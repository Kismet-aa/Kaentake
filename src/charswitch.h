#pragma once

class CInPacket;

// charswitch.h - in-game "Switch Character".
//
// The ESC main menu (CUIGameMenu) gets a 5th button (ID=1004, X=6, Y=128).
// Clicking it requests the character list (0x3713 sub=4) and the server replies
// with the account's characters on opcode 0x3715. We show a bare-layer overlay
// (custom UI, no native CLogin) listing name / level / job. Double-clicking a
// row sends 0x3713 sub=5 with the target char id; the server saves the current
// character and fakes a channel-change migrate to the same channel. After the
// client reconnects, PlayerLoggedinHandler loads the target character directly
// - no re-login, no password.
//
// Patch anchors (IDA v83 i64):
//   * CUIGameMenu::OnCreate @0x84A176 (7 bytes `83 8B ?? ?? ?? ?? ??`),
//     CodeCave 7 bytes: restore original instructions, create the 5th button,
//     jump back to site+7 (native sets ecx=this and calls ResetButtonState).
//   * vtable[32]=0x84A49C button click handler, CodeCave 9 bytes
//     (`8B 44 24 04 3D E8 03 00 00 72`): intercept a2==1004, else restore
//     `mov eax,[esp+4]; cmp eax,1000` and jump back to +9.
//
// Both patches are located by signature scan, never hard-coded RVA.
// Mouse input for the overlay is forwarded by bypass.cpp
// (CWndMan::TranslateMessage_hook -> CharSwitch_HandleMouseMessage).
//
// ASCII comments only (source encoding safety).

// Called from hook.h AttachClientHooks() during startup.
void AttachCharSwitchMod();

// Inbound 0x3715 char-list reply (routed by PacketDispatcher).
void CharSwitch_HandleInbound(CInPacket* p);

// Mouse forwarding from bypass.cpp; returns true if the overlay consumed it.
bool CharSwitch_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* plResult);
