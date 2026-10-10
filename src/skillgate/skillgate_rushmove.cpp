#include "pch.h"

#include "hook.h"

#include "skillgate.h"

// ============================================================
// 表 kRushMoveTable —— 命中后前冲位移技能白名单
//
// 【这张表改的是哪一处的白名单】
//   函数   : CUserLocal::TryDoingMeleeAttack @0x952E0D 起的比较链
//             = "命中怪物后人物向前冲刺位移"的技能判定。
//   替换点 : 三条原生 cmp/jz + 一条 jnz 共 31 字节
//     0x952E0D  cmp [ebp-10h], 1121006   (Hero Rush)
//     0x952E16  cmp [ebp-10h], 1221007   (Paladin Rush)
//     0x952E1F  cmp [ebp-10h], 1321003   (DK Rush)
//     0x952E28  jnz -> 0x952F20（不在表内: 跳过前冲）
//   命中任一 -> 0x952E2C: HitMobInRect 检查 + sub_9535C1 速度曲线 +
//               SetMovePathAttribute(9) + 1770ms 状态锁（v83 原生 Rush 位移）。
//
//   表项语义:
//     nParam0 = 1 = 走原生前冲位移；0 = 不位移（保留原样，便于临时关掉某技能）
//
// 【它不是下面这些白名单, 别混淆】
//   - 不是二段跳白名单       -> skillgate_boundjump.cpp
//   - 不是召唤落点白名单     -> skillgate_summon.cpp
//   - 不是技能分类分发白名单 -> RegisterDualBladeSkillDispatch
//   - 不是多目标 gate        -> sub_766722（火焰箭群攻那类 AoE 判定）
//
// 【跳转目标为什么不再写死】
//   旧 PATCH RM（dualblade.cpp）把命中/跳过目标写成常量 0x00952E2C /
//   0x00952F20。玩家实跑的 exe 与 IDA 的 IDB build 不一致时写死必翻车,
//   这里改为从原生 jz rel8 / jnz rel32 现场提取。
// ============================================================

static const SkillGateEntry kRushMoveTable[] = {
    {  1121006, 1, 0 },   // 英雄 突进（原生）
    {  1221007, 1, 0 },   // 圣骑士 突进（原生）
    {  1321003, 1, 0 },   // 黑骑士 突进（原生）
    {  4331005, 1, 0 },   // 暗影双刀 俯冲突击 FLYING_ASSAULTER
    {  4341004, 1, 0 },   // 暗影双刀 突袭 SUDDEN_RAID
    // * [2026-10-07] 血雨腥风 4331000 / 双刀风暴 4311003 的"命中后前冲位移"。
    //   依据 v95（IDA GMS_v95.0_U_DEVM，全符号）CUserLocal::TryDoingMeleeAttack：
    //     0x924973  if ( nSkillID == 4331000 && nCount > 0 )   <- ★ 命中数>0 才继续
    //                 BeRushValid(this); m_rush.nSkillID = nSkillID;
    //                 AddRushElem(初速 = |等级数据 lt| / ((tTotalDelay-150)/30-1))
    //     0x92445b  if ( nSkillID == 4311003 && nCount > 0 )   <- 同款
    //                 (4311003 在反编译里显示为 &loc_41C7D6+5，值就是 4311003)
    //                 BeRushValid + 按 1-10 / 11-20 选 ACTIONDATA 的"滚"加减速
    //   本表这两项 = v83 的原生同款位移：命中后 HitMobInRect 判定 + sub_9535C1
    //   速度曲线 + SetMovePathAttribute(9) + 1770ms 状态锁（就是原生 Hero Rush
    //   走的那一段）。动作本体仍是各自的动作码（血雨腥风 166 / 双刀风暴 164+165），
    //   位移由这里给 ---- "打远怪时人要冲过去" 就是这个。
    //   注：4311003 曾在 2026-09-29 的 rushmove 崩溃修复里被一并删掉（那次真凶是
    //   "先装 cave 后读立即数 → 野跳转目标"，与本表项无关），此处按 v95 证据补回。
    //   若某一条表现不对，把它的 nParam0 改成 0 即可单独关掉（不动别的技能）。
    {  4331000, 1, 0 },   // 暗影双刀 血雨腥风 BLOODY_STORM（命中前冲）
    {  4311003, 1, 0 },   // 暗影双刀 双刀风暴 SLASH_STORM（命中前冲）
    // * [2026-10-09] 终极斩 4341002 的"释放"位移。
    //   它和平常的技能不同: 它的释放不是走 DoActiveSkill，而是插件在松手钩子里
    //   补调 CUserLocal::TryDoingPreparedSkill(0x96CF1D) -> 本函数(0x950921)，
    //   也就是说它同样会经过这一处比较链，所以在这里加表项就生效。
    //   位移仍然受原生"命中数 > 0"约束（0x952E2C cmp/jle）: 打空不冲、打中才冲。
    //   手感不对就把 nParam0 改 0 单独关掉这一条。
    {  4341002, 1, 0 },   // 暗影双刀 终极斩 FINAL_CUT（释放命中前冲）
};

static const int kRushMoveCount =
    (int)(sizeof(kRushMoveTable) / sizeof(kRushMoveTable[0]));

// 以下地址在特征码命中后填入，cave 只按表返回跳转目标
static DWORD g_rmHit  = 0;   // 原生 jz 目标 = 前冲位移分支
static DWORD g_rmSkip = 0;   // 原生 jnz 目标 = 跳过
static DWORD g_rmTgt  = 0;

extern "C" DWORD __cdecl SkillGate_RM_Target(int nSkillId) {
    const SkillGateEntry* e = SkillGate_FindEntry(kRushMoveTable, kRushMoveCount, nSkillId);
    return (e && e->nParam0) ? g_rmHit : g_rmSkip;
}

__declspec(naked) void SkillGate_RushMove_cave() {
    __asm {
        pushad
        push    dword ptr [ebp-10h]
        call    SkillGate_RM_Target
        add     esp, 4
        mov     dword ptr [g_rmTgt], eax
        popad
        jmp     dword ptr [g_rmTgt]
    }
}

void AttachSkillGateRushMove() {
    // 31 字节比较链，特征码取前两个 cmp 的头
    static const unsigned char kOrig[31] = {
        0x81, 0x7D, 0xF0, 0xEE, 0x1A, 0x11, 0x00,   // cmp [ebp-10h], 1121006
        0x74, 0x16,                                  // jz  -> hit
        0x81, 0x7D, 0xF0, 0x8F, 0xA1, 0x12, 0x00,   // cmp [ebp-10h], 1221007
        0x74, 0x0D,                                  // jz  -> hit
        0x81, 0x7D, 0xF0, 0x2B, 0x28, 0x14, 0x00,   // cmp [ebp-10h], 1321003
        0x0F, 0x85, 0xF4, 0x00, 0x00, 0x00,         // jnz -> skip
    };
    unsigned char* p = (unsigned char*)SkillGate_Find("rushmove",
        "81 7D F0 EE 1A 11 00 74 16 81 7D F0 8F A1 12 00");
    if (!p) return;
    // ★ 跳转目标必须在装 cave 之前算: CodeCave 会把这 31 字节整体刷成 NOP,
    //   之后读立即数只会得到 0x90909090 -> 野地址(曾让所有近战崩到 0x9125BEBC)
    // 第一条 jz 在 +7，rel8 在 +8，跳回基址 = +9
    const DWORD dwHit = (DWORD)(uintptr_t)p + 9 + (char)p[8];
    // jnz 在 +0x19，rel32 在 +0x1B，跳回基址 = +0x1F
    const DWORD dwSkip = (DWORD)(uintptr_t)p + 0x1F + *(int*)(p + 0x1B);
    if (!SkillGate_CheckTarget("rushmove.hit", dwHit)) return;
    if (!SkillGate_CheckTarget("rushmove.skip", dwSkip)) return;
    if (!SkillGate_CaveAt("rushmove", p, kOrig, sizeof(kOrig), &SkillGate_RushMove_cave)) {
        return;
    }
    g_rmHit  = dwHit;
    g_rmSkip = dwSkip;
    LOG_INFO("[SkillGate] rushmove: table %d entries, hit=%08X skip=%08X",
             kRushMoveCount, g_rmHit, g_rmSkip);
}
