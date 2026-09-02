#pragma warning(disable: 4819)
#include "pch.h"
#include "hook.h"
#include "constants.h"
#include "wvs/wvsapp.h"
#include "wvs/wndman.h"
#include "wvs/stage.h"
#include "wvs/packet.h"
#include "wvs/exception.h"
#include "wvs/util.h"
#include "wvs/tooltip.h"
#include "ztl/ztl.h"
#include "wvs/clientsocket.h"
#include "uiDamageRank.h"
#include "hudbuttons.h"
#include "cashshopwnd.h"

#include <windows.h>
#include <comdef.h>

#pragma comment(lib, "winmm.lib")
#pragma warning(disable : 4996)
extern bool DamageRank_HandleMouseMessage(
        UINT msg,
        WPARAM wParam,
        LPARAM lParam,
        LRESULT* plResult);

extern void CheckinButton_Update();

namespace {

struct ISMSG {
    unsigned int message;
    unsigned int wParam;
    int lParam;
};

class CInputSystem : public TSingleton<CInputSystem, 0x00BEC33C> {
};
static bool GetDamageRankWheelCursorPoint(POINT& pt) {
    auto inputSystem = CInputSystem::GetInstance();
    if (!inputSystem) {
        return false;
    }

    using GetCursorPosFn = void(__thiscall*)(CInputSystem*, POINT*);
    auto fnGetCursorPos =
            reinterpret_cast<GetCursorPosFn>(0x0059A388);

    pt.x = 0;
    pt.y = 0;
    fnGetCursorPos(inputSystem, &pt);

    return true;
}

static void ClearDamageRankFocus(CWndMan* wndMan) {
    if (!wndMan) {
        return;
    }

    using SetFocusFn = void(__thiscall*)(CWndMan*, void*);
    auto fnSetFocus = reinterpret_cast<SetFocusFn>(0x009E3264);

    fnSetFocus(wndMan, nullptr);
}
class CConfig : public TSingleton<CConfig, 0x00BEBF9C> {
};

class CActionMan : public TSingleton<CActionMan, 0x00BE78D4> {
};

} // anonymous namespace

void CClientSocket::Connect_hook(const CONNECTCONTEXT& ctx) {
    Connect(this, ctx);
}

void CWvsApp::Constructor_hook() {
    LOG_INFO("CWvsApp::CWvsApp");
    ms_pInstance = this;
    m_hWnd = nullptr;
    m_bPCOMInitialized = 0;
    m_hHook = nullptr;
    m_tUpdateTime = 0;
    m_bFirstUpdate = 1;
    construct(&m_sCmdLine);
    m_nGameStartMode = 0;
    m_bAutoConnect = 1;
    m_bShowAdBalloon = 0;
    m_bExitByTitleEscape = 0;
    m_hrZExceptionCode = S_OK;
    m_hrComErrorCode = S_OK;

    m_nGameStartMode = 2;
    m_dwMainThreadId = GetCurrentThreadId();

    OSVERSIONINFOA ovi;
    ovi.dwOSVersionInfoSize = 148;
    GetVersionExA(&ovi);
    m_bWin9x = ovi.dwPlatformId == 1;
    if (ovi.dwMajorVersion >= 6 && !m_nGameStartMode) {
        m_nGameStartMode = 2;
    }

    typedef BOOL(WINAPI * LPFN_ISWOW64PROCESS)(HANDLE, PBOOL);
    auto fnIsWow64Process = reinterpret_cast<LPFN_ISWOW64PROCESS>(GetProcAddress(GetModuleHandleA("KERNEL32"), "IsWow64Process"));
    BOOL bIs64 = 0;
    if (fnIsWow64Process) {
        fnIsWow64Process(GetCurrentProcess(), &bIs64);
    }
    if (ovi.dwMajorVersion >= 6 && !bIs64) {
        // ResetLSP();
        reinterpret_cast<void(__cdecl*)()>(0x0044ED47)();
    }
}

void CWvsApp::SetUp_hook() {
    LOG_INFO("CWvsApp::SetUp");
    // CWvsApp::InitializeAuth(this);
    reinterpret_cast<void(__thiscall*)(CWvsApp*)>(0x009F7097)(this);
    srand(timeGetTime());
    // GetSEPrivilege();
    reinterpret_cast<void(__cdecl*)()>(0x0044E824)();

    // CWvsApp::InitializePCOM(this);
    reinterpret_cast<void(__thiscall*)(CWvsApp*)>(0x009F6D77)(this);
    // CWvsApp::CreateMainWindow(this);
    reinterpret_cast<void(__thiscall*)(CWvsApp*)>(0x009F6D97)(this);
    // TSingleton<CClientSocket::CreateInstance();
    reinterpret_cast<void(__cdecl*)()>(0x009F9E53)();
    // CWvsApp::ConnectLogin(this);
    reinterpret_cast<void(__thiscall*)(CWvsApp*)>(0x009F6F27)(this);
    // TSingleton<CFuncKeyMappedMan>::CreateInstance();
    reinterpret_cast<void(__cdecl*)()>(0x009F9E98)();
    // TSingleton<CQuickslotKeyMappedMan>::CreateInstance();
    reinterpret_cast<void(__cdecl*)()>(0x009FA0CB)();
    // TSingleton<CMacroSysMan>::CreateInstance();
    reinterpret_cast<void(__cdecl*)()>(0x009F9EEE)();
    // CWvsApp::InitializeResMan(this);
    reinterpret_cast<void(__thiscall*)(CWvsApp*)>(0x009F7159)(this);

    // CWvsApp::InitializeGr2D(this);
    reinterpret_cast<void(__thiscall*)(CWvsApp*)>(0x009F7A3B)(this);
    // TSingleton<CInputSystem>::CreateInstance();
    auto pInputSystem = static_cast<CInputSystem*>(ZAllocEx<ZAllocAnonSelector>::s_Alloc(0x9D0));
    if (pInputSystem) {
        // CInputSystem::CInputSystem(pInputSystem);
        reinterpret_cast<void(__thiscall*)(CInputSystem*)>(0x009F821F)(pInputSystem);
    }
    // CInputSystem::Init(CInputSystem::GetInstance(), m_hWnd, m_ahInput);
    reinterpret_cast<void(__thiscall*)(CInputSystem*, HWND, void**)>(0x00599EBF)(pInputSystem, m_hWnd, m_ahInput);
    // CWvsApp::InitializeSound(this);
    reinterpret_cast<void(__thiscall*)(CWvsApp*)>(0x009F82BC)(this);
    // CWvsApp::InitializeGameData(this);
    reinterpret_cast<void(__thiscall*)(CWvsApp*)>(0x009F8B61)(this);
    // CWvsApp::CreateWndManager(this);
    reinterpret_cast<void(__thiscall*)(CWvsApp*)>(0x009F7034)(this);
    // CConfig::ApplySysOpt(TSingleton<CConfig>::ms_pInstance, nullptr, nullptr);
    reinterpret_cast<void(__thiscall*)(CConfig*, void*, void*)>(0x0049EA33)(CConfig::GetInstance(), nullptr, nullptr);

    // TSingleton<CActionMan>::CreateInstance()->Init();
    // 首次 Init 时循环上限仍是 162(Early 不 patch pInitLimit), 只预载 0-161。
    // 原动作表 bsName(+0) 是启动期动态初始化器填充的, 首次 Init 后已就绪,
    // 因此影子表注入必须等首次 Init 完成(见本函数尾部 post-Init 重建)。
    auto pActionMan = reinterpret_cast<void*(__cdecl*)()>(0x009F9DA6)();
    reinterpret_cast<void(__thiscall*)(void*)>(0x00406ABD)(pActionMan);
    // TSingleton<CAnimationDisplayer>::CreateInstance();
    reinterpret_cast<void*(__cdecl*)()>(0x009F9DFC)();
    // TSingleton<CMapleTVMan>::CreateInstance()->Init()
    auto pMapleTVMan = reinterpret_cast<void*(__cdecl*)()>(0x009F9F87)();
    reinterpret_cast<void(__thiscall*)(void*)>(0x00636F4E)(pMapleTVMan);
    // TSingleton<CQuestMan>::CreateInstance()->LoadDemand();
    auto pQuestMan = reinterpret_cast<void*(__cdecl*)()>(0x009F9AC2)();
    if (!reinterpret_cast<int(__thiscall*)(void*)>(0x0071D8DF)(pQuestMan)) {
        ErrorMessage("Failed to load quest data.");
    }
    // CQuestMan::LoadPartyQuestInfo(pQuestMan);
    reinterpret_cast<int(__thiscall*)(void*)>(0x00723341)(pQuestMan);
    // CQuestMan::LoadExclusive(pQuestMan);
    reinterpret_cast<int(__thiscall*)(void*)>(0x007247A1)(pQuestMan);
    // TSingleton<CMonsterBookMan>::CreateInstance()->LoadBook();
    auto pMonsterBookMan = reinterpret_cast<void*(__cdecl*)()>(0x009F9B73)();
    if (!reinterpret_cast<int(__thiscall*)(void*)>(0x0068487C)(pMonsterBookMan)) {
        ErrorMessage("Failed to load monster book data.");
    }
    // TSingleton<CRadioManager>::CreateInstance();
    reinterpret_cast<void*(__cdecl*)()>(0x009FA078)();

    // (CLogo*) operator new(0x38); -> (CLogin*) operator new(0x28C);
    CStage* pStage = static_cast<CStage*>(ZAllocEx<ZAllocAnonSelector>::s_Alloc(0x28C));
    if (pStage) {
        // CLogo::CLogo(pStage); -> CLogin::Clogin(pStage);
        reinterpret_cast<void(__thiscall*)(void*)>(0x005F3C59)(pStage);
    }
    // set_stage(pStage, nullptr);
    reinterpret_cast<void(__cdecl*)(CStage*, void*)>(0x00777347)(pStage, nullptr);

    // ??? UI ??Ч???棺??ε?????? Sound.wz ???? + CSoundMan ???????
    // ???????а?? hover/click ??Ч????????
    auto play_ui_sound = reinterpret_cast<void(__cdecl*)(const wchar_t*)>(0x00989588);
    play_ui_sound(L"BtMouseOver");
    play_ui_sound(L"BtMouseClick");
    play_ui_sound(L"MenuUp");
    play_ui_sound(L"MenuDown");

    // 暗影双刀专属动作表：首次 Init(0-161) 已完成, 原动作表 bsName(+0) 已就绪。
    // 建影子表 + patch 表基址。
    // ★ 注意: 不做"重新 Init"。重新 Init 会用影子表重写 0-161(原生动作)的
    //   状态数据(+0xC 总delay 等), 实测导致"所有职业技能施放卡住"(不只双刀)。
    //   162-194 的 CActionMan 帧由 load_item_action 运行时从形象img加载。
    LOG_INFO("[DualBlade][Diag] post-Init diag: orig bsName[0]=0x%08X elem5+0xC=%d",
        *(DWORD*)0x00BEC620, *(DWORD*)(0x00BEC620 + 5 * 24 + 12));
    LOG_INFO("[DualBlade][Diag] SetUp: action-table attach (post-Init) begin");
    // [2026-08-27] Re-enabled after fixing the transparency root causes:
    //   1) g_shadowCurAction coupling -> ShadowArray cave is now self-sufficient (GetOneTimeAction).
    //   2) ShadowArray cave jge +13 -> +14 (OTA>=162 landed mid-instruction -> exception/transparency).
    //   Character.wz slashStorm nodes are present -> expect real slashStorm animation for 4311003.
    // [2026-08-28] 修复 Update/PrepareActionLayer guard 物理 patch 偏移错误后重新启用。
    //   根因：原 patch 偏移错一格（imm32 高位/ModR/M 字节），导致 guard 立即数变极大值、
    //   jge 未变，所有动作码(含0..161)都不跳过 Update/Prepare 主体 -> 所有职业透明。
    AttachDualBladeActionMod();
    LOG_INFO("[DualBlade][Diag] SetUp: action-table attach re-enabled (guard offset fixed)");
}

void CWvsApp::CallUpdate_hook(int tCurTime) {
    if (m_bFirstUpdate) {
        m_tUpdateTime = tCurTime;
        m_bFirstUpdate = 0;
    }
    while (tCurTime - m_tUpdateTime > 0) {
        auto pStage = get_stage();
        if (pStage) {
            pStage->Update();
        }
        // CWndMan::s_Update();
        reinterpret_cast<void(__cdecl*)()>(0x009E47C3)();
        m_tUpdateTime += 30;
        if (tCurTime - m_tUpdateTime > 0) {
            get_gr()->UpdateCurrentTime(m_tUpdateTime);
        }
    }
    get_gr()->UpdateCurrentTime(tCurTime);
    if (CActionMan::IsInstantiated()) {
        // CActionMan::GetInstance()->SweepCache();
        reinterpret_cast<void(__thiscall*)(CActionMan*)>(0x00411BBB)(CActionMan::GetInstance());
    }
    CheckinButton_Update();
    CashShopButton_Update();
    CashShopWnd_Tick();
}

void CWvsApp::Run_hook(int* pbTerminate) {
    MSG msg;
    ISMSG isMsg;
    memset(&msg, 0, sizeof(msg));
    memset(&isMsg, 0, sizeof(isMsg));
    if (CClientSocket::IsInstantiated()) {
        // CClientSocket::ManipulatePacket(TSingleton<CClientSocket>::GetInstance());
        reinterpret_cast<void(__thiscall*)(CClientSocket*)>(0x0049651D)(CClientSocket::GetInstance());
    }
    do {
        DWORD dwRet = MsgWaitForMultipleObjects(3, m_ahInput, FALSE, 0, 0xFF);
        if (dwRet <= 2) {
            // CInputSystem::UpdateDevice(TSingleton<CInputSystem>::GetInstance(), dwRet);
            reinterpret_cast<void(__thiscall*)(CInputSystem*, int)>(0x0059A2E9)(CInputSystem::GetInstance(), dwRet);
            do {
                // if (!CInputSystem::GetISMessage(TSingleton<CInputSystem>::GetInstance(), &isMsg))
                if (!reinterpret_cast<int(__thiscall*)(CInputSystem*, ISMSG*)>(0x0059A306)(CInputSystem::GetInstance(), &isMsg)) {
                    break;
                }
                // CWvsApp::ISMsgProc(this, isMsg.message, isMsg.wParam, isMsg.lParam);
                reinterpret_cast<void(__thiscall*)(CWvsApp*, unsigned int, unsigned int, int)>(0x009F97B7)(this, isMsg.message, isMsg.wParam, isMsg.lParam);
            } while (!*pbTerminate);
        } else if (dwRet == 3) {
            do {
                if (!PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
                    break;
                }
                // CJK search input: the game's ISMsgProc pipeline has no WM_CHAR, so
                // composed IME characters are pulled from the Win32 queue here and
                // forwarded to the cash-shop search box while it is focused.
                if (msg.message == WM_IME_CHAR || msg.message == WM_CHAR) {
                    if (CashShopWnd_SearchActive()) {
                        // consumed: do not let it reach TranslateMessage again (would
                        // double the character)
                        CashShopWnd_HandleChar((unsigned int)msg.wParam, msg.message == WM_IME_CHAR);
                        continue;
                    }
                }
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
                // CWvsApp::ExtractComErrorCode(this, &hr);
                if (m_hrComErrorCode) {
                    HRESULT hr = m_hrComErrorCode;
                    m_hrComErrorCode = S_OK;
                    m_hrZExceptionCode = S_OK;
                    _com_raise_error(hr, nullptr);
                }
                // CWvsApp::ExtractZExceptionCode(this, &hr)
                if (m_hrZExceptionCode) {
                    HRESULT hr = m_hrZExceptionCode;
                    m_hrComErrorCode = S_OK;
                    m_hrZExceptionCode = S_OK;
                    if (hr == 0x20000000) {
                        throw CPatchException(m_nTargetVersion);
                    } else if (hr >= 0x21000000 && hr <= 0x21000006) {
                        throw CDisconnectException(hr);
                    } else if (hr >= 0x22000000 && hr <= 0x2200000E) {
                        throw CTerminateException(hr);
                    }
                    throw ZException(hr);
                }
            } while (!*pbTerminate && msg.message != WM_QUIT);
        } else {
            // CInputSystem::GenerateAutoKeyDown(TSingleton<CInputSystem>::GetInstance(), &isMsg);
            if (reinterpret_cast<int(__thiscall*)(CInputSystem*, ISMSG*)>(0x0059B2D2)(CInputSystem::GetInstance(), &isMsg)) {
                // CWvsApp::ISMsgProc(this, isMsg.message, isMsg.wParam, isMsg.lParam);
                reinterpret_cast<void(__thiscall*)(CWvsApp*, unsigned int, unsigned int, int)>(0x009F97B7)(this, isMsg.message, isMsg.wParam, isMsg.lParam);
            }
            int tCurTime = get_gr()->nextRenderTime;
            CallUpdate_hook(tCurTime);
            // CWndMan::RedrawInvalidatedWindows();
            reinterpret_cast<void(__cdecl*)()>(0x009E4547)();
            get_gr()->RenderFrame();
            Sleep(1);
        }
    } while (!*pbTerminate && msg.message != WM_QUIT);

    if (msg.message == WM_QUIT) {
        PostQuitMessage(0);
    }
}


class CSystemInfo {
public:
    unsigned char SupportId[16];
    unsigned char MachineId[16];

    virtual ~CSystemInfo() = default;
};

class CLogin {
public:
    struct WORLDITEM;
    struct BALLOON;

    MEMBER_AT(int, 0x170, m_bRequestSent)
    MEMBER_AT(ZArray<WORLDITEM>, 0x18C, m_aWorldItem)
    MEMBER_AT(ZArray<BALLOON>, 0x204, m_aBalloon)
    MEMBER_HOOK(int, 0x005F6952, SendCheckPasswordPacket, char* sID, char* sPasswd)
};

int CLogin::SendCheckPasswordPacket_hook(char* sID, char* sPasswd) {
    if (m_bRequestSent) {
        return 0;
    }
    // m_aWorldItem.RemoveAll();
    reinterpret_cast<void(__thiscall*)(ZArray<WORLDITEM>*)>(0x005FDDE3)(&m_aWorldItem);
    // m_aBalloon.RemoveAll();
    reinterpret_cast<void(__thiscall*)(ZArray<BALLOON>*)>(0x005FDF26)(&m_aBalloon);
    CSystemInfo si;
    // CSystemInfo::Init(&si);
    reinterpret_cast<void(__thiscall*)(CSystemInfo*)>(0x00A54BD0)(&si);

    COutPacket oPacket(1); // CP_CheckPassword
    oPacket.EncodeStr(sID);
    oPacket.EncodeStr(sPasswd);
    oPacket.EncodeBuffer(si.MachineId, 16);
    oPacket.Encode4(0); // CSystemInfo::GetGameRoomClient(&v15)
    oPacket.Encode1(CWvsApp::GetInstance()->m_nGameStartMode);
    oPacket.Encode1(0);
    oPacket.Encode1(0);
    oPacket.Encode4(0); // CConfig::GetPartnerCode(TSingleton<CConfig>::ms_pInstance._m_pStr)
    // CClientSocket::SendPacket(CClientSocket::GetInstance(), oPacket);
    reinterpret_cast<void(__thiscall*)(CClientSocket*, const COutPacket&)>(0x0049637B)(CClientSocket::GetInstance(), oPacket);
    return 1;
}
int CWndMan::TranslateMessage_hook(
        UINT& msg,
        WPARAM& wParam,
        LPARAM& lParam,
        LRESULT* plResult) {
    if (msg == WM_LBUTTONDOWN) {
        const int screenX = static_cast<short>(lParam & 0xFFFF);
        const int screenY = static_cast<short>((lParam >> 16) & 0xFFFF);
        auto& ui = CUIDamageRank::GetInstance();
        
        if (ui.IsVisible() && !ui.IsScreenPointInside(screenX, screenY)) {
            ui.ReleaseInputCapture();
        }
    }
    
    // Damage-rank mouse input is delivered by forwarding raw mouse messages
    // straight to its handler. No CWnd hit shell is used, so it never steals
    // keyboard focus from native dialogs (ESC / NPC chat) and never covers
    // unrelated game buttons with a pinned hit-rect.
    DamageRank_HandleMouseMessage(msg, wParam, lParam, plResult);
    CheckinButton_HandleMouseMessage(msg, wParam, lParam, plResult);
    CashShopButton_HandleMouseMessage(msg, wParam, lParam, plResult);

    return CWndMan::TranslateMessage(this, msg, wParam, lParam, plResult);
}

void AttachClientBypass() {
    ATTACH_HOOK(CClientSocket::Connect, CClientSocket::Connect_hook);
    ATTACH_HOOK(CWvsApp::Constructor, CWvsApp::Constructor_hook);
    ATTACH_HOOK(CWvsApp::SetUp, CWvsApp::SetUp_hook);
    ATTACH_HOOK(CWvsApp::Run, CWvsApp::Run_hook);
    ATTACH_HOOK(CLogin::SendCheckPasswordPacket, CLogin::SendCheckPasswordPacket_hook);
    ATTACH_HOOK(CWndMan::TranslateMessage, CWndMan::TranslateMessage_hook);

    PatchRetZero(0x009FEC62); // CWvsApp::EnableWinKey
    PatchRetZero(0x009F18C9); // ShowStartUpWndModal
    PatchRetZero(0x00422C7E); // ShowAdBalloon
    PatchRetZero(0x009F191B); // SendHSLog
    Patch1(0x00797074, 0xEB); // ZExceptionHandler::UnhandledExceptionFilter - fix process hang
}