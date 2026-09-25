// ============================================================================
// [QuestSubJob] v95 subJob parity for the dual-blade quest line
// ----------------------------------------------------------------------------
// v95 has two things v83 does not:
//   * the character-stat packet carries nSubJob -- a WORD right after the last
//     int the v83 client already reads, and
//   * Check.img quests may carry `subJobFlags`: bit N means "only a character
//     whose subJob == N may take this quest".
//
// v83 drops the unknown requirement key and has no nSubJob field at all, so the
// dual-blade story line is neither exclusive nor deliverable. This module adds
// the missing client half:
//
//   1) 0x004E2CE9  GW_CharacterStat::Decode tail  -> consume one more WORD
//   2) Quest/Check.img/<id>/0/subJobFlags         -> cached lookup
//   3) 0x00721163  CQuestMan::CheckStartDemand    -> reject on mismatch
//
// The server (BeiDou PacketCreator.addCharStats) appends that same WORD. The two
// halves must ship together: with only one of them every field behind it is
// parsed one WORD short.
//
// ASCII-only comments on purpose -- the rest of this tree is GBK.
// ============================================================================
#include "pch.h"
#include "hook.h"

#include "ztl/ztl.h"
#include "wvs/util.h"

#include <unordered_map>

namespace {

// ------------------------------------------------------------------ addresses
static auto const kCharStatDecode_PatchAddr = 0x004E2CE9;   // mov [esi+0E3h], eax (6 bytes)
static auto const kCharStatDecode_ExitAddr  = 0x004E2CEF;   // pop esi (patch end)
static constexpr size_t kCharStatDecode_PatchSize = 6;
static constexpr uintptr_t kCInPacket_Decode2     = 0x0042470C; // WORD CInPacket::Decode2()
static constexpr uintptr_t kAddr_CheckStartDemand = 0x00721163; // int __thiscall(qm,u16,u32,cd,ss,int,int)

// Captured from the character-stat packet. 0 = normal, 1 = dual blade.
unsigned short g_nLocalSubJob = 0;

auto CInPacket_Decode2 = reinterpret_cast<unsigned short(__thiscall*)(void*)>(kCInPacket_Decode2);

using t_CheckStart = int(__thiscall*)(void*, unsigned short, unsigned int, void*, void*, int, int);
t_CheckStart g_origCheckStartDemand = reinterpret_cast<t_CheckStart>(kAddr_CheckStartDemand);

// ------------------------------------------------------- 1) capture nSubJob
// Runs where GW_CharacterStat::Decode stores its last field:
//   esi = GW_CharacterStat*, edi = CInPacket*
// Replays the overwritten store, consumes the extra WORD, resumes at the pops.
void __declspec(naked) CharStatDecode_SubJobHook() {
    __asm {
        mov     [esi + 0E3h], eax
        // The packet reference is the first argument, NOT edi: 0x4E2CE8 is a
        // `pop edi`, so by the time this cave runs edi already holds the caller's
        // value again. Using it crashed inside CInPacket::Decode2
        // (kaentake.dll+0x6554E -> Decode2+0x2E, `mov ax,[eax]` on garbage).
        // IDA: GW_CharacterStat::Decode entry does `mov edi, [ebp+arg_0]`.
        mov     ecx, [ebp + 8]
        call    CInPacket_Decode2
        mov     word ptr [g_nLocalSubJob], ax
        jmp     [kCharStatDecode_ExitAddr]
    }
}

// ------------------------------------------------------- 2) subJobFlags lookup
// Kept SEH-free so the wrapper below can use __try without tripping C2712.
int GetSubJobFlagsInner(unsigned short questId) {
    static std::unordered_map<unsigned short, int> s_cache;

    auto it = s_cache.find(questId);
    if (it != s_cache.end())
        return it->second;

    int flags = 0;
    IWzPropertyPtr check = get_rm()->GetObjectA(L"Quest/Check.img").GetUnknown();
    if (check) {
        wchar_t sId[16];
        _snwprintf_s(sId, _countof(sId), _TRUNCATE, L"%u", questId);
        IWzPropertyPtr quest  = check->item[sId].GetUnknown();
        IWzPropertyPtr group0 = quest ? quest->item[L"0"].GetUnknown() : nullptr;   // 0 = start requirements
        if (group0)
            flags = get_int32(group0->item[L"subJobFlags"], 0);
    }

    s_cache.emplace(questId, flags);
    return flags;
}

int GetSubJobFlags(unsigned short questId) {
    int flags = 0;
    __try {
        flags = GetSubJobFlagsInner(questId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        flags = 0;   // a WZ hiccup must never change quest availability
    }
    return flags;
}

// ------------------------------------------------------- 3) availability gate
// Same signature worldmapinfo.cpp uses for this address. Nonzero == startable.
int __fastcall CheckStartDemand_SubJobHook(void* qm, void* /*edx*/, unsigned short questId,
                                           unsigned int a3, void* cd, void* ss, int a6, int a7) {
    const int ok = g_origCheckStartDemand(qm, questId, a3, cd, ss, a6, a7);
    if (ok == 0)
        return 0;                       // the client already refuses

    const int flags = GetSubJobFlags(questId);
    if (flags == 0)
        return ok;                      // this quest carries no subJob requirement

    // v95 semantics (kinoko QuestSubJobCheck): ((1 << subJob) & flags) != 0
    if (((1 << (g_nLocalSubJob & 31)) & flags) != 0)
        return ok;

    LOG_INFO("[QuestSubJob] quest %u rejected: local subJob=%u flags=0x%X",
             questId, g_nLocalSubJob, flags);
    return 0;
}

} // namespace

// ------------------------------------------------------------------- install
void AttachQuestSubJobMod() {
    CodeCave(kCharStatDecode_PatchAddr, &CharStatDecode_SubJobHook, kCharStatDecode_PatchSize);
    LOG_INFO("[QuestSubJob] char-stat nSubJob hook installed at 0x%08X", kCharStatDecode_PatchAddr);

    if (AttachHook(reinterpret_cast<void**>(&g_origCheckStartDemand), CastHook(&CheckStartDemand_SubJobHook))) {
        LOG_INFO("[QuestSubJob] CheckStartDemand hook installed at 0x%08X", kAddr_CheckStartDemand);
    } else {
        LOG_ERROR("[QuestSubJob] CheckStartDemand hook FAILED", 0);
    }
}

// [2026-09-24] read-only accessor for other modules (dualblade.cpp identity gate).
// g_nLocalSubJob lives in the anonymous namespace above, so expose one C entry point.
extern "C" unsigned short GetLocalSubJobFlag(void) {
    return g_nLocalSubJob;
}
