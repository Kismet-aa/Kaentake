#include "pch.h"
#include "hook.h"
#include "SkillDispatchFix.h"

// 注：以下 static 变量/函数均放在文件级（不用匿名 namespace），
// 与 dualblade.cpp 现有 naked asm 引用全局符号的方式保持一致。

// ---- 注册表（注册阶段写入，DoActiveSkill 运行期只读） ----
struct DispatchEntry {
    int skillId;
    SkillDispatchType type;
};
static const int kMaxDispatch = 128;
static DispatchEntry g_entries[kMaxDispatch];
static int g_nCount = 0;

// ---- 施放路径目标（AttachSkillDispatchFix 时由锚点 + 偏移算出） ----
static void* g_pTargetMelee  = nullptr;
static void* g_pTargetMagic  = nullptr;
static void* g_pTargetShoot  = nullptr;
static void* g_pTargetBuff   = nullptr;
static void* g_pTargetSummon = nullptr;
static void* g_pTargetJump   = nullptr;

// ---- 原分支语义（未注册技能必须精确恢复） ----
static unsigned int g_dwClassThreshold = 0;   // mov eax, imm32  mov eax, imm32 的分类阈值（v83 为 0x4DFCDD）
static void* g_pJgTarget    = nullptr;         // jg ? jg 目标 loc_9682A1
static void* g_pJzTarget    = nullptr;         // jz ? jz 目标 loc_968A26
static void* g_pFallThrough = nullptr;         // 0x967936 (mov eax, 231C4Dh)

// 查询注册表，返回对应重定向施放路径地址，未注册返回 0。
// 被 naked 分类器直接 call（cdecl），callee-save 寄存器自动保护。
// noinline：避免编译器内联导致 naked asm 引用失效。
__declspec(noinline) void* __cdecl SkillDispatchLookup(int skillId) {
    for (int i = 0; i < g_nCount; i++) {
        if (g_entries[i].skillId == skillId) {
            // [Diag] 双刀技能 dispatch 命中, 记录路由类型(melee/magic/shoot/buff/summon/jump)
            if (skillId >= 4300000 && skillId < 4350000)
                LOG_INFO("[SkillDispatch][Diag] dispatch skill=%d type=%d", skillId, (int)g_entries[i].type);
            switch (g_entries[i].type) {
            case kDispMelee:  return g_pTargetMelee;
            case kDispMagic:  return g_pTargetMagic;
            case kDispShoot:  return g_pTargetShoot;
            case kDispBuff:   return g_pTargetBuff;
            case kDispSummon: return g_pTargetSummon;
            case kDispJump:   return g_pTargetJump;
            default:          return nullptr;
            }
        }
    }
    return nullptr;
}

// naked 分类器：由 0x96792A 的 CodeCave 跳入。
// 进入时寄存器 = DoActiveSkill 到达该点时的状态：esi = skillId,
// ebx = CUserLocal*, ebp = 栈帧。分类成功后直接 jmp 到施放路径
// （路径内部仍依赖 ebx/ebp/esi），未注册技能恢复原 jg/jz/fall-through 语义。
__declspec(naked) void SkillDispatchCave() {
    // 栈核算：push esi(-4) + call(函数自平衡,0) + add esp,4(+4) => 跳转时 esp 与原代码一致。
    __asm {
        push esi                    // cdecl 参数 skillId
        call SkillDispatchLookup
        add esp, 4
        test eax, eax
        jnz do_dispatch
        // 未注册 -> 恢复 0x96792A 原始分支（jg loc_9682A1 / jz loc_968A26）
        mov eax, dword ptr [g_dwClassThreshold]
        cmp esi, eax
        jg  jg_out
        jz  jz_out
        jmp dword ptr [g_pFallThrough]
    jg_out:
        jmp dword ptr [g_pJgTarget]
    jz_out:
        jmp dword ptr [g_pJzTarget]
    do_dispatch:
        // 方案B：双刀 melee 不再直调 sub_96B3FB（动作表注入被跳过时该表未就绪，施放即崩），
        // 全部走原生施放路径 jmp eax（melee -> loc_9690AE DoActiveSkill_MeleeAttack
        // -> TryDoingMeleeAttack，PATCH B 已放行 43xxxx 武器校验，无需绕开）。
        // ebp/esp/寄存器保持 DoActiveSkill 原样，原生路径内部自行消费。
        jmp eax
    }
}

bool RegisterSkillDispatch(int skillId, SkillDispatchType type) {
    if (skillId <= 0 || type < 0 || type >= kDispTypeMax) return false;
    for (int i = 0; i < g_nCount; i++) {
        if (g_entries[i].skillId == skillId) {
            g_entries[i].type = type;
            LOG_INFO("[SkillDispatch] skill=%d type updated -> %d", skillId, (int)type);
            return true;
        }
    }
    if (g_nCount >= kMaxDispatch) {
        LOG_WARN("[SkillDispatch] registry full (%d), skill %d not registered", kMaxDispatch, skillId);
        return false;
    }
    g_entries[g_nCount].skillId = skillId;
    g_entries[g_nCount].type = type;
    g_nCount++;
    LOG_INFO("[SkillDispatch] registered skill=%d type=%d", skillId, (int)type);
    return true;
}

void AttachSkillDispatchFix() {
    // 锚点特征码：DoActiveSkill 内 0x967923 处的分类判定块
    //   mov eax, 4DFCDDh (B8 DD FC 4D 00) / cmp esi, eax (3B F0) / jg +0x971 (0F 8F 71 09 00 00)
    //   已用 IDA 逐字节核对（0x967923 起 14 字节）
    static const char* kAnchorPattern =
        "B8 DD FC 4D 00 3B F0 0F 8F 71 09 00 00";
    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, kAnchorPattern);
    if (!p) {
        LOG_WARN("[SkillDispatch] DoActiveSkill anchor pattern not found, fix disabled");
        return;
    }
    unsigned char* pPatch = p + 7;              // jg 指令 = 0x96792A

    // 校验 patch 点确为 jg（0F 8F rel32）
    if (pPatch[0] != 0x0F || pPatch[1] != 0x8F) {
        LOG_WARN("[SkillDispatch] anchor byte mismatch (got %02X %02X), fix disabled",
                 pPatch[0], pPatch[1]);
        return;
    }

    // 原 jg 目标 = pPatch + 6 + rel32（小端）
    g_pJgTarget = pPatch + 6 + *(unsigned int*)(pPatch + 2);
    // pPatch+6 处为 jz（0F 84 rel32）或直接 fall-through
    if (pPatch[6] == 0x0F && pPatch[7] == 0x84) {
        g_pJzTarget = pPatch + 12 + *(unsigned int*)(pPatch + 8);
    } else {
        g_pJzTarget = pPatch + 12;
    }
    g_pFallThrough = pPatch + 12;               // 0x967936

    // 分类阈值立即数：mov eax, imm32 在 pPatch-7，立即数在 pPatch-6
    if (pPatch[-7] == 0xB8) {
        g_dwClassThreshold = *(unsigned int*)(pPatch - 6);
    } else {
        g_dwClassThreshold = 0;
    }

    // 施放路径 = 锚点函数内固定偏移 + 首字节校验（全部为 DoActiveSkill 内部 loc）
    auto setupTarget = [&](void** pOut, int off, unsigned char b0, unsigned char b1) {
        void* t = pPatch + off;
        unsigned char* pb = (unsigned char*)t;
        if (pb[0] != b0 || pb[1] != b1) {
            *pOut = nullptr;
            LOG_WARN("[SkillDispatch] target off +0x%X byte mismatch (%02X %02X), skipped", off, pb[0], pb[1]);
            return;
        }
        *pOut = t;
    };
    setupTarget(&g_pTargetMelee,  0x1784, 0xFF, 0x75);  // loc_9690AE MeleeAttack
    setupTarget(&g_pTargetShoot,  0x17BF, 0xFF, 0x75);  // loc_9690E9 ShootAttack
    setupTarget(&g_pTargetMagic,  0x1961, 0xFF, 0x75);  // loc_96928B MagicAttack
    setupTarget(&g_pTargetBuff,   0x195A, 0x6A, 0x02);  // loc_969284 statChange (push 2)
    setupTarget(&g_pTargetSummon, 0x10B5, 0xFF, 0x75);  // loc_9689DF  loc_9689DF 召唤物
    setupTarget(&g_pTargetJump,   0x1050, 0xFF, 0x75);  // loc_96897A BoundJump

    // 一次性 CodeCave：覆盖 jg 指令 6 字节 -> 跳分类器
    CodeCave((uintptr_t)pPatch, &SkillDispatchCave, 6);

    LOG_INFO("[SkillDispatch] cave @0x%08X (thr=%08X jg=%08X jz=%08X ft=%08X) "
             "melee=%08X magic=%08X shoot=%08X buff=%08X summon=%08X jump=%08X regs=%d",
             (uintptr_t)pPatch, g_dwClassThreshold, (uintptr_t)g_pJgTarget,
             (uintptr_t)g_pJzTarget, (uintptr_t)g_pFallThrough, (uintptr_t)g_pTargetMelee,
             (uintptr_t)g_pTargetMagic, (uintptr_t)g_pTargetShoot, (uintptr_t)g_pTargetBuff,
             (uintptr_t)g_pTargetSummon, (uintptr_t)g_pTargetJump, g_nCount);
}

// ============================================================
// 影子动作层框架实现（通用，技能无关）
//
// 客户端动作层数组（CAvatar+0x4F0）编译期固定 162 层。扩展动作码
// （双刀 162-194 等）写入该数组会越界写坏对象外内存。本框架把扩展码
// 的"层数据"放到独立影子堆 g_pShadowLayers，写端/读端重定向到影子堆。
//
// 层布局（IDA 实证 ClearActionLayer）：每码一层 0x5DC 字节，
//   +0x10  CHARACTERACTIONFRAMEENTRY ZArray 头数组
//   +0x298 TAMINGMOBACTIONFRAMEENTRY ZArray 头数组
//   +0x520 MORPHACTIONFRAMEENTRY ZArray 头数组
// ZArray 头初始化为合法空（0），LoadCharacterAction 填帧时越界自动扩容。
//
// 写端：ShadowPrepareActionLayer 直接调用 CActionMan::LoadCharacterAction
//   （0x407757，__thiscall），把 2000.img 的帧加载进影子层 ZArray。
//   不碰 this+0x4F0、不改 CAvatar 布局。
// 读端：Update 的状态层（0x452750）/帧层（0x45278C）物理 cave 重定向
//   层基址到 g_pShadowLayers（Update 入口未被 hook，物理 patch 安全）。
// ============================================================

// 框架全局（文件级，供 naked cave 直接引用，勿加 static）
unsigned char* g_pShadowLayers = nullptr;   // ? 影子层堆基址（一块，容纳扩展码全部槽）
int g_shadowRangeFirst = 0;                 //  首个扩展动作码
int g_shadowRangeLast  = -1;                // ? 末个扩展动作码
int g_shadowRangeCount = 0;                 //  扩展码数量（= last-first+1）

// 层布局（IDA 实证 ClearActionLayer / Update / PrepareActionLayer 三方一致）：
//   每个动作层（每 OTA 层）固定 0x5DC 字节，内部三段 ZArray 头槽，每段每码 4 字节：
//     +0x10  CHARACTERACTIONFRAMEENTRY ZArray 头数组（162 槽：code*4）
//     +0x298 TAMINGMOBACTIONFRAMEENTRY ZArray 头数组（162 槽）
//     +0x520 MORPHACTIONFRAMEENTRY   ZArray 头数组（46 槽）
//   读端：v41 = this + OTA*0x5DC + 0x4F0（OTA = 当前动作码本身）。
//   影子层作为"完整层数组"的替身：影子层基址 = g_pShadowLayers + OTA*0x5DC，
//   其 [0] 即层基址起点（含 0x4F0 前置区），段内偏移与原版完全一致。
//   双刀动作码 162-194，影子层覆盖 0..194 的 OTA 层（0-161 空置），仅 162-194 填帧。
// [2026-08-30] 层步进 0x5DC -> 0x840: 原版层内三段 ZArray 头数组按 code*4 索引,
// MORPH 段(+0x520)对 code>=46 即越层 (0x520+194*4+8 = 0x830 > 0x5DC), 影子层
// 162-194 的 MORPH 槽会写穿到相邻层(破坏下码 CHARACTER 段)/堆尾约 592 字节。
// 0x840 容纳 code=194 全段: CHARACTER 0x10+0x308、TAMING 0x298+0x308、MORPH
// 0x520+0x308 均 < 0x840。4 处 naked cave 的 imul 立即数已同步 (5DCh -> 840h)。
// [2026-09-01 修正] 上句有误: MORPH 段 0x520+194*4 = 0xD28 实际 > 0x840, 0x840 时越界写穿相邻层/堆尾;
//   SHADOW_LAYER_STRIDE 已提到 0xD40 (容纳 0xD28), main/frame 两处 cave 的 imul 立即数从 840h 同步到 0D40h。
constexpr size_t SHADOW_LAYER_STRIDE = 0xD40;   // ? 每动作层字节数(容纳 MORPH 段: 0x520+194*4 = 0xD28 < 0xD40)
constexpr size_t SHADOW_LAYER_BLOCK  = 195 * SHADOW_LAYER_STRIDE;  //  覆盖 code 0..194 的 OTA 层

static size_t g_shadowHeapSize = 0;   //  已分配影子堆字节数(二次注册扩容用)

void RegisterShadowRange(int nFirst, int nLast, const wchar_t* imgName) {
    if (nFirst < 0 || nLast < nFirst) {
        LOG_WARN("[SkillFix][Shadow] invalid range %d..%d", nFirst, nLast);
        return;
    }
    int nNewFirst = (g_shadowRangeLast == -1) ? nFirst : (nFirst < g_shadowRangeFirst ? nFirst : g_shadowRangeFirst);
    int nNewLast  = (g_shadowRangeLast == -1) ? nLast  : (nLast  > g_shadowRangeLast  ? nLast  : g_shadowRangeLast);
    int nNewCount = nNewLast - nNewFirst + 1;
    // [2026-08-30] 二次注册扩容: 新范围(code 0..nNewLast)超出已分配容量时重新分配
    // 并拷贝旧数据(保留已填影子层)。初始分配按注册范围计算, 不依赖固定 BLOCK。
    size_t nNeed = (size_t)(nNewLast + 1) * SHADOW_LAYER_STRIDE;
    if (!g_pShadowLayers) {
        g_pShadowLayers = (unsigned char*)VirtualAlloc(nullptr, nNeed,
            MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!g_pShadowLayers) {
            LOG_WARN("[SkillFix][Shadow] VirtualAlloc %zu bytes failed", nNeed);
            return;
        }
        memset(g_pShadowLayers, 0, nNeed);   // ZArray ?? 0 =  ZArray 头全 0 = 合法空
        g_shadowHeapSize = nNeed;
    } else if (nNeed > g_shadowHeapSize) {
        unsigned char* pNew = (unsigned char*)VirtualAlloc(nullptr, nNeed,
            MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!pNew) {
            LOG_WARN("[SkillFix][Shadow] grow %zu -> %zu bytes failed (keep old heap)",
                g_shadowHeapSize, nNeed);
            // 扩容失败: 保持旧堆(宁可部分越界也不丢已填影子层)
        } else {
            memset(pNew, 0, nNeed);
            memcpy(pNew, g_pShadowLayers, g_shadowHeapSize);
            VirtualFree(g_pShadowLayers, 0, MEM_RELEASE);
            g_pShadowLayers = pNew;
            g_shadowHeapSize = nNeed;
            LOG_INFO("[SkillFix][Shadow] heap grown -> %zu bytes @%p", nNeed, pNew);
        }
    }
    g_shadowRangeFirst = nNewFirst;
    g_shadowRangeLast  = nNewLast;
    g_shadowRangeCount = nNewCount;
    LOG_INFO("[SkillFix][Shadow] range %d..%d (%d codes) @%p heap=%zu img=%ls",
             g_shadowRangeFirst, g_shadowRangeLast, g_shadowRangeCount,
             g_pShadowLayers, g_shadowHeapSize, imgName ? imgName : L"(default)");
}

bool IsShadowActionCode(int nCode) {
    return nCode >= g_shadowRangeFirst && nCode <= g_shadowRangeLast && g_pShadowLayers != nullptr;
}

// 扩展码 code 的影子层"层基址"（= g_pShadowLayers + OTA*0x5DC，OTA=code）。
// 其 [0] 即层基址起点（含前置 0x4F0 区），段内偏移与原版 this+0x4F0 完全一致。
unsigned char* ShadowLayerBase(int nCode) {
    if (!IsShadowActionCode(nCode)) return nullptr;
    return g_pShadowLayers + (size_t)nCode * SHADOW_LAYER_STRIDE;
}

// 见 SkillDispatchFix.h 注释：常规清理路径 ClearActionLayer(1) 清不到影子层，
// 故记录活跃影子动作码，供 ClearActionLayer_hook 取层。
int g_activeShadowCode = -1;


// CActionMan::LoadCharacterAction (0x407757, __thiscall)
// 签名来自 IDA：LoadCharacterAction(this, nAction, nGender, nSkin, aAvatarHairEquip,
//   a6, a7, nWeaponStickerID, nVehicleID, bTamingMobTired, nGhostIndex)
// 只写传入的 ZArray 输出参数，不碰 CAvatar 层数组 -> 可安全复用于影子层。
typedef void(__thiscall* fnLoadCharacterAction)(void*, int, int, unsigned int, int**,
    int*, int, int, int, int, const wchar_t**);
static const fnLoadCharacterAction pLoadCharacterAction =
    (fnLoadCharacterAction)0x407757;
// 全局 CActionMan 实例指针（PrepareActionLayer 调用点 ecx = dword_BE78D4）
#define ADDR_ACTIONMAN_PTR 0x00BE78D4

// [2026-08-28] IWzGr2DLayer::Animate (0x426BAB, __thiscall)：
// 原版 PrepareActionLayer 普通分支(0x455100-0x4556B1)对 CHARACTER 帧数据每一帧调用，
// 把帧动画注册到层（layer1=*(CAvatar+0x10C8) 帧项+12；layer2=*(CAvatar+0x10C4) 帧项+16）。
// 签名：Animate(this=layer, pvargDest=输出, nType, 5×输入 variant 指针)。
// 5 个输入原版均为全局 pvargSrc(0xBF6300) 的拷贝（0x4554C9-0x455506 sub_402F85 循环）。
typedef VARIANT* (__thiscall* fnAnimate426BAB)(void*, VARIANT*, int,
    VARIANT*, VARIANT*, VARIANT*, VARIANT*, VARIANT*);
static const fnAnimate426BAB pAnimate = (fnAnimate426BAB)0x426BAB;
// sub_402F85 (0x402F85, __thiscall)：VariantInit + ZtlTaskMemFreeImp = variant 拷贝封装。
typedef VARIANT* (__thiscall* fnVariantCopy402F85)(VARIANT*, VARIANT*);
static const fnVariantCopy402F85 pVariantCopy = (fnVariantCopy402F85)0x402F85;
// 全局动画输入 variant（PrepareActionLayer 汇编 `push ebx` 处 ebx = &pvargSrc）
#define ADDR_PVARGSRC 0x00BF6300

// 影子层帧 delay 表（每码一个，Update 0x452CCF `mov edx,[edi+edx*4]` 读 [层基址+0xC]）。
// 原版 PrepareActionLayer 用 sub_457267 从帧数据提取真实 delay；影子层无此步骤，
// 用固定 30（与原版 Update 固定 30/call 的换帧步长一致）保证 countdown 正常推进不崩。
static const int kMaxDualCodes = 128;  // ? 双刀扩展动作码数量上限（162-194 现用 33，留扩展余量）
int s_shadowDelayTable[kMaxDualCodes][256];   //  非 static：FillDualBladeFrameArray 经 ShadowSetFrameDelay 写 WZ 真实 delay
bool s_bShadowDelayInit = false;

// [2026-09-01] 双刀**原码范围**的 delay 修复
// 双刀普攻用的还是原版动作码（初始化时 g_dualActionBase 暂为 129 -> 146/147/148），
// 不在影子动作 162-194 内，ShadowPrepareActionLayer 不会被调用，仅日志 PAL2 高时打印
// native PrepareActionLayer 往[层+0xC] 没写 delay（该 0x452CCF 读到 0 ->
// countdown 不累加 -> 每 Update 推进 1 帧 -> 4 帧几十次刷新 = "打到一下/武器全"。
// 故为双刀原码范围建一张表，让 itemeff.cpp 在 PAL 回写时写原码的 +0xC。
extern int g_dualActionBase;                  // dualblade_action.cpp
static const int kDualDelayCodes = 33;        // = kDualActionCount，双刀动作码数量
static int s_dualDelayTable[kDualDelayCodes][256];
static bool s_bDualDelayInit = false;

// [2026-08-28] 由 FillDualBladeFrameArray 调用：写入动作码 code 第 nFrame 引用的 WZ 真实 delay。
// Update 0x452CCF `mov edx,[edi+edx*4]` 按层[0](引用索引) 读 [层+0xC] delay 表 -> countdown 累加，
// 使动画换帧节奏与 WZ 帧 delay 一致（原固定 30 导致每 Update 帧 1 帧，比设计快 4-7 倍）。
// [2026-09-01] 双刀码（原码范围 + 影子范围）都写一张表，把 delay 中的 30 换成真实 countdown 推进值
void ShadowSetFrameDelay(int nCode, int nFrame, int nDelay) {
    if (nFrame < 0 || nFrame >= 256) return;
    if (!s_bShadowDelayInit) {
        for (int i = 0; i < kMaxDualCodes; i++)
            for (int j = 0; j < 256; j++) s_shadowDelayTable[i][j] = 0;
        s_bShadowDelayInit = true;
    }
    if (!s_bDualDelayInit) {
        for (int i = 0; i < kDualDelayCodes; i++)
            for (int j = 0; j < 256; j++) s_dualDelayTable[i][j] = 0;
        s_bDualDelayInit = true;
    }
    // WZ 某些帧 delay 是负值（如实际 146/147/148 的 f0 是 -180），负值无意义
    // countdown 累加/推进 -> 帧播放按 WZ 真实延迟而非固定 30。
    int dWrite = (nDelay > 0) ? nDelay : 30;

    if (nCode >= g_shadowRangeFirst && nCode <= g_shadowRangeLast) {
        int idx = nCode - g_shadowRangeFirst;
        if (idx >= 0 && idx < kMaxDualCodes) s_shadowDelayTable[idx][nFrame] = dWrite;
        return;
    }
    int d = nCode - g_dualActionBase;
    if (d >= 0 && d < kDualDelayCodes) s_dualDelayTable[d][nFrame] = dWrite;
}

void* DualDelayTableForCode(int nCode) {
    if (!s_bDualDelayInit) return nullptr;
    int d = nCode - g_dualActionBase;
    if (d < 0 || d >= kDualDelayCodes) return nullptr;
    return s_dualDelayTable[d];
}

bool ShadowPrepareActionLayer(void* pAvatar, int nCode) {
    if (!pAvatar || !IsShadowActionCode(nCode)) return false;
    void* pCM = *(void**)ADDR_ACTIONMAN_PTR;
    if (!pCM) {
        LOG_WARN("[SkillFix][Shadow] ActionMan null");
        return false;
    }
    unsigned char* pLayer = (unsigned char*)ShadowLayerBase(nCode);  //  层基址（段内偏移同原版）
    if (!pLayer) return false;
    // 清空本层全部 ZArray 头槽（仿 ClearActionLayer 整层 0x5DC 归零）
    memset(pLayer, 0, SHADOW_LAYER_STRIDE);

    unsigned char* a = (unsigned char*)pAvatar;
    // 段内偏移（与 PrepareActionLayer 一致）：
    //   CHARACTER ZArray 头 = 层基址 + 0x10 + code*4
    //   TAMING   ZArray 头 = 层基址 + 0x298 + code*4
    int* pCharZ = (int*)(pLayer + 0x10 + (size_t)nCode * 4);
    int* pTamZ  = (int*)(pLayer + 0x298 + (size_t)nCode * 4);
    // 参数逐项照抄 PrepareActionLayer loc_454549 调用点（0x4545dd..0x45465b）
    // [2026-08-30] 新建双刀影子加载上下文的模型：pLoadCharacterAction 内部会每帧 actCode 回调子动作，
    // 身体/头等节点会再次进入 LoadItemAction_hook，此时 g_bShadowLoadContext==true 强制 00002006/00012006，
    // 从而双刀帧就尽可能从 95 完整版 img 取，加载结果一致且返回值 0，普通动作(不影响双刀碰撞)也受影响。
    extern volatile bool g_bShadowLoadContext;
    g_bShadowLoadContext = true;
    pLoadCharacterAction(
        pCM,
        nCode,                          // nAction
        *(unsigned char*)(a + 0x10),    // nGender (byte, [edi+10h])
        *(unsigned int*)(a + 0x4BC),    // nSkin ([edi+4BCh]  nSkin ([edi+4BCh] 与 PrepareActionLayer 一致)
        (int**)(a + 0x1D),              // aAvatarHairEquip (lea [edi+1Dh])
        pCharZ, (int)pTamZ,             // a6 (CHARACTER), a7 (TAMING)
        *(int*)(a + 0x19),              // nWeaponStickerID ([edi+19h])
        *(int*)(a + 0x4BC),             // nVehicleID ([edi+4BCh])
        *(int*)(a + 0x4DC),             // bTamingMobTired ([edi+4DCh])
        (const wchar_t**)*(void**)(a + 0x11)); // nGhostIndex ([edi+11h]  nGhostIndex ([edi+11h] 与 PrepareActionLayer 一致)
    g_bShadowLoadContext = false;

    // [2026-08-28] 补初始化 Update 依赖的层基址字段（原版 PrepareActionLayer 会设，
    // LoadCharacterAction 不设，影子层全 0 导致 Update 0x452CCF 读 [0xC]=0 -> 崩）：
    //   [0x0]  帧计数（Update 0x452809 `++*v41`）
    //   [0x4]  countdown（Update 0x45275E 减 30，0x452CD2 加 delay）
    //   [0xC]  delay 表指针（Update 0x452CCF `mov edx,[edi+edx*4]`）
    int idx = nCode - g_shadowRangeFirst;
    if (idx < 0 || idx >= kMaxDualCodes) return false;
    // [2026-08-28] delay 表改为 WZ 真实帧延迟驱动：
    // 仅首次初始化填 0（0 = 未填，Update 读到 0 -> countdown 保持 <=0 -> 每帧推进，
    // 等价 fallback 不崩）；FillDualBladeFrameArray 经 ShadowSetFrameDelay 写入 WZ 真实 delay
    // （tripleStab: 120/90/150...），PAL 不再覆盖 -> 动画节奏对齐 WZ 帧延迟。
    if (!s_bShadowDelayInit) {
        for (int i = 0; i < kMaxDualCodes; i++)
            for (int j = 0; j < 256; j++) s_shadowDelayTable[i][j] = 0;
        s_bShadowDelayInit = true;
    }
    *(int*)(pLayer + 0x0) = 0;
    *(int*)(pLayer + 0x4) = 0;
    *(int*)(pLayer + 0xC) = (int)(s_shadowDelayTable[idx]);

    // [2026-08-28] MORPH 槽 = pLayer + 0x520 + code*4。
    // Update 主帧推进(0x4523D2/0x45240E-0x452426)：
    //   eax = [var_24](MORPH槽) -> pData
    //   0x4523D4 cmp pData, code          -> 相等=结束
    //   0x4523DA cmp 帧计数, [pData-4]     -> 帧计数<帧数 则主帧推进
    //   0x45241B cmp [pData-4], 0         -> size==0 => 结束(0x45241E jz)
    //   0x452426 mov eax,[pData+帧*8+4]   -> 帧数据
    // 关键：pData 必须指向有效帧数据数组(size>0)，否则 size==0 每帧触发
    // OTA 结束+ClearActionLayer+重载(0x4523DF-0x452407) -> 无限循环卡死。
    // 原版 MORPH 槽与 CHARACTER 槽数据同源（LoadCharacterAction 填的帧数组），
    // 这里直接填 CHARACTER ZArray 数据指针（pCharZ[0]，含 7 帧 + size header）。
    *(int*)(pLayer + 0x520 + (size_t)nCode * 4) = *(int*)(pLayer + 0x10 + (size_t)nCode * 4);

    LOG_INFO("[SkillFix][Shadow] LoadCharacterAction code=%d -> shadow layer %p", nCode, pLayer);

    // [2026-08-28] 复刻原版 PrepareActionLayer 普通分支(0x455100-0x4556B1)的帧动画注册，
    // 让 layer 播放影子动作动画（否则 shadow 只填充数据不播动画，角色不显示动作）。
    // 对 CHARACTER 帧数据(每帧 8 字节, +4=帧项)每一帧调 Animate：
    //   layer1 = *(CAvatar+0x10C8)，nType = 帧项+12
    //   layer2 = *(CAvatar+0x10C4)，nType = 帧项+16
    // 5 个输入 variant 均取全局 pvargSrc(0xBF6300) 拷贝（与原版一致）。
    // 不调原版循环内 vtable+68/+76 的 canvas 缩放（LoadCharacterAction 已按 WZ 填充画布）。
    __try {
        VARIANT* pSrc = (VARIANT*)ADDR_PVARGSRC;
        int* pCharData = (int*)*pCharZ;
        if (pCharData) {
            int nFrames = pCharData[-1];               // ZArray count ZArray count（Update 0x4523A3 同源）
            if (nFrames > 0 && nFrames < 512) {
                void* pL1 = *(void**)(a + 0x10C8);     //  普通分支 layer1
                void* pL2 = *(void**)(a + 0x10C4);     //  普通分支 layer2
                for (int f = 0; f < nFrames; f++) {
                    int* pEntry = *(int**)((char*)pCharData + f * 8 + 4);  // 帧项
                    if (!pEntry) continue;
                    VARIANT vOut;
                    if (pL1) {
                        VARIANT va[5];
                        for (int k = 0; k < 5; k++) pVariantCopy(&va[k], pSrc);
                        VariantInit(&vOut);
                        pAnimate(pL1, &vOut, pEntry[3], &va[0], &va[1], &va[2], &va[3], &va[4]);
                        for (int k = 0; k < 5; k++) VariantClear(&va[k]);
                        VariantClear(&vOut);
                    }
                    if (pL2) {
                        VARIANT va[5];
                        for (int k = 0; k < 5; k++) pVariantCopy(&va[k], pSrc);
                        VariantInit(&vOut);
                        pAnimate(pL2, &vOut, pEntry[4], &va[0], &va[1], &va[2], &va[3], &va[4]);
                        for (int k = 0; k < 5; k++) VariantClear(&va[k]);
                        VariantClear(&vOut);
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_WARN("[SkillFix][Shadow] Animate exception code=%d", nCode);
    }
    // [2026-08-30] 关键修复：原版 PrepareActionLayer 会把"当前动作码"字段(this+0x4E8)写为 action，
    // 如果对影子码调用原函数(会越界) -> 该字段没有更新 -> CAvatar::Update 每帧只认"当前动作码"。
    // 而初始进入 idle(0) 走影子 cave -> eax 返回 179 -> shadowRenderHits 仍 0 -> 影子层没渲染 -> 站定失败。
    // 故手动写 (nCode<<1)，GetCurrentAction 读 this+0x4E8 再 MoveAction2RawAction(=arg1>>1) 还原为 nCode。
    // 使 Update 用 179 继续影子层渲染，而不被之后 idle PrepareActionLayer(0) 把原动作码字段写成 0，导致影子不渲染。
    *(int*)((char*)pAvatar + 0x4E8) = (nCode << 1);
    return true;
    return true;
}

// ---- Update 读端重定向（物理 cave）----
// Update（0x4522A6）入口未被 hook，函数体内物理 patch 安全。
//
// IDA 实证 Update 读端语义：
//   0x452749 mov ecx,ebx; call GetOneTimeAction  -> eax = OTA
//   0x452750 xor ecx,ecx; cmp eax,-1; setnle cl; imul ecx,5DCh
//        -> ecx = (OTA>-1 ? 0x5DC : 0)  （不按 code 索引，只按是否 OneTime）
//   0x45275E add [ecx+ebx+4F4h],-30    状态计时器（写 this+(OTA?0x5DC:0)+0x4F4，不越界）
//   ...（帧动画推进，0-161 的 OTA 动作也走这段，无需重定向）
//   0x452781 mov edi,[ebp+var_18+4]    -> edi = 动作码 code
//   0x452784 xor ecx,ecx; cmp eax,-1; setnle cl
//   0x45278C imul ecx,5DCh             -> ecx = (OTA?0x5DC:0)
//   0x452792 cmp edi,24h
//   0x452795 lea esi,[ecx+ebx+4F0h]    -> esi = this + (OTA?0x5DC:0) + 0x4F0
//   0x45279C lea eax,[esi+edi*4+10h]   CHARACTER 帧槽 = esi + code*4 + 0x10
//   0x4527A3 lea eax,[esi+edi*4+298h]  TAMING   帧槽 = esi + code*4 + 0x298
//   -> 只有 0x45278C 的 esi 基址按 code 索引，双刀 162-194 越出 162 层。
//   重定向 esi = g_pShadowLayers + code*0x5DC（code 在 edi，OTA=code）。

static DWORD g_dwUpdateFrameBack = 0;   // 0x45279C
static DWORD g_dwUpdateMainBack = 0;    // 0x4523A3
// [2026-09-01 修] 动作码可靠捕获：门禁 0x4522F4 处 [ebp-14h] 是动作码（门禁能生效即证明），
// 但深层 cave(0x45239C/0x45278C)处的 [ebp-14h] 在实机被复用成别的栈变量 -> 范围判断恒失败 ->
// esi 不重定向 -> 帧不推进(f=0) -> 头/脸层不更新。故在门禁(可靠点)把动作码捕获到此全局，
// 深层 cave 读此全局判断，不再依赖 [ebp-14h]。
volatile long g_shadowActiveCode = -1;

// [2026-08-28] Update 入口关卡：0x4522EE `jnz loc_453687`（[ebx+4A0]!=0 且 code>=46
// 时跳过整个帧推进）。施放双刀技能后 [ebx+4A0] 非 0 -> 162 每帧被跳 -> frame 永远 0 卡死。
// 修复：code∈[162,194] 时放行（走 0x452301 帧推进），否则保持原版（test eax;jnz 0x453687）。
static DWORD g_dwPassBack = 0;          // 0x4522F4 0x4522F4（原版 jz 落点）
static DWORD g_dwPassContinue = 0;      // 0x452301 0x452301（帧推进入口）
static DWORD g_dwPassSkip = 0;          // 0x453687（原版跳过）
__declspec(naked) void ShadowPassThrough_cave() {
    __asm {
        // 进入: eax = [ebx+4A0h], [ebp-14h] = code (IDA var_18+4, 实证 0x4522D9 89 45 EC), ebx = this
        mov  edx, dword ptr [ebp - 14h]          // edx = code
        mov  dword ptr [g_shadowActiveCode], edx // [capture] 门禁处 [ebp-14h] 是可靠动作码，捕获供深层 cave 使用
        cmp  edx, dword ptr [g_shadowRangeFirst]
        jl   pt_orig
        cmp  edx, dword ptr [g_shadowRangeLast]
        jg   pt_orig
        jmp  dword ptr [g_dwPassContinue]        // 162-194  162-194 放行 -> 0x452301
    pt_orig:
        test eax, eax                            // 重放 0x4522EC cmp eax,edi
        jnz  pt_skip                             // [4A0]!=0 -> 0x453687
        jmp  dword ptr [g_dwPassBack]            // ==0 -> 0x4522F4
    pt_skip:
        jmp  dword ptr [g_dwPassSkip]
    }
}

// [2026-08-31] Update 第二个入口关卡(也被 codecave 覆盖): 0x4522F4
//   cmp dword ptr [ebp-14h], 0A2h   (81 7D EC A2 00 00 00, 7字节)
//   jge loc_453687                  (0F 8D 86 13 00 00, 6字节)   共 13 字节
// state1184==0 时 0x4522E4 的 jz 直接落到 0x4522F4, 绕过了 patch 点 0x4522EE,
// 导致 code>=162 的 jge 跳进 Update 主 -> 帧推进、帧计数定位全部执行(f 卡 0/动画丢失)。
// 修复: code 在[162,194] 直接走 0x452301(帧推进入口), 其他保持原版语义。
__declspec(naked) void ShadowPass162_cave() {
    __asm {
        push edx
        mov  edx, dword ptr [ebp - 14h]           // edx = code
        mov  dword ptr [g_shadowActiveCode], edx // [capture] 门禁处 [ebp-14h] 是可靠动作码，捕获供深层 cave 使用
        cmp  edx, dword ptr [g_shadowRangeFirst]
        jl   p162_orig                            // <162 -> 原样判断
        cmp  edx, dword ptr [g_shadowRangeLast]
        jg   p162_orig                            // >194 -> 原样判断
        pop  edx
        jmp  dword ptr [g_dwPassContinue]         // 162-194  162-194 放行 -> 0x452301
    p162_orig:
        pop  edx
        cmp  dword ptr [ebp - 14h], 0A2h          // 复位原指令1 (pop 后影子码标志位)
        jge  p162_skip                            // 复位原指令2 (>=162 -> 跳过)
        jmp  dword ptr [g_dwPassContinue]         // <162 ->  162-194 放行 -> 0x452301
    p162_skip:
        jmp  dword ptr [g_dwPassSkip]             // 0x453687
    }
}

// [2026-08-28] countdown 重定向：0x452365 `add [ecx+ebx+4F4h],-30`
//   ecx = OTA*0x5DC → 写 this + OTA*0x5DC + 0x4F4（原版 OTA 层计时器）。
//   对 162-194：该层越界到 CAvatar 垃圾内存 → countdown 随机 > 0 →
//   0x45237B `jg loc_4525B5` 每帧跳过帧推进 → frame 永远 0 → 卡死。
// 修复：OTA∈[162,194] 时把 countdown 指向影子层 + 0x4（ShadowPrepareActionLayer 置 0）。
static DWORD g_dwCountdownBack = 0;     // 0x452381
static DWORD g_dwCountdownSkip = 0;     // 0x4525B5
__declspec(naked) void ShadowCountdown_cave() {
    __asm {
        // 进入: eax = OTA(GetOneTimeAction), ecx = (OTA>-1?0x5DC:0), ebx = this, edi = ?
        push edx
        mov  edx, eax                    // edx = OTA
        test ecx, ecx                    // OTA  OTA 无效(-1) → 原版
        jz   cd_orig
        cmp  edx, dword ptr [g_shadowRangeFirst]
        jl   cd_orig
        cmp  edx, dword ptr [g_shadowRangeLast]
        jg   cd_orig
        // 影子层 countdown = g_pShadowLayers + OTA*0x5DC + 4
        mov  eax, dword ptr [g_pShadowLayers]
        imul edx, edx, 0D40h
        add  eax, edx
        lea  eax, [eax + 4]
        add  dword ptr [eax], -30        // countdown -= 30
        cmp  dword ptr [eax], 0
        jg   cd_skip                     // countdown > 0  countdown > 0 → 跳过帧推进(0x4525B5)
        pop  edx
        jmp  dword ptr [g_dwCountdownBack]   // -> 0x452381
    cd_skip:
        pop  edx
        jmp  dword ptr [g_dwCountdownSkip]   // -> 0x4525B5
    cd_orig:
        pop  edx
        add  dword ptr [ecx + ebx + 4F4h], -30   // 重放 0x452365
        cmp  dword ptr [ecx + ebx + 4F4h], edi   // 重放 0x45236D
        jg   short cd_skip2
        jmp  dword ptr [g_dwCountdownBack]
    cd_skip2:
        jmp  dword ptr [g_dwCountdownSkip]
    }
}

// [2026-08-28] 第二个 countdown 段 0x45275E-0x452779（Update 后半帧推进前）。
// 同样写 this+OTA*0x5DC+0x4F4（162 越界），0x452774 jg loc_453488 跳过帧推进。
// back=0x45277A, skip=0x453488。
static DWORD g_dwCountdown2Back = 0;     // 0x45277A
static DWORD g_dwCountdown2Skip = 0;     // 0x453488
__declspec(naked) void ShadowCountdown2_cave() {
    __asm {
        push edx
        mov  edx, eax                    // edx = OTA
        test ecx, ecx
        jz   cd2_orig
        cmp  edx, dword ptr [g_shadowRangeFirst]
        jl   cd2_orig
        cmp  edx, dword ptr [g_shadowRangeLast]
        jg   cd2_orig
        mov  eax, dword ptr [g_pShadowLayers]
        imul edx, edx, 0D40h
        add  eax, edx
        lea  eax, [eax + 4]
        add  dword ptr [eax], -30
        cmp  dword ptr [eax], 0
        jg   cd2_skip
        pop  edx
        jmp  dword ptr [g_dwCountdown2Back]
    cd2_skip:
        pop  edx
        jmp  dword ptr [g_dwCountdown2Skip]
    cd2_orig:
        pop  edx
        add  dword ptr [ecx + ebx + 4F4h], -30   // 重放 0x45275E
        cmp  dword ptr [ecx + ebx + 4F4h], edi   // 重放 0x452766
        jg   short cd2_skip2
        jmp  dword ptr [g_dwCountdown2Back]
    cd2_skip2:
        jmp  dword ptr [g_dwCountdown2Skip]
    }
}

// 0x45239C "lea esi,[ecx+ebx+4F0h]" (ecx=OTA*0x5DC, ebx=this)，esi=层基址。
// 0x4523A3 "lea ecx,[esi+eax*4+520h]" (eax=code) 算 MORPH 槽。
// 0x4523CD 帧推进段用 esi([esi]帧计数) 与 var_24/var_1C。code∈[162,194] 时
// esi 重定向到 ShadowLayerBase(code)= g_pShadowLayers+code*0x5DC（影子层无 OTA 偏移基址）。
__declspec(naked) void ShadowUpdateMain_cave() {
    __asm {
        push edx
        // [2026-09-01 修2] 范围判断改用 cave 入口的可靠寄存器 eax(0x45238D 已设 code),
        // 不依赖门禁捕获的 g_shadowActiveCode —— 实机 [ebp-14h] 在深层 cave 处被复用成别
        // 的栈变量, 门禁捕获值也不可靠 -> 之前判断恒失败 -> esi 不重定向 -> f 卡0 + 脸消失。
        mov  edx, eax                          // edx = 动作码(eax 在 0x45238D 已设为 code, 寄存器内仍可靠; 不依赖门禁 [ebp-14h] 捕获)
        cmp  edx, dword ptr [g_shadowRangeFirst]
        jl   main_orig
        cmp  edx, dword ptr [g_shadowRangeLast]
        jg   main_orig
        mov  eax, edx                      // eax = code(供 0x4523A3 `lea ecx,[esi+eax*4+520h]` 使用)
        mov  esi, dword ptr [g_pShadowLayers]
        imul edx, edx, 0D40h              // code * SHADOW_LAYER_STRIDE (0xD40, 容纳 MORPH 段 0x520+code*4)
        add  esi, edx                    // esi = ? esi = 影子层基址（含层起点，无 +0x4F0）
        // 重定向到影子层基址（无 OTA 偏移）
        pop  edx
        jmp  dword ptr [g_dwUpdateMainBack]   // -> 0x4523A3
    main_orig:
        pop  edx
        lea  esi, [ecx + ebx + 4F0h]     //  重放 0x45239C
        jmp  dword ptr [g_dwUpdateMainBack]
    }
}

// ============================================================
// [2026-09-01] Update 主路径门禁 cave（安装点 0x452343 `jz loc_452709`）
//   IDA(v83.i64)实证的控制流：
//     45233D  cmp [ebx+4A0h], edi        ; state1184
//     452343  jz  loc_452709             ; st==0 -> 跳过下面整段主路径
//     452365  add [ecx+ebx+4F4h], -30    ; 倒计时 cave(影子层倒计时)
//     45239C  lea esi,[ecx+ebx+4F0h]     ; 主 cave(身体渲染层解析)
//     4523CD  inc dword ptr [esi]        ; 帧推进
//   影子动作实测 st 恒为 0 -> 主路径整段被跳过 -> 主 cave 全程只命中 1 次
//   (shadowRenderHits=1) -> 帧只从 0 推进到 1 就冻住 -> "身体不动"。
//   修法: 动作码∈[162,194] 强制走主路径(0x452349), 其余码重放原 jz 语义。
// ============================================================
static DWORD g_dwMainPathBack = 0x00452349;   // 主路径入口(不跳, 继续往下走)
static DWORD g_dwMainPathSkip = 0x00452709;   // 原 jz 目标(MORPH 路径)
__declspec(naked) void ShadowMainPathGate_cave() {
    __asm {
        // 入口时 ZF = (state1184 == 0)，edi 仍为那条 cmp 用的 0，未破坏
        push eax
        mov  eax, dword ptr [ebp - 14h]            // 动作码 [ebp-14h]
        cmp  eax, dword ptr [g_shadowRangeFirst]
        jl   gate_orig
        cmp  eax, dword ptr [g_shadowRangeLast]
        jg   gate_orig
        pop  eax
        jmp  dword ptr [g_dwMainPathBack]          // 影子码 -> 走主路径, 每帧刷新身体层
    gate_orig:
        pop  eax
        cmp  dword ptr [ebx + 4A0h], edi           // 重建 ZF(重放 0x45233D 的 cmp)
        jz   gate_skip
        jmp  dword ptr [g_dwMainPathBack]
    gate_skip:
        jmp  dword ptr [g_dwMainPathSkip]
    }
}

// ---- ClearActionLayer 影子化 ----
// ClearActionLayer (0x453A29, __thiscall(this, code)): 清 this + code*0x5DC + 0x4F0
// 起 3 个 ZArray 数组(CHARACTER/TAMING/MORPH)。code=165 越界清内存 -> 崩。
// hook: code∈[162,194] 清 g_pShadowLayers+(code-162)*0x5DC(0x5DC 归零=合法空 ZArray),
// 否则调原函数。Update 0x4523F6 调用它清 OTA 动作层。
typedef void(__thiscall* fnClearActionLayer)(void*, int);
static fnClearActionLayer pOrigClearActionLayer = (fnClearActionLayer)0x00453A29;

static void __fastcall ClearActionLayer_hook(void* pThis, void*, int code) {
    // [2026-08-30] 安全版（止血，之前 2-3 次内崩溃）
    // 双刀技能高端动作码的影子系统(162-194)，NOT afterimage(CreateAfterimageLayer 内 >=162 才处理)。
    // 原版 ClearActionLayer 对 162-194 越界(this+code*0x5DC+0x4F0，已实测 code=165 越界崩)。
    // 故不能调原版清影子码(OOB 写客户端堆，任何情况下不能崩)。
    // 也不能用 memset 清整层块(影响 CAni 与冲突动画渲染层 pL1/pL2 @+0x10C8/+0x10C4
    // 的同一块，memset 与客户端渲染 race -> use-after-free)。
    // 因此只记录影子结束并调用原版清原码；清影子层由客户端动画完成，或自然
    // 迁移到 idle 时清层(新路径 also-clear 路径接管)。
    if (IsShadowActionCode(code)) {
        if (g_activeShadowCode == code) g_activeShadowCode = -1;
        LOG_INFO("[SkillFix][Shadow] ClearActionLayer shadow code=%d (skip: native OOB, no memset)", code);
        return;
    }
    // 普通码(例如按 B 调 ClearActionLayer(1))走原版，code=1 的影子码不受影响，也不冲突
    // 并自然迁移，此处仅记录，不越界不清理，避免 race。
    if (g_activeShadowCode >= 0 && IsShadowActionCode(g_activeShadowCode)) {
        g_activeShadowCode = -1;
    }
    pOrigClearActionLayer(pThis, code);
}

static bool g_bClearHookAttached = false;
void AttachShadowClearActionLayer() {
    if (g_bClearHookAttached) return;
    // Detours hook：入口重定向到 ClearActionLayer_hook，原函数走 trampoline（AttachHook 成功会改写 pOrigClearActionLayer）
    g_bClearHookAttached = AttachHook((void**)&pOrigClearActionLayer, (void*)ClearActionLayer_hook);
    if (!g_bClearHookAttached) {
        pOrigClearActionLayer = (fnClearActionLayer)0x00453A29;   // ? 失败回退直接调用原地址
    }
    LOG_INFO("[SkillFix][Shadow] ClearActionLayer hook %s", g_bClearHookAttached ? "attached" : "FAILED");
}

// [2026-08-28] Skill 数据加载诊断: CSkillInfo 加载单个技能数据时打印 skillId,
// 确认 4301001 等双刀技能是否真的走了 v83 原生加载（sub_75CD52 读 action 等）。
// 签名: int __thiscall sub_75CD52(CSkillInfo*, void* a2, int skillId, void* a4, void* a5)
typedef int(__thiscall* fnSub75CD52)(void*, void*, int, void*, void*);
static fnSub75CD52 g_origSub75CD52 = (fnSub75CD52)0x75CD52;
static int __fastcall Sub75CD52_hook(void* pThis, void* _edx, void* a2, int skillId, void* a4, void* a5) {
    int ret = g_origSub75CD52(pThis, a2, skillId, a4, a5);
    if (skillId >= 4300000 && skillId < 4350000) {
        LOG_INFO("[SkillLoad] sub_75CD52 dual skill=%d ret=%d", skillId, ret);
    }
    return ret;
}
// [2026-08-28] 确认 StringPool 0x15EE 的节点名（skill 的 action 读取用）
// StringPool::GetString 0x79E993: __thiscall (ecx=instance, out=ZXString*, nIdx, a4)
typedef void*(__thiscall* fnGetString_diag)(void*, void*, int, int);
static fnGetString_diag g_origGetString_diag = (fnGetString_diag)0x79E993;
static void __fastcall GetString_diag_hook(void* pThis, void* _edx, void* out, int nIdx, int a4) {
    void* r = g_origGetString_diag(pThis, out, nIdx, a4);
    if (nIdx == 0x15EE) {
        unsigned char* p = (unsigned char*)out;
        LOG_INFO("[SkillLoad] GetString(0x15EE) out=%p d0=%08X d1=%08X d2=%08X d3=%08X",
            out, *(unsigned*)p, *(unsigned*)(p+4), *(unsigned*)(p+8), *(unsigned*)(p+12));
        const char* s = *(const char**)p;
        LOG_INFO("[SkillLoad] GetString(0x15EE) s0='%s'", s ? s : "(null)");
    }
}
static bool g_bGetStringDiagAttached = false;

// [2026-08-28] GetLevelData 内读 skill action 的 sub_75F464 诊断
// 签名: int __thiscall sub_75F464(LevelData* this, int skillId, void* a3, int a4, void* a5)
//   LevelData+0x160/+0x168 是动作码存储（GetRandomAppointedAction 读取）
typedef int(__thiscall* fnSub75F464)(void*, int, void*, int, void*);
static fnSub75F464 g_origSub75F464 = (fnSub75F464)0x75F464;
static int __fastcall Sub75F464_hook(void* pThis, void* _edx, int skillId, void* a3, int a4, void* a5) {
    bool bDual = (skillId >= 4300000 && skillId < 4350000);
    if (bDual) LOG_INFO("[SkillLoad] sub_75F464 dual skill=%d called", skillId);
    int ret = g_origSub75F464(pThis, skillId, a3, a4, a5);
    if (bDual) {
        int v160 = pThis ? *(int*)((char*)pThis + 0x160) : 0;
        int v168 = pThis ? *(int*)((char*)pThis + 0x168) : 0;
        LOG_INFO("[SkillLoad] sub_75F464 skill=%d -> LvD+160=%d +168=%d", skillId, v160, v168);
    }
    return ret;
}

static bool g_bSkillLoadDiagAttached = false;
void AttachSkillLoadDiag() {
    if (g_bSkillLoadDiagAttached) return;
    // 确认 StringPool 0x15EE 节点名（skill action）
    if (!g_bGetStringDiagAttached) {
        g_origGetString_diag = (fnGetString_diag)0x79E993;
        g_bGetStringDiagAttached = AttachHook((void**)&g_origGetString_diag, (void*)GetString_diag_hook);
        if (!g_bGetStringDiagAttached) g_origGetString_diag = (fnGetString_diag)0x79E993;
        LOG_INFO("[SkillLoad] GetString diag hook %s", g_bGetStringDiagAttached ? "attached" : "FAILED");
    }
    g_bSkillLoadDiagAttached = AttachHook((void**)&g_origSub75CD52, (void*)Sub75CD52_hook);
    if (!g_bSkillLoadDiagAttached) g_origSub75CD52 = (fnSub75CD52)0x75CD52;
    LOG_INFO("[SkillLoad] sub_75CD52 hook %s", g_bSkillLoadDiagAttached ? "attached" : "FAILED");
// [2026-08-28] GetLevelData 内读 skill action 的 sub_75F464 诊断
    g_origSub75F464 = (fnSub75F464)0x75F464;
    bool ok2 = AttachHook((void**)&g_origSub75F464, (void*)Sub75F464_hook);
    if (!ok2) g_origSub75F464 = (fnSub75F464)0x75F464;
    LOG_INFO("[SkillLoad] sub_75F464 hook %s", ok2 ? "attached" : "FAILED");
}

__declspec(naked) void ShadowUpdateFrame_cave() {
    __asm {
        // 覆盖点 0x45278C：ecx=(OTA>-1 ? 1 : 0), ebx=this，
        // [2026-09-01 修2] 范围判断改用 cave 入口的可靠寄存器 edi(0x452781 已 mov edi,[ebp-14h]
        // 载入 code, 寄存器内仍有效), 不依赖门禁捕获的 g_shadowActiveCode —— 实机 [ebp-14h]
        // 在深层 cave 处被复用, 门禁捕获值也不可靠 -> 之前判断恒失败 -> esi 不重定向 -> f 卡0。
        push edx
        mov  edx, edi                          // edx = 动作码(edi 在 0x452781 已从可靠 [ebp-14h] 载入, 寄存器内仍有效; 不依赖门禁捕获)
        cmp  edx, dword ptr [g_shadowRangeFirst]
        jl   frame_orig
        cmp  edx, dword ptr [g_shadowRangeLast]
        jg   frame_orig
        mov  edi, edx                    // edi = 动作码(供 lea esi+edi*4 与 cmp edi,24h 使用)
        mov  eax, edx                    // eax = 动作码(一份拷贝)
        mov  esi, dword ptr [g_pShadowLayers]
        imul edx, edx, 0D40h              // code * SHADOW_LAYER_STRIDE (0xD40, 容纳 MORPH 段 0x520+code*4)
        add  esi, edx                    // esi = ? esi = 影子层基址（含层起点，无 +0x4F0）
        // ★ 2026-08-28 帧不推进根因：原 `xor ecx,ecx` 置 ZF=1 -> 0x4527B0 `jz 4527C1`
        //   恒跳（该 jz 依赖被 cave 覆盖掉的 0x452792 `cmp edi,24h` 的 ZF）-> 0x4527CF
        //   `and [esi+4],0` 清零 cd + 0x4527D3 jmp 453488 直接 return -> 0x452805
        //   `inc [esi]` 帧推进永远不执行 -> 影子层 frame 恒 0。
        //   修法：用 mov ecx,0（不碰 ZF）替代 xor，并重建 cmp edi,24h 供 0x4527B0 判断。
        mov  ecx, 0                      // ecx=0 ecx=0（影子层无 OTA 偏移基址），mov 不影响 ZF
        cmp  edi, 24h                    //  重建 0x452792，ZF=(code==0x24) -> 0x4527B0 jz 语义恢复
        pop  edx
        jmp  dword ptr [g_dwUpdateFrameBack]   // -> 0x45279C (lea eax,[esi+edi*4+10h])
    frame_orig:
        pop  edx
        imul ecx, ecx, 5DCh              //  重放 0x45278C
        cmp  edi, 24h                    //  重建 0x452792，ZF=(code==0x24) -> 0x4527B0 jz 语义恢复
        lea  esi, [ecx + ebx + 4F0h]     //  重放 0x45239C
        jmp  dword ptr [g_dwUpdateFrameBack]   // -> 0x45279C
    }
}


// [2026-08-28] v83 load_item_action 路径 A 帧索引修复 cave：
//   原版 0x412FD9 `push edi; call _Int2StrW` 用循环计数 edi(v49) 作为基础动作帧索引，
//   不看引用帧的 frame(+4)。对 slashStorm2(165) 这类复合动作，v49=4,5,6 会取 swingOF[4,5,6]
//   （swingOF 只有 0-3）-> 空帧 -> 动画后段缺失/不完整。
//   ★ 162-194 改用帧数组项 +4 (frame)，0..161 走原版 push edi。
//   [ebp+1Ch]=arg_14=&帧数组 (0x412E03 lea eax,[esi+14h] -> 0x412E08 mov [ebp+arg_14],eax)
//   帧数组项 = pData + edi*32，frame = *(pData + edi*32 + 4)。
static DWORD g_dwInt2StrW = 0x00414ABC;      // _Int2StrW (cdecl int,wchar_t* -> _itow(a1,a2,10))
static DWORD g_dwFrameIdxBack = 0x00412FDF;  // 0x412FD9 之后 pop ecx
__declspec(naked) static void ShadowFrameIndexCave() {
    __asm {
        cmp  edi, dword ptr [g_shadowRangeFirst]
        jl   orig
        cmp  edi, dword ptr [g_shadowRangeLast]
        jg   orig
        // 162-194: frame = *(*(ebp+1Ch) + edi*32 + 4)
        mov  eax, dword ptr [ebp+1Ch]    // &? &帧数组 (arg_14)
        mov  eax, dword ptr [eax]        // pData
        lea  eax, dword ptr [eax+edi*8]  // pData + edi*32
        mov  eax, dword ptr [eax+4]      // frame ( frame (引用帧指定的基础动作帧号)
        push eax                         // _Int2StrW  _Int2StrW 第一个参数 = frame
        jmp  do_call
    orig:
        push edi                         // ? 原版: 循环计数 v49
    do_call:
        mov  eax, dword ptr [g_dwInt2StrW]
        call eax                         // _Int2StrW(val, buf) 栈上已有 buf(0x412FD8 push)
        jmp  dword ptr [g_dwFrameIdxBack] // -> 0x412FDF pop ecx
    }
}

// ============================================================
// [2026-08-29] 武器残影越界兜底（CActionMan::CreateAfterimageLayer）
//   v83 残影表固定 162 槽（GetWeaponAfterImage 按动作码 0..161 填充）。
//   双刀动作码 162-194 无对应槽，0x414350 解引用越界槽 count 崩溃。
//   兜底：动作码 >=162 时跳过残影创建（等价 gms-95 版空槽直接 return）。
// ============================================================
DWORD g_dwAfterimageBack = 0;   //  正常回跳（lea esi,[eax+ecx*4]）
DWORD g_dwAfterimageSkip = 0;   // ? 越界跳过（原生"残影槽空"清理路径）

__declspec(naked) void AfterimageBound_cave() {
    __asm {
        mov eax, [eax+0Ch]      // ?? 原指令1：eax = aapCanvas.a
        mov ecx, [ebp+0Ch]      // ?? 原指令2：ecx = 动作码参数
        cmp ecx, 162            // v83  v83 残影表 162 槽（0..161）
        jae skip_out            //  无符号 >=162（含负动作码）-> 无残影
        jmp dword ptr [g_dwAfterimageBack]
    skip_out:
        jmp dword ptr [g_dwAfterimageSkip]
    }
}

void AttachAfterimageBoundFix() {
    // 特征码：CreateAfterimageLayer@0x414341 段（IDA 逐字节核对）：
    //   mov eax,[eax+0Ch] 8B 40 0C / mov ecx,[ebp+0Ch] 8B 4D 0C
    //   lea esi,[eax+ecx*4] 8D 34 88 / mov eax,[esi] 8B 06
    //   test eax,eax 85 C0 / jz +44 74 44 / mov edi,[eax-4] 8B 78 FC
    static const char* kPattern =
        "8B 40 0C 8B 4D 0C 8D 34 88 8B 06 85 C0 74 44 8B 78 FC";
    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, kPattern);
    if (!p) {
        LOG_WARN("[Afterimage] CreateAfterimageLayer pattern not found, bound fix disabled");
        return;
    }
    // 字节级校验
    if (p[0] != 0x8B || p[1] != 0x40 || p[2] != 0x0C || p[3] != 0x8B ||
        p[4] != 0x4D || p[5] != 0x0C || p[6] != 0x8D) {
        LOG_WARN("[Afterimage] pattern hit byte mismatch (%02X %02X %02X %02X %02X %02X %02X), fix disabled",
                 p[0], p[1], p[2], p[3], p[4], p[5], p[6]);
        return;
    }
    g_dwAfterimageBack = (DWORD)(DWORD_PTR)(p + 6);     // 0x414347 lea esi,[eax+ecx*4]
    g_dwAfterimageSkip = (DWORD)(DWORD_PTR)(p + 0x53);  // 0x414394 ? 0x414394 原生"残影槽空"清理路径
    CodeCave((uintptr_t)p, &AfterimageBound_cave, 6);
    {
        unsigned char b = *(unsigned char*)p;
        LOG_INFO("[Afterimage] CreateAfterimageLayer bound cave @0x%08X (back=%X skip=%X) byte=%02X",
                 (DWORD)(DWORD_PTR)p, g_dwAfterimageBack, g_dwAfterimageSkip, b);
        if (b != 0xE9) {
            PatchJmp(p, &AfterimageBound_cave);
            LOG_WARN("[Afterimage] 0x%08X was NOT jmp (byte=%02X), re-patched",
                     (DWORD)(DWORD_PTR)p, b);
        }
    }
}

void AttachShadowLayerUpdate() {
    // [2026-08-29] 武器残影越界兜底独立安装（不依赖 g_pShadowLayers）
    AttachAfterimageBoundFix();
    if (!g_pShadowLayers) {
        LOG_WARN("[SkillFix][Shadow] AttachShadowLayerUpdate skipped (no shadow heap)");
        return;
    }
    // [2026-08-28] Skill 数据加载诊断 hook（确认双刀技能是否被原生加载）
    AttachSkillLoadDiag();
    // 帧层 cave：覆盖 0x45278C 起 13 字节（imul ecx,5DCh(3) + cmp edi,24h(3) +
    // lea esi,[ecx+ebx+4F0h](7) 至 0x45279C lea eax 前），跳回 0x45279C。
    // edi 在 0x452781 已是动作码，cave 用 edi 判断/索引影子层。
    g_dwUpdateFrameBack = 0x0045279C;
    // [2026-08-30] 特征码定位(IDA v83.i64 唯一命中): imul ecx,ecx,5DCh; cmp edi,24h
    DWORD dwFrameSite = (DWORD)GetAddressByPatternQuiet(nullptr, "69 C9 DC 05 00 00 83 FF 24");
    if (!dwFrameSite) {
        LOG_WARN("[SkillFix][Shadow] Update frame cave site sig miss -> fallback 0x45278C");
        dwFrameSite = 0x0045278C;
    }
    CodeCave(dwFrameSite, &ShadowUpdateFrame_cave, 13);
    // [2026-08-28] 自愈验证：0x45278C 必须变成 E9(jmp)。上一版实测 esi=0 ->
    //   该 cave 未生效，但 0x45239C/0x4522EE/0x452365 都 byte=E9 生效，怀疑后半段
    //   两个 cave 的 CodeCave 失败/被覆盖。加验证+重打。
    {
        unsigned char bFrame = *(unsigned char*)dwFrameSite;
        LOG_INFO("[SkillFix][Shadow] frame cave @0x%08X byte=%02X cave=%p",
            dwFrameSite, bFrame, (void*)&ShadowUpdateFrame_cave);
        if (bFrame != 0xE9) {
            PatchJmp(dwFrameSite, &ShadowUpdateFrame_cave);
            LOG_WARN("[SkillFix][Shadow] 0x%08X was NOT jmp (byte=%02X), re-patched", dwFrameSite, bFrame);
        }
    }

    // 主帧推进段 cave：覆盖 0x45239C "lea esi,[ecx+ebx+4F0h]"（7字节），
    // 跳回 0x4523A3。eax=code(0x45238D 已设)，供 0x4523CD 帧推进段。
    g_dwUpdateMainBack = 0x004523A3;
    // [2026-08-30] 特征码定位(IDA v83.i64 唯一命中): cmp eax,9; lea esi,[ecx+ebx+4F0h];
    //   lea ecx,[esi+eax*4+520h] -> 命中地址 +3 = cave 安装点 (原写死 0x45239C)
    DWORD dwMainSeg = (DWORD)GetAddressByPatternQuiet(nullptr,
        "83 F8 09 8D B4 19 F0 04 00 00 8D 8C 86 20 05 00 00");
    DWORD dwMainSite = dwMainSeg ? (dwMainSeg + 3) : 0x0045239C;
    if (!dwMainSeg) {
        LOG_WARN("[SkillFix][Shadow] Update main cave site sig miss -> fallback 0x45239C");
    }
    CodeCave(dwMainSite, &ShadowUpdateMain_cave, 7);
    // [2026-08-28] 自愈验证：0x45239C 必须变成 E9(jmp)，否则 CodeCave 可能被其他 patch
    // 覆盖/失败，直接物理重打并打日志（上一次实测 esi=0 -> 该 cave 未生效）。
    {
        unsigned char bMain = *(unsigned char*)dwMainSite;
        LOG_INFO("[SkillFix][Shadow] main cave @0x%08X byte=%02X cave=%p",
            dwMainSite, bMain, (void*)&ShadowUpdateMain_cave);
        if (bMain != 0xE9) {
            PatchJmp(dwMainSite, &ShadowUpdateMain_cave);
            LOG_WARN("[SkillFix][Shadow] 0x%08X was NOT jmp (byte=%02X), re-patched", dwMainSite, bMain);
        }
    }

    // [2026-09-01] 主路径门禁 cave: st==0 时 0x452343 的 jz 会跳过整个主路径,
    // 导致身体渲染层从不刷新("身体不动", shadowRenderHits 恒=1)。影子码强制走主路径。
    // 特征码(IDA v83.i64 实测唯一命中 0x45233D): cmp [ebx+4A0h],edi; jz rel32 -> 站点 +6。
    {
        DWORD dwGateSeg = (DWORD)GetAddressByPatternQuiet(nullptr, "39 BB A0 04 00 00 0F 84");
        DWORD dwGateSite = dwGateSeg ? (dwGateSeg + 6) : 0x00452343;
        if (!dwGateSeg) {
            LOG_WARN("[SkillFix][Shadow] main-path gate sig miss -> fallback 0x452343");
        }
        CodeCave(dwGateSite, &ShadowMainPathGate_cave, 6);
        unsigned char bGate = *(unsigned char*)dwGateSite;
        LOG_INFO("[SkillFix][Shadow] main-path gate cave @0x%08X byte=%02X", dwGateSite, bGate);
        if (bGate != 0xE9) {
            PatchJmp(dwGateSite, &ShadowMainPathGate_cave);
            LOG_WARN("[SkillFix][Shadow] 0x%08X was NOT jmp (byte=%02X), re-patched", dwGateSite, bGate);
        }
    }

    // [2026-08-28] countdown cave：覆盖 0x452365-0x452380（28字节，
    // add/cmp/lea + jg loc_4525B5）。OTA∈[162,194] 时把 countdown 指向
    // 影子层+0x4（否则写 this+OTA*0x5DC+0x4F4 越界垃圾 -> 每帧跳过帧推进 frame 卡 0）。
    // [2026-08-28] Update 入口关卡 cave：0x4522EE `jnz loc_453687`（6字节）。
    // code∈[162,194] 放行帧推进（否则 [ebx+4A0]!=0 每帧跳过 -> frame 卡 0）。
    g_dwPassBack = 0x004522F4;
    g_dwPassContinue = 0x00452301;
    g_dwPassSkip = 0x00453687;
    CodeCave(0x004522EE, &ShadowPassThrough_cave, 6);
    {
        unsigned char bPass = *(unsigned char*)0x004522EE;
        LOG_INFO("[SkillFix][Shadow] pass-through cave @0x4522EE (back=%X cont=%X skip=%X) byte=%02X",
            g_dwPassBack, g_dwPassContinue, g_dwPassSkip, bPass);
        if (bPass != 0xE9) {
            PatchJmp(0x004522EE, &ShadowPassThrough_cave);
            LOG_WARN("[SkillFix][Shadow] 0x4522EE re-patched (was %02X)", bPass);
        }
    }

    // [2026-08-31] 第二个入口关卡: 0x4522F4 (cmp+jge 共13字节) 覆盖点。见 ShadowPass162_cave 注释。
    // 否则影子动作码的 Update 主全量执行(帧卡0/动画丢失)，而 0x4522EE 是单码分支判断未覆盖此处。
    CodeCave(0x004522F4, &ShadowPass162_cave, 13);
    {
        unsigned char bP162 = *(unsigned char*)0x004522F4;
        LOG_INFO("[SkillFix][Shadow] pass-162 cave @0x4522F4 (cont=%X skip=%X) byte=%02X",
            g_dwPassContinue, g_dwPassSkip, bP162);
        if (bP162 != 0xE9) {
            PatchJmp(0x004522F4, &ShadowPass162_cave);
            LOG_WARN("[SkillFix][Shadow] 0x4522F4 re-patched (was %02X)", bP162);
        }
    }

    g_dwCountdownBack = 0x00452381;
    g_dwCountdownSkip = 0x004525B5;
    CodeCave(0x00452365, &ShadowCountdown_cave, 0x381 - 0x365);
    {
        unsigned char bCd = *(unsigned char*)0x00452365;
        LOG_INFO("[SkillFix][Shadow] countdown cave @0x452365 (back=%X skip=%X) byte=%02X",
            g_dwCountdownBack, g_dwCountdownSkip, bCd);
        if (bCd != 0xE9) {
            PatchJmp(0x00452365, &ShadowCountdown_cave);
            LOG_WARN("[SkillFix][Shadow] 0x452365 re-patched (was %02X)", bCd);
        }
    }

// [2026-08-28] 第二个 countdown 段 0x45275E-0x452779（Update 后半帧推进前）。
    g_dwCountdown2Back = 0x0045277A;
    g_dwCountdown2Skip = 0x00453488;
    CodeCave(0x0045275E, &ShadowCountdown2_cave, 0x77A - 0x75E);
    {
        unsigned char bCd2 = *(unsigned char*)0x0045275E;
        LOG_INFO("[SkillFix][Shadow] countdown2 cave @0x45275E (back=%X skip=%X) byte=%02X",
            g_dwCountdown2Back, g_dwCountdown2Skip, bCd2);
        if (bCd2 != 0xE9) {
            PatchJmp(0x0045275E, &ShadowCountdown2_cave);
            LOG_WARN("[SkillFix][Shadow] 0x45275E was NOT jmp (byte=%02X), re-patched", bCd2);
        }
    }

    // ClearActionLayer 影子化（双刀码清影子层）
    AttachShadowClearActionLayer();

    // 放开 guard：原版在 Update/PrepareActionLayer 入口用 "cmp code,162; jge skip"
    // 把 >=162 的动作码整段跳过（原版只支持 0..161）。双刀动作码 162-194 需要放行。
    //
    // 之前用过"改 cmp 立即数 162->194 + jge->jg"的物理 patch，但在登录阶段触发进程被杀
    // （疑似多核指令撕裂/ Detours 冲突）。改为 NOP 掉 jge 跳转指令：让所有 code 都不跳过、
    // 一律进入函数主体。0..161 走原版主体逻辑（正确），162-194 走 cave 层基址重定向。
    // 游戏内不会传 >194 的 code，故 NOP 掉 jge 安全。
    //
    // Update:        jge loc_453687 = 0F 8D 87 2F 00 00 (6 bytes @0x4522FB)
    // PrepareAction: jge            = 0F 8D xx xx xx xx (6 bytes @0x453B31)
    PatchNop((void*)0x004522FB, (void*)0x00452301); // NOP Update  NOP Update 的 jge (0x4522FB..0x452300, 6 bytes)
    LOG_INFO("[SkillFix][Shadow] Update entry jge NOP'd (162-194 pass through)");

    // [2026-08-28] PrepareActionLayer 不再做任何物理 patch：
    //   - 写端已由 itemeff.cpp 的 CAvatar__PrepareActionLayer_hook（Detours）接管：
    //     对 162-194 调 ShadowPrepareActionLayer(C++)直接填影子层，0..161 走原版。
    //   - 0x453B52 层基址 cave 与 Detours trampoline 冲突，且会让原版 PrepareActionLayer
    //     主体（含 call [层基址+offset] 间接调用）在影子堆上执行 -> 影子堆被当代码执行
    //     (ILLEGAL_INSTRUCTION @0x3A2Cxxxx) -> 选角色/进图崩溃。必须移除。
    //   - 原版 jge guard (0F 8D 60 2B 00 00 = jge loc_456697) 恢复，0..161 原版语义不变，
    //     162-194 由 hook 拦截不触达原版主体，无需放行。
    // 恢复 PrepareActionLayer 原版 jge guard：
    const BYTE kOrigJge[] = { 0x0F, 0x8D, 0x60, 0x2B, 0x00, 0x00 };
    PatchMemory((void*)0x00453B31, (void*)kOrigJge, sizeof(kOrigJge));
    LOG_INFO("[SkillFix][Shadow] PrepareActionLayer jge restored (Detours hook owns 162-194)");

    // [已移除] PrepareActionLayer 层基址 cave @0x453B52：见上，与 Detours hook 重复且导致
    //   影子堆被当代码执行崩溃。写端由 CAvatar__PrepareActionLayer_hook 的
    //   ShadowPrepareActionLayer(C++) 负责。

    // [2026-08-28] load_item_action 路径 A 帧索引修复：
    //   0x412FD9 `push edi(57) + call _Int2StrW(E8 rel32,5B)` 共 6 字节 ->
    //   jmp ShadowFrameIndexCave。162-194 改用帧数组项+4(frame)，0..161 原版 push edi。
    //   只 patch 前 5 字节(jmp)，0x412FDE 残留 1 字节被跳过(cave 跳回 0x412FDF)。
    {
        // [2026-08-30] 特征码定位(IDA v83.i64 唯一命中): push edi; call _Int2StrW; pop ecx;
        //   mov ecx,esp; mov [ebp-1Ch],esp; push eax; call sub; lea ecx,[ebp-..]
        DWORD dwIdxSite = (DWORD)GetAddressByPatternQuiet(nullptr,
            "57 E8 ?? ?? ?? ?? 59 8B CC 89 65 E4 50 E8 ?? ?? ?? ?? 8D 4D");
        if (!dwIdxSite) {
            LOG_WARN("[SkillFix][Shadow] frame-index cave site sig miss -> fallback 0x412FD9");
            dwIdxSite = 0x00412FD9;
        } else if (*(unsigned char*)dwIdxSite != 0x57) {
            // 首字节校验: 必须仍是 push edi, 否则宁可跳过(不破坏无关代码)
            LOG_WARN("[SkillFix][Shadow] frame-index site @0x%08X byte=%02X != 0x57, skip",
                dwIdxSite, *(unsigned char*)dwIdxSite);
            dwIdxSite = 0;
        }
        if (dwIdxSite) {
            unsigned char patch[5];
            patch[0] = 0xE9;
            *(DWORD*)(patch + 1) = (DWORD)(DWORD_PTR)&ShadowFrameIndexCave - (dwIdxSite + 5);
            PatchMemory((void*)dwIdxSite, patch, 5);
            LOG_INFO("[SkillFix][Shadow] load_item_action frame-index cave @0x%08X -> %p (frame, not v49)",
                dwIdxSite, &ShadowFrameIndexCave);
        }
    }

    LOG_INFO("[SkillFix][Shadow] Update frame-layer cave installed @0x45278C");
}

