#include "pch.h"

#include "hook.h"
#include "skillgate/skillgate.h"

#include "summoned_avatar.h"

// get_rm() / get_unknown() + the full IWzGr2DLayer interface (Animate/Putflip),
// same includes dualblade.cpp uses to drive the mirror layers.
#include "wvs/util.h"
#include "wvs/avatar.h"            // CAvatar members: m_pLayerUnderFace @0x10C8
#include "WzLib/IWzVector2D.h"
#include "WzLib/IWzGr2D.h"

// ============================================================================
// summoned_avatar.cpp -- see the header for the v95 evidence trail.
//
// Layout of this file:
//   1. v83 facts (addresses resolved by signature, never hard coded)
//   2. CInPacket / ZRef helpers
//   3. the embedded-CAvatar table (replaces v95's CSummoned::m_pAvatar)
//   4. the three hooks: Init(CInPacket&), PrepareActionLayer, dtor
//   5. installation
// ============================================================================

// ---------------------------------------------------------------------------
// 1. Everything below is located by signature at run time.
//
//    Signatures were taken from the IDB and each one was checked to match
//    exactly once inside .text (the two ZRef<CAvatar> template members are the
//    exception: they match ~100 times, so they are found through a unique
//    caller and the call's rel32 instead -- see ResolveCallTarget).
// ---------------------------------------------------------------------------
typedef int  (__fastcall* fnInitPacket)(void* pThis, void* edx, void* pOwner, void* pPacket);
typedef void (__fastcall* fnPrepareActionLayer)(void* pThis, void* edx);
typedef void (__fastcall* fnProcessAction)(void* pThis, void* edx, int tCur);
typedef void* (__fastcall* fnScalarDtor)(void* pThis, void* edx, unsigned int bDelete);
typedef void (__fastcall* fnZRefOp)(void* pRef, void* edx);
typedef void (__fastcall* fnAvatarLookDecode)(void* pLook, void* edx, void* pPacket);
typedef void (__fastcall* fnCAvatarInit)(void* pThis, void* edx, const void* pLook,
                                         int nMoveAction, void* pOrigin, void* pOverlay,
                                         int z, int x, int y, int nScale, int nEmotion);

// Resolved at install time.
static fnInitPacket        s_pfnInitPacket      = nullptr;
static fnPrepareActionLayer s_pfnPrepare        = nullptr;
static fnProcessAction     s_pfnProcessAction   = nullptr;
static fnScalarDtor        s_pfnScalarDtor      = nullptr;   // taken from the vtable
static fnAvatarLookDecode  s_pfnAvatarLookDecode = nullptr;
static fnCAvatarInit       s_pfnCAvatarInit     = nullptr;
static fnZRefOp            s_pfnZRefAlloc       = nullptr;
static fnZRefOp            s_pfnZRefClear       = nullptr;

// Real implementations (Detours).
static fnInitPacket        s_origInitPacket     = nullptr;
static fnPrepareActionLayer s_origPrepare       = nullptr;
static fnProcessAction     s_origProcessAction  = nullptr;
static fnScalarDtor        s_origScalarDtor     = nullptr;

static bool s_bInstalled     = false;   // signature set resolved
static bool s_bDtorHooked    = false;   // dtor detour attached (deferred, see below)

// ---------------------------------------------------------------------------
// 2. CInPacket: +0x08 data, +0x0C length, +0x14 cursor.
//    Verified against CInPacket::Decode1 in the IDB:
//        v1 = *(this + 20); if (*(this + 12) == v1) throw;
//        result = *(v1 + *(this + 8)); *(this + 20) = v1 + 1;
//    These are structure offsets, not addresses -- they hold for any build
//    whose wire format is unchanged.
// ---------------------------------------------------------------------------
static const int kOffPktData   = 0x08;
static const int kOffPktLength = 0x0C;
static const int kOffPktCursor = 0x14;

static inline unsigned char* PktData(void* pPkt) {
    return *reinterpret_cast<unsigned char**>(reinterpret_cast<char*>(pPkt) + kOffPktData);
}
static inline int PktLength(void* pPkt) {
    // The length is a 16-bit value at +0x0C -- dailycheckin.cpp reads it the same
    // way.  Reading 32 bits here pulls in the next field: measured len=593035384
    // while the true value was 120.
    return (int)*reinterpret_cast<unsigned short*>(reinterpret_cast<char*>(pPkt) + kOffPktLength);
}
static inline int PktCursor(void* pPkt) {
    return *reinterpret_cast<int*>(reinterpret_cast<char*>(pPkt) + kOffPktCursor);
}
static inline void PktSetCursor(void* pPkt, int n) {
    *reinterpret_cast<int*>(reinterpret_cast<char*>(pPkt) + kOffPktCursor) = n;
}

// ZRef<T> is 8 bytes with the object pointer at +4 (from ZRef<CAvatar>::_Alloc:
// "cmp dword ptr [esi+4],0 ... mov [esi+4],eax ... add eax,10h").
static const int kOffZRefPtr = 4;

// ---------------------------------------------------------------------------
// 2b. v83 structure offsets, each one read straight out of this build's IDB.
//
//   CSummoned::Update              reads the vec-ctrl as *(this+83)   -> +0x14C
//   CSummoned::PrepareActionLayer   reads the skill id as *(this+45)   -> +0xB4
//   CUser::m_CAvatar                +0x88 (dualblade.cpp V83_CUSER_CAVATAR_OFF)
//   CAvatar::m_pLayerUnderFace      0x10C8 (wvs/avatar.h)
//
//   m_pvc is an IWzVector2D* (Update passes it to CVecCtrl::UpdateActive and
//   v95 _LoadEffect hands it to LoadLayer as pOrigin verbatim).
// ---------------------------------------------------------------------------
static const int kOffSummonedSkill   = 0xB4;    // CSummoned::m_nSkillID
static const int kOffSummonedVecCtrl = 0x14C;   // CSummoned::m_pvc
static const int kOffUserAvatar      = 0x88;    // CUser::m_CAvatar

// The mirror image stands this far to the side of the body, opposite the facing
// (v95 CUser::PrepareMirrorActionLayer, transcribed at dualblade.cpp:4306).
static const int kMirrorOffset = 50;

// v83 CAnimationDisplayer::LoadLayer -- the real body (0x444EFA is a thin
// com_ptr wrapper):
//   void** __cdecl(void** ppRet, IWzProperty* pNode, int bFlip, IWzVector2D* pOrigin,
//                  int rx, int ry, IWzGr2DLayer* pOverlay, int z, int alpha, int magLevel)
// The callee Releases pNode / pOrigin / pOverlay, so each must be AddRef'd first
// (same contract cashshopwnd.cpp and dualblade.cpp document).
static const unsigned long kAddrCreateAnimLayer = 0x0043EA3Eu;
typedef void** (__cdecl* fnCreateAnimLayer)(void**, void*, int, void*, int, int, void*, int, int, int);

static inline void* ZRefGet(void* pRef) {
    return *reinterpret_cast<void**>(reinterpret_cast<char*>(pRef) + kOffZRefPtr);
}

// ---------------------------------------------------------------------------
// 3. The embedded CAvatar table.
//
//    v95 keeps m_pAvatar inside CSummoned.  v83's CSummoned has no such member
//    (its constructor at 0x7A30A9 initialises no avatar slot), so the same
//    ownership is modelled here: one entry per summon, released when the summon
//    is destroyed.  Fixed capacity, no heap, zero-initialised in .bss.
// ---------------------------------------------------------------------------
static const int kMaxSummonedSlots = 64;

struct SummonedAvatarSlot {
    void*         pSummoned;        // key, null when free
    unsigned char refCAvatar[8];    // ZRef<CAvatar>
    void*         pEffect;          // current VFX layer (effect, then repeat)
    void*         pEffect0;         // current VFX layer (effect0, then repeat0)
    int           bSwapEffect;      // 1 = the one-shot layer still has to be
    int           bSwapEffect0;     //     replaced by its looping counterpart
};

static SummonedAvatarSlot s_slots[kMaxSummonedSlots];

static int SummonedAvatar_Find(void* pSummoned) {
    if (!pSummoned) return -1;
    for (int i = 0; i < kMaxSummonedSlots; ++i) {
        if (s_slots[i].pSummoned == pSummoned) return i;
    }
    return -1;
}

static int SummonedAvatar_Reserve(void* pSummoned) {
    const int existing = SummonedAvatar_Find(pSummoned);
    if (existing >= 0) return existing;
    for (int i = 0; i < kMaxSummonedSlots; ++i) {
        if (!s_slots[i].pSummoned) {
            s_slots[i].pSummoned = pSummoned;
            return i;
        }
    }
    return -1;
}

// Drops the two summon-VFX layers.  Each holds the single reference the load
// factory handed back (see SummonedAvatar_LoadOneEffect), so Release is enough.
//
// [2026-09-24 崩溃修复] 实测 VEH 记录过一次 eip=0 的 ACCESS_VIOLATION，栈全落在本模块
//   并由 0x95AEB5（SkillGate puppet.chase cave）调进来 —— 即"调用了空的函数指针"。
//   对 IUnknown 而言那就是 vtable 槽为 null / 对象已释放半初始化。Release 前做可读性
//   与槽校验，把"崩溃"降级为"记录并跳过"（正常对象照旧 Release，行为不变）。
static void SummonedAvatar_SafeRelease(void* pObj) {
    if (!pObj) return;
    if (IsBadReadPtr(pObj, 4)) return;
    void** pVtbl = *reinterpret_cast<void***>(pObj);
    if (!pVtbl || IsBadReadPtr(pVtbl, 4 * 3)) {
        LOG_WARN("[SummonedAvatar] Release: bad vtable %p (obj %p), skipped %d",
                 static_cast<void*>(pVtbl), pObj, 1);
        return;
    }
    if (!pVtbl[2]) {                       // IUnknown::Release = 槽 2
        LOG_WARN("[SummonedAvatar] Release slot is null (obj %p), skipped %d", pObj, 1);
        return;
    }
    reinterpret_cast<IUnknown*>(pObj)->Release();
}

static void SummonedAvatar_ReleaseLayers(SummonedAvatarSlot& slot) {
    if (slot.pEffect) {
        SummonedAvatar_SafeRelease(slot.pEffect);
        slot.pEffect = nullptr;
    }
    if (slot.pEffect0) {
        SummonedAvatar_SafeRelease(slot.pEffect0);
        slot.pEffect0 = nullptr;
    }
    slot.bSwapEffect  = 0;
    slot.bSwapEffect0 = 0;
}

// Releases the embedded CAvatar (if any) and frees the slot.
static void SummonedAvatar_Release(void* pSummoned) {
    const int slot = SummonedAvatar_Find(pSummoned);
    // Diagnostic: this is the ONLY place the plugin learns that the client
    // actually dropped a puppet (the server's removeSummon should lead here).
    // If a puppet is gone server-side but this never prints, the client is not
    // routing removeSummon into this object and the layers must be torn down
    // some other way.
    LOG_INFO("[SummonedAvatar] release: summon=%p slot=%d", pSummoned, slot);
    if (slot < 0) return;
    // Layers first: both VFX layers are anchored on the avatar's under-face
    // layer, so they must be gone before that avatar (and its layers) is.
    SummonedAvatar_ReleaseLayers(s_slots[slot]);
    if (s_pfnZRefClear) {
        s_pfnZRefClear(s_slots[slot].refCAvatar, nullptr);
    }
    s_slots[slot].pSummoned = nullptr;
    for (int i = 0; i < 8; ++i) s_slots[slot].refCAvatar[i] = 0;
    LOG_INFO("[SummonedAvatar] release done: slot %d cleared", slot);
}

// ---------------------------------------------------------------------------
// AvatarLook decode, guarded.
//
//   AvatarLook::Decode reads a variable-length structure and CInPacket throws a
//   ZException when it runs off the end, so a malformed/truncated packet must not
//   be allowed to escape into the client's packet loop.
//
//   The v83 layout (IDA, AvatarLook::Decode @0x4E749A) is:
//       +0x0C byte  nGender
//       +0x0D byte  nSkin
//       +0x11 dword nFace
//       +0x19 dword nHair          (the byte before it is read and discarded)
//       +0x19 int[52] hairEquip    (pairs of byte part, dword item, 0xFF end)
//       +0xE9 int[52] unseenEquip  (same shape)
//       +0x1B9 dword weaponStickerId
//       +0x1BD 12 bytes petIds
//   Highest byte touched is 441+12 = 453, so a 1 KiB scratch is ample.
//
//   No vtable is installed: Decode only stores raw fields and CAvatar::Init
//   copies the structure field by field (AvatarLook::operator= @0x451541), so
//   nothing ever dereferences it.  This avoids depending on
//   CAvatar::m_avatarLook's offset.
// ---------------------------------------------------------------------------
static const int kAvatarLookScratch = 0x400;

static bool AvatarLook_DecodeSafe(unsigned char* pScratch, void* pPacket) {
    __try {
        s_pfnAvatarLookDecode(pScratch, nullptr, pPacket);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---------------------------------------------------------------------------
// 3b. Where the puppet stands: on the MIRROR IMAGE, not on the caster.
//
//   The skill detaches the shadow partner's clone, so the puppet appears where
//   that clone is -- 50px to the side of the body, opposite the facing:
//       is_back_action ? (0, +50) : (flip ? +50 : -50, 0)     (y == 0 normally)
//   read out of v95 CUser::PrepareMirrorActionLayer (dualblade.cpp:4306).
//
//   The facing is the flip of the under-face layer -- the same layer that then
//   serves as the VFX overlay, so one read serves both.  The client-side packet
//   for 4341006 carries the caster's own position, hence the offset is applied
//   here (and the server must send the plain caster position for this skill).
// ---------------------------------------------------------------------------
static const int kOffAvatarUnderFace  = 0x10C8;   // CAvatar::m_pLayerUnderFace
static const int kOffAvatarBodyOrigin = 0x10B8;   // CAvatar::m_pBodyOrigin

// CUserLocal singleton -- the address dualblade.cpp already relies on.
static void* const kV83LocalUserAddr = reinterpret_cast<void*>(0x00BEBF98u);

// The summon this module decorates (Dark Blade 4341006, the "mirrored target").
static const int kPuppetSkill = 4341006;

// Getflip() is a COM call that throws _com_error, reached through a raw engine
// pointer that can AV.  One wrapper per failure mode so both are covered --
// the same split the module already uses for AvatarLook::Decode.
static int SummonedAvatar_FlipCxx(void* pUnderFace) {
    try {
        return reinterpret_cast<IWzGr2DLayer*>(pUnderFace)->Getflip();
    } catch (...) {
        return 0;
    }
}

static int SummonedAvatar_FlipSafe(void* pUnderFace) {
    if (!pUnderFace) return 0;
    __try {
        return SummonedAvatar_FlipCxx(pUnderFace);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// The caster's facing, used by the mirror offset.
//
//   NOTE: this reads the LOCAL user on purpose, never the summoner.
//   v83's CSummoned::Init(CInPacket&) is __thiscall(this, int, CInPacket*) --
//   its second argument lands on the `int` head of
//   Init(int,int,int,short,int,int,int,AvatarLook*), so it is NOT a CUser* and
//   must not be dereferenced.  An earlier revision did dereference it and
//   faulted the moment a puppet was cast.
static int SummonedAvatar_LocalUserFlip() {
    __try {
        void* pLocal = *reinterpret_cast<void**>(kV83LocalUserAddr);
        if (!pLocal) return 0;
        void* pAvatar = *reinterpret_cast<void**>(reinterpret_cast<char*>(pLocal) + kOffUserAvatar);
        if (!pAvatar) return 0;
        void* pUnderFace = *reinterpret_cast<void**>(reinterpret_cast<char*>(pAvatar) + kOffAvatarUnderFace);
        if (!pUnderFace) return 0;
        return SummonedAvatar_FlipCxx(pUnderFace);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// ---------------------------------------------------------------------------
// 3c. The summon VFX -- port of v95 CSummoned::_LoadEffect (IDA @0x754050).
//
//   v95 builds its layer UOL from SKILLENTRY::sSummonedUOL, whose value is
//   exactly
//       Skill/<skillId/10000>.img/skill/<skillId>/summon
//   so it is assembled here directly.  That removes the dependency on the
//   CSkillInfo singleton and on the sSummonedUOL member offset.
//
//   overlay = the embedded avatar's m_pLayerUnderFace -- v95 takes precisely
//             this branch once m_pAvatar is present (same member at 0x10C8)
//   origin  = CSummoned::m_pvc, which puts the VFX on the puppet itself
//
//   Per slot v95 tries "effect" / "effect0" first and starts it with GA_STOP;
//   only if that node is missing does it fall back to "repeat" / "repeat0" with
//   GA_REPEAT.  434.img has both effect nodes, so the one-shot pair is what
//   actually plays.  Each created layer then copies the overlay's flip.
// ---------------------------------------------------------------------------
// Inner body: COM failures (missing UOL, dead resource manager) arrive as
// _com_error and are stopped here.
//
//   pOverlay is deliberately NOT passed.  v95 hands the avatar's under-face
//   layer there, but that also makes the engine a co-owner of the new layer,
//   which is what corrupted teardown.  The layer is anchored by pOrigin alone --
//   and the origin is the avatar's body origin, which is what actually keeps the
//   VFX sitting on the puppet.
static void* SummonedAvatar_LoadOneEffectCxx(const wchar_t* sUol, void* pOrigin,
                                            int nFlip, bool bLooped) {
    try {
        Ztl_variant_t  obj  = get_rm()->GetObjectA(sUol);
        IWzPropertyPtr node = get_unknown(obj);
        if (!node) return nullptr;

        // The factory consumes one reference from pNode and from pOrigin.
        void* pNodeRaw = node.GetInterfacePtr();
        reinterpret_cast<IUnknown*>(pNodeRaw)->AddRef();
        reinterpret_cast<IUnknown*>(pOrigin)->AddRef();

        void* pRaw = nullptr;
        reinterpret_cast<fnCreateAnimLayer>(kAddrCreateAnimLayer)(
                &pRaw, pNodeRaw, 0, pOrigin, 0, 0, nullptr, 0, 255, 0);
        if (!pRaw) return nullptr;

        // Left as a raw interface pointer on purpose: assigning it to a com_ptr
        // would AddRef behind our back and make the ownership ambiguous.  The
        // factory returns exactly one reference and the slot releases exactly
        // one, so the two stay balanced.
        IWzGr2DLayer* pLayer = reinterpret_cast<IWzGr2DLayer*>(pRaw);
        pLayer->Animate(bLooped ? GA_REPEAT : GA_STOP);
        pLayer->Putflip(nFlip);
        pLayer->visible = 1;

        // Diagnostic: a non-zero animationState means the engine took the
        // animation.  GA_STOP == GA_NORMAL == 0, i.e. "play every frame at its
        // own delay" -- 4341006/summon/effect is 6 frames and effect0 is 5, so
        // both should animate.  A zero here means the layer was built but never
        // started, which is exactly what "the effect does not move" looks like.
        int nAnimState = -1;
        try { nAnimState = pLayer->GetanimationState(); } catch (...) {}
        LOG_INFO("[SummonedAvatar] fx layer %p looped=%d animState=%d",
                 pRaw, (int)bLooped, nAnimState);
        return pRaw;
    } catch (...) {
        return nullptr;
    }
}

// Outer guard: an access violation from a stale engine pointer never reaches
// catch(...), so it has to be stopped here -- the same reason
// AvatarLook_DecodeSafe above is wrapped in __try.
static void* SummonedAvatar_LoadOneEffect(const wchar_t* sUol, void* pOrigin,
                                         int nFlip, bool bLooped) {
    if (!sUol || !pOrigin) return nullptr;
    __try {
        return SummonedAvatar_LoadOneEffectCxx(sUol, pOrigin, nFlip, bLooped);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static void SummonedAvatar_LoadEffectCxx(SummonedAvatarSlot& slot, void* pSummoned, void* pAvatar) {
    const int nSkill = *reinterpret_cast<int*>(reinterpret_cast<char*>(pSummoned) + kOffSummonedSkill);
    if (nSkill <= 0) return;

    // Anchor on the AVATAR's body origin, not on CSummoned::m_pvc.  The vec-ctrl
    // is built inside Init from the packet's original (caster) coordinates while
    // the avatar was just placed on the mirror offset, so using the vec-ctrl as
    // the origin strands the VFX at the caster's feet.
    void* pUnderFace = *reinterpret_cast<void**>(reinterpret_cast<char*>(pAvatar) + kOffAvatarUnderFace);
    void* pOrigin    = *reinterpret_cast<void**>(reinterpret_cast<char*>(pAvatar) + kOffAvatarBodyOrigin);
    if (!pOrigin) {
        LOG_WARN("[SummonedAvatar] summon fx skipped: skill=%d bodyOrigin=%p", nSkill, pOrigin);
        return;
    }

    // v95 copies the under-face layer's flip onto both VFX layers.
    const int nFlip = SummonedAvatar_FlipSafe(pUnderFace);

    wchar_t sBase[160];
    _snwprintf_s(sBase, _TRUNCATE, L"Skill/%d.img/skill/%d/summon", nSkill / 10000, nSkill);

    static const wchar_t* const kOneShot[2] = { L"/effect", L"/effect0" };
    static const wchar_t* const kLooped[2]  = { L"/repeat", L"/repeat0" };

    for (int i = 0; i < 2; ++i) {
        wchar_t sUol[192];
        _snwprintf_s(sUol, _TRUNCATE, L"%s%s", sBase, kOneShot[i]);

        void* pLayer = SummonedAvatar_LoadOneEffect(sUol, pOrigin, nFlip, false);
        const bool bOneShot = (pLayer != nullptr);
        if (!pLayer) {
            _snwprintf_s(sUol, _TRUNCATE, L"%s%s", sBase, kLooped[i]);
            pLayer = SummonedAvatar_LoadOneEffect(sUol, pOrigin, nFlip, true);
        }

        // v95 sets m_bSummonedEffect / m_bSummonedEffect0 here and lets
        // _UpdateEffect swap the one-shot layer for the looping one later.  The
        // flag is only needed when "effect" existed; the "repeat" fallback is
        // already looping.
        if (i == 0) {
            slot.pEffect      = pLayer;
            slot.bSwapEffect  = bOneShot ? 1 : 0;
        } else {
            slot.pEffect0     = pLayer;
            slot.bSwapEffect0 = bOneShot ? 1 : 0;
        }

        LOG_INFO("[SummonedAvatar] summon fx slot %d: %p (%s)", i, pLayer,
                 bOneShot ? "one-shot, will be replaced by loop" : "loop fallback");
    }
}

// ---------------------------------------------------------------------------
// Port of v95 CSummoned::_UpdateEffect @0x754970, which
//   CSummoned::Update @0x757F70 calls from +0x48 every frame.
//
//   "effect" / "effect0" are one-shot (GA_STOP) introductions.  The moment the
//   engine reports them finished -- GetanimationState() == 0 -- v95 loads
//   "repeat" / "repeat0" in their place and starts that with GA_REPEAT.  This
//   swap is the whole reason the puppet's effect keeps playing instead of
//   freezing on its last frame.
//
//   The replacement layer gets the same origin and the overlay's flip, exactly
//   as in _LoadEffect.  pOrigin/pOverlay are NOT passed as overlay here: see
//   SummonedAvatar_LoadOneEffectCxx for why the engine must not co-own the
//   layer.
// ---------------------------------------------------------------------------
static void SummonedAvatar_UpdateEffectCxx(SummonedAvatarSlot& slot, void* pSummoned) {
    if (!slot.bSwapEffect && !slot.bSwapEffect0) return;

    void* pAvatar = ZRefGet(slot.refCAvatar);
    if (!pAvatar) return;

    const int nSkill = *reinterpret_cast<int*>(reinterpret_cast<char*>(pSummoned) + kOffSummonedSkill);
    if (nSkill <= 0) return;

    void* pUnderFace = *reinterpret_cast<void**>(reinterpret_cast<char*>(pAvatar) + kOffAvatarUnderFace);
    void* pOrigin    = *reinterpret_cast<void**>(reinterpret_cast<char*>(pAvatar) + kOffAvatarBodyOrigin);
    if (!pOrigin) return;

    const int nFlip = SummonedAvatar_FlipSafe(pUnderFace);

    wchar_t sBase[160];
    _snwprintf_s(sBase, _TRUNCATE, L"Skill/%d.img/skill/%d/summon", nSkill / 10000, nSkill);

    static const wchar_t* const kLooped[2] = { L"/repeat", L"/repeat0" };

    for (int i = 0; i < 2; ++i) {
        int&  bSwap  = (i == 0) ? slot.bSwapEffect  : slot.bSwapEffect0;
        void*& pCur  = (i == 0) ? slot.pEffect      : slot.pEffect0;
        if (!bSwap || !pCur) continue;

        // Still playing?  v95 waits for animationState == 0.
        int nAnimState = -1;
        __try {
            nAnimState = reinterpret_cast<IWzGr2DLayer*>(pCur)->GetanimationState();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            nAnimState = 0;   // treat a faulted query as "finished" so we stop probing
        }
        if (nAnimState != 0) continue;

        bSwap = 0;            // v95 clears the flag before loading the replacement

        wchar_t sUol[192];
        _snwprintf_s(sUol, _TRUNCATE, L"%s%s", sBase, kLooped[i]);

        void* pNew = SummonedAvatar_LoadOneEffect(sUol, pOrigin, nFlip, true);
        if (!pNew) {
            LOG_WARN("[SummonedAvatar] fx slot %d: no looping counterpart, leaving the one-shot", i);
            continue;
        }

        // Replace, then drop the finished one-shot layer.
        // [2026-09-24 崩溃修复] 这里原来是裸的 ->Release()：若 pCur 指向已释放/半初始化
        //   对象（vtable 槽为 null）就是 call 0 —— 与 VEH 记录到的 eip=0 崩溃吻合。
        SummonedAvatar_SafeRelease(pCur);
        pCur = pNew;

        LOG_INFO("[SummonedAvatar] fx slot %d: one-shot finished -> looping layer %p", i, pNew);
    }
}

static void SummonedAvatar_UpdateEffect(SummonedAvatarSlot& slot, void* pSummoned) {
    __try {
        SummonedAvatar_UpdateEffectCxx(slot, pSummoned);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_WARN("[SummonedAvatar] fx update aborted");
    }
}

// SEH wrapper for the whole decoration step (see SummonedAvatar_LoadOneEffect).
static void SummonedAvatar_LoadEffect(SummonedAvatarSlot& slot, void* pSummoned, void* pAvatar) {
    __try {
        SummonedAvatar_LoadEffectCxx(slot, pSummoned, pAvatar);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_WARN("[SummonedAvatar] summon fx aborted: exception while building layers");
    }
}

// ---------------------------------------------------------------------------
// Creates the embedded CAvatar for one summon.
//   Mirrors v95 Init's avatar branch:
//       ZRef<CAvatar>::_Alloc(&m_pAvatar);
//       CAvatar::Init(m_pAvatar.p, look, nMoveAction, 0, 0, 0, x, y, 100, 0);
//   and the client's own standalone-avatar routine sub_754779 (Alloc ->
//   AvatarLook -> CAvatar::Init) shows this two-step is legitimate here.
// ---------------------------------------------------------------------------
static bool SummonedAvatar_Create(void* pSummoned, const unsigned char* pLook,
                                  int nMoveAction, int x, int y) {
    const int slot = SummonedAvatar_Reserve(pSummoned);
    if (slot < 0) {
        LOG_WARN("[SummonedAvatar] table full, summon %p stays frame-less", pSummoned);
        return false;
    }

    // The puppet stands where the mirror image stands.  Getflip() yields 0/1 and
    // returns 0 on failure, in which case the facing-right default is used.
    //
    //   Only the Dark Blade puppet is re-positioned: it is the only summon the
    //   server attaches an AvatarLook to, so an avatar-bearing summon of any
    //   other skill keeps the position the server sent.
    const int nSummonedSkill =
        *reinterpret_cast<int*>(reinterpret_cast<char*>(pSummoned) + kOffSummonedSkill);
    if (nSummonedSkill == kPuppetSkill) {
        x += SummonedAvatar_LocalUserFlip() ? kMirrorOffset : -kMirrorOffset;
    }

    s_pfnZRefAlloc(s_slots[slot].refCAvatar, nullptr);

    void* pAvatar = ZRefGet(s_slots[slot].refCAvatar);
    if (!pAvatar) {
        s_slots[slot].pSummoned = nullptr;
        LOG_WARN("[SummonedAvatar] ZRef<CAvatar>::_Alloc produced nothing");
        return false;
    }

    s_pfnCAvatarInit(pAvatar, nullptr, pLook, nMoveAction,
                     nullptr, nullptr,   // origin / overlay: the puppet does not move
                     0, x, y, 100, 0);   // z, x, y, scale, emotion

    LOG_INFO("[SummonedAvatar] avatar summon %p -> CAvatar %p (moveAction=%d pos=%d,%d)",
             pSummoned, pAvatar, nMoveAction, x, y);

    // v95 runs _LoadEffect right after the avatar exists -- the overlay is the
    // avatar's own under-face layer, so it cannot be done any earlier.
    SummonedAvatar_LoadEffect(s_slots[slot], pSummoned, pAvatar);
    return true;
}

// ---------------------------------------------------------------------------
// Called right after the native Init(CInPacket&) has consumed the v83 body.
//   The native body is exactly 10 bytes:
//       Decode2 nX, Decode2 nY, Decode1 nMoveAction, Decode2 nFoothold,
//       Decode1 nMoveAbility, Decode1 nAssistType, Decode1 nEnterType
//   The server now appends: byte bAvatarLook, then (if set) an encoded
//   AvatarLook -- the exact shape of the v95 SummonedPacket.  Old servers simply
//   do not append anything, in which case there is no trailing byte and this
//   function is a no-op.
// ---------------------------------------------------------------------------
static void SummonedAvatar_TryAttach(void* pSummoned, void* pPacket, int nBodyStart) {
    if (!pSummoned || !pPacket || !s_pfnAvatarLookDecode || !s_pfnCAvatarInit) return;

    unsigned char* pData = PktData(pPacket);
    const int      nLen  = PktLength(pPacket);

    // Diagnostic: the v83 body is exactly 10 bytes, so the byte the server appends
    // (bAvatarLook) must sit right at bodyStart + 10.  Logging the window and the
    // skill id makes "server did not send it" distinguishable from "we looked in the
    // wrong place" without guesswork.  MSummoned's skill id lives at +0xB4
    // (sub_95ADEC reads [edi+0B4h]).
    const int nBodyEnd = nBodyStart + 10;
    {
        const int nSkill = *reinterpret_cast<int*>(reinterpret_cast<char*>(pSummoned) + kOffSummonedSkill);
        const int nLenShort =
            (int)*reinterpret_cast<unsigned short*>(reinterpret_cast<char*>(pPacket) + kOffPktLength);
        int nProbe = -1;
        if (pData && nBodyEnd >= 0 && nBodyEnd < nLen) nProbe = pData[nBodyEnd];
        LOG_INFO("[SummonedAvatar] probe: skill=%d bodyStart=%d bodyEnd=%d len=%d lenShort=%d "
                 "probeByte=%d", nSkill, nBodyStart, nBodyEnd, nLen, nLenShort, nProbe);
    }

    if (!pData || nLen <= 0) return;
    if (nBodyEnd >= nLen) return;                       // no trailing field: old protocol

    const unsigned char bAvatarLook = pData[nBodyEnd];
    if (!bAvatarLook) return;

    // Head of the body: position and move action (already validated by bounds).
    const short         nX          = *reinterpret_cast<const short*>(pData + nBodyStart);
    const short         nY          = *reinterpret_cast<const short*>(pData + nBodyStart + 2);
    const unsigned char nMoveAction = pData[nBodyStart + 4];

    // Decode with a temporary cursor, then restore it: the caller
    // (CUserLocal's summon-create case) keeps using the packet afterwards.
    const int nCursorSaved = PktCursor(pPacket);
    PktSetCursor(pPacket, nBodyEnd + 1);

    unsigned char look[kAvatarLookScratch];
    ZeroMemory(look, sizeof(look));

    const bool bDecoded = AvatarLook_DecodeSafe(look, pPacket);
    PktSetCursor(pPacket, nCursorSaved);

    if (!bDecoded) {
        LOG_WARN("[SummonedAvatar] AvatarLook decode failed (truncated?), summon %p", pSummoned);
        return;
    }

    SummonedAvatar_Create(pSummoned, look, nMoveAction, nX, nY);
}

// ---------------------------------------------------------------------------
// 4. Hooks
// ---------------------------------------------------------------------------

// True when this summon is drawn from an embedded avatar.
//
//   The avatar table alone cannot answer this: v83's CSummoned::Init(CInPacket&)
//   calls PrepareActionLayer from inside itself, before TryAttach has had any
//   chance to register the summon.  The skill id is already set by then (Init
//   itself reads it as *(this+45)), so keying the test off it makes the skip
//   effective from the very first call -- which is what keeps
//   LoadSummonedAction(4341006) and its CTerminateException out of the picture
//   and leaves m_posFrame populated for ProcessAction.
static bool SummonedAvatar_IsAvatarSummon(void* pSummoned) {
    if (SummonedAvatar_Find(pSummoned) >= 0) return true;
    __try {
        return *reinterpret_cast<int*>(reinterpret_cast<char*>(pSummoned) + kOffSummonedSkill)
               == kPuppetSkill;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void* __fastcall Hook_CSummonedDtor(void* pThis, void* edx, unsigned int nFlags);

// CSummoned::Init(CInPacket&)  --  int __thiscall (this, owner, packet)
//   The detour only observes: the native body runs untouched, then we look for
//   the v95 trailing fields.  No byte of the original function is rewritten, so
//   nothing here can disturb the summon pipeline itself.
static int __fastcall Hook_CSummonedInitPacket(void* pThis, void* edx,
                                               void* pOwner, void* pPacket) {
    if (!s_origInitPacket) return 0;

    int nBodyStart = 0;
    if (pPacket) nBodyStart = PktCursor(pPacket);

    // [2026-09-24 崩溃修复] 原函数指针未解析成功时不得裸调（call 0 -> eip=0 的 AV）。
    if (!s_origInitPacket) {
        LOG_WARN("[SummonedAvatar] init hook: original pointer is null, skipped %d", 1);
        return 0;
    }
    const int nRet = s_origInitPacket(pThis, edx, pOwner, pPacket);

    // The native body returns 0 when the skill entry is unknown; then no summon
    // is built and we must not interpret the packet.
    if (nRet == 0 || !pPacket) return nRet;

    // First successful summon: take the scalar-deleting-destructor straight off
    // the object's vtable (slot 1) instead of scanning .rdata for it.  Nothing
    // can be destroyed before Init has run, so attaching the detour here is safe.
    if (!s_bDtorHooked) {
        void** pVtbl = *reinterpret_cast<void***>(pThis);
        if (pVtbl && pVtbl[1]) {
            // vtable slot 1 is the scalar deleting destructor; DetourAttach turns
            // s_origScalarDtor into the trampoline that calls the original.
            const void* pDtor = pVtbl[1];
            if (SkillGate_HookAt("summonedavatar.dtor", const_cast<void*>(pDtor),
                                 reinterpret_cast<void**>(&s_origScalarDtor),
                                 CastHook(&Hook_CSummonedDtor))) {
                s_bDtorHooked = true;
                LOG_INFO("[SummonedAvatar] dtor hooked at %p (vtable %p)", pDtor, pVtbl);
            }
        }
    }

    // NB: pOwner is deliberately unused.  See SummonedAvatar_LocalUserFlip for
    // why the summoner argument must not be dereferenced as a CUser*.
    SummonedAvatar_TryAttach(pThis, pPacket, nBodyStart);
    return nRet;
}

// CSummoned::PrepareActionLayer  --  void __thiscall (this)
//   v95 line 1: if (this->m_pAvatar.p == 0) { ...load frames, or throw... }
//   With an embedded avatar we simply return: no Skill.wz lookup, and in
//   particular no _CxxThrowException(CTerminateException) -- which is precisely
//   what killed 4341006 (its summon/ node has none of the 15 legal action names).
static void __fastcall Hook_CSummonedPrepareActionLayer(void* pThis, void* edx) {
    if (SummonedAvatar_IsAvatarSummon(pThis)) return;   // v95: avatar present -> skip
    if (s_origPrepare) s_origPrepare(pThis, edx);
}

// CSummoned::ProcessAction  --  void __thiscall (this, tCur)
//
//   v95's version opens with `if (this->m_pAvatar.p == 0)` and an avatar summon
//   never enters the frame walk below it.  v83 has no such guard, and its walk
//   depends on two fields that only PrepareActionLayer ever sets:
//
//       +0xF4  m_aAction            (set by Init)
//       +0xF8  m_posFrame           (set at the END of PrepareActionLayer)
//       +0xFC  m_tCurFrameRemain
//
//   Because the frame path for 4341006 must be skipped (434.img has no action
//   frames, so LoadSummonedAction would throw CTerminateException), m_posFrame is
//   left null and the walk faults here:
//       mov eax,[ebx+0F8h] ; null -> add eax,-16 -> and ecx,eax -> ecx=0
//       mov eax,[ecx+4]    ; AV
//
//   Only ProcessAction reads m_posFrame for anything (verified by scanning every
//   access to +0xF8 / +0xD8 across the whole CSummoned range), so returning early
//   for avatar summons is sufficient and matches v95 exactly.
static void __fastcall Hook_CSummonedProcessAction(void* pThis, void* edx, int tCur) {
    // v95 drives _UpdateEffect from CSummoned::Update every frame.  ProcessAction
    // is the per-frame hook already owned here, so the one-shot -> looping swap
    // rides along on it.
    const int slot = SummonedAvatar_Find(pThis);
    if (slot >= 0) {
        SummonedAvatar_UpdateEffect(s_slots[slot], pThis);
        return;                                          // v95: avatar branch, no frame walk
    }
    if (SummonedAvatar_IsAvatarSummon(pThis)) return;
    if (s_origProcessAction) s_origProcessAction(pThis, edx, tCur);
}

// CSummoned scalar deleting destructor  --  void* __thiscall (this, flags)
//   Releases the embedded CAvatar before the object (and its layers) go away, so
//   the clone cannot be left standing on the map.
static void* __fastcall Hook_CSummonedDtor(void* pThis, void* edx, unsigned int nFlags) {
    SummonedAvatar_Release(pThis);
    // [2026-09-24 崩溃修复] 原来这里无条件调用 s_origScalarDtor：若该指针尚未解析成功
    //   （特征码未命中）就是 call 0（eip=0 的 ACCESS_VIOLATION，实测崩过）。加校验。
    if (!s_origScalarDtor) {
        LOG_WARN("[SummonedAvatar] dtor hook: original pointer is null, skipped %d", 1);
        return nullptr;
    }
    return s_origScalarDtor(pThis, edx, nFlags);
}

// CSummoned removal handler  --  int __thiscall (this, CInPacket*)
//
//   This is where the client's own removeSummon path lands: the user-pool
//   summon dispatcher (sub_938DD7) calls it for opcode 176 right after looking
//   the object up by its object id.
//
//   v83 CSummoned has no embedded avatar, so that teardown only drops the
//   object's own layers and never touches the CAvatar this module attaches --
//   and because the frame walk is skipped for an avatar summon, the object can
//   survive its own teardown.  That is exactly why the destructor hook never
//   fired and the puppet stayed on screen after the server withdrew it.
//
//   Releasing the clone here makes the mirror image disappear the moment the
//   server says so, independently of whether the destructor is ever reached.
//   Doing it twice is harmless: Release is a no-op once the slot is cleared,
//   and it is a no-op for any summon that is not ours.
static int (__fastcall* s_origSummonedRemoved)(void*, void*, void*);

static int __fastcall Hook_CSummonedRemoved(void* pThis, void* edx, void* pPacket) {
    const int slot = SummonedAvatar_Find(pThis);
    LOG_INFO("[SummonedAvatar] remove packet: summon=%p slot=%d", pThis, slot);
    if (slot >= 0) {
        SummonedAvatar_Release(pThis);
    }
    const int nRet = s_origSummonedRemoved ? s_origSummonedRemoved(pThis, edx, pPacket) : 0;
    LOG_INFO("[SummonedAvatar] remove packet done: summon=%p ret=%d", pThis, nRet);
    return nRet;
}

// ---------------------------------------------------------------------------
// 5. Installation
// ---------------------------------------------------------------------------

// Reads the rel32 of the `call` at pFn+offset and returns the callee.
//   Used for the two ZRef<CAvatar> template members, whose own byte patterns are
//   shared by every ZRef<T> instantiation and therefore not unique: the callers
//   below are unique, and the call site inside them is fixed in this build.
static void* ResolveCallTarget(unsigned char* pFn, int nOffset, const char* sTag) {
    unsigned char* pCall = pFn + nOffset;
    if (pCall[0] != 0xE8) {
        LOG_WARN("[SummonedAvatar] %s: expected call at +0x%X, found 0x%02X",
                 sTag, nOffset, pCall[0]);
        return nullptr;
    }
    const int nRel = *reinterpret_cast<int*>(pCall + 1);
    return pCall + 5 + nRel;
}

void AttachSummonedAvatarMod() {
    if (s_bInstalled) return;

    // ---- CSummoned::Init(CInPacket&) -------------------------------------
    //   mov ebp,esp? no: push ebp; mov ebp,esp; sub esp,14h; push ebx; push esi;
    //   mov esi,[ebp+0Ch]; push edi; mov edi,ecx; mov ecx,esi; call Decode2
    static const SkillGateByteCheck kInitChecks[] = {
        { 0, 0x55 }, { 1, 0x8B }, { 2, 0xEC },       // push ebp; mov ebp,esp
        { 5, 0x14 },                                 // sub esp,14h
        { 6, 0x53 }, { 7, 0x56 },                    // push ebx; push esi
        { 8, 0x8B }, { 10, 0x0C },                   // mov esi,[ebp+0Ch]
        { 23, 0x0F }, { 24, 0xBF },                  // movsx ebx,ax
    };
    void* pInitPacket = SkillGate_Find("summonedavatar.init",
        "55 8B EC 83 EC 14 53 56 8B 75 0C 57 8B F9 8B CE E8 ?? ?? ?? ?? 8B CE 0F BF D8 E8",
        kInitChecks, (int)(sizeof(kInitChecks) / sizeof(kInitChecks[0])));

    // ---- CSummoned::PrepareActionLayer -----------------------------------
    static const SkillGateByteCheck kPrepChecks[] = {
        { 10, 0x83 }, { 11, 0xEC }, { 12, 0x7C },    // sub esp,7Ch
        { 13, 0x53 }, { 14, 0x56 }, { 15, 0x57 },    // push ebx/esi/edi
        { 19, 0x8B }, { 20, 0xF1 },                  // mov esi,ecx
        { 27, 0x8B }, { 28, 0x96 },                  // mov edx,[esi+0F4h]
    };
    void* pPrepare = SkillGate_Find("summonedavatar.prepare",
        "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 EC 7C 53 56 57 8D 45 E8 8B F1 50 E8 ?? ?? ?? ?? 8B 96 F4 00 00 00",
        kPrepChecks, (int)(sizeof(kPrepChecks) / sizeof(kPrepChecks[0])));

    // ---- AvatarLook::Decode ----------------------------------------------
    void* pLookDecode = SkillGate_Find("summonedavatar.lookdecode",
        "53 55 56 57 8B 7C 24 14 8B F1 8B CF E8 ?? ?? ?? ?? 8B CF 88 46 0C E8 ?? ?? ?? ?? 0F B6 C0 8B CF",
        nullptr, 0);

    // ---- CAvatar::Init ----------------------------------------------------
    void* pAvatarInit = SkillGate_Find("summonedavatar.avatarinit",
        "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 56 8B F1 FF 75 18 8B 45 24 51 89 86 F4 10 00 00",
        nullptr, 0);

    // ---- ZRef<CAvatar>::_Alloc / Clear through unique callers -------------
    //   sub_754779 : this client's own "build a standalone CAvatar" routine,
    //                it calls _Alloc at +0x1D.
    //   sub_60A020 : calls Clear at +0x29.
    void* pHostAlloc = SkillGate_Find("summonedavatar.hostalloc",
        "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 81 EC DC 01 00 00 53 56 8B F1 57 8D BE 10 01 00 00 8B CF E8",
        nullptr, 0);
    void* pHostClear = SkillGate_Find("summonedavatar.hostclear",
        "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 EC 58 53 56 8B 75 08 57 8B F9 56 89 7D F0 E8",
        nullptr, 0);

    if (pHostAlloc) {
        void* p = ResolveCallTarget(reinterpret_cast<unsigned char*>(pHostAlloc), 0x1D, "ZRef<CAvatar>::_Alloc");
        if (p) s_pfnZRefAlloc = reinterpret_cast<fnZRefOp>(p);
    }
    if (pHostClear) {
        void* p = ResolveCallTarget(reinterpret_cast<unsigned char*>(pHostClear), 0x29, "ZRef<CAvatar>::Clear");
        if (p) s_pfnZRefClear = reinterpret_cast<fnZRefOp>(p);
    }

    // ---- CSummoned::ProcessAction ----------------------------------------
    //   Unique by its tail instruction `add dword ptr [ebx+0FCh], -30`
    //   (83 83 FC 00 00 00 E2) -- only ProcessAction has it in .text.
    void* pProcessAction = SkillGate_Find("summonedavatar.processaction",
        "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 EC 18 53 56 57 8B D9 6A 00 E8 ?? ?? ?? ?? 83 83 FC 00 00 00 E2",
        nullptr, 0);

    if (!pInitPacket || !pPrepare || !pProcessAction || !pLookDecode || !pAvatarInit ||
        !s_pfnZRefAlloc || !s_pfnZRefClear) {
        LOG_WARN("[SummonedAvatar] incomplete: init=%p prepare=%p processaction=%p look=%p "
                 "avatarInit=%p zalloc=%p zclear=%p -- module disabled",
                 pInitPacket, pPrepare, pProcessAction, pLookDecode, pAvatarInit,
                 s_pfnZRefAlloc, s_pfnZRefClear);
        return;
    }
    s_pfnProcessAction = reinterpret_cast<fnProcessAction>(pProcessAction);

    s_pfnAvatarLookDecode = reinterpret_cast<fnAvatarLookDecode>(pLookDecode);
    s_pfnCAvatarInit      = reinterpret_cast<fnCAvatarInit>(pAvatarInit);

    // The dtor is resolved lazily from the vtable (see Hook_CSummonedInitPacket);
    // hooking Init and PrepareActionLayer is what makes the mechanism work.
    SkillGate_HookAt("summonedavatar.init", pInitPacket,
                     reinterpret_cast<void**>(&s_origInitPacket),
                     CastHook(&Hook_CSummonedInitPacket));
    SkillGate_HookAt("summonedavatar.prepare", pPrepare,
                     reinterpret_cast<void**>(&s_origPrepare),
                     CastHook(&Hook_CSummonedPrepareActionLayer));
    SkillGate_HookAt("summonedavatar.processaction", pProcessAction,
                     reinterpret_cast<void**>(&s_origProcessAction),
                     CastHook(&Hook_CSummonedProcessAction));

    // ---- CSummoned removal entry (sub_7A64EB) -----------------------------
    //   Lives outside the PDB's function list, but this build's user-pool summon
    //   dispatcher (sub_938DD7, opcode 176) calls it directly, so the address is
    //   fixed for this client.  This is the reliable "the server withdrew the
    //   summon" signal; the destructor is not.
    SkillGate_HookAt("summonedavatar.removed", reinterpret_cast<void*>(0x007A64EB),
                     reinterpret_cast<void**>(&s_origSummonedRemoved),
                     CastHook(&Hook_CSummonedRemoved));

    s_bInstalled = true;
    LOG_INFO("[SummonedAvatar] installed: init=%p prepare=%p processaction=%p lookDecode=%p "
             "avatarInit=%p zalloc=%p zclear=%p",
             pInitPacket, pPrepare, pProcessAction, pLookDecode, pAvatarInit,
             s_pfnZRefAlloc, s_pfnZRefClear);
}
