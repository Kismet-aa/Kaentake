#include "pch.h"
#include "hook.h"

#include "uiDamageRank.h"
#include "wvs/field.h"
#include <windows.h>


namespace {

auto CFieldOnKey = CField::OnKey;

void __fastcall CFieldOnKey_hook(
        CField* pThis,
        void* _EDX,
        unsigned int wParam,
        int lParam) {
    const bool isKeyUp = (lParam & 0x80000000) != 0;
    const bool wasAlreadyDown = (lParam & 0x40000000) != 0;

    if (wParam == VK_F12 && !isKeyUp && !wasAlreadyDown) {
        auto& ui = CUIDamageRank::GetInstance();

        const bool wasVisible = ui.IsVisible();

        CUIDamageRank::ToggleByHotkey();

        // Play only when F12 opens the UI from hidden state.
        if (!wasVisible && ui.IsVisible()) {
            CUIDamageRank::PlayUISound(L"MenuUp");
        }

        return;
    }

    CFieldOnKey(pThis, wParam, lParam);
}
} // namespace

void AttachF12test() {
    // Mouse input for the damage-rank UI is now delivered by native CWndMan
    // routing through its CWnd hit shell (uiDamageRank.cpp). The old
    // CField::OnMouseButton / OnMouseMove / CWnd::OnMouseWheel hooks are gone.
    ATTACH_HOOK(CFieldOnKey, CFieldOnKey_hook);
}
