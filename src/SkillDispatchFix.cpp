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
static unsigned int g_dwClassThreshold = 0;   // mov eax, imm32 的分类阈值（v83 为 0x4DFCDD）
static void* g_pJgTarget    = nullptr;         // jg 目标 loc_9682A1
static void* g_pJzTarget    = nullptr;         // jz 目标 loc_968A26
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
    setupTarget(&g_pTargetSummon, 0x10B5, 0xFF, 0x75);  // loc_9689DF 召唤物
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
