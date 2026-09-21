#include "pch.h"

#include "hook.h"

#include "skillgate.h"

// ============================================================
// 表 kDoubleJumpJobs —— 双击跳跃 -> 二段跳 (输入层)
//
// 【这里改的不是白名单, 而是补 v83 缺失的输入层】
//   CUserLocal::Jump @0x94C383 = "按下跳跃键"的入口, 它本身不含任何技能
//   ID 比较; v83 原生在 Jump 里【根本不触发任何技能】—— 二段跳只能靠玩家
//   把技能单独拖到一个键上手动按。所以"跳跃时再按跳跃"这个语义在 v83 是
//   不存在的, 必须自己补: 在 Jump 里做双击检测, 命中后按职业查下表拿到
//   二段跳技能 ID, 再调 CUserLocal::DoActiveSkill。
//
// 【与 kBoundJumpTable (skillgate_boundjump.cpp) 的区别】
//   kBoundJumpTable: 技能 ID 白名单, 作用在 BoundJump 处理器内部, 决定
//       "这个技能能不能进处理器 / 位移多少 / 叠不叠飞侠特效"
//   kDoubleJumpJobs: 职业 -> 二段跳技能 的映射表, 作用在输入层 Jump,
//       决定"这个职业连按跳跃时放哪个技能"
//   两张表都要过: 表里查不到职业不会触发, 技能不在 BoundJump 表里则进了
//   处理器也会被丢弃。
//
// 【双击窗口】两次 Jump 间隔落在 [40, 320] ms 视为双击: 40ms 下限防同帧
//   重复触发, 320ms 上限防误触。参考的做法用 ClientTick @0x987257 取游戏
//   tick, 这里改用 GetTickCount(), 只取相对间隔, 少挂一个地址更稳。
//
// 【动画/特效不归本 patch 管】技能正常进 DoActiveSkill 之后, 动画与特效
//   全由技能自己的 WZ 节点决定 (ShowSkillEffect 按 SKILLENTRY 的 effect /
//   action 播放), 插件不追加任何硬编码特效 UOL。
// ============================================================

static const JobSkillEntry kDoubleJumpJobs[] = {
    { 411, 4111006 },   // 盗贼(飞侠) 二段跳
    { 412, 4111006 },   // 刺客(飞侠) 二段跳
    { 430, 4321003 },   // 见习刀客
    { 431, 4321003 },   // 双刀客
    { 432, 4321003 },   // 双刀侠
    { 433, 4321003 },   // 血刀
    { 434, 4321003 },   // 暗影双刀
};

static const int kDoubleJumpJobCount =
    (int)(sizeof(kDoubleJumpJobs) / sizeof(kDoubleJumpJobs[0]));

// CUserLocal::Jump          void __thiscall(int a2)                    retn 4
// CUserLocal::DoActiveSkill int __thiscall(int, unsigned int, long*)   retn 0Ch
typedef int (__thiscall* CUserLocalJumpFn)(void* pThis, int a2);
typedef int (__thiscall* CUserLocalDoActiveSkillFn)(void* pThis, int nSkillId,
                                                    unsigned int nSLV, long* pOut);

static CUserLocalJumpFn          s_fnJump          = 0;
static CUserLocalDoActiveSkillFn s_fnDoActiveSkill = 0;
static DWORD                     s_dwLastJumpTick  = 0;

static void SkillGate_DJ_AfterJump(void* pUserLocal) {
    if (!pUserLocal || !s_fnDoActiveSkill) return;
    const int nJob   = SkillGate_GetCurrentJob();
    const int nSkill = SkillGate_FindJobSkill(kDoubleJumpJobs, kDoubleJumpJobCount, nJob);
    if (nSkill == 0) return;

    const DWORD now = GetTickCount();
    const DWORD dt  = now - s_dwLastJumpTick;
    s_dwLastJumpTick = now;
    if (dt < 40 || dt > 320) return;          // 双击窗口外, 不触发

    long nOut = 0;
    const int r = s_fnDoActiveSkill(pUserLocal, nSkill, 0, &nOut);
    LOG_INFO("[SkillGate] doublejump: job=%d skill=%d dt=%ums ret=%d", nJob, nSkill, dt, r);
}

// thiscall detour: ecx=this, edx 未用, a2 是原生栈参数
static int __fastcall CUserLocalJump_Hook(void* pThis, void* /*edx*/, int a2) {
    const int result = s_fnJump(pThis, a2);
    SkillGate_DJ_AfterJump(pThis);
    return result;
}

void AttachSkillGateDoubleJump() {
    static const SkillGateByteCheck kJumpChecks[] = {
        { 13, 0x75 },   // jnz
        { 15, 0xE8 },   // call
    };
    void* pJump = SkillGate_Find("doublejump.jump",
        "55 8B EC 51 83 7D 08 00 56 57 8B F1 75 3F E8 ?? ?? ?? ??",
        kJumpChecks, (int)(sizeof(kJumpChecks) / sizeof(kJumpChecks[0])));
    if (!pJump) return;

    static const SkillGateByteCheck kSkillChecks[] = {
        { 10, 0x83 },   // sub esp, 74h
        { 11, 0xEC },
        { 12, 0x74 },
    };
    void* pSkill = SkillGate_Find("doublejump.skill",
        "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 EC 74 53 56 57 8B F9 33 DB",
        kSkillChecks, (int)(sizeof(kSkillChecks) / sizeof(kSkillChecks[0])));
    if (!pSkill) return;

    s_fnDoActiveSkill = (CUserLocalDoActiveSkillFn)pSkill;
    SkillGate_HookAt("doublejump.jump", pJump, (void**)&s_fnJump,
                     CastHook(&CUserLocalJump_Hook));
    LOG_INFO("[SkillGate] doublejump: %d jobs mapped", kDoubleJumpJobCount);
}
