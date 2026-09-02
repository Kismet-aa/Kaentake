#pragma warning(disable:4819)
// charswitch.cpp - in-game "Switch Character".
//
// The ESC main menu (CUIGameMenu) gets a 5th button (ID=1004, X=6, Y=128).
// Clicking it requests the character list (0x3713 sub=4) and the server replies
// with the account's characters on opcode 0x3715. We show a bare-layer overlay
// (custom UI, no native CLogin) listing name / level / job. Double-clicking a
// row sends 0x3713 sub=5 with the target char id; the server saves the current
// character and fakes a channel-change migrate to the same channel. After the
// client reconnects, PlayerLoggedinHandler loads the target character directly
// - no re-login, no password. See CustomPacketHandler.handleCharSwitchSelect.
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

#include "pch.h"
#include "charswitch.h"
#include "hook.h"
#include "debug.h"
#include "wvs/ctrlwnd.h"
#include "wvs/wnd.h"
#include "wvs/wndman.h"
#include "wvs/clientsocket.h"
#include "wvs/packet.h"
#include "wvs/util.h"
#include "ztl/ztl.h"
#include "ztl/zcom.h"

#include <cstdio>
#include <string>
#include <vector>
#include <windows.h>

// Native CWnd container for the switch-select overlay.
// The overlay graphics live in this window's m_pLayer, composited by CWndMan in
// the UI pass (z = kSwitchZ lands inside the UI band). Hit-testing is fully
// transparent; mouse input is forwarded from bypass.cpp instead.
class CCharSwitchWindow : public CWnd {
public:
    CCharSwitchWindow() = default;

    virtual int HitTest(int /*rx*/, int /*ry*/, CCtrlWnd** /*ppCtrl*/) override {
        return 0;
    }

    virtual void OnKey(unsigned int /*wParam*/, unsigned int /*lParam*/) override {}
    virtual void OnMouseButton(unsigned int /*msg*/, unsigned int /*wParam*/, int /*rx*/, int /*ry*/) override {}
    virtual int OnMouseMove(int /*rx*/, int /*ry*/) override { return 0; }
    virtual int OnMouseWheel(int /*rx*/, int /*ry*/, int /*nWheel*/) override { return 0; }
    virtual int OnSetFocus(int /*bFocus*/) override { return 0; }

    virtual void Draw(const RECT* pRect) override {
        CWnd::Draw(pRect);
    }

    virtual void OnDestroy() override {
        CWnd::OnDestroy();
    }
};

namespace {

// ---- protocol ----
constexpr unsigned short kOpcodeCustomPacket = 0x3713;
constexpr unsigned char  kSubTypeCharList    = 4;    // request in-game char list
constexpr unsigned char  kSubTypeSelectChar  = 5;    // pick a character to switch to
constexpr unsigned short kOpcodeCharList     = 0x3715; // server -> client char list

// ---- ESC menu 5th button ----
constexpr unsigned int kCharSwitchButtonId = 1004;
constexpr int kCharSwitchButtonX = 6;
constexpr int kCharSwitchButtonY = 128;

// ---- switch-select overlay layout ----
constexpr int kSwitchWinW = 240;
constexpr int kSwitchTitleH = 32;
constexpr int kSwitchRowH = 26;
constexpr int kSwitchFootH = 30;
constexpr int kSwitchZ = -1073343200;          // UI band (same as damage rank)
constexpr int kSwitchTextX = 12;
constexpr int kSwitchRowsY = kSwitchTitleH;

// ---- state ----
struct SwitchCharEntry {
    int charId = 0;
    int job = 0;
    int level = 0;
    std::string name;
};

CCharSwitchWindow* g_switchWnd = nullptr;
IWzGr2DLayerPtr g_switchLayer;
IWzFontPtr g_switchFontMain;
IWzFontPtr g_switchFontOutline;
std::vector<SwitchCharEntry> g_switchEntries;
bool g_switchVisible = false;
int g_switchSel = -1;
int g_switchWinH = 100;
int g_switchPosX = 0;
int g_switchPosY = 0;
DWORD g_switchLastClickMs = 0;
int g_switchLastClickRow = -1;

// ---- cave jump-back addresses ----
static uintptr_t g_pCharswitchCaveBack_OnCreate = 0;   // patch_site + 7
static uintptr_t g_pCharswitchCaveBack_OnClick = 0;     // patch_site + 9

// ============================================================================
// binary reading helpers (same layout as uiDamageRank.cpp)
// ============================================================================
uint8_t ReadU8(const uint8_t*& p) {
    const uint8_t v = *p;
    p += 1;
    return v;
}

uint16_t ReadU16(const uint8_t*& p) {
    const uint16_t v = *reinterpret_cast<const uint16_t*>(p);
    p += 2;
    return v;
}

uint32_t ReadU32(const uint8_t*& p) {
    const uint32_t v = *reinterpret_cast<const uint32_t*>(p);
    p += 4;
    return v;
}

std::string ReadStr(const uint8_t*& p) {
    const uint16_t len = ReadU16(p);
    if (len == 0) {
        return std::string();
    }
    std::string s(reinterpret_cast<const char*>(p), reinterpret_cast<const char*>(p) + len);
    p += len;
    return s;
}

// ============================================================================
// text / font helpers
// ============================================================================
std::wstring SwitchToWide(const std::string& s) {
    if (s.empty()) {
        return std::wstring();
    }
    const int len = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, nullptr, 0);
    if (len <= 0) {
        return std::wstring();
    }
    std::wstring w(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, &w[0], len);
    w.resize(static_cast<size_t>(len) - 1);
    return w;
}

bool SwitchCreateFontObject(IWzFontPtr& outFont, const wchar_t* face, unsigned long color) {
    if (outFont) {
        return true;
    }
    PcCreateObject<IWzFontPtr>(L"Canvas#Font", outFont, nullptr);
    if (!outFont) {
        return false;
    }
    Ztl_variant_t style = L"B";
    auto fnCreate =
            reinterpret_cast<HRESULT(__thiscall*)(IWzFont*, Ztl_bstr_t, unsigned long, unsigned long, const Ztl_variant_t&)>(
                    0x0046341A);
    return SUCCEEDED(fnCreate(outFont, Ztl_bstr_t(face), 12, color, style));
}

bool SwitchEnsureFonts() {
    if (g_switchFontMain && g_switchFontOutline) {
        return true;
    }
    const bool outlineOk = SwitchCreateFontObject(g_switchFontOutline, L"Arial", 0xFF000000);
    const bool mainOk = SwitchCreateFontObject(g_switchFontMain, L"Arial", 0xFFFFFFFF);
    return outlineOk && mainOk;
}

void SwitchDrawOutlinedText(IWzCanvasPtr canvas, int x, int y, const std::wstring& text) {
    if (!canvas || !g_switchFontMain || !g_switchFontOutline || text.empty()) {
        return;
    }
    Ztl_bstr_t zText(text.c_str());
    Ztl_variant_t alpha(static_cast<long>(180));
    canvas->DrawTextA(x - 1, y - 1, zText, g_switchFontOutline, alpha);
    canvas->DrawTextA(x - 1, y, zText, g_switchFontOutline, alpha);
    canvas->DrawTextA(x - 1, y + 1, zText, g_switchFontOutline, alpha);
    canvas->DrawTextA(x, y - 1, zText, g_switchFontOutline, alpha);
    canvas->DrawTextA(x, y + 1, zText, g_switchFontOutline, alpha);
    canvas->DrawTextA(x + 1, y - 1, zText, g_switchFontOutline, alpha);
    canvas->DrawTextA(x + 1, y, zText, g_switchFontOutline, alpha);
    canvas->DrawTextA(x + 1, y + 1, zText, g_switchFontOutline, alpha);
    canvas->DrawTextA(x, y, zText, g_switchFontMain);
}

std::wstring SwitchJobName(int job) {
    const int branch = job / 100;
    switch (branch) {
        case 1: return L"Warrior";
        case 2: return L"Mage";
        case 3: return L"Bowman";
        case 4: return L"Thief";
        case 5: return L"Pirate";
        default: return L"Beginner";
    }
}

int SwitchWindowHeight() {
    return kSwitchTitleH + static_cast<int>(g_switchEntries.size()) * kSwitchRowH + kSwitchFootH;
}

// ============================================================================
// outbound packets
// ============================================================================
void SendCharSwitchRequest() {
    if (!CClientSocket::IsInstantiated()) {
        LOG_WARN("[CharSwitch] CClientSocket not instantiated, skip");
        return;
    }
    COutPacket packet(kOpcodeCustomPacket);
    packet.Encode1(kSubTypeCharList);
    CClientSocket::GetInstance()->SendPacket(packet);
    LOG_INFO("[CharSwitch] sent char-list request, opcode=0x3713 sub=%u", kSubTypeCharList);
}

void SendCharSwitchSelect(int charId) {
    if (!CClientSocket::IsInstantiated()) {
        LOG_WARN("[CharSwitch] CClientSocket not instantiated, skip");
        return;
    }
    COutPacket packet(kOpcodeCustomPacket);
    packet.Encode1(kSubTypeSelectChar);
    packet.Encode4(static_cast<unsigned int>(charId));
    CClientSocket::GetInstance()->SendPacket(packet);
    LOG_INFO("[CharSwitch] sent select char id=%d, opcode=0x3713 sub=%u", charId, kSubTypeSelectChar);
}

// ============================================================================
// overlay UI
// ============================================================================
IWzCanvasPtr SwitchBuildCanvas() {
    SwitchEnsureFonts();

    IWzCanvasPtr canvas;
    PcCreateObject<IWzCanvasPtr>(L"Canvas", canvas, nullptr);
    if (!canvas) {
        return IWzCanvasPtr();
    }

    const int h = SwitchWindowHeight();
    canvas->Create(kSwitchWinW, h, vtMissing, vtMissing);

    // background
    canvas->DrawRectangle(0, 0, kSwitchWinW, h, 0xE8000000);

    // title
    SwitchDrawOutlinedText(canvas, kSwitchTextX, 8, L"Switch Character");

    // rows
    int y = kSwitchRowsY;
    for (size_t i = 0; i < g_switchEntries.size(); ++i) {
        const SwitchCharEntry& e = g_switchEntries[i];
        if (static_cast<int>(i) == g_switchSel) {
            canvas->DrawRectangle(2, y, kSwitchWinW - 2, y + kSwitchRowH, 0x501010FF);
        }
        std::wstring name = SwitchToWide(e.name);
        if (name.empty()) {
            name = L"(unknown)";
        }
        wchar_t buf[160] = {};
        swprintf_s(buf, L"%ls   Lv.%d  %ls", name.c_str(), e.level, SwitchJobName(e.job).c_str());
        SwitchDrawOutlinedText(canvas, kSwitchTextX, y + 6, buf);
        y += kSwitchRowH;
    }

    // cancel
    SwitchDrawOutlinedText(canvas, kSwitchTextX, h - kSwitchFootH + 5, L"[ Cancel ]");
    return canvas;
}

void SwitchRedraw() {
    if (!g_switchLayer) {
        return;
    }
    IWzCanvasPtr canvas = SwitchBuildCanvas();
    if (!canvas) {
        return;
    }
    g_switchLayer->RemoveCanvas(0);
    g_switchLayer->InsertCanvas(canvas, 0, 255, 255, 100, 100);
    if (g_switchWnd) {
        g_switchWnd->InvalidateRect(nullptr);
    }
}

bool SwitchOpen(const std::vector<SwitchCharEntry>& entries) {
    if (entries.empty()) {
        return false;
    }
    g_switchEntries = entries;
    g_switchSel = -1;
    g_switchLastClickRow = -1;
    g_switchLastClickMs = 0;
    g_switchWinH = SwitchWindowHeight();
    g_switchPosX = (800 - kSwitchWinW) / 2;
    g_switchPosY = (600 - g_switchWinH) / 2;

    if (!g_switchWnd) {
        g_switchWnd = new CCharSwitchWindow();
    }
    if (!g_switchLayer) {
        CWnd::CreateWnd(g_switchWnd, g_switchPosX, g_switchPosY, kSwitchWinW, g_switchWinH,
                        kSwitchZ, 1, nullptr, 0);
        g_switchLayer = g_switchWnd->GetLayer();
        if (!g_switchLayer) {
            return false;
        }
    }

    g_switchLayer->width = kSwitchWinW;
    g_switchLayer->height = g_switchWinH;
    g_switchWnd->MoveWnd(g_switchPosX, g_switchPosY);

    g_switchVisible = true;
    if (g_switchLayer) {
        g_switchLayer->visible = 1;
    }
    SwitchRedraw();
    return true;
}

void SwitchClose() {
    g_switchVisible = false;
    g_switchEntries.clear();
    g_switchSel = -1;
    g_switchLastClickRow = -1;
    if (g_switchLayer) {
        g_switchLayer->visible = 0;
    }
}

} // namespace

// ============================================================================
// button handlers (called from naked caves, C linkage)
// ============================================================================
extern "C" void __cdecl charswitch_OnFifthButtonClick(int pMenuThis) {
    // 1. Ask the server for the account's character list (0x3713 sub=4).
    SendCharSwitchRequest();

    // 2. Close the ESC menu (CWnd::Destroy via vtable[13]) so the overlay is visible.
    if (pMenuThis) {
        void** vtable = *reinterpret_cast<void***>(reinterpret_cast<void*>(pMenuThis));
        reinterpret_cast<void(__thiscall*)(void*, int)>(vtable[13])(reinterpret_cast<void*>(pMenuThis), 1);
        LOG_INFO("[CharSwitch] menu Destroy(1) called");
    }
}

extern "C" void __cdecl charswitch_CreateFifthButton(int pMenuThis) {
    if (!pMenuThis) {
        return;
    }
    LOG_INFO("[CharSwitch] Create5th enter this=0x%08X", pMenuThis);

    void* pMem = ZAllocEx<ZAllocAnonSelector>::s_Alloc(0x5A4);
    if (!pMem) {
        LOG_WARN("[CharSwitch] ZAlloc failed for CtrlButton, skip");
        return;
    }

    CCtrlButton* pBtn = new (pMem) CCtrlButton();
    if (!pBtn) {
        return;
    }
    LOG_INFO("[CharSwitch] Create5th ctor ok vtab=0x%08X", *(reinterpret_cast<uintptr_t*>(pBtn)));

    // Button image UOL: reuse native BtChannel (StringPool SP_2208=0x8A0).
    typedef void* (__thiscall* t_StringPoolGetInstance)(void);
    typedef void* (__thiscall* t_StringPoolGetStringW)(void*, void*, unsigned int);
    char sUolRaw[4] = {0, 0, 0, 0};
    void* pPool = reinterpret_cast<t_StringPoolGetInstance>(0x0079E805)();
    reinterpret_cast<t_StringPoolGetStringW>(0x00406276)(pPool, sUolRaw, 0x8A0);

    int v33[4] = {1, 0, 0, 0};
    v33[3] = *reinterpret_cast<int*>(sUolRaw);
    void** ppVtab = *reinterpret_cast<void***>(pBtn);
    typedef void(__thiscall* fnCreateCtrl_t)(void*, int, unsigned int, int, int, int, void*);
    fnCreateCtrl_t pCreateCtrl = reinterpret_cast<fnCreateCtrl_t>(ppVtab[8]);
    pCreateCtrl(pBtn, pMenuThis, kCharSwitchButtonId, kCharSwitchButtonX, kCharSwitchButtonY, 0, v33);
    LOG_INFO("[CharSwitch] Create5th CreateCtrl ok");
}

// cave 1: CUIGameMenu::OnCreate @0x84A176 (7 bytes).
//   ebx = this. Restore the 7 overwritten bytes, create the 5th button,
//   jump back to site+7 so native code sets ecx=this and calls ResetButtonState.
__declspec(naked) void charswitch_OnCreate_cave() {
    __asm {
        or [ebx + 0xFC], 0xFFFFFFFF
        mov dword ptr [ebx + 0xF4], 1
        mov [ebx + 0xF8], edi
        mov eax, ebx
        push eax
        call charswitch_CreateFifthButton
        add esp, 4
        mov eax, g_pCharswitchCaveBack_OnCreate
        jmp eax
    }
}

// cave 2: vtable[32] = 0x84A49C button click handler (9 bytes).
//   esp+4 = a2 (button ID, thiscall). a2==1004 -> our handler, ret 4.
//   else restore `mov eax,[esp+4]; cmp eax,1000` and jump to +9 (native jb).
__declspec(naked) void charswitch_OnClick_cave_safe() {
    __asm {
        cmp dword ptr [esp + 4], 1004
        jne loc_back_to_native

        push ecx
        call charswitch_OnFifthButtonClick
        add esp, 4
        xor eax, eax
        ret 4

    loc_back_to_native:
        mov eax, dword ptr [esp + 4]
        cmp eax, 1000
        jmp dword ptr [g_pCharswitchCaveBack_OnClick]
    }
}

namespace {

// ============================================================================
// patch installation (signature scan, no hard-coded RVA)
// ============================================================================
void InstallCharSwitchPatches() {
    // Cave-1: CUIGameMenu::OnCreate @0x84A176 (7 bytes).
    void* pOnCreateSite = GetAddressByPatternQuiet(NULL,
        "83 8B ?? ?? ?? ?? ?? 8B CB C7 83");
    if (pOnCreateSite) {
        g_pCharswitchCaveBack_OnCreate = reinterpret_cast<uintptr_t>(pOnCreateSite) + 7;
        CodeCave(reinterpret_cast<uintptr_t>(pOnCreateSite),
                 reinterpret_cast<uintptr_t>(&charswitch_OnCreate_cave),
                 7);
        LOG_INFO("[CharSwitch] cave-1 installed at 0x%08X (back=0x%08X)",
                 reinterpret_cast<uintptr_t>(pOnCreateSite),
                 g_pCharswitchCaveBack_OnCreate);
    } else {
        LOG_WARN("[CharSwitch] cave-1 pattern not found, skip");
    }

    // Cave-2: vtable[32]=0x84A49C button click handler (9 bytes).
    void* pOnClickSite = GetAddressByPatternQuiet(NULL,
        "8B 44 24 04 3D E8 03 00 00 72 14 3D EC 03 00 00 73 0D 05 18 FC FF FF 89 81 FC 00 00 00");
    if (pOnClickSite) {
        g_pCharswitchCaveBack_OnClick = reinterpret_cast<uintptr_t>(pOnClickSite) + 9;
        CodeCave(reinterpret_cast<uintptr_t>(pOnClickSite),
                 reinterpret_cast<uintptr_t>(&charswitch_OnClick_cave_safe),
                 9);
        LOG_INFO("[CharSwitch] cave-2 installed at 0x%08X (back=0x%08X)",
                 reinterpret_cast<uintptr_t>(pOnClickSite),
                 g_pCharswitchCaveBack_OnClick);
    } else {
        LOG_WARN("[CharSwitch] cave-2 pattern not found, skip");
    }
}

} // namespace

// ============================================================================
// inbound 0x3715 char-list reply (routed by PacketDispatcher)
// ============================================================================
void CharSwitch_HandleInbound(CInPacket* packet) {
    if (!packet) {
        return;
    }
    const uint8_t* p = packet->CurrentPublic();

    const uint16_t opcode = ReadU16(p);
    if (opcode != kOpcodeCharList) {
        return;
    }

    const uint8_t count = ReadU8(p);
    std::vector<SwitchCharEntry> entries;
    entries.reserve(count);
    for (uint8_t i = 0; i < count; ++i) {
        SwitchCharEntry e;
        e.charId = static_cast<int>(ReadU32(p));
        e.job = static_cast<int>(ReadU32(p));
        e.level = static_cast<int>(ReadU32(p));
        e.name = ReadStr(p);
        entries.push_back(e);
    }
    LOG_INFO("[CharSwitch] char-list received, count=%u", count);

    if (SwitchOpen(entries)) {
        LOG_INFO("[CharSwitch] switch overlay opened");
    } else {
        LOG_WARN("[CharSwitch] switch overlay open failed (empty list?)");
    }
}

// ============================================================================
// mouse forwarding from bypass.cpp
// ============================================================================
bool CharSwitch_HandleMouseMessage(UINT msg, WPARAM wParam, LPARAM lParam, LRESULT* /*plResult*/) {
    if (!g_switchVisible) {
        return false;
    }
    if (msg != WM_LBUTTONDOWN) {
        return false;
    }

    const int screenX = static_cast<short>(lParam & 0xFFFF);
    const int screenY = static_cast<short>((lParam >> 16) & 0xFFFF);
    const int localX = screenX - g_switchPosX;
    const int localY = screenY - g_switchPosY;

    if (localX < 0 || localY < 0 || localX >= kSwitchWinW || localY >= g_switchWinH) {
        return false;
    }

    // cancel button
    if (localY >= g_switchWinH - kSwitchFootH) {
        SwitchClose();
        return true;
    }

    // row hit
    const int row = (localY - kSwitchRowsY) / kSwitchRowH;
    if (row < 0 || row >= static_cast<int>(g_switchEntries.size())) {
        return true;
    }

    const DWORD now = GetTickCount();
    if (row == g_switchLastClickRow && now - g_switchLastClickMs < 500) {
        // double-click: switch to this character
        SendCharSwitchSelect(g_switchEntries[row].charId);
        SwitchClose();
        LOG_INFO("[CharSwitch] switching to char id=%d", g_switchEntries[row].charId);
    } else {
        g_switchSel = row;
        g_switchLastClickRow = row;
        g_switchLastClickMs = now;
        SwitchRedraw();
    }
    return true;
}

// ============================================================================
// entry point (called from hook.h AttachClientHooks)
// ============================================================================
void AttachCharSwitchMod() {
    InstallCharSwitchPatches();
}
