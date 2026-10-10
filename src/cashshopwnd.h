#pragma once

// ============================================================
// cashshopwnd.h — shared surface of the standalone Cash Shop window.
//
// See cashshopwnd.cpp for the design. Only the opcode pair and the three entry
// points PacketDispatcher.cpp / bypass.cpp / hook.h need are declared here, which
// is the same split setitem.h and equiproll.h use.
// ============================================================

class CInPacket;

// Custom opcode pair, this project 0x372x block. The block was full through 0x372F
// (BAG_WINDOW 0x3724/5, SET_ITEM 0x3726/7, EQUIP_ROLL 0x3728/9, GACHAPON 0x372A,
// BEAUTY 0x372C/D, WEAPON_TINT 0x372E/F), so this is the next free pair under the
// even = request / odd = reply convention. 0x372B is free but odd and so cannot be
// a CP. Server halves are net.opcodes.RecvOpcode.CASHSHOP_WINDOW_ACTION /
// SendOpcode.CASHSHOP_WINDOW_SYNC — equal only by convention, nothing enforces it,
// so change both sides or neither.
static constexpr unsigned short kCashShopActionOpcode = 0x3730;   // client -> server
static constexpr unsigned short kCashShopSyncOpcode   = 0x3731;   // server -> client

// Routed from PacketDispatcher.cpp. Runs on the RECEIVE thread: it only fills the
// catalog under a mutex and raises a flag, it never touches the window.
void CashShopWnd_HandleSync(CInPacket* pPacket);

// Ask the server to open the windowed shop (e.g. via the GM command). The server replies
// with the full state (Open+Index+Cash) and the window appears on the next main-thread Tick.
namespace CashShopWnd {
    void SendOpenRequest();
}

// Open the windowed shop and jump straight to the damage-skin sub page (tab 99, cat 1).
// Driven by the left-side cash-shop button: clicking its hover icon opens the shop already
// on the damage-skin page so the player never has to navigate there by hand.
void OpenToDamageSkin();

// Per-frame driver from CWvsApp::CallUpdate_hook (bypass.cpp). Creating a CWnd is a
// main-thread job, so the server's "open" arrives as a flag and is acted on here.
void CashShopWnd_Tick();

// 窗口是否开着（HUD 左侧按钮在商城界面时需要静默，见 hudbuttons/battlestats 的门禁）
bool CashShopWnd_IsOpen();

// From bypass.cpp CWvsApp::Run_hook's Win32-message branch: forwards WM_IME_CHAR /
// WM_CHAR characters to the search box so CJK input works. The game's own
// ISMsgProc pipeline (DInput -> ISMsgProc) carries no WM_CHAR at all, so without
// this the box can never receive a composed character.
bool CashShopWnd_SearchActive();
void CashShopWnd_HandleChar(unsigned int wParam, bool bImeChar);
