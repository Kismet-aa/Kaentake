#pragma once
// ---------------------------------------------------------------------------
// wvs/weather_shared.h -- unified shared header for the weather / day-night
// system (ported from MapleMoon's split client/weather.h + integration/wvs-*.h.snippet
// + hair-sway avatar offsets).
//
// This is the single include the weather*.cpp and hairsway.cpp files use instead
// of the three separate package headers. It reuses kaentake's existing
// wvs/packet.h (bounded Decode / Peek2) and wvs/avatar.h (m_avatarLook@0x4,
// m_pLayerUnderFace@0x10C8) and adds only the field/world glue that the package
// declared in its field snippet.
//
// ALL hook addresses below were verified against Angel.exe (base 0x400000) via
// ida-pro-mcp. The CField 0x5Bxxxx hooks live inside symbol-less functions in our
// IDB, so they are taken from MapleMoon's snippet and annotated accordingly.
// ---------------------------------------------------------------------------
#include "hook.h"
#include "wvs/field.h"
#include "wvs/packet.h"
#include "wvs/avatar.h"
#include "ztl/ztl.h"
#include <windows.h>

// Forward declarations for types that live in other translation units /
// WzLib headers pulled in by pch.h at build time. Kept minimal so this header
// is self-contained for the weather .cpp files (mirrors MapleMoon's snippet).
class CWvsContext;
class CNpcPool;
struct IWzGr2D;
struct IWzGr2DLayer;
template <typename T> struct ZRef;
using IWzGr2DLayerPtr = ZRef<IWzGr2DLayer>;
using IWzGr2DPtr = ZRef<IWzGr2D>;
using IWzPropertyPtr = ZRef<void>;
class Ztl_variant_t;


// ---- world / context glue (from integration/wvs-field.h.snippet) ----

// CWvsContext singleton (kaentake already uses 0x00BE7918 for the dispatcher).
inline CWvsContext* WvsContext_Instance() {
    return *reinterpret_cast<CWvsContext**>(0x00BE7918);
}

// Field backup used by the weather mod when it swaps the rendered field. The
// real functions live in CWvsContext at these verified offsets.
inline void WvsContext_GenerateBackupFieldData() {
    return reinterpret_cast<void(__thiscall*)(CWvsContext*)>(0x0044C8E6)(
        WvsContext_Instance());
}
inline void WvsContext_RestoreBackupFieldData() {
    return reinterpret_cast<void(__thiscall*)(CWvsContext*)>(0x0044C9F4)(
        WvsContext_Instance());
}

// CClientSocket::ProcessPacket host pointer (kaentake's PacketDispatcher already
// detours 0x004965F1; this is the same site, used by weather's own dispatcher).
static constexpr auto CClientSocket_ProcessPacket_with_ctx =
    reinterpret_cast<void(__thiscall*)(void*, void*)>(0x004965F1);

// User pool of the current field (CNpcPool::OnNpcEnterField is 0x006D9993).
inline CNpcPool* get_user_pool() {
    CField* pField = get_field();
    return *reinterpret_cast<CNpcPool**>(reinterpret_cast<uintptr_t>(pField) + 0x1A8);
}

// IWzGr2D render context (CreateLayer is 0x00426C7E, verified).
inline IWzGr2DPtr& get_gr() {
    return *reinterpret_cast<IWzGr2DPtr*>(0x00BDF430);
}

// IWzGr2D::CreateLayer signature (verified: nLeft,nTop,uWidth,uHeight,z,vCanvas,dwFilter).
using IWzGr2D_CreateLayer_t = IWzGr2DLayerPtr(__thiscall*)(IWzGr2D*, int, int, int, int, int,
                                                           const Ztl_variant_t&, int);
static constexpr uintptr_t IWZGR2D_CREATELAYER = 0x00426C7E;
