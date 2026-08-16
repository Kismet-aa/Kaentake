#pragma once
// ============================================================
// damageskin_share.h -- cross-TU access surface for damage skins.
//
// The cashshop damage-skin page (cashshopwnd.cpp) reuses the skin
// data already loaded by damageskin.cpp (skin ids / owned set /
// WZ thumbnails / active id) instead of keeping a second catalog.
//
// All functions forward to the rendering engine inside damageskin.cpp;
// the old apply/purchase packets (0x110 / 0x111) are reused as-is, no
// new packet is introduced. This file only declares the interface and
// keeps it pure ASCII so it can be #included from either GBK or UTF-8
// translation units without encoding issues.
// ============================================================
#include <vector>
#include <string>

#include "WzLib/IWzCanvas.h"  // IWzCanvasPtr is the global _com_ptr_t smart pointer.

namespace DamageSkinShare {

// Catalog bucket for the damage-skin page, aligned with the server
// cashshop_window_damageskin table.
constexpr int kDamageTab = 99;
constexpr int kDamageCat = 1;

// All loaded damage skin ids (order matches server side).
const std::vector<int>& GetSkinIds();

// Whether the given skin has been purchased (reads g_vOwnedSkins).
bool IsOwned(int skinId);

// The currently applied damage skin id (reads g_nDamageSkin).
int GetActiveSkin();

// Whether this skin has a loadable thumbnail frame (NoRed0 present).
bool HasThumb(int skinId);

// Draw the skin thumbnail (NoRed0/"8" frame) scaled to fit maxW x maxH,
// centered at the (x, y) top-left origin of the destination canvas.
// Returns true when a thumbnail was actually drawn.
bool DrawThumb(IWzCanvasPtr c, int skinId, int x, int y, int maxW, int maxH);

// Purchase (0x111) / apply (0x110). Forwarded to the existing engine
// senders; the apply path also triggers a server round-trip that ends
// with the client updating g_nDamageSkin to make it take effect.
void SendPurchase(int skinId);
void SendApply(int skinId);

// Local-only apply: immediately switches the active skin used by the
// render hooks without waiting for the server. Used by the cashshop
// page after a successful 0x172 result so the effect is instant.
void SetActive(int skinId);

// Local-only ownership flag: marks a skin as owned so the cashshop page
// reflects the new "owned" state immediately after a purchase, before the
// server's result round-trip arrives. Idempotent.
void MarkOwned(int skinId);

// Full replacement of the owned list. Called by the cashshop page when the
// server pushes the authoritative owned list (0x3731 RESP_DAMAGE_OWNED),
// replacing any session-local state so the DB stays the single source.
void ReplaceOwned(const std::vector<int>& owned);

}  // namespace DamageSkinShare
