#include "pch.h"

#include "hook.h"
#include "hairsway.h"
#include "wvs/avatar.h"

// THE STANDALONE HOST.
//
// hairsway.cpp installs no detour of its own on any MapleStory.exe address. It is a
// library: four entry points that something has to call at the right moments during
// avatar assembly. On a stock Kaentake tree nothing calls them, so hair sway is inert
// until this file (or an equivalent of it in your own code) is compiled in.
//
// TAKE THIS FILE ONLY IF YOU DO NOT ALREADY HOOK CAvatar::PrepareActionLayer. If you
// took a runtime recolour or a weapon-tint feature, you almost certainly do, and a
// SECOND Detour on one address does not stack -- the later attach fails and one of the
// two features silently does nothing. In that case delete this file and merge
// client/integration/prepareactionlayer.cpp.snippet into the hook you already own.
//
// =====================================================
// THE ADDRESS
// =====================================================
// CAvatar::PrepareActionLayer. CAvatar's vtable is stored by its constructor
// (CAvatar::Constructor @ 0x0044FE6C) at 0x0044FFB1:
//     mov dword ptr [esi], 0xAF14D8
// and 0x00AF14D8[5] = 0x00453AD1. Slot 5 is PrepareActionLayer: CAvatar::
// SetRidingVehicle (0x00456E35) ends with
//     push 0 / push 0x64 / push 6 / mov ecx,esi / call dword ptr [eax+0x14]
// i.e. a three-argument call through vtable offset 0x14 = slot 5, which matches the
// PrepareActionLayer(nActionSpeed, nWalkSpeed, bKeyDown) signature.
//
// Verify this in your own binary before shipping. It is stock v83 GMS, but a client
// that has been patched in this region will send you somewhere else entirely, and the
// symptom is a crash inside avatar assembly rather than a missing feature.
constexpr uintptr_t kAddr_CAvatar_PrepareActionLayer = 0x00453AD1;

namespace {

using t_PrepareActionLayer = void(__thiscall*)(void*, int, int, int);
auto PrepareActionLayer_Orig =
    reinterpret_cast<t_PrepareActionLayer>(kAddr_CAvatar_PrepareActionLayer);

// The avatar's hair id, read defensively.
//
// SEH RATHER THAN A NULL CHECK, and not a C++ try/catch: this is a raw structure read
// through a pointer the client handed us during its own assembly pass, and a torn or
// half-constructed avatar faults rather than throwing. __except catches that; catch(...)
// does not, unless you build with /EHa, which you should not have to.
bool SehHairIdOf(CAvatar* pAvatar, int& hairId) {
    hairId = 0;
    __try {
        hairId = pAvatar->m_avatarLook.anHairEquip[0];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        hairId = 0;
        return false;
    }
    return true;
}

void __fastcall PrepareActionLayer_Hook(void* pThis, void* /*edx*/,
                                        int nActionSpeed, int nWalkSpeed, int bKeyDown) {
    auto* pAvatar = reinterpret_cast<CAvatar*>(pThis);

    int hairId = 0;
    const bool bHaveHair = SehHairIdOf(pAvatar, hairId);
    const bool bSway = bHaveHair && HairSway_Applies(pAvatar, hairId);

    // RAII, not a matched pair of calls. The original below can throw, and an unbalanced
    // BeginLayer leaves the WZ tree holding posed canvases in place of the real hair for
    // every later avatar in the session -- including other players. The guard makes the
    // restore unconditional.
    struct Scope {
        bool active;
        ~Scope() { if (active) HairSway_EndLayer(); }
    } scope{bSway};

    // ORDER MATTERS: BeginLayer LAST, immediately before the original.
    //
    // BeginLayer reads whatever canvas is sitting in the WZ tree at that instant and
    // bends it into a pose bank. If you run it before a recolour or tint has installed
    // its own canvas swap, the bank is built from the untinted art and the player's hair
    // reverts to its stock colour for exactly as long as it is swaying.
    if (bSway) {
        HairSway_BeginLayer(pAvatar, hairId);
    }

    PrepareActionLayer_Orig(pThis, nActionSpeed, nWalkSpeed, bKeyDown);
}

}   // namespace

// Call this once, from your DllMain / attach path, alongside your other AttachXxxMod()
// calls. Order against other mods does not matter: this hooks an address nothing else in
// this bundle touches, and hairsway.cpp installs its canvas hooks lazily on first use.
void AttachHairSwayMod() {
    ATTACH_HOOK(PrepareActionLayer_Orig, PrepareActionLayer_Hook);
}
