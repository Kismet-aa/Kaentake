#include "pch.h"
#include "hook.h"
#include "skillgate.h"


// ============================================================
//  龙卷风冲刺（暗影双刀 43x）
//
//  客户端原生链路:
//      双击方向 -> CSequencedKeyMan 匹配到"双击冲刺"序列(启用门槛在 Restore 里)
//               -> 动作函数 0x74C73A
//                    DashingSkill = CUser::GetDashingSkill();      // 本模块映射为 4321000
//                    if (CSkillInfo::GetSkillLevel(charData, DashingSkill, 0) > 0)
//                        CUserLocal::DoActiveSkill(DashingSkill, 0, 0);
//               -> 冲刺状态机(位移) + CUser::Update 每帧建冲刺层(special) + 结束 stopEffect
//
//  已实测确认:
//    · 服务端派生 4321000 后, 客户端技能记录里 lv4321000 = 20 
//    · DoActiveSkill(4321000) 能过"等级/消耗"两道关(CheckConsume ret=1) 
//    · 冲刺中按攻击 -> 封包携带 4321001 且 ret=1 / numAttacked>0 
//
//  本模块只做三件事(都是已验证、不改变原生控制流的最小改动):
//    ① 冲刺技号映射          —— 原生状态机认它
//    ② 冲刺中攻击 -> 4321001 —— 已验收(封包/命中/服务端回应都对)
//    ③ 攻击时不取消冲刺      —— 边冲边打
//  另有 ① 的一个前提(见 AttachSkillGateDashMap): 双击冲刺序列的启用门槛常数补丁。
//
//  历史教训(留档, 别再走一遍):
//    · 每帧/边沿"补调 DoActiveSkill"看似能启动冲刺, 实测会把客户端状态搅乱
//      (攻击 CD 失效; 之后 Alloc 返回野指针 -> 0x41EEF3 崩溃)。已全部撤除。
//    · 单靠"映射技号"不足以启动冲刺: 启动点先查这个技号的【学习等级】,
//      记录里没有 -> 等级 0 -> 什么都不做(所以服务端必须派生 4321000)。
// ============================================================

static const JobSkillEntry kDashJobMap[] = {
    { 431, 4321000, },
    { 432, 4321000, },
    { 433, 4321000, },
    { 434, 4321000, },
};
static const int kDashJobMapCount =
    (int)(sizeof(kDashJobMap) / sizeof(kDashJobMap[0]));

static const uintptr_t kLocalUserPtr = 0x00BEBF98;   // CUserLocal*
static const int kDashAttackSkill  = 4321001;        // 旋风攻击（冲刺中攻击用）
static const int kOurDashSkill     = 4321000;        // 龙卷风（冲刺状态技）

typedef int (__thiscall* fnGetDashingSkill)(void*);
static fnGetDashingSkill Real_GetDashingSkill =
    reinterpret_cast<fnGetDashingSkill>(0x009433A2);

static int __fastcall SkillGate_GetDashingSkill_hook(void* pThis, void* /*edx*/) {
    void* pLocal = *reinterpret_cast<void**>(kLocalUserPtr);
    if (pThis == pLocal) {
        const int nId = SkillGate_FindJobSkill(kDashJobMap, kDashJobMapCount,
                                               SkillGate_GetCurrentJob());
        if (nId > 0) {
            return nId;
        }
    }
    return Real_GetDashingSkill(pThis);
}

// ============================================================
//  取"我自己"某个技能的等级 + 技能项
//
//  客户端自己的写法 (CGrenade::BombAndAttackMob @0x58FBA0):
//      v2 = *(CWvsContext::GetCharacterData(0xBE7918, &ref) + 4);      // CharacterData*
//      lv = CSkillInfo::GetSkillLevel(0xBE78DC, v2, skillId, &entry);
//
//  ★ 不要调 CWvsContext::GetCharacterData(0x425D0B): 它按值返回 ZRef,
//    隐藏返回指针的 ABI 在本客户端会崩(VEH addr=0x00425D1F, mov [esi+4],eax)。
//    这里直接读 CWvsContext+0x20B8 上的 CharacterData 指针(与 DualBlade_GetCurrentJob /
//    cashshopwnd 用的同一个偏移), 不调那个函数、不涉及引用计数。
// ============================================================
static int SkillGate_QuerySkill(int nSkillId, void** ppEntry) {
    typedef int(__thiscall* fnGetSkillLevel)(void*, const void*, int, const void**);
    static fnGetSkillLevel pGetSkillLevel =
        reinterpret_cast<fnGetSkillLevel>(0x007616F6);

    int nLv = 0;
    if (ppEntry != 0) { *ppEntry = 0; }
    __try {
        void* pCtx = *reinterpret_cast<void**>(0x00BE7918);        // CWvsContext*
        void* pSkillInfo = *reinterpret_cast<void**>(0x00BE78DC);  // CSkillInfo*
        void* pCharData = 0;
        if (pCtx != 0) {
            pCharData = *reinterpret_cast<void**>(reinterpret_cast<char*>(pCtx) + 0x20B8);
        }
        if (pSkillInfo != 0) {
            if (pCharData != 0) {
                const void* pEntry = 0;
                nLv = pGetSkillLevel(pSkillInfo, pCharData, nSkillId, &pEntry);
                if (ppEntry != 0) { *ppEntry = const_cast<void*>(pEntry); }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        nLv = 0;
    }
    return nLv;
}

// ============================================================
//  冲刺中按攻击 -> 用 4321001 打（已验收）
//
//  v83 原生(HandleCtrlKeyDown 0x94E256): 若 IsDashing() -> SendSkillCancelRequest(GetDashingSkill())
//  然后 TryDoingMeleeAttack(pSkill = 0) —— 普通近战, 4321001 永不出现。
//  v95 做法: 把"冲刺攻击技"交给同一个近战入口 => 动作/特效/封包都按该技能走。
//
//  ABI 实证: 该函数 __thiscall; 调用点 0x58FBE6..0x58FBEC 连 push 7 个 dword;
//  被调方结尾 0x95355A = retn 1Ch (28 字节 = 7 个 dword)。
// ============================================================
typedef int (__thiscall* fnMeleeAttack)(void* pThis, void* pSkillENTRY, int nLevel,
                                        long* pA3, long nA4, unsigned long nA5,
                                        long nA6, void* pGrenade);
static fnMeleeAttack Real_MeleeAttack =
    reinterpret_cast<fnMeleeAttack>(0x00950921);
static fnGetDashingSkill Real_IsDashing2 =
    reinterpret_cast<fnGetDashingSkill>(0x0095F900);

static int __fastcall SkillGate_MeleeAttack_hook(void* pThis, void* /*edx*/,
                                                 void* pSkillENTRY, int nLevel,
                                                 long* pA3, long nA4, unsigned long nA5,
                                                 long nA6, void* pGrenade) {
    if (pSkillENTRY == 0) {
        int   bDash  = 0;
        int   nMine  = 0;
        int   nLvAtk = 0;
        void* pAtk   = 0;
        __try {
            bDash = Real_IsDashing2(pThis);
            if (bDash != 0) {
                nMine = SkillGate_FindJobSkill(kDashJobMap, kDashJobMapCount,
                                               SkillGate_GetCurrentJob());
                if (nMine == kOurDashSkill) {
                    nLvAtk = SkillGate_QuerySkill(kDashAttackSkill, &pAtk);
                    if (pAtk != 0 && nLvAtk > 0) {
                        pSkillENTRY = pAtk;
                        nLevel      = nLvAtk;
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    return Real_MeleeAttack(pThis, pSkillENTRY, nLevel, pA3, nA4, nA5, nA6, pGrenade);
}

// ============================================================
//  攻击时不取消冲刺
//
//  HandleCtrlKeyDown 在"冲刺中按攻击"时会先 SendSkillCancelRequest(DashingSkill),
//  那一步会把冲刺停掉 -> 攻击时人不动、也看不到"边冲边打"。
//  v95 的冲刺攻击是边冲边打, 不取消冲刺; 这里只在攻击键处理期间吃掉这一步。
// ============================================================
typedef void (__thiscall* fnSkillCancelReq)(void*, int);
static fnSkillCancelReq Real_SkillCancelReq =
    reinterpret_cast<fnSkillCancelReq>(0x0096D873);
static volatile long g_nSuppressDashCancel = 0;

static void __fastcall SkillGate_SkillCancelReq_hook(void* pThis, void* /*edx*/, int nSkillId) {
    if (nSkillId == kOurDashSkill) {
        if (InterlockedCompareExchange(&g_nSuppressDashCancel, 0, 0) != 0) {
            return;                                   // 保住冲刺状态
        }
    }
    Real_SkillCancelReq(pThis, nSkillId);
}

// ------------------------------------------------------------
//  冲刺中攻击: 走 v95 那条路(技能自己的施放路径 -> 动作取技能的 action)
//
//  v95 CUserLocal::HandleCtrlKeyDown @0x932971 原文:
//      当前动作==冲刺动作 && IsOnFoothold() && GetSkillLevel(4321001)>19
//                           && GetSkillLevel(4331005)>9
//      -> avatar->PrepareActionLayer(6, 100, 0);
//      -> CUserLocal::DoActiveSkill(4321001, 0, 0);
//
//  v83 对应物(地址/原型都是本工程已验证的):
//      CAvatar::PrepareActionLayer @0x00453AD1  (actiontable_expand.cpp:1831)
//      CUserLocal::DoActiveSkill   @0x00966F7A  (skillgate_doublejump.cpp:105 的调用形态)
//
//  为什么必须换掉旧做法: 旧做法是把 4321001 的技能项塞进 TryDoingMeleeAttack,
//  那是"普通近战"入口, 动作按普攻取 -> 播的是普攻动作, 不是技能的 tornadoRush。
// ------------------------------------------------------------
typedef void (__thiscall* fnPrepareActionLayer)(void*, int, int, int);
static fnPrepareActionLayer Real_PrepareActionLayer =
    reinterpret_cast<fnPrepareActionLayer>(0x00453AD1);

typedef int (__thiscall* fnDoActiveSkill)(void*, int, unsigned, void*);
static fnDoActiveSkill Real_DoActiveSkill =
    reinterpret_cast<fnDoActiveSkill>(0x00966F7A);

extern int  ActionTableExpand_FindNewActionCode(const wchar_t* pName);
extern void ActionTableExpand_MarkPendingAction(int nActionCode);

static DWORD g_dwLastDashAtk = 0;

typedef int (__thiscall* fnCtrlKeyDown)(void*);
static fnCtrlKeyDown Real_CtrlKeyDown =
    reinterpret_cast<fnCtrlKeyDown>(0x0094E256);

static int __fastcall SkillGate_CtrlKeyDown_hook(void* pThis, void* /*edx*/) {
    int bInDash = 0;
    __try {
        bInDash = Real_IsDashing2(pThis);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        bInDash = 0;
    }

    if (bInDash != 0) {
        InterlockedExchange(&g_nSuppressDashCancel, 1);

        // ★ v95 那条路: 冲刺中按攻击键 -> PrepareActionLayer(6,100,0) + DoActiveSkill(4321001)
        const int nMine = SkillGate_FindJobSkill(kDashJobMap, kDashJobMapCount,
                                                 SkillGate_GetCurrentJob());
        if (nMine == kOurDashSkill) {
            int nLvAtk = 0;
            __try {
                nLvAtk = SkillGate_QuerySkill(kDashAttackSkill, nullptr);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                nLvAtk = 0;
            }
            // 原生那条路由 CanSendExclRequest 卡了 200ms; 我们绕开了它, 自己保同样的节奏
            const DWORD dwNow = GetTickCount();
            if (nLvAtk > 0 && (int)(dwNow - g_dwLastDashAtk) > 200) {
                __try {
                    // CAvatar 是【嵌在】CUserLocal+0x88 里
                    void* pAvatar = reinterpret_cast<char*>(pThis) + 0x88;
                    Real_PrepareActionLayer(pAvatar, 6, 100, 0);

                    // ★ 动作: v95 是技能自己的 action(4321001/action = tornadoRush)。
                    //   v83 里的 DoActiveSkill 内部会把动作按"普攻"取(实测打出来是普攻),
                    //   所以这里用动作表扩表那套已验证的机制直接把它 arm 住。
                    const int nAct = ActionTableExpand_FindNewActionCode(L"tornadoRush");
                    if (nAct > 0) {
                        ActionTableExpand_MarkPendingAction(nAct);
                    }

                    Real_DoActiveSkill(pThis, kDashAttackSkill, 0, nullptr);
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                }
                g_dwLastDashAtk = dwNow;
                InterlockedExchange(&g_nSuppressDashCancel, 0);
                return 1;                 // 不再走原生近战(否则会发两次)
            }
            // 冲刺中即使被节流挡住, 也不能漏回原生普攻 -> 直接吞掉这次按键
            if (nLvAtk > 0) {
                InterlockedExchange(&g_nSuppressDashCancel, 0);
                return 1;                 // 节流期间吞掉, 不出普攻
            }
        }
    }

    const int nRet = Real_CtrlKeyDown(pThis);
    InterlockedExchange(&g_nSuppressDashCancel, 0);
    return nRet;
}

// ============================================================
//  冲刺收尾动作（结束的那一帧）
//
//  v95: 冲刺结束时播动作 tornadoDashStop。
//  判据用 CUser::IsDashing（客户端自己那个"双击序列正在跑"的状态）：
//  它 1->0 的那一帧就是冲刺结束。只读 + 只在边沿做一次，不参与冲刺本身
//  （每帧去动 DoActiveSkill 会把客户端状态搅坏，这条已经用崩溃验证过）。
//
//  特效那块（自己建 stopEffect 层）已按要求删除 —— 不再借用镜像分身模块，
//  也不再自己播特效。
// ============================================================
static int g_nDashWasOn = 0;

// 收尾(动作 + 特效)整段按 v95 CUser::TryDoingCycloneAfter 的做法放在
// skillgate_cycloneafter.cpp
extern "C" void SkillGate_CycloneAfter(void* pUser);
extern "C" void SkillGate_CycloneAfter_Tick(void);

extern "C" void SkillGate_Dash_Tick(void* pUser) {
    SkillGate_CycloneAfter_Tick();
    int bNow = 0;
    __try {
        bNow = Real_IsDashing2(pUser);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        bNow = 0;
    }

    if (bNow == 0 && g_nDashWasOn != 0) {
        // 冲刺结束：只有"我们的冲刺技"才收尾
        const int nMine = SkillGate_FindJobSkill(kDashJobMap, kDashJobMapCount,
                                                 SkillGate_GetCurrentJob());
        if (nMine == kOurDashSkill) {
            const int nLv = SkillGate_QuerySkill(kOurDashSkill, nullptr);
            if (nLv > 0) {
                SkillGate_CycloneAfter(pUser);
            }
        }
    }
    g_nDashWasOn = bNow;
}

void AttachSkillGateDashMap() {
    ATTACH_HOOK(Real_GetDashingSkill, SkillGate_GetDashingSkill_hook);
    ATTACH_HOOK(Real_MeleeAttack, SkillGate_MeleeAttack_hook);
    ATTACH_HOOK(Real_SkillCancelReq, SkillGate_SkillCancelReq_hook);
    ATTACH_HOOK(Real_CtrlKeyDown, SkillGate_CtrlKeyDown_hook);

    // ============================================================
    //  双击方向序列的启用门槛: 把常数 5001005 换成 4321000
    //
    //  CSequencedKeyMan::Restore (0x74AB67) 在【技能记录下发时】
    //  (调用点 CWvsContext::OnChangeSkillRecordResult @0xA1E59D) 重建按键序列表,
    //  其中决定"双击方向"这条序列要不要启用的四个条件是【或】关系:
    //      0x74C37A  push 004C4F2D   -> 5001005 (海盗疾驰)
    //      0x74C38E  push 00E4E5AB   -> 15001003
    //      0x74C3A2  push 000003F6   -> 1014    (Beginner.SPACE_DASH)
    //      0x74C3B6  push 00989A77   -> 10001015
    //  双刀一个都没有 -> 序列从不启用 -> 双击方向什么都不发生。
    //  把第一个换成我们的冲刺技 4321000(0x41EEE8): "有龙卷风冲刺技就启用",
    //  语义与原意一致, 另外三个常数不动, 不影响其他职业。
    //  (补丁在 DLL 加载时即写入, 早于登录时的技能记录, 所以不需要重跑 Restore)
    // ============================================================
    {
        unsigned nBefore = 0;
        __try {
            nBefore = *reinterpret_cast<unsigned*>(0x0074C37B);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        Patch4(0x0074C37B, 4321000u);
        unsigned nAfter = 0;
        __try {
            nAfter = *reinterpret_cast<unsigned*>(0x0074C37B);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        LOG_INFO("[DashSeq] gate @0x0074C37B: 0x%08X (%u) -> 0x%08X (%u)",
                 nBefore, nBefore, nAfter, nAfter);
    }

    LOG_INFO("[DashAttack] melee-attack hook @0x950921 (4321000 -> 4321001)");
    LOG_INFO("[SkillGate] dashmerge: table %d jobs -> %d (no alias)",
             kDashJobMapCount, 4321000);
}
