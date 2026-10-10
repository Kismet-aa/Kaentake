#include "pch.h"
#include "hook.h"
#include "SkillDispatchFix.h"

// [2026-10-09] 松手时刻(ms)，由 bombthrow.cpp 定义，用于毫秒级时序探针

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
static void* g_pTargetMelee     = nullptr;
static void* g_pTargetMagic     = nullptr;
static void* g_pTargetShoot     = nullptr;
static void* g_pTargetBuffSelf  = nullptr;   // statChange flag=1 (push 1 @0x967B6F)
static void* g_pTargetBuffParty = nullptr;   // statChange flag=2 (push 2 @0x969284)
static void* g_pTargetSummon    = nullptr;
static void* g_pTargetJump      = nullptr;
static void* g_pTargetPrepare   = nullptr;   // DoActiveSkill_Prepare @0x969229


// ---- 原分支语义（未注册技能必须精确恢复） ----
static unsigned int g_dwClassThreshold = 0;   // mov eax, imm32 的分类阈值（v83 为 0x4DFCDD）
static void* g_pJgTarget    = nullptr;         // jg 目标 loc_9682A1
static void* g_pJzTarget    = nullptr;         // jz 目标 loc_968A26
static void* g_pFallThrough = nullptr;         // 0x967936 (mov eax, 231C4Dh)

// 查询注册表，返回对应重定向施放路径地址，未注册返回 0。
// 被 naked 分类器直接 call（cdecl），callee-save 寄存器自动保护。
// noinline：避免编译器内联导致 naked asm 引用失效。
__declspec(noinline) void* __cdecl SkillDispatchLookup(int skillId) {
    // [2026-10-10] 这里就是"本次攻击用的是哪个技能"最准的记录点：cave 在原生派发之前调用本函数，
    //   位于伤害计算的上游。终极斩 4341002 的加成要在伤害计算里生效(官方语义)，计算时才需要
    //   知道当前技能是否属于 psdSkill 列表(4311002/4311003/4321001/4331000/4331004/4331005)。
    FinalCut_NoteAttackSkill(skillId);
    for (int i = 0; i < g_nCount; i++) {
        if (g_entries[i].skillId == skillId) {
            switch (g_entries[i].type) {
            case kDispMelee:     return g_pTargetMelee;
            case kDispMagic:     return g_pTargetMagic;
            case kDispShoot:     return g_pTargetShoot;
            case kDispBuffSelf:  return g_pTargetBuffSelf;
            case kDispBuffParty: return g_pTargetBuffParty;
            case kDispSummon:    return g_pTargetSummon;
            case kDispJump:      return g_pTargetJump;
            case kDispPrepare:   return g_pTargetPrepare;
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
extern "C" void BombThrow_OnCast(void* pUser, int nSkillId);   // [2026-10-09] instant throw for flash bang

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
        pushad                          // keep esi=skillId / ebx=CUserLocal* intact
        push esi
        push ebx
        call BombThrow_OnCast          // cdecl(pUser, skillId)
        add esp, 8
        popad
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
    setupTarget(&g_pTargetMelee,     0x1784, 0xFF, 0x75);  // loc_9690AE MeleeAttack
    setupTarget(&g_pTargetShoot,     0x17BF, 0xFF, 0x75);  // loc_9690E9 ShootAttack
    setupTarget(&g_pTargetMagic,     0x1961, 0xFF, 0x75);  // loc_96928B MagicAttack
    setupTarget(&g_pTargetBuffSelf,  0x0245, 0x6A, 0x01);  // 0x967B6F statChange flag=1 (push 1)
    setupTarget(&g_pTargetBuffParty, 0x195A, 0x6A, 0x02);  // 0x969284 statChange flag=2 (push 2)
    setupTarget(&g_pTargetSummon,    0x10B5, 0xFF, 0x75);  // 0x9689DF 召唤物 (sub_96B140)
    setupTarget(&g_pTargetJump,      0x1050, 0xFF, 0x75);  // 0x96897A BoundJump
    setupTarget(&g_pTargetPrepare,   0x18FF, 0xFF, 0x75);  // 0x969229 DoActiveSkill_Prepare

    // 一次性 CodeCave：覆盖 jg 指令 6 字节 -> 跳分类器
    CodeCave((uintptr_t)pPatch, &SkillDispatchCave, 6);

    LOG_INFO("[SkillDispatch] cave @0x%08X (thr=%08X jg=%08X jz=%08X ft=%08X) "
             "melee=%08X magic=%08X shoot=%08X buffSelf=%08X buffParty=%08X "
             "summon=%08X jump=%08X prepare=%08X regs=%d",
             (uintptr_t)pPatch, g_dwClassThreshold, (uintptr_t)g_pJgTarget,
             (uintptr_t)g_pJzTarget, (uintptr_t)g_pFallThrough, (uintptr_t)g_pTargetMelee,
             (uintptr_t)g_pTargetMagic, (uintptr_t)g_pTargetShoot, (uintptr_t)g_pTargetBuffSelf,
             (uintptr_t)g_pTargetBuffParty, (uintptr_t)g_pTargetSummon, (uintptr_t)g_pTargetJump,
             (uintptr_t)g_pTargetPrepare, g_nCount);

    AttachPrepareReleaseFix();
}


// ============================================================
// Prepare 释放分派：蓄力技能蓄满后的动作  [2026-09-20]
//
// v83 CUserLocal::TryDoingPreparedSkill 的释放分支是一串硬编码 ID 比较：
//   96D054  cmp ecx, 2111002 ; jz  -> TryDoingMagicAttack(this, pSkill, nSLV, 0, 0)
//   96D05C  cmp ecx, 4211001 ; jnz -> 落空（只把蓄力状态清空，什么都不做）
//   96D064  push 1 / push nSLV / push pSkill ; call DoActiveSkill_StatChange
// 双刀 4341002 终极斩 / 4341003 怪物炸弹 走 Prepare 进蓄力，但 ID 不在以上两条里，
// 蓄满即被丢弃（无伤害、无发包）。本机无投掷（NotPrepare_Bomb）处理器，CGrenade
// 投掷物命中也是由 BombAndAttackMob 回调 TryDoingMeleeAttack 结算，故投掷类
// 统一走 TryDoingMeleeAttack 是正确的结算入口（伤害/命中由服务端判定）。
//
// 本 cave 覆盖 96D054 起 0x2C 字节，按表分派：
//   1 -> 原生 TryDoingMagicAttack 压栈序列（2111002 行为不变）
//   2 -> 原生 DoActiveSkill_StatChange 压栈序列（4211001 行为不变）
//   3 -> DoActiveSkill_MeleeAttack(this, pSkill, nSLV)，2 栈参 retn 8
//        (2026-10-09 由裸调 TryDoingMeleeAttack 改为原生入口, 参数语义相同)
//   0 -> 直接回落原生出口 96D080
// 三个目标函数地址：StatChange/MagicAttack 从原生 call 指令相对位移提取，
// TryDoingMeleeAttack 用特征码定位，全程无硬编码 RVA。
// ============================================================
extern "C" void ActionTableExpand_ArmSkillAction(int nSkillId);
extern "C" int  ActionTableExpand_ResolveSkillActionCode(int nSkillId);

enum { kPrepMax = 32 };
struct PrepReleaseEntry { int skillId; int mode; };
static PrepReleaseEntry g_prepEntries[kPrepMax];
static int g_nPrepCount = 0;

static void* g_pFnPrepMelee  = nullptr;
static void* g_pFnPrepMagic  = nullptr;
static void* g_pFnPrepStat   = nullptr;
static DWORD g_dwPrepBack    = 0;

__declspec(noinline) int __cdecl PrepReleaseLookup(int skillId) {
    for (int i = 0; i < g_nPrepCount; i++) {
        if (g_prepEntries[i].skillId == skillId) {
            // [2026-09-29 probe] 蓄力技能确实走到了"释放"这一步（有这行 = 释放分支进了）
            return g_prepEntries[i].mode;
        }
    }
    return kPrepNone;
}

bool RegisterPrepareRelease(int skillId, SkillPrepareRelease mode) {
    if (skillId <= 0) return false;
    for (int i = 0; i < g_nPrepCount; i++) {
        if (g_prepEntries[i].skillId == skillId) {
            g_prepEntries[i].mode = (int)mode;
            LOG_INFO("[SkillDispatch] prep-release skill=%d mode updated -> %d", skillId, (int)mode);
            return true;
        }
    }
    if (g_nPrepCount >= kPrepMax) {
        LOG_WARN("[SkillDispatch] prep-release table full, skill %d not registered", skillId);
        return false;
    }
    g_prepEntries[g_nPrepCount].skillId = skillId;
    g_prepEntries[g_nPrepCount].mode = (int)mode;
    g_nPrepCount++;
    LOG_INFO("[SkillDispatch] prep-release registered skill=%d mode=%d", skillId, (int)mode);
    return true;
}

// 入口状态（覆盖点 96D054）：eax = SKILLENTRY*, ecx = skillId,
//                          esi = CUserLocal*, edi = 0, [ebp-8] = nSLV
__declspec(naked) void PrepReleaseCave() {
    __asm {
        pushad
        push ecx                        // cdecl 参数 skillId
        call PrepReleaseLookup
        add esp, 4
        mov [esp+28], eax               // 返回值写入 pushad 的 eax 槽
        popad                           // eax = mode，其余寄存器原样恢复
        cmp eax, 3
        je  do_melee
        cmp eax, 2
        je  do_statchange
        cmp eax, 1
        je  do_magic
        jmp dword ptr [g_dwPrepBack]
    do_statchange:
        mov eax, dword ptr [ebp-4]      // pSkill
        push 1
        push dword ptr [ebp-8]          // nSLV
        push eax                        // pSkill
        mov ecx, esi
        call dword ptr [g_pFnPrepStat]
        jmp dword ptr [g_dwPrepBack]
    do_magic:
        mov eax, dword ptr [ebp-4]
        push edi
        push edi
        push dword ptr [ebp-8]
        push eax
        mov ecx, esi
        call dword ptr [g_pFnPrepMagic]
        jmp dword ptr [g_dwPrepBack]
    do_melee:
        // [2026-09-29] 补播动作：本 cave 替换掉了原生"施法->动作映射"，
        //   终极斩/怪物炸弹蓄满松手后原本只有伤害、没有出招动画。
        //   入口处 ecx = skillId（popad 已恢复），cdecl 调用不破坏 esi/edi/ebp。
        // [2026-10-09] 结算入口改为原生 DoActiveSkill_MeleeAttack(this, pSkill, nSLV)：
        //   它内部就是 TryDoingMeleeAttack(this, pSkill, nSLV, 0,0,0,0,0) —— 与本 cave
        //   原先裸调的 7 个参数逐字一致（即血雨腥风走的同一条原生 melee 分支），
        //   额外多了 IsWeaponDisabled/状态 两道前置判断与 *(this+2775)=结果 回写。
        push ecx
        call ActionTableExpand_ArmSkillAction
        add esp, 4
        // [2026-10-09] 把动作真正挂上身（引擎自己的调用方式，与 OnKeyDownSkillEnd /
        //   DoActiveSkill_Prepare 一致）：CAvatar::vtbl[5](avatar, code, 100, 0)。
        //   此前只有 ArmSkillAction（登记 + 下一帧由 GetCurActionCode 钩子返回），
        //   这一帧发包时动作仍是 0 -> 包里的动作字节为 0。
        mov     eax, dword ptr [ebp-4]      // pSkill
        push    dword ptr [eax]             // skillId
        call    ActionTableExpand_ResolveSkillActionCode
        add     esp, 4
        test    eax, eax
        jle     skip_arm_action
        mov     edx, esi
        add     edx, 88h                    // CAvatar*
        push    0
        push    64h                         // 100（原生同款）
        push    eax                         // 动作码
        mov     ecx, edx
        mov     eax, dword ptr [edx]
        call    dword ptr [eax+14h]         // CAvatar::vtbl[5]
    skip_arm_action:
        mov eax, dword ptr [ebp-4]      // pSkill
        push dword ptr [ebp-8]          // nSLV
        push eax                        // pSkill
        mov ecx, esi                    // CUserLocal*
        call dword ptr [g_pFnPrepMelee] // DoActiveSkill_MeleeAttack
        jmp dword ptr [g_dwPrepBack]
    }
}
void AttachPrepareReleaseFix() {
    // 比较链特征码（全二进制唯一，命中 0x96D054）：
    //   cmp ecx, 20361Ah / jz +17h / cmp ecx, 404139h / jnz +1Ch
    static const char* kChainPattern =
        "81 F9 1A 36 20 00 74 17 81 F9 39 41 40 00 75 1C";
    // TryDoingMeleeAttack 特征码（唯一，命中 0x95092B = 函数入口 +10）：
    //   sub esp, 0C14h / push ebx / push esi / xor esi, esi
    static const char* kMeleePattern =
        "81 EC 14 0C 00 00 53 56 33 F6";

    unsigned char* p = (unsigned char*)GetAddressByPatternQuiet(NULL, kChainPattern);
    if (!p) {
        LOG_WARN("[SkillDispatch] prep-release chain pattern not found, skip");
        return;
    }
    unsigned char* pCallStat  = p + 0x18;   // call DoActiveSkill_StatChange
    unsigned char* pCallMagic = p + 0x27;   // call TryDoingMagicAttack
    if (pCallStat[0] != 0xE8 || pCallMagic[0] != 0xE8) {
        LOG_WARN("[SkillDispatch] prep-release call bytes mismatch (%02X %02X), skip",
                 pCallStat[0], pCallMagic[0]);
        return;
    }
    g_pFnPrepStat  = pCallStat  + 5 + *(int*)(pCallStat  + 1);
    g_pFnPrepMagic = pCallMagic + 5 + *(int*)(pCallMagic + 1);

    unsigned char* pMelee = (unsigned char*)GetAddressByPatternQuiet(NULL, kMeleePattern);
    if (!pMelee) {
        LOG_WARN("[SkillDispatch] TryDoingMeleeAttack pattern not found, skip");
        return;
    }
    // [2026-10-09] mode 3 的目标 = CUserLocal::DoActiveSkill_MeleeAttack @0x00969465
    //   (this, pSkill, nSLV) —— 血雨腥风那条原生 melee 分支用的同一层入口。
    //   用函数前缀字节做运行时校验（B8 ?? ?? ?? ?? E8 = EH prolog 形式），
    //   对不上就整体不装 cave，避免野跳。
    static const unsigned char kMeleeEntryPrefix[6] = { 0xB8, 0xB0, 0xF8, 0xAD, 0x00, 0xE8 };
    unsigned char* pEntry = (unsigned char*)0x00969465;
    bool bEntryOk = true;
    for (int i = 0; i < 6; ++i) {
        if (pEntry[i] != kMeleeEntryPrefix[i]) { bEntryOk = false; break; }
    }
    if (!bEntryOk) {
        LOG_WARN("[SkillDispatch] DoActiveSkill_MeleeAttack prefix mismatch @0x969465 (%02X %02X %02X), skip",
                 pEntry[0], pEntry[1], pEntry[2]);
        return;
    }
    g_pFnPrepMelee = pEntry;                // 原生 melee 入口
    (void)pMelee;                           // raw TryDoingMeleeAttack 仅留作交叉参照

    // 原生两条分支必须显式注册，否则 2111002/4211001 会退化成无动作
    RegisterPrepareRelease(2111002, kPrepMagic);
    RegisterPrepareRelease(4211001, kPrepStatChange);

    g_dwPrepBack = (DWORD)(p + 0x2C);       // 96D080 原生出口 pop edi/pop esi/pop ebx
    CodeCave((uintptr_t)p, &PrepReleaseCave, 0x2C);
    LOG_INFO("[SkillDispatch] prep-release cave @0x%08X (stat=%08X magic=%08X melee=%08X back=%08X) regs=%d",
             (uintptr_t)p, (uintptr_t)g_pFnPrepStat, (uintptr_t)g_pFnPrepMagic,
             (uintptr_t)g_pFnPrepMelee, g_dwPrepBack, g_nPrepCount);
}