#include "pch.h"
#include "hook.h"
#include "wvs/iteminfo.h"
#include "wvs/clientsocket.h"
#include "wvs/avatar.h"
#include "ztl/ztl.h"

// ============================================================
// 六戒（戒5/戒6）核心 —— 按 md「六戒_服务端客户端插件改动照抄.md」的 ShadowZRefForBp 设计
//   槽位：戒5 = BP52 / 库存 -52；戒6 = BP53 / 库存 -53
//   UI 坐标：戒5 红3=(104,35)，戒6 红4=(137,35)
//
// 为什么必须走「影子」：
//   客户端原生 Character TSec 装备数组只有 52 槽（普通 this+235、现金 this+651）。
//   若把槽位 -52/-53 直接写进原生数组，-52 会写到 this+235+8*52 = this+651（现金槽0），
//   污染现金装备；-53 更越界。因此 -52/-53 一律走 DLL 静态影子 ZRef（g_ring52ZRef[2]）。
//
// 影子存储（ZRef<GW_ItemSlotBase> 8 字节，指针在 +4）：
//   g_ring52ZRef[0] = 占位（vtable/refcount 区），g_ring52ZRef[1] = 实际物品指针（+4 偏移）
//   ShadowZRefForBp(52) 返回 &g_ring52ZRef[0]（ZRef 对象起始）
//
// 核心链路（md 7e）：
//   SetItem(-52/-53) 被 cave 拦截 -> 写到 shadow ZRef（不碰原生数组）
//   GetItem(-52/-53) 被 cave 拦截 -> 从 shadow ZRef 读物品指针
//   bound imm（-51）抬到 -53，让 -52/-53 能进 shl 分支被 cave 接管
//
// 安装顺序（md 7i，致命）：
//   1. Clear ring shadows
//   2. 装 GetItem/SetItem addr cave
//   3. 再抬 bound imm（>= -53）
//   4. 装 draw / dblclick / apply-max / HitTest
//   5. ATTACH_HOOK(is_correct_bodypart) + get_bodypart_from_item
//   禁止先抬 bound 再装 cave（-53 会砸 TSecType @Char+0x293）
// ============================================================

// 影子总开关：1=启用 GetItem/SetItem 影子 + bound 抬升（核心）
#define SIXRINGS_ENABLE_SHADOW 1
// UI 扩展（绘制 7f / 双击 7g / 坐标）：1=启用，0=仅影子（数据安全存取，不画图标不双击）
// 2026-08-04：native_test 已改 jmp kDrawCommonJoin(0x7FEEEC)、draw_empty/too_high 已改 jmp kDrawSkipSlot，
// 崩溃点已修，现启用绘制+双击（装备栏显示戒5/6 的必要条件）。保留 Log* 诊断日志便于出问题定位。
#define SIXRINGS_ENABLE_UI_EXT 1

namespace sixrings {

// ============ 7d. 影子 ZRef 存储（戒5/6） ============
// 静态 ZRef 对象（8 字节数组），[0]=占位，[1]=实际物品指针（对应 ZRef 指针 +4 偏移）
alignas(8) static void* g_ring52ZRef[2] = {nullptr, nullptr};
alignas(8) static void* g_ring53ZRef[2] = {nullptr, nullptr};
// 返回指定 BP 的影子 ZRef 对象起始地址（戒5/6 专用）
static void* __cdecl ShadowZRefForBp(int bp) {
    switch (bp) {
    case 52: return &g_ring52ZRef[0];
    case 53: return &g_ring53ZRef[0];
    default: return nullptr;
    }
}

// 返回指定库存负槽的影子 ZRef 对象起始地址（-52/-53 专用）
static void* __cdecl ShadowZRefForNegSlot(int nSlot) {
    if (nSlot == -52 || nSlot == -53) {
        return ShadowZRefForBp(-nSlot);
    }
    return nullptr;
}

// 获取当前角色 CharacterData：CWvsContext 单例 @0xBE7918 -> CharacterData @+0x20B8
// （偏移 0x20B8 与 beautyshop.cpp kOff_CharacterDataInCtx 一致，项目已验证）
// 双击穿戴找空槽需要真正的 CD 槽位：原生 0x4F0B72 用 var_1C(非CD)+0x28B 索引导致
// 戒指多槽全部判空、永远替换 1 号位。这里提供可靠 CD 供 site2 检查 GetItem 数组。
static void* __cdecl GetRingCharData() {
    void* pCtx = *reinterpret_cast<void**>(0x00BE7918);
    if (!pCtx) return nullptr;
    return *reinterpret_cast<void**>(reinterpret_cast<char*>(pCtx) + 0x20B8);
}

// 清空影子（登录/换角色时调用）
// cached character gender (0=male,1=female), updated by hook_is_correct_bodypart
static int g_nSixRingsGender = 0;
// g_slotXY_M 54项 (index0-53, BP1-54), 戒5(BP52)/戒6(BP53) 自定义坐标
static int g_slotXY_M[54][2] = {
  {38,35},   {38,68},   {71,101},   {137,101},   {38,134},   {38,167},
  {71,200},   {5,167},   {5,134},   {170,134},   {137,134},   {137,167},
  {170,167},   {137,233},   {137,68},   {170,68},   {71,134},   {5,233},
  {38,233},   {71,233},   {5,68},   {71,167},   {104,134},   {0,0},
  {0,0},   {0,0},   {0,0},   {0,0},   {0,0},   {0,0},
  {0,0},   {0,0},   {0,0},   {0,0},   {0,0},   {0,0},
  {0,0},   {0,0},   {0,0},   {0,0},   {0,0},   {0,0},
  {0,0},   {0,0},   {0,0},   {0,0},   {0,0},   {0,0},
  {0,0},   {0,0},   {0,0},   {137,35},   {170,35},   {0,0},
};
// g_slotXY_F 54项 (index0-53, BP1-54), 戒5(BP52)/戒6(BP53) 自定义坐标
static int g_slotXY_F[54][2] = {
  {38,35},   {38,68},   {71,101},   {104,101},   {38,134},   {38,167},
  {71,200},   {5,167},   {5,134},   {137,134},   {104,134},   {104,167},
  {137,167},   {112,77},   {104,68},   {137,68},   {71,134},   {5,233},
  {38,233},   {71,233},   {0,0},   {0,0},   {0,0},   {0,0},
  {0,0},   {0,0},   {0,0},   {0,0},   {0,0},   {0,0},
  {0,0},   {0,0},   {0,0},   {0,0},   {0,0},   {0,0},
  {0,0},   {0,0},   {0,0},   {0,0},   {0,0},   {0,0},
  {0,0},   {0,0},   {0,0},   {0,0},   {0,0},   {0,0},
  {0,0},   {0,0},   {0,0},   {104,35},   {137,35},   {0,0},
};
// ============ 8. Ring5/6 slot XY table patch (male/female, DLL local big table) ============
// Draw BP52/53 coords come from lea table-base imm in sub_7FEFEA/sub_7FF006 (index=bodypart-1).
// Native male 0xBE2580 / female 0xBE23F0 only ~50 entries; female BP52/53 would hit male BP2/3.
// Patch 4 lea imm (0xBE2580/0xBE23F0) to DLL local tables g_slotXY_M/F (BP52/53 custom coords).
static void __cdecl PatchRingSlotXYTables() {
    void* pM1 = GetAddressByPatternQuiet(NULL, "8D 04 C5 80 25 BE 00");
    void* pM2 = GetAddressByPatternQuiet(NULL, "8D 0C C5 80 25 BE 00");
    void* pF1 = GetAddressByPatternQuiet(NULL, "8D 04 C5 F0 23 BE 00");
    void* pF2 = GetAddressByPatternQuiet(NULL, "8D 0C C5 F0 23 BE 00");
    if (pM1) { Patch4((uintptr_t)pM1 + 3, (DWORD)(uintptr_t)&g_slotXY_M[0]); }
    if (pM2) { Patch4((uintptr_t)pM2 + 3, (DWORD)(uintptr_t)&g_slotXY_M[0]); }
    if (pF1) { Patch4((uintptr_t)pF1 + 3, (DWORD)(uintptr_t)&g_slotXY_F[0]); }
    if (pF2) { Patch4((uintptr_t)pF2 + 3, (DWORD)(uintptr_t)&g_slotXY_F[0]); }
}
void __cdecl ClearRingShadows() {
    g_ring52ZRef[0] = nullptr;
    g_ring52ZRef[1] = nullptr;
    g_ring53ZRef[0] = nullptr;
    g_ring53ZRef[1] = nullptr;
}


inline bool IsRingExtendedSlot(int slot) {
    return slot == -52 || slot == -53;
}


// ============ Decode entry detour (server-driven shadow clear) ============
// CharacterData::Decode @0x4E5CC0 entry patched (overwrites push 34h; lea esi first 5 bytes).
// On every Decode (character login/map change), clears shadow unconditionally,
// rebuilds native instructions and jumps back to pop ebx (0x4E5CC8).
// Decode then iterates server-sent equip packets; -52/-53 redirected to shadow.
// Guarantees shadow always == current character server data, no cross-contamination.
// Sig: "6A 34 8D B0 EB 00 00 00 5B 33 FF" (unique: Decode entry push 34h..xor edi,edi)
static DWORD kDecodeEntryBack = 0x004E5CC8;  // pop ebx (after push+lea rebuilt)
__declspec(naked) void DecodeEntry_ClearShadows_cave() {
    __asm {
        push eax
        push ecx
        push edx
        call ClearRingShadows
        pop edx
        pop ecx
        pop eax
        push 34h                     // rebuild overwritten native instr
        lea esi, [eax + 0EBh]
        jmp kDecodeEntryBack         // -> pop ebx (0x4E5CC8) continue native Decode
    }
}
void InstallDecodeEntryCave() {
    void* pDecode = GetAddressByPatternQuiet(NULL, "6A 34 8D B0 EB 00 00 00 5B 33 FF");
    if (!pDecode) {
        LOG_WARN("[SixRings] Decode entry pattern not found, skip decode-entry cave");
        return;
    }
    kDecodeEntryBack = (DWORD)((uintptr_t)pDecode + 8);  // push+lea = 8 bytes -> pop ebx
    PatchJmp((uintptr_t)pDecode, &DecodeEntry_ClearShadows_cave);
}
// ============ 7e. GetItem / SetItem 影子 cave ============
// GetItem @0x42838B（shl eax,3），back @0x428396（test ecx,ecx）
//   原生：shl eax,3 / sub ecx,eax / mov ecx,[ecx+0xEB]
//   拦截 -52/-53 走影子：从 g_ringXXZRef[1] 读物品指针到 ecx，再跳 back
// SetItem @0x47B10C（shl eax,3），back @0x47B117（jmp loc_47B14D 写槽公共点）
//   原生：shl eax,3 / sub ecx,eax / add ecx,0xE7
//   拦截 -52/-53 走影子：ecx = shadow ZRef 对象地址（写入目标），再跳 back

// GetItem 返回跳转点（原生 `test ecx,ecx` 处，写入 ZRef+4 + InterlockedIncrement）
static DWORD kGetItemAddrBack = 0x00428396;
// SetItem 返回跳转点（原生 `jmp loc_47B14D` 处，写槽公共点）
static DWORD kSetItemAddrBack = 0x0047B117;

__declspec(naked) void GetItem_ExtraRingAddr_cave() {
    __asm {
        cmp eax, -52
        jg  native_get_direct
        cmp eax, -53
        jl  native_get_direct
        ; eax == -52 or -53
        push ecx
        push eax
        call ShadowZRefForNegSlot
        test eax, eax
        jz  native_get_pop
        mov ecx, dword ptr [eax + 4]    ; ecx = shadow 存的物品指针
        pop eax                         ; 弹原生 push eax 的 slot
        pop eax                         ; 弹原生 push ecx 的 ecx
        jmp kGetItemAddrBack
    native_get_pop:
        pop eax
        pop ecx
    native_get_direct:
        shl eax, 3
        sub ecx, eax
        mov ecx, dword ptr [ecx + 0xEB]
        jmp kGetItemAddrBack
    }
}

__declspec(naked) void SetItem_ExtraRingAddr_cave() {
    __asm {
        cmp eax, -52
        jg  native_set_direct
        cmp eax, -53
        jl  native_set_direct
        ; eax == -52 or -53
        push ecx
        push eax
        call ShadowZRefForNegSlot
        test eax, eax
        jz  native_set_pop
        mov ecx, eax                   ; ecx = shadow ZRef 对象地址（写入目标）
        pop eax
        pop eax
        jmp kSetItemAddrBack
    native_set_pop:
        pop eax
        pop ecx
    native_set_direct:
        shl eax, 3
        sub ecx, eax
        add ecx, 0xE7
        jmp kSetItemAddrBack
    }
}

// 安装 GetItem/SetItem 影子 cave（特征码定位，不写死 RVA）
// GetItem 特征码：C1 E0 03 2B C8 8B 89 EB 00 00 00 85 C9  -> shl eax,3 / sub ecx,eax / mov ecx,[ecx+0xEB] / test ecx,ecx
// SetItem 特征码：C1 E0 03 2B C8 81 C1 E7 00 00 00 EB 34  -> shl eax,3 / sub ecx,eax / add ecx,0xE7 / jmp loc_47B14D
void InstallGetSetShadowCave() {
    void* pGet = GetAddressByPatternQuiet(NULL, "C1 E0 03 2B C8 8B 89 EB 00 00 00 85 C9");
    void* pSet = GetAddressByPatternQuiet(NULL, "C1 E0 03 2B C8 81 C1 E7 00 00 00 EB 34");
    if (!pGet || !pSet) {
        LOG_WARN("[SixRings] Get/Set cave pattern not found (Get=0x%08X Set=0x%08X), skip shadow", 
            (uintptr_t)pGet, (uintptr_t)pSet);
        return;
    }
    // 更新返回跳转点（用扫描到的实际地址 + 固定偏移，兼容地址浮动）
    kGetItemAddrBack = (DWORD)((uintptr_t)pGet + 0x0B);  // 0x42838B + 0x0B = 0x428396
    kSetItemAddrBack = (DWORD)((uintptr_t)pSet + 0x0B);  // 0x47B10C + 0x0B = 0x47B117
    PatchJmp((uintptr_t)pGet, &GetItem_ExtraRingAddr_cave);
    PatchJmp((uintptr_t)pSet, &SetItem_ExtraRingAddr_cave);
}

// ============ 7e. bound imm 抬升（让 -52/-53 能进 shl 分支被 cave 接管） ============
// GetItem bound @0x42834E: cmp eax, 0xFFFFFFCD(-51)；SetItem bound @0x47B0BF: 同
//   特征码 83 F8 CD 7D 09 83 F8 9C 命中两处；区分第 11 字节：
//   GetItem = 0F 8D 91（jge loc_4283EC），SetItem = 0F 8D 9C（jge loc_47B169）
// imm 从 0xCD(-51) 抬到 0xCB(-53)，放行 -52/-53
void PatchRingSlotBound() {
    // GetItem bound 不能用完整特征码 "83 F8 CD 7D 09 83 F8 9C 0F 8D 91" 扫描：
    // 因为 SetItem 也有相同 8 字节前缀 "83 F8 CD 7D 09 83 F8 9C"，GetAddressByPatternQuiet
    // 在 SetItem 处遇到该前缀、后缀 0F 8D 9C != 91 即整体返回 NULL，导致 GetItem 永远扫不到。
    // 改用：先定位 GetItem 的 shl 段（唯一特征码，已知能命中 0x42838B），再向前找
    // "83 F8 CD"（cmp eax,-51）即 bound 指令，抬高其 imm 到 -53，放行 -52/-53。
    void* pGet = GetAddressByPatternQuiet(NULL, "C1 E0 03 2B C8 8B 89 EB 00 00 00 85 C9");
    if (pGet) {
        uintptr_t pBound = 0;
        for (int off = 4; off < 0x120; off++) {
            unsigned char* p = (unsigned char*)pGet - off;
            if (p[0] == 0x83 && p[1] == 0xF8 && p[2] == 0xCD) {  // cmp eax, -51
                pBound = (uintptr_t)p;
                break;
            }
        }
        if (pBound) {
            Patch1(pBound + 2, 0xCB);   // imm 0xCD -> 0xCB (-53)
        } else {
            LOG_WARN("[SixRings] GetItem slot bound (cmp eax,-51) not found near shl, skip");
        }
    } else {
        LOG_WARN("[SixRings] GetItem shl pattern not found, skip bound");
    }
    // SetItem：83 F8 CD 7D 09 83 F8 9C 0F 8D 9C
    void* pSetBound = GetAddressByPatternQuiet(NULL, "83 F8 CD 7D 09 83 F8 9C 0F 8D 9C");
    if (pSetBound) {
        Patch1((uintptr_t)pSetBound + 2, 0xCB);   // imm 0xCD -> 0xCB (-53)
    } else {
        LOG_WARN("[SixRings] SetItem slot bound pattern not found, skip");
    }
}

// ============ 1. CharacterData::Decode 抬槽位边界（apply-max，md 7h） ============
// 原机器码（Angel.exe 已确认）：
//   equip 区段 0x4E5D0C : 83 FE 33 7F 50   (cmp esi,0x33; jg)
//   cash 区段 0x4E5DCC : 83 FE 33 7F 53   (cmp esi,0x33; jg)
// 0x33=51，改成 0x37=55，让槽位 52/53 被客户端 Decode 接收
// 2026-08-15 修复（方案A）：只抬 equip 段，cash 段保持 51 边界！
// 原因：cash 段没有 shadow cave 保护（Decode_EquipTarget_cave 只挂 equip 段），
// 若放开 52/53，原生 lea ecx,[eax+esi*8+0E7h] 会把 52/53 算到现金区(0x287/0x28F)，
// 与现金帽(-101) 抢同一内存 -> 戒6图标被顶成空白 / 先帽后戒闪退（用户实测）。
// 戒5/6 是普通戒指，走 equip 段 shadow 即可，不需要 cash 段放行。
void PatchDecodeSlotBound() {
    void* pEquip = GetAddressByPatternQuiet(NULL, "83 FE 33 7F 50");
    if (pEquip) {
        Patch1((uintptr_t)pEquip + 2, 0x37);
    } else {
        LOG_WARN("[SixRings] Decode equip bound pattern not found, skip");
    }
    // 注意：不再 patch cash 段边界（83 FE 33 7F 53），保持 51，避免与现金帽冲突
}

// ============ 5. CUIEquip::Draw 主循环上限 51 -> 55 ============
// CUIEquip::Draw @0x7FEC81，主循环上限 @0x7FEFB4
//   39 03 89 4D E0 0F 95 C0 83 C0 32 39 45 08 -> imm 0x32=50 -> 53(0x35)
// 立即数在索引10（0x32），不是索引9（ModRM 0xC0）。曾写 pLoop+9 把 ModRM 改成 0x37，
// 破坏 add eax,0x32 为非法指令 -> UI_EXT=1 进图即崩（UI_EXT=0 不调用此函数所以不崩）。
void PatchEquipDrawLoop() {
    void* pLoop = GetAddressByPatternQuiet(NULL, "39 03 89 4D E0 0F 95 C0 83 C0 32 39 45 08");
    if (pLoop) {
        Patch1((uintptr_t)pLoop + 10, 0x35);  // 50->53 (BP1-53, ring6 stop)
    } else {
        LOG_WARN("[SixRings] EquipDraw loop bound pattern not found, skip");
    }
}

// ============ Decode 快路径 shadow cave（防 -52/-53 写原生数组污染） ============
// CharacterData::Decode 装备段，普通玩家进图走快路径，直接写原生数组：
//   0x4E5D4E: lea eax,[ebp-2Ch] ; push eax ; mov eax,[ebp-14h]
//   0x4E5D55: lea ecx,[eax+esi*8+0E7h]   <-- 目标 ZRef 地址，bodypart=52/53 会越界写 this+0x287 污染 cash 区
//   0x4E5D5C: call sub_428285
// 必须在 0x4E5D55 拦截，bodypart 52/53 重定向 shadow ZRef；其余走原生
static DWORD kDecodeCallTarget = 0x004E5D5C;  // call sub_428285 处

__declspec(naked) void Decode_EquipTarget_cave() {
    __asm {
        cmp esi, 52
        je  do_shadow
        cmp esi, 53
        jne native_target
    do_shadow:
        ; bodypart 52/53 (fast path: esi positive) -> ecx = shadow ZRef 地址
        ; note: fast path @0x4E5D4E runs WITHOUT neg esi; esi stays positive
        push eax
        push esi
        call ShadowZRefForBp
        add esp, 4
        mov ecx, eax
        pop eax
        jmp kDecodeCallTarget
    native_target:
        lea ecx, [eax + esi*8 + 0E7h]   ; 还原原生
        jmp kDecodeCallTarget
    }
}

// 安装 Decode 快路径 cave（特征码定位）
void InstallDecodeShadowCave() {
    void* pTarget = GetAddressByPatternQuiet(NULL, "8D 45 D4 50 8B 45 EC 8D 8C F0 E7 00 00 00");
    if (!pTarget) {
        LOG_WARN("[SixRings] Decode equip-target pattern not found, skip decode cave");
        return;
    }
    // lea ecx 在 +7 处（0x4E5D4E+7=0x4E5D55）；call 在 +0x0E 处（0x4E5D5C）
    void* pLea = (void*)((uintptr_t)pTarget + 7);
    kDecodeCallTarget = (DWORD)((uintptr_t)pTarget + 0x0E);
    PatchJmp((uintptr_t)pTarget + 7, &Decode_EquipTarget_cave);
}

// ============ 2. is_correct_bodypart 放行 BP52/53 ============
// bool __cdecl is_correct_bodypart(int nItemID, int nBodyPart, int nGender) @0x460358
typedef bool(__cdecl* is_correct_bodypart_fn)(int, int, int);
static is_correct_bodypart_fn orig_is_correct_bodypart = nullptr;
// [2026-09-24] 134(katara) 穿戴三轮校验（定义在 dualblade.cpp）：
//     job/10==43 && 主武器类别==133 && subJob==1
extern "C" int DualBlade_CanWearKatara(void);

static bool __cdecl hook_is_correct_bodypart(int nItemID, int nBodyPart, int nGender) {
    g_nSixRingsGender = nGender;   // cache gender for HitTest coordinate table selection
    if ((nBodyPart == 52 || nBodyPart == 53) && (nItemID / 10000) == 111) {
        return true;
    }
    // Dual Blade katara (134xxxx): allow SHIELD(10) or WEAPON(11) so the off-hand
    // katara can sit in the shield slot next to the main-hand kukri.
    // ★★ [2026-09-24 用户口径] 这里是【穿戴合法性】判定，是"134 能不能穿"的正确关口：
    //   三轮校验 job/10==43 && 主武器 133 && subJob==1（DualBlade_CanWearKatara）。
    //   ★ 不能在这里用"盾位已是 katara"那种判定 —— 此刻 katara 还没穿上，会自锁。
    //   （映射层 get_bodypart_from_item 只做"134 -> 槽位 10"，不加校验。）
    if ((nItemID / 10000) == 134 && (nBodyPart == 10 || nBodyPart == 11)) {
        if (DualBlade_CanWearKatara()) {
            return true;
        }
        return orig_is_correct_bodypart(nItemID, nBodyPart, nGender);   // 非双刀：原生判定
    }
    return orig_is_correct_bodypart(nItemID, nBodyPart, nGender);
}

// ============ 3. get_bodypart_from_item 扩戒指数组 ============
// int get_bodypart_from_item(int nItemID, int a2_gender, int* a3_bodyParts, int a4_writeAll) @0x4606A0
// 戒指(前缀111) 原生写 {12,13,15,16} 返回4；扩展为 {52,53,12,13,15,16} 返回6
typedef int(__cdecl* get_bodypart_from_item_fn)(int, int, int*, int);
static get_bodypart_from_item_fn orig_get_bodypart_from_item = nullptr;
static int __cdecl hook_get_bodypart_from_item(int nItemID, int a2_gender, int* a3_bodyParts, int a4_writeAll) {
    // Dual Blade katara (134xxxx): map to SHIELD(10) so the equip UI targets slot -10.
    if ((nItemID / 10000) == 134) {
        if (a3_bodyParts) a3_bodyParts[0] = 10;
        return 1;
    }
    // Ring(111xxxx): extend {12,13,15,16} -> {52,53,12,13,15,16}
    if ((nItemID / 10000) != 111)
        return orig_get_bodypart_from_item(nItemID, a2_gender, a3_bodyParts, a4_writeAll);
    if (a4_writeAll) {
        int count = orig_get_bodypart_from_item(nItemID, a2_gender, a3_bodyParts, 1);
        a3_bodyParts[count]     = 52;
        a3_bodyParts[count + 1] = 53;
        return count + 2;
    } else {
        int allParts[8];
        int count = orig_get_bodypart_from_item(nItemID, a2_gender, allParts, 1);
        allParts[count]     = 52;
        allParts[count + 1] = 53;
        a3_bodyParts[0] = allParts[0];
        return count + 2;
    }
}

#if SIXRINGS_ENABLE_UI_EXT
// ============ 7f. 绘制：强制 BP52/53 走 HasItem 影子 ============
// DrawForceNormal site @0x7FEEC2（test esi,esi; jz）：BP52/53 强制走 HasItem 影子路径
// DrawHasItem   site @0x7FEEDB（mov ecx,[ebp-14h]）：BP52/53 从 ShadowZRefForBp 读物品
//
// 说明：0x7FEEDB 被安装成 DrawHasItem_Bp53_shadow_cave 后，
//       DrawForceNormalBp52_53_cave 在 BP52/53 时 `push 0x7FEEDB; ret` 直达该 cave。
//       cave 从影子读物品指针填入 esi(v20) 并设置 v44，然后跳回绘制公共点。

static DWORD kDrawHasItemMovEcx = 0x007FEEDB;  // DrawHasItem site（= shadow cave 入口）
static DWORD kDrawCommonJoin   = 0x007FEEEC;   // 绘制公共点（xor esi,edi 处，set 完 esi/v44 后汇合）
static DWORD kDrawNativeContinue = 0x007FEEC6; // 原 test 之后 mov ecx,[ebp-24h] 处
static DWORD kDrawSkipSlot     = 0x007FEFA5;   // 循环步进点 loc_7FEFA5（++v49）：shadow 空时跳过绘制

// 检查当前槽位 BP（[ebp+8]）是否 52/53：是则强制走 HasItem 影子分支
__declspec(naked) void DrawForceNormalBp52_53_cave() {
    __asm {
        cmp dword ptr [ebp + 8], 52
        jb  native_test
        cmp dword ptr [ebp + 8], 53
        ja  too_high
        xor esi, esi              ; v20 = 0，强制走 0x7FEEDB HasItem 分支
        push kDrawHasItemMovEcx   ; 直达 DrawHasItem_Bp53_shadow_cave（0x7FEEDB 已被 cave 接管）
        ret
    too_high:
        ; BP >= 54：原生数组无此槽，跳过绘制（防原生画越界垃圾崩溃）
        jmp kDrawSkipSlot
    native_test:
        test esi, esi             ; 还原原 85 F6
        jz  native_jz
        ; esi != 0：0x7FEEC6 被 PatchJmp 覆盖，重建 mov ecx,[ebp-24h]..mov [ebp-1Ch],eax 再跳公共点
        mov ecx, dword ptr [ebp - 24h]
        mov edx, dword ptr [ebp - 14h]
        xor eax, eax
        xor edi, edi
        cmp dword ptr [ecx + edx], edi
        setnz al
        mov dword ptr [ebp - 1Ch], eax
        jmp kDrawCommonJoin
    native_jz:
        jmp kDrawHasItemMovEcx    ; 原 0x7FEEC4 jz -> 0x7FEEDB
    }
}

// 从 ShadowZRefForBp 读物品指针作为 v20，设置 v44，跳到公共点
// 入口时 [ebp+8]=BP，此 cave 接管 0x7FEEDB（mov ecx,[ebp-14h]）
// 仅 BP52/53 走影子；其它 BP 还原原生 0x7FEEDB 逻辑（v20=v19, v44=*v46!=0）
__declspec(naked) void DrawHasItem_Bp53_shadow_cave() {
    __asm {
        cmp dword ptr [ebp + 8], 52
        jb  native_has
        cmp dword ptr [ebp + 8], 53
        ja  native_has
        ; BP52/53 -> 从影子读
        mov eax, dword ptr [ebp + 8]
        push ecx
        push eax
        call ShadowZRefForBp
        add esp, 4
        pop ecx
        test eax, eax
        jz  draw_empty
        mov ecx, dword ptr [eax + 4]      ; ecx = shadow 物品指针
        test ecx, ecx
        jz  draw_empty
        mov esi, ecx                      ; v20 = 物品指针
        xor edi, edi                      ; 复位 edi！原生 0x7FEEE7 在此清零 edi，
                                          ; 缺失会让 edi 残留上一 BP 的 BP-1 值，经 0x7FEF30-32
                                          ; push edi 污染 bMag2/bPetDead/bHideCashIcon，
                                          ; 导致 bHideCashIcon!=0 -> 图标不画（BP53 消失根因）
        mov dword ptr [ebp - 1Ch], 1      ; v44 = 1 (HasItem)
        jmp kDrawCommonJoin
    draw_empty:
        ; shadow 空（无截5/截6）→ 直接跳过绘制，继续循环（防 esi=0 被绘制引发崩溃）
        jmp kDrawSkipSlot
    native_has:
        ; 还原原生 0x7FEEDB 分支
        mov ecx, dword ptr [ebp - 14h]
        xor eax, eax
        cmp dword ptr [ecx], eax
        mov esi, edi
        setnz al
        xor edi, edi
        mov dword ptr [ebp - 1Ch], eax
        jmp kDrawCommonJoin
    }
}

// 安装绘制 hook（特征码定位）
void InstallDrawShadow() {
    void* pForce = GetAddressByPatternQuiet(NULL, "85 F6 74 15 8B 4D DC 8B 55 EC 33 C0 33 FF 39 3C 11");
    void* pHas   = GetAddressByPatternQuiet(NULL, "8B 4D EC 33 C0 39 01 8B F7 0F 95 C0 33 FF 89 45 E4");
    if (!pForce || !pHas) {
        LOG_WARN("[SixRings] Draw hook pattern not found (Force=0x%08X Has=0x%08X), skip draw",
            (uintptr_t)pForce, (uintptr_t)pHas);
        return;
    }
    // 更新跳回点：0x7FEEDB 处覆盖 mov ecx,[ebp-14h]（3字节）后，原生下一句是 xor eax,eax（0x7FEEDE）
    // 但 shadow cave 已重建逻辑并跳到公共点 0x7FEEEC，故需先安装 Has cave 再 Force cave。
    kDrawHasItemMovEcx = (DWORD)(uintptr_t)pHas;
    // 公共点 0x7FEEEC 在 Force site 之后的固定偏移：0x7FEEC2 + 0x2A = 0x7FEEEC
    kDrawCommonJoin = (DWORD)((uintptr_t)pForce + 0x2A);
    kDrawNativeContinue = (DWORD)((uintptr_t)pForce + 0x04);  // 0x7FEEC6
    kDrawSkipSlot        = (DWORD)((uintptr_t)pForce + 0xE3);  // 0x7FEEC2 + 0xE3 = 0x7FEFA5 (++v49)
    PatchJmp((uintptr_t)pHas, &DrawHasItem_Bp53_shadow_cave);
    PatchJmp((uintptr_t)pForce, &DrawForceNormalBp52_53_cave);
}

// ============ 7g. 双击：占用读影子 + 六满轮询 + 已装备双击卸 ============
// site1 @0x4F0B58（xor ecx,ecx）DblClick_EquippedUnequip：已装备双击卸
// site2 @0x4F0B72（cmp [esi+edx*8+28Bh],0）DblClick_OccBp53：BP52/53 占用读影子
// site3 @0x4F0B84（jmp loc_4EFD4C）DblClick_RingFullRotate：六槽全满轮询

// 双击轮询 index
static int g_ringDblClickRotateIdx = 0;
static int __cdecl RingFullRotatePickIndex() {
    const int idx = g_ringDblClickRotateIdx % 6;
    g_ringDblClickRotateIdx = (g_ringDblClickRotateIdx + 1) % 1000000;
    return idx;
}

// 判断 BP 是否为戒头（含扩展戒 52/53）
static bool __cdecl IsRingBodyPartListHead(int bp) {
    return bp == 52 || bp == 53 || bp == 12 || bp == 13 || bp == 15 || bp == 16;
}

// 占用检查：BP52/53 读影子而非 Char+0x28B（@4F0B72）
// 原生：cmp dword ptr [esi+edx*8+28Bh],0 ; jz loc_4F0B89
//   拦截：edx=BP，若 52/53 则读 ShadowZRefForBp(bp)[1] 是否非空
static DWORD kDblOccNative = 0x004F0B7A;   // 原 jz loc_4F0B89 目标处（非空则 continue）
static DWORD kDblOccSkip  = 0x004F0B89;    // 空则跳（push [ebp+ecx*4+var_124] 装备）
__declspec(naked) void DblClick_OccBp53_cave() {
    __asm {
        cmp edx, 52
        jb  native_occ
        cmp edx, 53
        ja  native_occ
        push ecx
        push edx
        call ShadowZRefForBp
        add esp, 4
        pop ecx
        test eax, eax
        jz  occ_empty
        cmp dword ptr [eax + 4], 0         ; shadow[1] 非空 => 已占用
        jnz occ_occupied
    occ_empty:
        jmp kDblOccSkip                    ; 空 -> 跳去装备
    occ_occupied:
        jmp kDblOccNative                  ; 已占用 -> 原生 continue（inc ecx）
    native_occ:
        ; 原生 0x4F0B72 用 var_1C(非CD)+0x28B 索引，戒指多槽全判空 -> 永远替换1号位。
        ; 改用 GetRingCharData 取真 CD，检查 GetItem 数组槽占用（起点 CD+0xEB）。
        ; BUG(2026-08-15): call GetRingCharData 是 __cdecl 会破坏 edx，
        ;   之前 mov ecx,edx 用垃圾 bodyPart 导致 12/13/15/16 占用判断全乱 +
        ;   越界崩溃(target=0xCBA24907 量级)。改为从栈恢复 bodyPart：
        ;   栈布局 push eax,ecx,edx -> [esp]=edx原值,[esp+4]=ecx原值,[esp+8]=eax原值。
        push eax
        push ecx
        push edx
        call GetRingCharData
        test eax, eax
        jz  native_empty
        mov esi, eax
        mov ecx, dword ptr [esp]                ; ecx = bodyPart (从栈取回，edx 已被 call 破坏)
        shl ecx, 3                              ; ecx = bodyPart*8
        cmp dword ptr [esi + ecx + 0xEB], 0     ; CD + bodyPart*8 + 0xEB (GetItem 槽)
        pop edx
        pop ecx
        pop eax
        jz  native_skip
        jmp kDblOccNative
    native_empty:
        pop edx
        pop ecx
        pop eax
    native_skip:
        jmp kDblOccSkip
    }
}

// 已装备双击卸（@4F0B58）：BP52/53 读影子占用，决定是否卸下
// 原生：xor ecx,ecx ; test edi,edi ; jle loc_4EFD4C ...
// 最小实现：直接走原生（保留原行为），戒5/6 的"已装备双击卸"依赖 OccBp53 + WearEquipItem 链路。
static DWORD kDblUnequipContinue = 0x004F0B62;  // 原 lea eax,[ebp+var_124] 处
__declspec(naked) void DblClick_EquippedUnequip_cave() {
    __asm {
        xor ecx, ecx
        test edi, edi
        jmp kDblUnequipContinue
    }
}

// 六槽全满：轮询 index 再 wear（@4F0B84，原 jmp loc_4EFD4C）
static DWORD kDblEquipWearNative = 0x004F0B89;  // push [ebp+ecx*4+var_124] 装备点
static DWORD kDblEquipFailExit  = 0x004EFD4C;   // 失败退出
__declspec(naked) void DblClick_RingFullRotate_cave() {
    __asm {
        lea eax, [ebp - 124h]
        mov edx, dword ptr [eax]
        push edx
        call IsRingBodyPartListHead
        add esp, 4
        test eax, eax
        jz  fail_native
        call RingFullRotatePickIndex
        mov ecx, eax
        jmp kDblEquipWearNative
    fail_native:
        jmp kDblEquipFailExit
    }
}

// 安装双击 hook（特征码定位）
void InstallDblClickShadow() {
    // site1: 33 C9 85 FF 0F 8E
    void* pSite1 = GetAddressByPatternQuiet(NULL, "33 C9 85 FF 0F 8E");
    // site2: 83 BC D6 8B 02 00 00 00 74 0D 41 83 C0 04 3B CF 7C E4 E9
    void* pSite2 = GetAddressByPatternQuiet(NULL, "83 BC D6 8B 02 00 00 00 74 0D 41 83 C0 04 3B CF 7C E4 E9");
    // site3: 41 83 C0 04 3B CF 7C E4 E9 (jmp 在 +8)
    void* pSite3 = GetAddressByPatternQuiet(NULL, "41 83 C0 04 3B CF 7C E4 E9");
    if (!pSite1 || !pSite2 || !pSite3) {
        LOG_WARN("[SixRings] DblClick pattern not found (s1=0x%08X s2=0x%08X s3=0x%08X), skip dblclick",
            (uintptr_t)pSite1, (uintptr_t)pSite2, (uintptr_t)pSite3);
        return;
    }
    // site1: xor ecx,ecx 后原生 test edi,edi; jle; lea eax -> 跳回 0x4F0B62
    kDblUnequipContinue = (DWORD)((uintptr_t)pSite1 + 0x0A);  // 0x4F0B58 + 0x0A = 0x4F0B62
    // site2: cmp [esi+edx*8+28Bh],0 后原生 jz loc_4F0B89 -> continue 0x4F0B7A
    kDblOccNative = (DWORD)((uintptr_t)pSite2 + 0x08);        // 0x4F0B72 + 0x08 = 0x4F0B7A
    kDblOccSkip   = (DWORD)((uintptr_t)pSite2 + 0x17);        // 0x4F0B72 + 0x17 = 0x4F0B89
    // site3: jmp 在 +8 (0x4F0B7C+8=0x4F0B84)
    kDblEquipWearNative = (DWORD)((uintptr_t)pSite3 + 0x0D);  // 0x4F0B7C + 0x0D = 0x4F0B89
    PatchJmp((uintptr_t)pSite1, &DblClick_EquippedUnequip_cave);
    PatchJmp((uintptr_t)pSite2, &DblClick_OccBp53_cave);
    PatchJmp((uintptr_t)pSite3 + 0x08, &DblClick_RingFullRotate_cave);
}

// ============ get_real_equip loop1 bound 51->53 (simplest: GetItem cave handles shadow) ============
// Site: cmp [ebp+var_3C], 33h at 0x77E48D, pattern 83 7D C4 33 0F 8E 08 FF FF FF
// Patch imm at +3: 0x33 -> 0x35 (loop1 iterates -1..-53 instead of -1..-51)
// GetItem cave already redirects -52/-53 reads to g_ring52ZRef/g_ring53ZRef shadow.
// Stats accumulate naturally in v181(v173,v174,v172) via native loop logic. No need for separate cave.
static void InstallGetRealEquipLoop53() {
    void* pSite = GetAddressByPatternQuiet(NULL, "83 7D C4 33 0F 8E 08 FF FF FF");
    if (!pSite) {
        LOG_WARN("[SixRings] get_real_equip loop1 cmp [ebp-3Ch],33h not found");
        return;
    }
    Patch1((uintptr_t)pSite + 3, 0x35);
}

// ============ sub_77EC9F cave: redirect BP52/53 reads to shadow ============
static DWORD kSub77EC9FResume = 0x0077EDFA;   // cmp [eax+4], 0
static DWORD kSub77EC9FNext = 0x0077EFB2;     // advance arrays + loop

__declspec(naked) void Sub77EC9F_RingShadow_cave() {
    __asm {
        // ebx = v20 (loop counter 1..102)
        cmp ebx, 52
        jl  native_path           // v20 < 52: native logic
        cmp ebx, 53
        jg  native_path           // v20 > 53: native logic (cash array)

        // v20 == 52 or 53: read from shadow
        push ebx
        push ecx
        mov ecx, ebx
        neg ecx                   // ecx = -52 or -53
        push ecx
        call ShadowZRefForNegSlot
        add esp, 4
        pop ecx
        pop ebx
        test eax, eax
        jz  skip_iter             // no shadow item -> skip
        jmp kSub77EC9FResume      // eax = shadow ZRef -> stat accumulation

    native_path:
        // replicate displaced instructions (8 bytes at 0x77EDEF):
        //   83 FB 33        cmp ebx, 0x33 (51)
        //   8B 45 10        mov eax, [ebp+0x10]   (cash array base)
        //   7F 03           jg +3  (v20 > 51 -> use cash eax)
        //   8B 45 FC        mov eax, [ebp-0x04]   (normal array)
        cmp ebx, 33h
        mov eax, [ebp + 10h]
        jg  goto_resume
        mov eax, [ebp - 4]
        jmp kSub77EC9FResume
    goto_resume:
        jmp kSub77EC9FResume

    skip_iter:
        jmp kSub77EC9FNext        // -> 0x77EFB2: advance arrays + continue loop
    }
}

static void InstallSub77EC9FRingShadow() {
    // site 0x77EDEF: cmp ebx,33h / mov eax,[ebp+10h] / jg / mov eax,[ebp-4]
    void* pSite = GetAddressByPatternQuiet(NULL, "83 FB 33 8B 45 10 7F 03 8B 45 FC");
    if (!pSite) {
        LOG_WARN("[SixRings] sub_77EC9F ring-shadow site not found");
        return;
    }
    CodeCave((uintptr_t)pSite, &Sub77EC9F_RingShadow_cave, 8);
}

// ============ 7j. EquipHitTest for BP52/53 ============
// ????2026-08-04 IDA ?????????? EquipHitTest ?ù?????б? 0xBE2264?????????= ??????????
//   ????? BP50 ?????cmp ecx,0xBE23F4; jb????BP52/53 ?????????? -> ?????????н?5/6??
//   ????????????BP4/BP10-13 ????????б? x = ?л???? x - 33??y ????????б? = ????????
//   ??5/6 ?????? g_slotXY_M/F?????б???????????????BP52=(104,35) BP53=(137,35) ???????
//   ?? HitTestRingExtra ????????? (137,35)/(170,35) ??????У?δ?? 33x??-> ???б??????? 33px??
//   ?????????????"?????????6?????????????????"?????
// ??????CodeCave ???? EquipHitTest ??? 7 ???????? BP52/53 ???????Σ????б???????
//   ???з??? 52/53????????????????????????????????????????????λ???У???
// ??????????????????patch ???б?????? g_slotXY_M?????????? 8D 0D(lea) д?? + ??????
//   patch ?? DLL ??????? EquipHitTest ???? -> tooltip/????Ч?????????
static int HitTestRingExtra(int x, int y) {
    // Game EquipHitTest table 0xBE2264 = female draw coords (no gender split).
    // Male draw offset = +33x, but HitTest MUST use female coords for all.
    // BP52 hit rect = (104,35) BP53 = (137,35) for both M/F.
    int bx52 = 104, by52 = 35;
    int bx53 = 137, by53 = 35;
    int result = 0;
    if (x >= bx52 && x < bx52 + 32 && y >= by52 && y < by52 + 32) result = 52;
    else if (x >= bx53 && x < bx53 + 32 && y >= by53 && y < by53 + 32) result = 53;
    return result;
}
static DWORD kEquipHitTestAfterCave = 0x007FEC39;
__declspec(naked) void EquipHitTest_Bp5253_cave() {
    __asm {
        mov eax, [esp + 4]             ; x (arg_0 on caller's stack)
        mov edx, [esp + 8]             ; y (arg_4)
        push edx
        push eax
        call HitTestRingExtra
        add esp, 8
        test eax, eax
        jz  _hit_native
        ret 8                          ; ???? -> ???? BP?????? 8 ??????
    _hit_native:
        xor edx, edx                   ; ?????????? 7 ???
        mov ecx, 0x00BE2264
        jmp kEquipHitTestAfterCave
    }
}
void InstallEquipHitTestCave() {
    // EquipHitTest ????33 D2 B9 64 22 BE 00 (xor edx,edx; mov ecx,0xBE2264) 7 ???
    void* pTest = GetAddressByPatternQuiet(NULL, "33 D2 B9 64 22 BE 00");
    if (!pTest) {
        LOG_WARN("[SixRings] EquipHitTest pattern not found, skip HitTest");
        return;
    }
    kEquipHitTestAfterCave = (DWORD)((uintptr_t)pTest + 7);
    CodeCave((uintptr_t)pTest, &EquipHitTest_Bp5253_cave, 7);
}

// ============ ???? BP51 ?????????????? ============
// ????PatchEquipDrawLoop ???????? 50->53 ??BP51??112 ?????????????????????? v45??
//   ?????????? g_slotXY_M[50]={0,0} -> ????? (0,0) ?????? RedFrame BP=51 ??????
//   BP51 ?????5/6??BP52/53?????裬????????????????? sub_5D6458 ??? + sub_7FF006 ???????
// patch sub_7FEC81 ???????????? 0x7FEE89??cmp [ebp+8],0x30; jle loc_7FEFA5????
//   BP==51 ??? LABEL_40 (0x7FEFA5) ????????????? BP ????????????
// ??????83 7D 08 30 0F 8E 12 01 00 00??@0x7FEE89??Ψ???
static DWORD kRedDrawEnter = 0x007FEE93;   // ????????BP>48 ?? !=51 ??????
static DWORD kRedSkipSlot  = 0x007FEFA5;   // LABEL_40??++v49 ?????????
__declspec(naked) void HideSkinHoodRedFrame_cave() {
    __asm {
        cmp dword ptr [ebp + 8], 51
        jz  skip51
        cmp dword ptr [ebp + 8], 30h   ; ??? cmp [ebp+8],0x30
        jle skip51                       ; ??? jle loc_7FEFA5??BP<=48 ??????
        jmp kRedDrawEnter                ; BP>48 ?? !=51 -> 0x7FEE93 ??????
    skip51:
        jmp kRedSkipSlot                 ; BP51???? BP<=48?????????
    }
}
void InstallHideSkinHoodRedFrame() {
    void* pSite = GetAddressByPatternQuiet(NULL, "83 7D 08 30 0F 8E 12 01 00 00");
    if (!pSite) {
        LOG_WARN("[SixRings] Red-frame site pattern not found, skip BP51 draw hide");
        return;
    }
    kRedDrawEnter = 0x007FEE93;
    kRedSkipSlot  = 0x007FEFA5;
    PatchJmp((uintptr_t)pSite, &HideSkinHoodRedFrame_cave);
}
#endif // SIXRINGS_ENABLE_UI_EXT

} // namespace sixrings

using namespace sixrings;

void AttachSixRingsMod() {
    // md 7i ???????????????????
    InstallDecodeEntryCave();               // 0. Decode entry detour (server-driven shadow clear)
    ClearRingShadows();                      // 1. DLL init clear (one-time at startup) ?????
    PatchRingSlotXYTables();                 // 1.5 ?????(DLL???)

#if SIXRINGS_ENABLE_SHADOW
    PatchRingSlotBound();                    // 3. ??? bound imm??>= -53??
    InstallGetSetShadowCave();               // 2. ? GetItem/SetItem addr cave
    // ??? Decode???????? position 52/53 ?????? + ??·?? shadow ????????硣
    // ??????ж?±?????????????????? get_bodypart_from_item ??磬??????????????????
    // ?????????????????? Decode ???? -52/-53 ????????"???/?????"??
    PatchDecodeSlotBound();                  // 4a. Decode apply-max?????λ??? 51->55??
    InstallDecodeShadowCave();               // 4a2. Decode ??·??????52/53 ????? shadow ???????
    // 4a3. panel stats: extend get_real_equip loop1 bound 51->53 (use GetItem shadow cave)
    InstallGetRealEquipLoop53();
    InstallSub77EC9FRingShadow();              // 4a3b. stat validate: sub_77EC9F BP52/53 shadow read
#else
    LOG_WARN("[SixRings] shadow disabled (SIXRINGS_ENABLE_SHADOW=0)");
#endif

#if SIXRINGS_ENABLE_UI_EXT
    PatchEquipDrawLoop();                    // 4b. ??????????????????? UI_EXT????????????
    InstallDrawShadow();                     // 4c. ?????BP52/53 ?? HasItem ???
    InstallDblClickShadow();                 // 4d.
    InstallEquipHitTestCave();               // 4e. HitTest: BP52/53 click select + tooltip hover path ???????????? + ???????
    InstallHideSkinHoodRedFrame();              // 4f. ???? BP1 ????????????
#endif

    // 5. detour
    {
        orig_is_correct_bodypart = (is_correct_bodypart_fn)GetAddressByPatternQuiet(NULL, "55 8B EC 56 8B 75 08 56 E8");
        if (!orig_is_correct_bodypart) {
            LOG_WARN("[SixRings] is_correct_bodypart pattern not found, skip");
        } else if (!AttachHook(reinterpret_cast<void**>(&orig_is_correct_bodypart), CastHook(&hook_is_correct_bodypart))) {
            LOG_ERROR("[SixRings] is_correct_bodypart attach failed");
        }
    }
    {
        orig_get_bodypart_from_item = (get_bodypart_from_item_fn)GetAddressByPatternQuiet(NULL, "55 8B EC 56 8B 75 08 57 56 E8");
        if (!orig_get_bodypart_from_item) {
            LOG_WARN("[SixRings] get_bodypart_from_item pattern not found, skip");
        } else if (!AttachHook(reinterpret_cast<void**>(&orig_get_bodypart_from_item), CastHook(&hook_get_bodypart_from_item))) {
            LOG_ERROR("[SixRings] get_bodypart_from_item attach failed");
        }
    }
} // AttachSixRingsMod
