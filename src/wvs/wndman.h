#pragma once
#include "constants.h"
#include "hook.h"
#include "wvs/wnd.h"
#include "wvs/util.h"
#include "ztl/ztl.h"
#include <windows.h>

class CWndMan : public CWnd, public TSingleton<CWndMan, 0x00BEC20C> {
public:
    inline static ZList<CWnd*>& ms_lpWindow = *reinterpret_cast<ZList<CWnd*>*>(0x00BF1648);
    inline static IWzVector2DPtr ms_pOrgWindowEx[UIOrigin::Origin_NUM];
    inline static IWzVector2DPtr ms_pOrgStatusBar;
    inline static IWzVector2DPtr ms_pOrgScreenMsg;
    inline static IWzVector2DPtr ms_pOrgQuickSlot;

    MEMBER_AT(IWzVector2DPtr, 0xDC, m_pOrgWindow)

    // bypass.cpp
    MEMBER_HOOK(int, 0x009E7D77, TranslateMessage, UINT& msg, WPARAM& wParam, LPARAM& lParam, LRESULT* plResult);

    // resolution.cpp
    MEMBER_HOOK(void, 0x009E2C42, Constructor, HWND hWnd)
    MEMBER_HOOK(void, 0x009E3026, Destructor)
    MEMBER_HOOK(IWzVector2DPtr*, 0x0048BBA5, GetOrgWindow, IWzVector2DPtr* result)

    IWzVector2DPtr& GetOrgWindowEx(CWnd::UIOrigin org) {
        return ms_pOrgWindowEx[org];
    }
    // Native hit-test entry used by CWndMan::ProcessMouse itself:
    // returns the top-most native window handler at (x, y), or null.
    void* GetHandlerFromPoint(long x, long y) {
        return reinterpret_cast<void*(__thiscall*)(CWndMan*, long, long)>(0x009E42B2)(this, x, y);
    }
    // 0x009E311B CWndMan::GetCursorPos: cursor position in the same UI space
    // that ProcessMouse feeds into GetHandlerFromPoint.
    void GetCursorPosUI(POINT* pt, int b) {
        reinterpret_cast<void(__thiscall*)(CWndMan*, POINT*, int)>(0x009E311B)(this, pt, b);
    }
    // True if any native window currently sits under the cursor. Used by the
    // bare-layer HUD buttons so a native window covering them (expanded chat
    // panel etc.) also swallows their clicks, matching native z-order.
    static bool IsCursorOverNativeWnd() {
        if (!IsInstantiated()) return false;
        CWndMan* pMan = GetInstance();
        POINT pt{ 0, 0 };
        pMan->GetCursorPosUI(&pt, 0);
        return pMan->GetHandlerFromPoint(pt.x, pt.y) != nullptr;
    }
    void ResetOrgWindow() {
        m_pOrgWindow->origin = static_cast<IUnknown*>(get_gr()->center);
        m_pOrgWindow->RelMove(-(get_screen_width() / 2), -(get_screen_height() / 2) - get_adjust_cy());
        for (int i = 0; i < UIOrigin::Origin_NUM; ++i) {
            int nX = -(get_screen_width() / 2);
            if (i % 3 == 1) {
                nX += (get_screen_width() - 800) / 2;
            } else if (i % 3 == 2) {
                nX += (get_screen_width() - 800);
            }
            int nY = -(get_screen_height() / 2) - get_adjust_cy();
            if (i / 3 == 1) {
                nY += (get_screen_height() - 600) / 2;
            } else if (i / 3 == 2) {
                nY += (get_screen_height() - 600);
            }
            ms_pOrgWindowEx[i]->origin = static_cast<IUnknown*>(get_gr()->center);
            ms_pOrgWindowEx[i]->RelMove(nX, nY);
        }
        if (CONSTANTS_CENTER_STATUSBAR) {
            ms_pOrgStatusBar->origin = static_cast<IUnknown*>(ms_pOrgWindowEx[Origin_CB]);
            ms_pOrgScreenMsg->origin = static_cast<IUnknown*>(ms_pOrgWindowEx[Origin_CB]);
            ms_pOrgQuickSlot->origin = static_cast<IUnknown*>(ms_pOrgWindowEx[Origin_CB]);
        } else {
            ms_pOrgStatusBar->origin = static_cast<IUnknown*>(ms_pOrgWindowEx[Origin_LB]);
            ms_pOrgScreenMsg->origin = static_cast<IUnknown*>(ms_pOrgWindowEx[Origin_RB]);
            ms_pOrgQuickSlot->origin = static_cast<IUnknown*>(ms_pOrgWindowEx[Origin_LB]);
            
            int nQuickSlotOffsetX = 0;
            int nQuickSlotOffsetY = 0;
            int nWidth = get_screen_width();
            int nHeight = get_screen_height();
            
            if (nWidth <= 800 && nHeight <= 600) {
                nQuickSlotOffsetX = 8;
                nQuickSlotOffsetY = 0;
            } else if (nWidth <= 1024 && nHeight <= 768) {
                nQuickSlotOffsetX = 160;
                nQuickSlotOffsetY = 74;
            } else if (nWidth <= 1366 && nHeight <= 768) {
                nQuickSlotOffsetX = 149;
                nQuickSlotOffsetY = 74;
            } else if (nWidth <= 1600 && nHeight <= 900) {
                nQuickSlotOffsetX = 149;
                nQuickSlotOffsetY = 74;
            } else {
                nQuickSlotOffsetX = 149;
                nQuickSlotOffsetY = 74;
            }
            
            ms_pOrgScreenMsg->RelMove(0, -10);
            ms_pOrgQuickSlot->RelMove(nQuickSlotOffsetX, nQuickSlotOffsetY);
        }
    }
};