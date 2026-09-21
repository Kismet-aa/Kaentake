#include "pch.h"

#include "hook.h"

#include "skillgate.h"

// ============================================================
// 表 kPrepareGateTable —— 蓄力(Prepare)入口放行白名单
//
// 【这张表改的是哪一处的白名单】
//   函数   : CUserLocal::DoActiveSkill_Prepare @0x96A86E
//             = v83 的"蓄力技能处理器"，由 DoActiveSkill 主分发 jumptable
//               进入（4341002 终极斩 / 4341003 怪物炸弹 走的就是它）。
//   替换点 : 0x96AB30 的 jge（6 字节）——蓄力入口的魔法动作校验闸门
//     96AB0A  push [esi+4ECh]      ; 主手武器 itemid
//     96AB10  call get_weapon_type  ; edi = 武器 type（双刀主手短剑 = 33）
//     96AB20  push [esi+4F8h]      ; nAttackActionType
//     96AB26  call get_random_magic_attack_action(nAttackActionType, nWT, pSkill, nSLV, 0)
//     96AB2E  test eax, eax
//     96AB30  jge  loc_96AE6D      ; >=0 才进入蓄力(LABEL_94)
//     96AB36  ... -> 0x96AEAE xor eax,eax / return 0
//
//   v83 原生 Prepare 技能全是魔法系(1121001/1221001/1321001)与弓弩系
//   (3221001/3121004)，双刀这两个技能走这条路必然返回 -1（没有魔法攻击
//   动作）-> 直接 return 0：**连蓄力都进不去，按下去完全无反应**。
//
//   表项语义:
//     nParam0 = 1 = 魔法动作校验失败(-1)时仍放行进蓄力
//
// 【它不是下面这些白名单, 别混淆】
//   - 不是蓄满后释放分派白名单 -> RegisterPrepareRelease (SkillDispatchFix)
//       那张表管"蓄满之后交给哪个处理器"，本表管"能不能开始蓄"，两层独立
//   - 不是技能分类分发白名单   -> RegisterDualBladeSkillDispatch (kDispPrepare)
//   - 不是武器校验白名单       -> dualblade.cpp PATCH A/B
//
// 【为什么必须 pushad/popad】
//   cave 内要调 C 查表函数，call 会破坏 eax/ecx/edx。原生 jge 之后的代码
//   仍可能读 eax，故整体保护后再从全局取跳转目标。
// ============================================================

static const SkillGateEntry kPrepareGateTable[] = {
    {  4341002, 1, 0 },   // 暗影双刀 终极斩 FINAL_CUT
    {  4341003, 1, 0 },   // 暗影双刀 怪物炸弹 MONSTER_BOMB
};

static const int kPrepareGateCount =
    (int)(sizeof(kPrepareGateTable) / sizeof(kPrepareGateTable[0]));

// 以下地址在特征码命中后填入，cave 只按表返回跳转目标
static DWORD g_pgPass = 0;   // 原生 jge 目标 = LABEL_94，进入蓄力
static DWORD g_pgBack = 0;   // 原生 jge 落空点 = 继续原生失败路径
static DWORD g_pgTgt  = 0;

// nSkillId 由 cave 从 SKILLENTRY+0 取出后传入
extern "C" DWORD __cdecl SkillGate_PG_Target(int nSkillId) {
    const SkillGateEntry* e =
        SkillGate_FindEntry(kPrepareGateTable, kPrepareGateCount, nSkillId);
    return (e && e->nParam0) ? g_pgPass : g_pgBack;
}

// 入口: eax = get_random_magic_attack_action 返回值, [ebp+8] = SKILLENTRY*
__declspec(naked) void SkillGate_PrepareGate_cave() {
    __asm {
        test eax, eax
        jl   short chk          // <0: 原生会放弃，查表决定是否放行
        jmp  dword ptr [g_pgPass]
    chk:
        pushad
        mov  ecx, dword ptr [ebp+8]     // arg_0 = SKILLENTRY*
        test ecx, ecx
        jz   short nodb
        push dword ptr [ecx]            // SKILLENTRY.nSkillID (+0x00)
        call SkillGate_PG_Target
        add  esp, 4
        mov  dword ptr [g_pgTgt], eax
        popad
        jmp  dword ptr [g_pgTgt]
    nodb:
        popad
        jmp  dword ptr [g_pgBack]
    }
}

void AttachSkillGatePrepareGate() {
    // 特征码：push 0 / push [ebp+0Ch] / mov edi,eax / push [ebp+08h] /
    //         push edi / push [esi+4F8h]  （紧接着是 call get_random_magic_attack_action）
    static const char* kPattern =
        "6A 00 FF 75 0C 8B F8 FF 75 08 57 FF B6 F8 04 00 00";
    static const SkillGateByteCheck kChecks[] = {
        { 0x11, 0xE8 },     // call get_random_magic_attack_action
        { 0x16, 0x83 },     // add esp, 18h
        { 0x17, 0xC4 },
        { 0x18, 0x18 },
        { 0x19, 0x85 },     // test eax, eax
        { 0x1A, 0xC0 },
        { 0x1B, 0x0F },     // jge
        { 0x1C, 0x8D },
    };
    unsigned char* p = (unsigned char*)SkillGate_Find("preparegate", kPattern,
                                                      kChecks, 8);
    if (!p) return;
    unsigned char* pJge = p + 0x1B;
    // ★ 先取原字节再算目标: CaveAt 之后这 6 字节变成 NOP, 立即数会读成 0x90909090
    unsigned char orig[6];
    memcpy(orig, pJge, sizeof(orig));
    if (orig[0] != 0x0F || orig[1] != 0x8D) {   // 必须是 jge rel32
        LOG_WARN("[SkillGate] preparegate: unexpected bytes @0x%08X (want 0F 8D), skip",
                 (unsigned)(uintptr_t)pJge);
        return;
    }
    const DWORD dwPass = (DWORD)(uintptr_t)pJge + 6 + *(int*)(orig + 2);   // jge 目标
    const DWORD dwBack = (DWORD)(uintptr_t)pJge + 6;                       // jge 落空点
    if (!SkillGate_CheckTarget("preparegate.pass", dwPass)) return;
    if (!SkillGate_CaveAt("preparegate", pJge, orig, sizeof(orig),
                          &SkillGate_PrepareGate_cave)) {
        return;
    }
    g_pgPass = dwPass;
    g_pgBack = dwBack;
    LOG_INFO("[SkillGate] preparegate: table %d entries, pass=%08X back=%08X",
             kPrepareGateCount, g_pgPass, g_pgBack);
}
