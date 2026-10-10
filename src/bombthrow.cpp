// ============================================================
//  bombthrow.cpp  --  dual-blade throwing skills (2026-09-28)
//
//  Flash Bang (4321002) / Monster Bomb (4341003)
//
//  v83 client ALREADY owns a complete "grenade skill" pipeline -- it is used by
//  Gunslinger GRENADE (5201002) and NightWalker POISON_BOMB (14111006).  All of
//  the following was verified in IDA (v83 idb):
//
//    is_keydown_skill                @0x4FB08F  (charge-skill list; contains 5201002/14111006)
//    CUserLocal::OnKeyDownSkillEnd   @0x95BEDF  on key release -> grenade branch ->
//                                               (*(*this + 0x50))(this, skillId, charge)
//    CUserLocal vtable slot 20       @0x0095EFC5  == "throw grenade":
//             sub_9420C6(skillId, charge, pos.x, pos.y)      (creates CGrenade locally)
//             COutPacket(109 = 0x6D) Encode4 x, y, charge, skillId -> SendPacket
//                                      ^^^^ exactly the packet the server's
//                                           RecvOpcode.GRENADE_EFFECT(0x6D) parses
//    TryDoingMeleeAttack             @0x950921  grenade-aware: the hit rect anchor is
//                                               taken from the grenade position
//
//  So NO new protocol is needed.  We only have to route our two skill ids into the
//  same path:
//      (1) is_keydown_skill hook      -> report them as charge skills
//      (2) OnKeyDownSkillEnd hook     -> on release, fire the existing throw
//      (3) melee anchor code cave     -> let them read the grenade position
//      (4) dispatch type              -> they must enter the Prepare (charge) path
//
//  NOTE: all globals that the naked asm below references are kept at FILE scope
//  (no anonymous namespace) -- same convention as dualblade.cpp / SkillDispatchFix.cpp.
// ============================================================
#include "pch.h"
#include "hook.h"
#include <intrin.h>   // _ReturnAddress()
#include "skillgate/skillgate.h"
#include "SkillDispatchFix.h"
#include "skillgate/skillgate.h"

// ---- action table bridge (implemented in actiontable_expand.cpp) ----
extern int  ActionTableExpand_FindNewActionCode(const wchar_t* pName);
extern void ActionTableExpand_MarkPendingAction(int nActionCode);

// ---------------- constants ----------------
static const int kFlashBang   = 4321002;   // 0x41EEEA
static const int kMonsterBomb = 4341003;   // 0x423D0B
static const int kFinalCut    = 4341002;   // 0x423D0A (charge-only, nothing thrown)
static const int kNativeGrenadeSkill = 5201002;   // 0x4F5C6A (Gunslinger GRENADE), used as the
                                                  // "pretend id" so the engine's own grenade
                                                  // branches are taken for our skills as well.

// pattern of the melee hit-rect anchor compare:
//   cmp eax, 5201002 ; jz +0x22 ; cmp eax, 14111006 ; jz +0x1B
static const char* kPatMeleeAnchor = "3D 6A 5C 4F 00 74 22 3D 1E 51 D7 00 74 1B";


// ---------------- original functions ----------------
typedef int(__cdecl* fnIsKeydownSkill)(int nSkillId);
fnIsKeydownSkill Real_IsKeydownSkill = reinterpret_cast<fnIsKeydownSkill>(0x004FB08F);

typedef void(__thiscall* fnOnKeyDownSkillEnd)(void* pThis);

fnOnKeyDownSkillEnd Real_OnKeyDownSkillEnd = reinterpret_cast<fnOnKeyDownSkillEnd>(0x0095BEDF);

// CUserLocal vtable slot 20 == throw grenade (this, skillId, chargeMs)
typedef void(__thiscall* fnThrowGrenade)(void* pThis, int nSkillId, int nChargeMs);
fnThrowGrenade Real_ThrowGrenade = reinterpret_cast<fnThrowGrenade>(0x0095EFC5);

// ---- charge-duration helpers (exactly the ones CUserLocal::OnKeyDownSkillEnd uses) ----
//   v14 = get_update_time() - *(CUserLocal + 3147*4)      // real hold time (client clock)
//   if (v14 <= 30) v14 = 30;
//   if (v14 >= cap) v14 = cap;        cap = 1000ms (what the native grenade skills get)
//
// NOTE [2026-09-28]: do NOT hook the engine's own cap helper (sub_500971 @0x500971).
//   It is a hot, shared helper -- called from CUserLocal::Update, CalcDamage::PDamage /
//   MDamage, CSkillInfo::CheckConsumeForActiveSkill, SendSkillCancelRequest and
//   OnKeyDownSkillEnd.  Hooking it froze the client:
//       VEH ACCESS_VIOLATION at MapleStory.exe+0xE86C2 (inside ZMap::GetAt, this=0x40),
//       return address inside kaentake.dll -> every skill stopped working.
//   We do not need it either: the engine never routes our skills through the grenade
//   branch of OnKeyDownSkillEnd, so the clamp is ours to apply (below).
typedef int(__cdecl* fnGetUpdateTime)();
fnGetUpdateTime Real_GetUpdateTime = reinterpret_cast<fnGetUpdateTime>(0x00987257);

static const int kOffKeydownStartMs = 3147 * 4;   // CUserLocal + 0x312C: key-down start tick
static const int kMaxChargeMs = 1000;             // same cap the native grenade skills get

static const uintptr_t kLocalUserSingleton = 0x00BEBF98;   // CUserLocal singleton pointer
static const int kOffKeydownSkillId = 2746 * 4;            // current charge-skill id
// [2026-10-09] CUserLocal::TryDoingPreparedSkill @0x96CF1D -- void __thiscall(void).
//   Entry that reaches the prep-release cave (mode 3 -> TryDoingMeleeAttack).
typedef void(__thiscall* fnTryDoingPreparedSkill)(void* pThis);
static fnTryDoingPreparedSkill Real_TryDoingPreparedSkill =
    reinterpret_cast<fnTryDoingPreparedSkill>(0x0096CF1D);
//   *(CUserLocal + 3149*4) = "skill prepare shown" flag the dispatch branch
//   requires to be 0.  OnKeyDownSkillEnd clears it, so we must run first.
static const int kOffPrepShown = 3149 * 4;

static bool  g_bBombThrowInstalled = false;
static DWORD g_dwLastThrowTick = 0;
static int   g_nLastThrowSkill = 0;
static DWORD g_dwMeleeAnchorBack = 0;

// thrown as a grenade -> gets the real hold-time force
static bool IsBombSkill(int nSkillId) {
    return nSkillId == kFlashBang || nSkillId == kMonsterBomb;
}

// charge (hold) skills -> reported to the engine as keydown skills.
//   [2026-09-28] 4341002 final cut joins them: its own img carries keydown(8 canvases)
//   + prepare + action, and it is played as a held skill, but nothing is thrown --
//   so it belongs here and NOT in IsBombSkill().
static bool IsChargeSkill(int nSkillId) {
    return nSkillId == kFinalCut || nSkillId == kMonsterBomb;
    // [2026-10-09] flash bang removed from this list: its img has no keydown /
    //   prepare frames (the official 43x reference data has neither), so it is an
    //   instant throw -- see BombThrow_OnCast().
}

static const wchar_t* ActionNameOfSkill(int nSkillId) {
    if (nSkillId == kFlashBang)   return L"flashBang";
    if (nSkillId == kMonsterBomb) return L"monsterBombThrow";
    return nullptr;
}

// ------------------------------------------------------------
//  (3) melee hit-rect anchor cave.
//      The site being patched is `cmp eax, 5201002` (6 bytes).  For our ids we
//      rewrite eax to 5201002 so the engine's own grenade handling (rect anchored
//      at the grenade position) runs; the original compare is then redone so the
//      following `jz` still sees correct flags.
// ------------------------------------------------------------
__declspec(naked) void MeleeAnchorCave() {
    __asm {
        cmp     eax, 41EEEAh              // 4321002 flash bang
        jne     try_bomb
        mov     eax, 4F5C6Ah
    try_bomb:
        cmp     eax, 423D0Bh              // 4341003 monster bomb
        jne     restore_flags
        mov     eax, 4F5C6Ah
    restore_flags:
        cmp     eax, 4F5C6Ah              // original compare (flags consumed by the next jz)
        jmp     dword ptr [g_dwMeleeAnchorBack]
    }
}

// ------------------------------------------------------------
//  (2) key release -> throw
// ------------------------------------------------------------
// real hold time, clamped exactly like the engine does it (>= 30ms, <= per-skill cap)
static int RealChargeMs(void* pThis, int nSkillId) {
    (void)nSkillId;
    int raw = 600;
    __try {
        if (Real_GetUpdateTime && pThis) {
            raw = Real_GetUpdateTime() -
                  *reinterpret_cast<int*>(static_cast<char*>(pThis) + kOffKeydownStartMs);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        raw = 600;
    }
    if (raw <= 30) {
        raw = 30;
    }
    if (raw >= kMaxChargeMs) {
        raw = kMaxChargeMs;
    }
    return raw;
}

static void FireGrenadeThrow(int nSkillId, int nChargeMs) {
    const DWORD dwNow = GetTickCount();
    if (g_nLastThrowSkill == nSkillId && (dwNow - g_dwLastThrowTick) < 250) {
        return;                       // same skill, same release: already thrown
    }
    g_nLastThrowSkill = nSkillId;
    g_dwLastThrowTick = dwNow;

    void* pUser = nullptr;
    __try {
        pUser = *reinterpret_cast<void**>(kLocalUserSingleton);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        pUser = nullptr;
    }
    if (!pUser || !Real_ThrowGrenade) {
        LOG_WARN("[BombThrow] local user/thrower unavailable, skill %d skipped", nSkillId);
        return;
    }

    // nChargeMs comes from RealChargeMs() -- the player's actual hold time, not a constant.

    __try {
        Real_ThrowGrenade(pUser, nSkillId, nChargeMs);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("[BombThrow] throw grenade AV (skill %d)", nSkillId);
        return;
    }

    const wchar_t* pName = ActionNameOfSkill(nSkillId);
    if (pName) {
        const int nCode = ActionTableExpand_FindNewActionCode(pName);
        if (nCode > 0) {
            ActionTableExpand_MarkPendingAction(nCode);
        }
    }
    LOG_INFO("[BombThrow] skill %d thrown (charge=%dms)", nSkillId, nChargeMs);
}

// ------------------------------------------------------------
//  (1) charge-skill list
// ------------------------------------------------------------
int __cdecl IsKeydownSkill_hook(int nSkillId) {
    if (IsChargeSkill(nSkillId)) {
        // [2026-10-10] 恢复官方行为: 这里是"是不是蓄力技能"的权威答复, 客户端据此在
        //   0x2C 攻击包里多写 4 字节蓄力时长(ms)。服务端 AbstractDealDamageHandler.parseDamage
        //   的蓄力白名单已加入 4341002(FINAL_CUT), 会把它读成 attack.charge, 后续字段随之对齐,
        //   并用它算官方的 HP 消耗(maxHp * x * charge / 600/100)与伤害增益(y * charge / 600)。
        //   ★ 不要再"看调用者骗它不写"(2026-10-09 的临时绕法): 那样服务端反而白读 4 字节,
        //     逐怪段整体前移、OID 读成垃圾 -> 有伤害数字但怪物不掉血。
        return 1;
    }
    return Real_IsKeydownSkill ? Real_IsKeydownSkill(nSkillId) : 0;
}

void __fastcall OnKeyDownSkillEnd_hook(void* pThis, void* /*edx*/) {
    int nSkillId = 0;
    {
        // [2026-09-29 probe] 松手回调到底有没有被调用（连一行都没有 = 根本没走到释放）
        static int s_nE = 0;
        if (s_nE < 20) {
            ++s_nE;
            __try {
                const int id = *reinterpret_cast<int*>(static_cast<char*>(pThis) + kOffKeydownSkillId);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
    }
    __try {
        nSkillId = *reinterpret_cast<int*>(static_cast<char*>(pThis) + kOffKeydownSkillId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        nSkillId = 0;
    }

    // [2026-10-09] Final Cut (4341002) is hold-and-release, but its release is absent
    //   from OnKeyDownSkillEnd's hardcoded chain, and the per-frame prepared-skill
    //   dispatcher can never fire for it either: this very function clears
    //   *(this+3149) (the flag its dispatch branch needs to be 0) and, on exit, the
    //   keydown id that gates it.  Force the dispatch here, while both are still valid.
    if (nSkillId == kFinalCut && Real_TryDoingPreparedSkill) {
        __try {
            *reinterpret_cast<int*>(static_cast<char*>(pThis) + kOffPrepShown) = 0;
            Real_TryDoingPreparedSkill(pThis);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }

    if (Real_OnKeyDownSkillEnd) {
        Real_OnKeyDownSkillEnd(pThis);      // original cleanup (it ignores unknown ids)
    }

    if (IsBombSkill(nSkillId)) {
        FireGrenadeThrow(nSkillId, RealChargeMs(pThis, nSkillId));   // * real hold time
    }
}

// ============================================================
typedef int(__thiscall* fnIsDashing)(void* pThis);
fnIsDashing Real_IsDashing = reinterpret_cast<fnIsDashing>(0x0095F900);


// ============================================================
//  [2026-09-30] 给 actiontable_expand.cpp 用：本地玩家现在是否处于冲刺状态。
//   判据就是 v83 原生 CUserLocal::IsDashing (0x0095F900) —— 无参、只读，
//   任何异常都按"不在冲刺"处理。
// ============================================================
extern "C" bool BombThrow_LocalDashing() {
    __try {
        void* pLocal = *reinterpret_cast<void**>(kLocalUserSingleton);
        if (!pLocal || !Real_IsDashing) {
            return false;
        }
        return Real_IsDashing(pLocal) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}


// ============================================================
//  [2026-09-30 v15] 退出/报错出口探针（只读）
//
//  为什么挂它们：effectN 的额外层已经砍掉（不再请求 effect2），客户端仍然在释放后
//  约 3 秒"干净退出"（无 VEH）。干净退出只有两条路：客户端自己的错误框(MessageBoxA
//  "38 已到文件尾" = ERROR_HANDLE_EOF) 或抛 HRESULT(_com_issue_error)。
//  三个 API 都是固定签名，直接把"谁调用的"打出来 => 一次定位真凶。

// ============================================================
//  install
// ============================================================
static void FireGrenadeThrow(int nSkillId, int nChargeMs);   // defined below

// [2026-10-09] instant-throw table: skill -> charge(ms).  Called from
//   SkillDispatchCave (do_dispatch) for every registered skill cast, with
//   pUser = CUserLocal* (ebx) and nSkillId = esi.  Only skills whose img has
//   no keydown/prepare frames belong here (the engine keydown path can never
//   fire their throw); the throw itself also sends CP 0x6D.  Damage still
//   comes from the normal attack packet -- the server swallows cp0x6D for
//   4341003 only (delayed explosion), so 4321002 must keep attacking.
//   4341003 is NOT here: it has keydown frames and throws on key release.
struct BombThrowEntry { int skillId; int chargeMs; };
static const BombThrowEntry kThrowTable[] = {
    { 4321002,   0 },   // flash bang: instant throw
};

extern "C" void BombThrow_OnCast(void* pUser, int nSkillId) {
    if (!pUser) {
        return;
    }
    for (int i = 0; i < _countof(kThrowTable); ++i) {
        if (kThrowTable[i].skillId == nSkillId) {
            FireGrenadeThrow(nSkillId, kThrowTable[i].chargeMs);
            return;
        }
    }
}

void AttachBombThrowMod() {
    if (g_bBombThrowInstalled) {
        return;
    }

    // (4) both skills must enter the charge/prepare path
    /* [2026-10-09] flash bang is NOT a charge skill: dualblade.cpp's kDispMelee stands; the throw comes from BombThrow_OnCast(). */
    RegisterSkillDispatch(kMonsterBomb, kDispPrepare);

    // (1)
    if (Real_IsKeydownSkill) {
        ATTACH_HOOK(Real_IsKeydownSkill, IsKeydownSkill_hook);
    }

    // (2)
    if (Real_OnKeyDownSkillEnd) {
        ATTACH_HOOK(Real_OnKeyDownSkillEnd, OnKeyDownSkillEnd_hook);
    }







    // ★★ [2026-09-28] (3) melee-anchor cave --- DISABLED.  It was the crash.
    //
    //   The site is 0x950B09 (inside CUserLocal::TryDoingMeleeAttack):
    //       00950B09  (5 bytes)  cmp eax, 5201002        3D 6A 5C 4F 00
    //       00950B0E  (2 bytes)  jz  short 950B32        74 22
    //   CodeCave(p, MeleeAnchorCave, 6) steals **6** bytes = the cmp AND the first
    //   byte (0x74) of the following jz, then returns to p+6 = 0x950B0F -- which is
    //   the middle of the jz instruction.  The engine then executes
    //   "22 3D 1E 51 D7 00 ..." (garbage) and jumps into nowhere:
    //       crash_veh: ACCESS_VIOLATION addr=0x4E86C2 (inside ZMap::GetAt,
    //                  mov edx,[eax+edx*4], eax/target garbage)
    //                  #00 kaentake.dll TryDoingMeleeAttack_hook ... #01 DoActiveSkill_MeleeAttack
    //   Identical faults every melee cast, no skill usable.
    //
    //   To re-enable, the cave must emulate ALL 6 stolen bytes -- i.e. re-do the cmp,
    //   then the original `jz 0x950B32`, then continue at 0x950B10.  It is NOT needed
    //   any more: the hit rect only mattered while the client computed the bomb damage
    //   locally.  4341003 damage is now settled server-side (GrenadeEffectHandler's
    //   950ms TimerManager branch), so the fake 5201002 id buys us nothing.
    //
    // unsigned char* p = static_cast<unsigned char*>(
    //     GetAddressByPatternQuiet(nullptr, kPatMeleeAnchor));
    // if (p) {
    //     g_dwMeleeAnchorBack = reinterpret_cast<DWORD>(p) + 6;
    //     CodeCave(reinterpret_cast<uintptr_t>(p), &MeleeAnchorCave, 6);
    //     LOG_INFO("[BombThrow] melee anchor cave @0x%08X (back=0x%08X)",
    //              static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)),
    //              static_cast<unsigned>(g_dwMeleeAnchorBack));
    // } else {
    //     LOG_WARN("[BombThrow] melee anchor pattern not found; hit rect stays player-anchored");
    // }
    LOG_INFO("[BombThrow] melee anchor cave DISABLED (5+1 byte steal bug -> VEH crash; "
             "damage is server-side now)");

    g_bBombThrowInstalled = true;
    LOG_INFO("[BombThrow] installed: flashBang=%d monsterBomb=%d thrower=0x%08X",
             kFlashBang, kMonsterBomb,
             static_cast<unsigned>(reinterpret_cast<uintptr_t>(Real_ThrowGrenade)));
}