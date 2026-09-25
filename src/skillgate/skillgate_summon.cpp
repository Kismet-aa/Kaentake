#include "pch.h"

#include "hook.h"

#include "skillgate.h"

// ============================================================
// 表 kSummonDropTable —— 召唤类技能落点距离白名单
//
// 【这张表改的是哪一处的白名单】
//   函数   : CUserLocal::DoActiveSkill_Summon (v83 exe 里 0x96B140, 特征码定位)
//             = v83 的"召唤类技能处理器" (发包 opcode 91), 由
//               DoActiveSkill 主分发 jumptable 进入。
//   替换点 :
//     (1) 门禁: 原生把"要算落点"的技能硬编码成
//             3111002 / 3211002 / 13111004(0xC80EDC) / sub_766612() 命中的两项,
//             其余直接 jz 到 0x96B303 发包(落点 = 玩家当前位置, 不偏移)。
//         ★ [2026-09-23 改法] 这里**不再**整段 39 字节装 cave(那次 39 字节全量
//           比对失败被 skip, 4341006 因此拿不到落点), 改成只把 `call sub_766612`
//           的 rel32 换向到 SkillGate_SM_IsExtraDropSkill —— 5 字节, 可靠得多,
//           而且被替换的原函数本来就只是 "id ∈ {5211001, 5220002}" 的纯判定
//           (IDA 反编译: return a1 == &loc_4F8376+3 || a1 == &off_4FA6A2;)。
//     (2) 落点距离: 原生二选一 —— 45px 或 200px, 再乘朝向 (左 -1 / 右 +1)。
//         表内 nParam0 就是距离, 支持负值 (= 身后)。
//
//   表项语义:
//     nParam0 = 落点距离 (像素, 乘朝向; 负数 = 身后)
//     nParam1 = 未用 (0)
//   默认 200px (与原生"不在表内"时的行为一致)。
//
// 【4341006 为什么两项都要】(95 语义)
//   95 的傀儡召唤是"把镜像分身克隆体分离出来做成傀儡", 落点在身后 50px
//   (v95: nDistance = -50)。95 客户端里 4341006 与 3111002/3211002 同类
//   (get_summon_idx_from_skill_id 显式 return 1), 而 v83 客户端三处名单里都没有它
//   —— 名单扩表见 skillgate_puppet.cpp。
//
// 【它不影响"能不能发包"】
//   与 BoundJump 不同: 召唤处理器的门禁只决定"要不要算落点", 不在表内
//   照样发包。所以这张表属于【形态】类白名单 —— 不加不会放不出, 只会
//   让分身落在脚下而不是身后 50px。
//
// 【它不是下面这些白名单】
//   - 不是 BoundJump 的 ID 门禁 -> skillgate_boundjump.cpp
//   - 不是输入层职业映射表       -> skillgate_doublejump.cpp
//   - 不是傀儡/召唤 "名单"       -> skillgate_puppet.cpp (槽位->技能id / 追怪 / 形态)
//   - 不是多目标白名单           -> sub_766722 (待补)
// ============================================================

// [2026-09-23] 4341006 keeps a POSITIVE drop distance on purpose.
//   v95 uses nDistance = -50 (50px behind the caster), but v83's DoActiveSkill_Summon
//   only falls back to "walk towards the caster in 15px steps" when the first probe
//   finds no foothold -- and CWvsPhysicalSpace2D::GetFootholdUnderneath dereferences a
//   null spatial table when the probe lands outside the loaded foothold set. That is a
//   hard AV (GetCrossCandidate -> sub_50892D: cmp [eax+4],0 with eax=0), so a negative
//   offset for a puppet-type summon is not survivable here. 45px matches the native
//   puppet summons and stays inside the safe path.
static const SkillGateEntry kSummonDropTable[] = {
    {  3111002,  45, 0 },   // 原生 45px
    {  3211002,  45, 0 },   // 原生 45px
    { 13111004,  45, 0 },   // 原生 45px
    {  5211001,  45, 0 },   // 原生 45px (sub_766612 判定项)
    {  5220002,  45, 0 },   // 原生 45px (sub_766612 判定项)
    {  4341006,  45, 0 },   // 暗影双刀 傀儡召唤: 取正值 (95 原本为身后的 -50, 见上方说明)
};

static const int kSummonDropCount =
    (int)(sizeof(kSummonDropTable) / sizeof(kSummonDropTable[0]));

static DWORD g_smDistBack = 0;   // 0x96B22D
static DWORD g_smTgtDist  = 0;
static DWORD g_smDistEdiAddr = 0;   // original: mov edi, ds:[imm32]

// ---------------------------------------------------------------------------
// (1) 接替原生 sub_766612 的判定
//     原生实现: return a1 == &loc_4F8376+3 || a1 == &off_4FA6A2;
//               (= 技能 id 是否为 5211001 / 5220002)
//     调用点: push eax; call sub_766612; test eax,eax; pop ecx; jz 直接发包
//     => 我们只是把 4341006 也加进来 (95 里它本来就该算落点)。
// ---------------------------------------------------------------------------
extern "C" int __cdecl SkillGate_SM_IsExtraDropSkill(int nSkillId) {
    return (nSkillId == 5211001 || nSkillId == 5220002 || nSkillId == 4341006) ? 1 : 0;
}

// ---------------------------------------------------------------------------
// (2) 落点距离: 按表取 (可为负), 原生是 "sub_766612 ? 45 : 200"
// ---------------------------------------------------------------------------
extern "C" int __cdecl SkillGate_SM_Distance(int nSkillId) {
    const SkillGateEntry* e =
        SkillGate_FindEntry(kSummonDropTable, kSummonDropCount, nSkillId);
    return e ? e->nParam0 : 200;   // 默认与原生一致
}

__declspec(naked) void SkillGate_SummonDist_cave() {
    __asm {
        pushad
        push    dword ptr [ebx]                 // ebx = SKILLENTRY*, 首字段 = 技能 ID
        call    SkillGate_SM_Distance
        add     esp, 4
        mov     dword ptr [g_smTgtDist], eax
        popad
        mov     edi, dword ptr [g_smDistEdiAddr]   // replay native: mov edi, ds:[0BEBFA0h]
        pop     ecx                                // replay native: pop ecx (stack balance)
        mov     eax, dword ptr [g_smTgtDist]
        jmp     dword ptr [g_smDistBack]
    }
}

static constexpr bool kEnableDropGateRetarget = false;   // [2026-09-23] 退掉 D: 让 4341006 进落点计算会把 v83 残缺的 foothold 路径踩崩

void AttachSkillGateSummon() {
    // [2026-09-23] DISABLED as a whole -- both halves below are net-negative on v83.
    //
    //   1) the gate retarget pushed 4341006 into the "compute a drop position" branch.
    //   2) the distance cave replaced the native "45 : 200" choice with a table, and that
    //      table also gave the *native* puppets 45px, silently changing their behaviour.
    //
    //   Why 45px is fatal here: DoActiveSkill_Summon probes CWvsPhysicalSpace2D for a
    //   foothold at the drop x and, when it finds none, walks back towards the caster in
    //   15px steps. 45px is close enough to sit outside the loaded foothold strip, so the
    //   probe enters the fallback walk and CWvsPhysicalSpace2D::GetFootholdUnderneath ends
    //   up dereferencing a null spatial table (GetCrossCandidate -> sub_50892D:
    //   "cmp [eax+4],0" with eax = 0) -- a hard AV in the middle of casting.
    //
    //   The native behaviour for a summon the gate does not recognise is to keep the
    //   caster's own position (no offset), which is exactly what we want for the puppet
    //   until the drop-position path is proven safe.  So: leave both patches off.
    if (!kEnableDropGateRetarget) {
        LOG_INFO("%s", "[SkillGate] summon.gate/dist: disabled (native drop position kept)");
        return;
    }
    // (1) 门禁换向: 只改 `call sub_766612` 的 rel32 (5 字节)
    //     特征码 = 门禁整段前 24 字节 (末字节是 call 的 E8), 后面 5 字节是
    //     test eax,eax / pop ecx / jz 的开头, 用来确认没撞到别处。
    static const SkillGateByteCheck kGateChecks[] = {
        { 25, 0xE8 },   // call
        { 30, 0x85 }, { 31, 0xC0 },   // test eax, eax
        { 32, 0x59 },                 // pop  ecx
        { 33, 0x0F }, { 34, 0x84 },   // jz   rel32 (直接发包)
    };
    unsigned char* p = (unsigned char*)SkillGate_Find("summon.gate",
        "3D 5A 78 2F 00 89 4D D8 74 1D 3D FA FE 30 00 74 16 3D DC 0E C8 00 74 0F 50 E8",
        kGateChecks, (int)(sizeof(kGateChecks) / sizeof(kGateChecks[0])));
    if (p) {
        unsigned char* pRel = p + 26;                       // call 的 rel32
        const int nNewRel = (int)((unsigned char*)&SkillGate_SM_IsExtraDropSkill - (pRel + 4));
        DWORD flOld = 0;
        if (VirtualProtect(pRel, 4, PAGE_EXECUTE_READWRITE, &flOld)) {
            *(int*)pRel = nNewRel;
            VirtualProtect(pRel, 4, flOld, &flOld);
            FlushInstructionCache(GetCurrentProcess(), pRel, 4);
            LOG_INFO("[SkillGate] summon.gate: call retargeted to our table (%d entries, "
                     "adds 4341006) @0x%08X", kSummonDropCount, (unsigned)(uintptr_t)p);
        } else {
            LOG_WARN("[SkillGate] summon.gate: VirtualProtect failed, err=%lu", GetLastError());
        }
    }

    // (2) 落点距离 @0x96B211, 28 字节
    //     原生: eax = (sub_766612(id) ? 45 : 200); 这里改成按表取 (可为负)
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
        g_smDistEdiAddr = *(DWORD*)(q + 13);   // read the imm32 BEFORE CaveAt NOPs the block
        if (SkillGate_CaveAt("summon.dist", q, orig, sizeof(orig),
                             &SkillGate_SummonDist_cave)) {
            g_smDistBack = (DWORD)(uintptr_t)(q + sizeof(orig));
            LOG_INFO("[SkillGate] summon.dist: back=0x%08X (%d entries)",
                     g_smDistBack, kSummonDropCount);
        }
    }
}
