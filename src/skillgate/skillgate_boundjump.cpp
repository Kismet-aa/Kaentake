#include "pch.h"

#include "hook.h"

#include "skillgate.h"

// ============================================================
// 表 kBoundJumpTable —— 二段跳类技能白名单
//
// 【这张表改的是哪一处的白名单】
//   函数   : CUserLocal::DoActiveSkill_BoundJump @0x96BE38
//             = v83 的"二段跳类技能处理器", 由 DoActiveSkill 主分发
//               jumptable 进入。
//   替换点 : 这个函数【内部】的三处硬编码技能 ID 比较
//     (1) 0x96BEF8 入口门禁: ID 不在表内 -> 直接 return 0, 技能放不出来
//     (2) 0x96BFCA 位移系数: 表内 nParam0 决定位移取 nSLV 还是 2*nSLV
//     (3) 0x96C056 特效 UOL: 表内 nParam1 决定是否追加 BasicEff.img/Flying
//
//   表项语义:
//     nParam0 = 位移系数  1 = nSLV (同 4111006), 2 = 2*nSLV (同 11101005)
//     nParam1 = 特效开关  1 = 追加 BasicEff.img/Flying (飞侠二段跳翅膀)
//
// 【它不是下面这些白名单, 别混淆】
//   - 不是跳跃键/输入层白名单 -> skillgate_doublejump.cpp 的职业映射表
//   - 不是宏/按键面板白名单   -> is_able_to_map_macrosys_skill @0x4FB292,
//       那是一张【禁止】表 (4111006 在其中, 4321003 不在 -> 天然可映射)
//   - 不是前冲位移白名单      -> dualblade.cpp PATCH RM (1121006/1221007/1321003)
//   - 不是技能分类分发白名单  -> RegisterDualBladeSkillDispatch
//
// 【4321003 双刀二段跳为什么 nParam1 = 0】
//   BasicEff.img/Flying 是飞侠二段跳的翅膀, 双刀复用它正是"动画特效看着
//   像飞侠二段跳"的根因。置 0 后 4321003 完全交给 ShowSkillEffect 按技能
//   WZ 自己的 effect / action 播放 —— 插件只负责让它正常释放, 特效动画由
//   技能自己的节点决定。
//
// 【触发链 (IDA 实证)】
//   CUserLocal::UseFuncKeyMapped @0x94F2F0 对功能键映射表里 type==1 的槽位
//   直接 DoActiveSkill(映射的技能 ID), 即"把二段跳映射到跳跃键"是 v83 原生
//   能力, 不需要额外 patch。
// ============================================================

static const SkillGateEntry kBoundJumpTable[] = {
    {  4111006, 1, 1 },   // 飞侠 二段跳 (原生)
    { 11101005, 2, 0 },   // 原生, SoulRush
    { 14101004, 1, 0 },   // 原生, Flying1
    {  4321003, 1, 0 },   // 暗影双刀 二段跳: 位移同 4111006, 特效走 WZ 自带
};

static const int kBoundJumpCount =
    (int)(sizeof(kBoundJumpTable) / sizeof(kBoundJumpTable[0]));

// 以下地址在特征码命中后填入, cave 只按表返回跳转目标
static DWORD g_bjGateBack  = 0;   // 0x96BF04 原生 cmp eax, 11101005
static DWORD g_bjGateAllow = 0;   // 0x96BF52 绳索/梯子/坠落检查后放行
static DWORD g_bjEffBack   = 0;   // 0x96C062 原生特效比较链
static DWORD g_bjEffFly    = 0;   // 0x96C0D4 BasicEff.img/Flying
static DWORD g_bjScale1    = 0;   // 0x96BFE9 位移 = nSLV
static DWORD g_bjScale2    = 0;   // 0x96BFE2 位移 = 2*nSLV
static DWORD g_bjTgtGate   = 0;
static DWORD g_bjTgtEff    = 0;
static DWORD g_bjTgtScale  = 0;

extern "C" DWORD __cdecl SkillGate_BJ_GateTarget(int nSkillId) {
    return SkillGate_FindEntry(kBoundJumpTable, kBoundJumpCount, nSkillId)
               ? g_bjGateAllow : g_bjGateBack;
}
extern "C" DWORD __cdecl SkillGate_BJ_EffectTarget(int nSkillId) {
    const SkillGateEntry* e = SkillGate_FindEntry(kBoundJumpTable, kBoundJumpCount, nSkillId);
    return (e && e->nParam1) ? g_bjEffFly : g_bjEffBack;
}
extern "C" DWORD __cdecl SkillGate_BJ_ScaleTarget(int nSkillId) {
    const SkillGateEntry* e = SkillGate_FindEntry(kBoundJumpTable, kBoundJumpCount, nSkillId);
    return (e && e->nParam0 == 2) ? g_bjScale2 : g_bjScale1;
}

// (1) 入口门禁: var_10 = skillId, 按表决定放行还是回原生比较链
__declspec(naked) void SkillGate_BoundJumpGate_cave() {
    __asm {
        pushad
        push    eax
        call    SkillGate_BJ_GateTarget
        add     esp, 4
        mov     dword ptr [g_bjTgtGate], eax
        popad
        mov     [ebp-10h], eax
        jmp     dword ptr [g_bjTgtGate]
    }
}

// (2) 位移系数: 保留原生写标记, 按表选 nSLV / 2*nSLV
__declspec(naked) void SkillGate_BoundJumpScale_cave() {
    __asm {
        mov     dword ptr [edi+2B58h], 1
        pushad
        push    dword ptr [ebp-10h]
        call    SkillGate_BJ_ScaleTarget
        add     esp, 4
        mov     dword ptr [g_bjTgtScale], eax
        popad
        jmp     dword ptr [g_bjTgtScale]
    }
}

// (3) 特效 UOL: 按表决定走 BasicEff.img/Flying 还是原生比较链
__declspec(naked) void SkillGate_BoundJumpEffect_cave() {
    __asm {
        mov     dword ptr [ebp-4], 1
        pushad
        push    dword ptr [ebp-10h]
        call    SkillGate_BJ_EffectTarget
        add     esp, 4
        mov     dword ptr [g_bjTgtEff], eax
        popad
        jmp     dword ptr [g_bjTgtEff]
    }
}

void AttachSkillGateBoundJump() {
    // (1) 入口门禁 @0x96BEF8, 12 字节
    static const unsigned char kGateOrig[12] = {
        0xBB, 0x9E, 0xBA, 0x3E, 0x00,   // mov ebx, 4111006
        0x3B, 0xC3,                      // cmp eax, ebx
        0x89, 0x45, 0xF0,                // mov [ebp-10h], eax
        0x74, 0x4E,                      // jz loc_96BF52
    };
    unsigned char* p = (unsigned char*)SkillGate_Find("boundjump.gate",
        "BB 9E BA 3E 00 3B C3 89 45 F0 74 4E");
    if (p) {
        // ★ 目标必须在装 cave 之前算(CaveAt 会把这 12 字节刷成 NOP)
        const DWORD dwBack  = (DWORD)(uintptr_t)(p + sizeof(kGateOrig));
        const DWORD dwAllow = (DWORD)(uintptr_t)p + sizeof(kGateOrig) + (char)p[11];
        if (SkillGate_CheckTarget("boundjump.gate.allow", dwAllow) &&
            SkillGate_CaveAt("boundjump.gate", p, kGateOrig, sizeof(kGateOrig),
                             &SkillGate_BoundJumpGate_cave)) {
            g_bjGateBack  = dwBack;
            g_bjGateAllow = dwAllow;
            LOG_INFO("[SkillGate] boundjump.gate: table %d entries, "
                     "allow=0x%08X back=0x%08X", kBoundJumpCount, dwAllow, dwBack);
        }
    }

    // (2) 位移系数 @0x96BFCA, 24 字节
    static const unsigned char kScaleOrig[24] = {
        0x39, 0x5D, 0xF0,                            // cmp [ebp-10h], ebx
        0xC7, 0x87, 0x58, 0x2B, 0x00, 0x00,
        0x01, 0x00, 0x00, 0x00,                      // mov dword [edi+2B58h], 1
        0x74, 0x10,                                  // jz loc_96BFE9
        0x81, 0x7D, 0xF0, 0x0C, 0x2A, 0xD7, 0x00,    // cmp [ebp-10h], 14101004
        0x74, 0x07,                                  // jz loc_96BFE9
    };
    unsigned char* q = (unsigned char*)SkillGate_Find("boundjump.scale",
        "39 5D F0 C7 87 58 2B 00 00 01 00 00 00 74 10 81 7D F0 0C 2A D7 00 74 07");
    if (q) {
        // ★ 同上: 先算目标(CaveAt 会把这 24 字节刷成 NOP)
        const DWORD dwScale1 = (DWORD)(uintptr_t)q + 15 + (char)q[14];    // 第一条 jz 目标
        const DWORD dwScale2 = (DWORD)(uintptr_t)q + sizeof(kScaleOrig);  // 顺序路径 2*nSLV
        if (SkillGate_CheckTarget("boundjump.scale1", dwScale1) &&
            SkillGate_CaveAt("boundjump.scale", q, kScaleOrig, sizeof(kScaleOrig),
                             &SkillGate_BoundJumpScale_cave)) {
            g_bjScale1 = dwScale1;
            g_bjScale2 = dwScale2;
        }
    }

    // (3) 特效 UOL @0x96C056, 12 字节
    static const unsigned char kEffOrig[12] = {
        0x39, 0x5D, 0xF0,                            // cmp [ebp-10h], ebx
        0xC7, 0x45, 0xFC, 0x01, 0x00, 0x00, 0x00,   // mov dword [ebp-4], 1
        0x74, 0x72,                                  // jz loc_96C0D4
    };
    unsigned char* r = (unsigned char*)SkillGate_Find("boundjump.effect",
        "39 5D F0 C7 45 FC 01 00 00 00 74 72");
    if (r) {
        // ★ 同上: 先算目标(CaveAt 会把这 12 字节刷成 NOP)
        const DWORD dwEffBack = (DWORD)(uintptr_t)r + sizeof(kEffOrig);
        const DWORD dwEffFly  = (DWORD)(uintptr_t)r + sizeof(kEffOrig) + (char)r[11];
        if (SkillGate_CheckTarget("boundjump.eff.fly", dwEffFly) &&
            SkillGate_CaveAt("boundjump.effect", r, kEffOrig, sizeof(kEffOrig),
                             &SkillGate_BoundJumpEffect_cave)) {
            g_bjEffBack = dwEffBack;
            g_bjEffFly  = dwEffFly;
        }
    }
}
