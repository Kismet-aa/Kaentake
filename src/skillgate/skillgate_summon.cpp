#include "pch.h"

#include "hook.h"

#include "skillgate.h"

// ============================================================
// 表 kSummonDropTable —— 召唤类技能落点距离白名单
//
// 【这张表改的是哪一处的白名单】
//   函数   : CUserLocal::DoActiveSkill_Summon @0x96B140
//             = v83 的"召唤类技能处理器" (发包 opcode 91), 由
//               DoActiveSkill 主分发 jumptable 进入。
//   替换点 :
//     (1) 0x96B1EA 落点门禁 (39 字节): 原生只认 3111002 / 3211002 /
//         13111004 / sub_766612() 命中的两项; 不在表内 -> jz 0x96B303
//         直接发包, 落点 x 就是玩家当前 x (不偏移)。
//     (2) 0x96B211 落点距离 (28 字节): 原生二选一 —— 45px 或 200px,
//         再乘朝向 (左 -1 / 右 +1)。表内 nParam0 就是距离, 支持负值
//         (= 身后)。
//
//   表项语义:
//     nParam0 = 落点距离 (像素, 乘朝向; 负数 = 身后)
//     nParam1 = 未用 (0)
//   默认 200px (与原生"不在表内"时的行为一致)。
//
// 【它不影响"能不能发包"】
//   与 BoundJump 不同: 召唤处理器的门禁只决定"要不要算落点", 不在表内
//   照样发包。所以这张表属于【形态】类白名单 —— 不加不会放不出, 只会
//   让分身落在脚下而不是身后 50px。
//
// 【它不是下面这些白名单】
//   - 不是 BoundJump 的 ID 门禁 -> skillgate_boundjump.cpp
//   - 不是输入层职业映射表       -> skillgate_doublejump.cpp
//   - 不是多目标白名单           -> sub_766722 (待补)
// ============================================================

static const SkillGateEntry kSummonDropTable[] = {
    {  3111002,  45, 0 },   // 原生 45px
    {  3211002,  45, 0 },   // 原生 45px
    { 13111004,  45, 0 },   // 原生 45px
    {  5211001,  45, 0 },   // 原生 45px (sub_766612 判定项)
    {  5220002,  45, 0 },   // 原生 45px (sub_766612 判定项)
    {  4341006, -50, 0 },   // 暗影双刀 分身: 身后 50px (95 的 nDistance=-50)
};

static const int kSummonDropCount =
    (int)(sizeof(kSummonDropTable) / sizeof(kSummonDropTable[0]));

static DWORD g_smGateCalc = 0;   // 0x96B211 计算落点
static DWORD g_smGateBack = 0;   // 0x96B303 直接发包 (原生未命中)
static DWORD g_smTgtGate  = 0;
static DWORD g_smDistBack = 0;   // 0x96B22D
static DWORD g_smTgtDist  = 0;

extern "C" DWORD __cdecl SkillGate_SM_GateTarget(int nSkillId) {
    return SkillGate_FindEntry(kSummonDropTable, kSummonDropCount, nSkillId)
               ? g_smGateCalc : g_smGateBack;
}

extern "C" int __cdecl SkillGate_SM_Distance(int nSkillId) {
    const SkillGateEntry* e =
        SkillGate_FindEntry(kSummonDropTable, kSummonDropCount, nSkillId);
    return e ? e->nParam0 : 200;   // 默认与原生一致
}

// (1) 落点门禁 @0x96B1EA, 39 字节
//     入口 eax = 技能 ID (由前一条 mov eax,[ebx] 设好), ecx = 玩家 x
__declspec(naked) void SkillGate_SummonGate_cave() {
    __asm {
        mov     [ebp-28h], ecx                  // 重放被覆盖的原生写入
        pushad
        push    eax
        call    SkillGate_SM_GateTarget
        add     esp, 4
        mov     dword ptr [g_smTgtGate], eax
        popad
        jmp     dword ptr [g_smTgtGate]
    }
}

// (2) 落点距离 @0x96B211, 28 字节
//     原生: eax = (sub_766612(id) ? 45 : 200); 这里改成按表取 (可为负)
__declspec(naked) void SkillGate_SummonDist_cave() {
    __asm {
        pushad
        push    dword ptr [ebx]                 // ebx = SKILLENTRY*, 首字段 = 技能 ID
        call    SkillGate_SM_Distance
        add     esp, 4
        mov     dword ptr [g_smTgtDist], eax
        popad
        mov     eax, dword ptr [g_smTgtDist]
        jmp     dword ptr [g_smDistBack]
    }
}

void AttachSkillGateSummon() {
    // (1) 门禁: cmp 3111002 / 3211002 / 13111004 + call sub_766612 + jz
    //     call 与 jz 的 rel32 随 build 变化, 校验前从实际字节回填
    static const unsigned char kGateTmpl[39] = {
        0x3D, 0x5A, 0x78, 0x2F, 0x00,                      // cmp eax, 3111002
        0x89, 0x4D, 0xD8,                                  // mov [ebp-28h], ecx
        0x74, 0x1D,                                        // jz +29
        0x3D, 0xFA, 0xFE, 0x30, 0x00,                      // cmp eax, 3211002
        0x74, 0x16,                                        // jz +22
        0x3D, 0xDC, 0x0E, 0xC8, 0x00,                      // cmp eax, 13111004
        0x74, 0x0F,                                        // jz +15
        0x50,                                              // push eax
        0xE8, 0x00, 0x00, 0x00, 0x00,                      // call sub_766612 (rel32 回填)
        0x85, 0xC0,                                        // test eax, eax
        0x59,                                              // pop ecx
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00,                // jz 直接发包 (rel32 回填)
    };
    unsigned char* p = (unsigned char*)SkillGate_Find("summon.gate",
        "3D 5A 78 2F 00 89 4D D8 74 1D 3D FA FE 30 00 74 16 3D DC 0E C8 00 "
        "74 0F 50 E8 ?? ?? ?? ?? 85 C0 59 0F 84");
    if (p) {
        unsigned char orig[sizeof(kGateTmpl)];
        memcpy(orig, kGateTmpl, sizeof(orig));
        memcpy(orig + 25, p + 25, 4);   // call rel32
        memcpy(orig + 35, p + 35, 4);   // jz rel32
        // ★ 目标必须在装 cave 之前算(CaveAt 会把这 39 字节刷成 NOP)
        const DWORD dwCalc = (DWORD)(uintptr_t)(p + sizeof(orig));
        const DWORD dwBack = (DWORD)(uintptr_t)(p + 39) + *(int*)(orig + 35);
        if (SkillGate_CheckTarget("summon.gate.back", dwBack) &&
            SkillGate_CaveAt("summon.gate", p, orig, sizeof(orig),
                             &SkillGate_SummonGate_cave)) {
            g_smGateCalc = dwCalc;
            g_smGateBack = dwBack;
            LOG_INFO("[SkillGate] summon.gate: calc@0x%08X back@0x%08X (%d entries)",
                     g_smGateCalc, g_smGateBack, kSummonDropCount);
        }
    }

    // (2) 距离: push [ebx]; call; neg; sbb; mov edi,...; and; add; pop ecx
    static const unsigned char kDistTmpl[28] = {
        0xFF, 0x33,                                        // push dword ptr [ebx]
        0xE8, 0x00, 0x00, 0x00, 0x00,                      // call (rel32 回填)
        0xF7, 0xD8,                                        // neg eax
        0x1B, 0xC0,                                        // sbb eax, eax
        0x8B, 0x3D, 0xA0, 0xBF, 0xBE, 0x00,                // mov edi, ...
        0x25, 0x65, 0xFF, 0xFF, 0xFF,                      // and eax, 0FFFFFF65h
        0x05, 0xC8, 0x00, 0x00, 0x00,                      // add eax, 0C8h
        0x59,                                              // pop ecx
    };
    unsigned char* q = (unsigned char*)SkillGate_Find("summon.dist",
        "FF 33 E8 ?? ?? ?? ?? F7 D8 1B C0 8B 3D A0 BF BE 00 25 65 FF FF FF 05 C8 00 00 00 59");
    if (q) {
        unsigned char orig[sizeof(kDistTmpl)];
        memcpy(orig, kDistTmpl, sizeof(orig));
        memcpy(orig + 3, q + 3, 4);     // call rel32
        if (SkillGate_CaveAt("summon.dist", q, orig, sizeof(orig),
                             &SkillGate_SummonDist_cave)) {
            g_smDistBack = (DWORD)(uintptr_t)(q + sizeof(orig));
            LOG_INFO("[SkillGate] summon.dist: back@0x%08X", g_smDistBack);
        }
    }
}
