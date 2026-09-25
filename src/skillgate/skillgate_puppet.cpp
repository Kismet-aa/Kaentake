#include "pch.h"

#include "hook.h"

#include "skillgate.h"
#include "dualblade_common.h"   // DualBlade_IsDualBladeJob (job 430-434)

extern "C" int IsRealDualBladeArmed(void);   // 三条件判定（dualblade.cpp）

// ============================================================
// 表 kPuppetListTable —— 傀儡/召唤技能名单  [2026-09-23]
//
// 【为什么会有这张表】
//   v83 客户端把"哪些技能算傀儡"硬编码在【三处互相独立】的地方(全部成对出现
//   3111002 / 3211002), 而 4341006(暗影双刀 傀儡召唤) 在三处里【全都没有】。
//   实测: 在实跑的 MapleStory.exe 里搜这三个技能号 ——
//       3111002 命中 5 处 / 3211002 命中 5 处 / 4341006 命中 0 处
//   => 客户端从来不认识 4341006 是傀儡, 于是服务端一 spawnSummon(4341006),
//      客户端就走"未知召唤"路径: 建出来的召唤物拿不到技能数据(艺术/等级全空),
//      随即在 ZAlloc 释放/读块头时崩:
//        [FATAL] VEH: ACCESS_VIOLATION addr=0x004031FE
//                ecx=0x00BF0B00(ZAllocAnonSelector) ebx=0x04F779C8(非本池块)
//        触发时刻 = 施放 4341006 的瞬间。
//
// 【95 是怎么做的(为什么它是"同一类技能")】
//   v95 = GMS_v95.0_U_DEVM(95idb), 用 IDA 反编译确证:
//     get_summon_idx_from_skill_id  @0x6ED570 : 4341006 与 33111003 并列, 显式 return 1
//                                              (= 与 3111002/3211002 同一个召唤索引)
//     get_summon_skill_id_from_idx  @0x6EE930 : 命中 4341006 (v83 对应函数没有)
//     DoActiveSkill_Summon          @0x93C0F0 : 命中 4341006
//     OnSummonedCreated             @0x90D590 : if (id==3111002||3211002||unk_C80EDC
//                                                     ||loc_423D0E) LetMobChasePuppet(1, ...)
//                                              ↑ 4341006 就写在这条名单里
//   => 95 里傀儡与原生傀儡【同类】; v83 只是缺这几项。
//
// 【434.img 的 summon 节点没有 summoned 动帧 ≠ 资源缺失】
//   95 的技能说明原文: "将镜像分身召唤的分身分离开来, 制作成傀儡" —— 傀儡本体来自
//   镜像分身层, summon 下只需要 effect/effect0/repeat。照搬 95 是对的。
//   (对照: 原生 3111002 的 summon 才有 summoned/stand 这类木桩动帧。)
//
// 【本模块改的三处(每处一张名单, 彼此独立, 与 summon 落点距离那张表无关)】
//   A 召唤槽位 -> 技能 id
//       sub_765D49(v83, 函数头特征码定位), 原逻辑:
//           job root 311 -> 3111002/3111005;  321 -> 3211002/3211005;
//           231 -> 2311006;  1311 -> C80EDC;  其余 return 0
//       ★ 暗影双刀(43x)没有任何分支 => 返回 0 => 召唤物拿不到技能 id。
//       修法: detour 转调原函数, 返回 0 且 idx==1 且当前是双刀 -> 返回 4341006。
//   B 召唤创建包: "让怪追傀儡" 名单
//       sub_95ADEC(v83) 在 ZAlloc(360) 建 CSummoned + Init 之后:
//           cmp [ebp-10h],3111002 / 3211002 / C80EDC  命中则 sub_679847(1, ...)
//       修法: 整段 27 字节装 cave, 名单换成 kPuppetListTable(含 4341006)。
//       = 95 OnSummonedCreated 那条名单。
//   C 召唤状态包: 形态/动作层名单
//       sub_7A64EB(v83) kind==2 时:
//           mov eax,[esi+0B4h]; cmp 3111002/3211002/C80EDC -> CSummoned::PrepareActionLayer
//       修法: 同样整段 27 字节装 cave, 名单换成 kPuppetListTable。
//
// 【它不是下面这些表, 别混淆】
//   - 不是召唤落点距离表   -> skillgate_summon.cpp (0x96B211 / kSummonDropTable)
//   - 不是召唤落点门禁     -> skillgate_summon.cpp (0x96B202 的 call sub_766612 已换向)
//   - 不是主分发 3111002/3211002 -> loc_9689DF 那条 -> 已由 SkillDispatchFix 接管
// ============================================================

static const SkillGateEntry kPuppetListTable[] = {
    {  3111002, 0, 0 },   // 原生: 木桩傀儡(job root 311)
    {  3211002, 0, 0 },   // 原生: 木桩傀儡(job root 321)
    { 0xC80EDC, 0, 0 },   // 原生: 13111004(豹子) 用的召唤模板对象
    {  4341006, 0, 0 },   // ★ 暗影双刀 傀儡召唤 (95: OnSummonedCreated 名单里的 loc_423D0E)
};

static const int kPuppetListCount =
    (int)(sizeof(kPuppetListTable) / sizeof(kPuppetListTable[0]));

// ---------------------------------------------------------------------------
// A. 召唤槽位 -> 技能 id  (sub_765D49, detour)
// ---------------------------------------------------------------------------
// int __cdecl f(int a1 /*CharacterData*/, int a2 /*槽位 idx 1/2*/)
typedef int (__cdecl* GetSummonSkillIdFromIdxFn)(void* pCharData, int nIdx);

static GetSummonSkillIdFromIdxFn s_fnSummonSlotToSkill = 0;

static int __cdecl GetSummonSkillIdFromIdx_Hook(void* pCharData, int nIdx) {
    if (!s_fnSummonSlotToSkill) return 0;
    const int r = s_fnSummonSlotToSkill(pCharData, nIdx);
    if (r != 0) return r;
    // 原表只有 311/321/231/1311 四个 job root; 95 的同名函数里 4341006 是 idx==1。
    // ★ [2026-09-24 收口] 原来只判 job(430..434)。按统一口径改成三条件：
    //   job ∈ 430..434 && 盾位 img 类别 = 134 && subJob == 1。
    if (nIdx == 1 && IsRealDualBladeArmed()) {
        LOG_ONCE_PER_ID(4341006, "[SkillGate] puppet.slot2skill: 4341006 supplied for dual blade (idx=1)");
        return 4341006;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// B. 召唤创建包: "让怪追傀儡" 名单 (sub_95ADEC @0x95AEB5, 27 字节 cave)
// ---------------------------------------------------------------------------
static DWORD g_ptChaseAllow = 0;   // 命中 -> 名单内分支 (0x95AED0)
static DWORD g_ptChaseDeny  = 0;   // 未命中 -> 原生 jnz 目标 (0x95AEEB)
static DWORD g_ptChaseTgt   = 0;

extern "C" DWORD __cdecl SkillGate_PT_ChaseTarget(int nSkillId) {
    return SkillGate_FindEntry(kPuppetListTable, kPuppetListCount, nSkillId)
               ? g_ptChaseAllow : g_ptChaseDeny;
}

__declspec(naked) void SkillGate_PT_Chase_cave() {
    __asm {
        pushad
        push    dword ptr [ebp-10h]          // var_10 = 召唤的技能 id
        call    SkillGate_PT_ChaseTarget
        add     esp, 4
        mov     dword ptr [g_ptChaseTgt], eax
        popad
        jmp     dword ptr [g_ptChaseTgt]
    }
}

// ---------------------------------------------------------------------------
// C. 召唤状态包: kind==2 时的形态/动作层名单 (sub_7A64EB @0x7A651B, 27 字节 cave)
// ---------------------------------------------------------------------------
static DWORD g_ptPrepAllow = 0;    // 命中 -> PrepareActionLayer 分支 (0x7A655D)
static DWORD g_ptPrepNext  = 0;    // 未命中 -> 落回原生下一条 (0x7A6536)
static DWORD g_ptPrepTgt   = 0;

extern "C" DWORD __cdecl SkillGate_PT_PrepareTarget(int nSkillId) {
    return SkillGate_FindEntry(kPuppetListTable, kPuppetListCount, nSkillId)
               ? g_ptPrepAllow : g_ptPrepNext;
}

__declspec(naked) void SkillGate_PT_Prepare_cave() {
    __asm {
        mov     eax, dword ptr [esi+0B4h]    // 重放被覆盖的原生读取 (esi = CSummoned*)
        pushad
        push    eax
        call    SkillGate_PT_PrepareTarget
        add     esp, 4
        mov     dword ptr [g_ptPrepTgt], eax
        popad
        jmp     dword ptr [g_ptPrepTgt]
    }
}

void AttachSkillGatePuppet() {
    // ---- A: sub_765D49 函数头 (detour, 不需要字节级 cave) ----
    {
        static const SkillGateByteCheck kChecks[] = {
            { 0, 0x53 },   // push ebx
            { 1, 0x56 },   // push esi
            { 2, 0x8B },   // mov esi, [esp+0Ch]
        };
        void* pFn = SkillGate_Find("puppet.slot2skill",
            "53 56 8B 74 24 0C 57 FF 76 3D 8D 7E 39 57 E8 ?? ?? ?? ?? 0F BF C0 68 37 01 00 00 "
            "50 E8 ?? ?? ?? ?? 8B 5C 24 24 83 C4 10",
            kChecks, (int)(sizeof(kChecks) / sizeof(kChecks[0])));
        if (pFn) {
            SkillGate_HookAt("puppet.slot2skill", pFn, (void**)&s_fnSummonSlotToSkill,
                             CastHook(&GetSummonSkillIdFromIdx_Hook));
        }
    }

    // ---- B: "让怪追傀儡" 名单 @0x95AEB5, 27 字节 ----
    static const unsigned char kChaseOrig[27] = {
        0x81, 0x7D, 0xF0, 0x5A, 0x78, 0x2F, 0x00,    // cmp [ebp-10h], 3111002
        0x74, 0x12,                                  // jz  +12h (名单内)
        0x81, 0x7D, 0xF0, 0xFA, 0xFE, 0x30, 0x00,    // cmp [ebp-10h], 3211002
        0x74, 0x09,                                  // jz  +09h
        0x81, 0x7D, 0xF0, 0xDC, 0x0E, 0xC8, 0x00,    // cmp [ebp-10h], 0C80EDCh
        0x75, 0x1B,                                  // jnz +1Bh (未命中: 不追)
    };
    unsigned char* q = (unsigned char*)SkillGate_Find("puppet.chase",
        "81 7D F0 5A 78 2F 00 74 12 81 7D F0 FA FE 30 00 74 09 81 7D F0 DC 0E C8 00 75 1B");
    if (q) {
        // ★ 目标必须在装 cave 之前算(CaveAt 会把这 27 字节刷成 NOP)
        const DWORD dwAllow = (DWORD)(uintptr_t)(q + sizeof(kChaseOrig));          // 0x95AED0
        const DWORD dwDeny  = dwAllow + (char)q[26];                               // 0x95AEEB
        if (SkillGate_CheckTarget("puppet.chase.deny", dwDeny) &&
            SkillGate_CaveAt("puppet.chase", q, kChaseOrig, sizeof(kChaseOrig),
                             &SkillGate_PT_Chase_cave)) {
            g_ptChaseAllow = dwAllow;
            g_ptChaseDeny  = dwDeny;
            LOG_INFO("[SkillGate] puppet.chase: allow=0x%08X deny=0x%08X (%d entries)",
                     dwAllow, dwDeny, kPuppetListCount);
        }
    }

    // ---- C: 形态/动作层名单 @0x7A651B, 27 字节 ----
    static const unsigned char kPrepOrig[27] = {
        0x8B, 0x86, 0xB4, 0x00, 0x00, 0x00,             // mov eax, [esi+0B4h]
        0x3D, 0x5A, 0x78, 0x2F, 0x00,                   // cmp eax, 3111002
        0x74, 0x35,                                     // jz  +35h (PrepareActionLayer)
        0x3D, 0xFA, 0xFE, 0x30, 0x00,                   // cmp eax, 3211002
        0x74, 0x2E,                                     // jz  +2Eh
        0x3D, 0xDC, 0x0E, 0xC8, 0x00,                   // cmp eax, 0C80EDCh
        0x74, 0x27,                                     // jz  +27h
    };
    unsigned char* r = (unsigned char*)SkillGate_Find("puppet.prepare",
        "8B 86 B4 00 00 00 3D 5A 78 2F 00 74 35 3D FA FE 30 00 74 2E 3D DC 0E C8 00 74 27");
    if (r) {
        // ★ 同上: 先从实际字节读 rel8 算出跳转目标
        const DWORD dwAllow = (DWORD)(uintptr_t)(r + 13) + (char)r[12];            // 0x7A655D
        const DWORD dwNext  = (DWORD)(uintptr_t)(r + sizeof(kPrepOrig));           // 0x7A6536
        if (SkillGate_CheckTarget("puppet.prepare.allow", dwAllow) &&
            SkillGate_CaveAt("puppet.prepare", r, kPrepOrig, sizeof(kPrepOrig),
                             &SkillGate_PT_Prepare_cave)) {
            g_ptPrepAllow = dwAllow;
            g_ptPrepNext  = dwNext;
            LOG_INFO("[SkillGate] puppet.prepare: allow=0x%08X next=0x%08X (%d entries)",
                     dwAllow, dwNext, kPuppetListCount);
        }
    }
}
