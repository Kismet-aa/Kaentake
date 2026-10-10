#pragma warning(disable: 4819)
#include "pch.h"
#include <intrin.h>          // _ReturnAddress（v20 RunLoop 退出溯源）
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
#include "battlestats.h"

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
extern void ChatEmoticon_Update();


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
    ActionTableExpand_Prepare();   // 动作表扩容：把原生表搬进新表并扩容（必须在 Init 之前）
    reinterpret_cast<void(__thiscall*)(void*)>(0x00406ABD)(pActionMan);
    ActionTableExpand_AfterInit();  // 打印新表项，确认 Init 已按名字建好帧数据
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

}

void CWvsApp::CallUpdate_hook(int tCurTime) {
    if (m_bFirstUpdate) {
        m_tUpdateTime = tCurTime;
        // [原版对齐] CWvsApp::CallUpdate(0x009F84D0) 的首帧不止写 m_tUpdateTime：
        // 反汇编 0x5F8506..0x5F853F 显示，原版还会把 0x44/0x48/0x4C/0x50 这四个
        // 时间戳一并设为 tCurTime，而且全二进制只有这一处写它们。我们复刻时漏了，
        // 它们会永远是 0，凡是用 "tCurTime - 该字段" 做到期/间隔判断的原生逻辑
        // （例如 0x5F8697 处 tCurTime - [this+0x44] 与 n*30 秒的比较）都会
        // 在启动后立刻判成"早已过期"。
        m_tUnkTime0 = tCurTime;
        m_tUnkTime1 = tCurTime;
        m_tUnkTime2 = tCurTime;
        m_tUnkTime3 = tCurTime;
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
    // HUD gate: only drive the left-side buttons / battle-stats panel inside a game scene
    // (login, char-select and the native cash shop all fail the probe).
    if (HudBar_Tick()) {
        CheckinButton_Update();
        CashShopButton_Update();
        QuestAlertButton_Update();
        BattleStats_Update();
    }
    CashShopWnd_Tick();
    ChatEmoticon_Update();   // 聊天表情包：按钮对齐 / 悬停播放 / 头顶动画回收
}

void CWvsApp::Run_hook(int* pbTerminate) {
// 谁把 *pbTerminate 置 1: 逐个原生调用打标记。
// 2=GetISMessage 3=ISMsgProc 4=TranslateMessage 5=DispatchMessage
// 6=CallUpdate 7=RedrawInvalidatedWindows 8=RenderFrame
static int s_nPhase = -1;

    MSG msg;
    ISMSG isMsg;
    memset(&msg, 0, sizeof(msg));
    memset(&isMsg, 0, sizeof(isMsg));
    {
        static int s_nEnter = 0;
        if (s_nEnter < 3) {
            ++s_nEnter;
            LOG_WARN("[RunLoop] enter: pbTerminate=%p", (void*)pbTerminate);
        }
    }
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
                s_nPhase = 2;
                if (!reinterpret_cast<int(__thiscall*)(CInputSystem*, ISMSG*)>(0x0059A306)(CInputSystem::GetInstance(), &isMsg)) {
                    break;
                }
                // CWvsApp::ISMsgProc(this, isMsg.message, isMsg.wParam, isMsg.lParam);
                s_nPhase = 3;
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
                s_nPhase = 4;
                TranslateMessage(&msg);
                s_nPhase = 5;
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
            s_nPhase = 6;
            CallUpdate_hook(tCurTime);
            // CWndMan::RedrawInvalidatedWindows();
            s_nPhase = 7;
            reinterpret_cast<void(__cdecl*)()>(0x009E4547)();
            s_nPhase = 8;
            get_gr()->RenderFrame();
            Sleep(1);
        }
    } while (!*pbTerminate && msg.message != WM_QUIT);

    // [2026-10-05 v20] 主循环为什么退出：terminate 标志 还是 WM_QUIT
    LOG_WARN("[RunLoop] exit: pbTerminate=%d msg=0x%04X lastPhase=%d",
             pbTerminate ? *pbTerminate : -1, (unsigned)msg.message, s_nPhase);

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
// ============================================================================
// [2026-09-23] 键盘焦点自愈 —— "NPC/任务对话框按空格/Y 关不掉"的修法
// ----------------------------------------------------------------------------
// 客户端机制（IDA 实证）：
//   1) 对话框的键盘焦点来自 CDialog::DoModal(0x4EDBA1) 开头的 sub_4EDBE9：
//        CWndMan::SetCaptureWnd(dlg+4) + CWndMan::SetFocus(dlg+4)。
//   2) CWndMan::Unlink(0x9E3454)（由 CWnd::Destroy 调用）在"被销毁的窗口正是当前焦点
//      窗口"时把 m_pFocus(CWndMan+0x88) 清 0；m_pActiveWnd 是 CWndMan+0x80。
//   3) CWndMan::ProcessKey(0x9E40F1) 里 m_pFocus==0 时会 SetFocus(CWndMan 自己)：
//        下一次按键 => 键盘判给地图层 CField::OnKey => 空格 = NPC对话键
//        => 对话框按空格/Y 毫无反应，再按一次空格反而又重新和 NPC 说话。
//   4) m_pActiveWnd 由 CWndMan 自己维护（对话框打开时就是该对话框；活动窗口被销毁时
//      Unlink 会安全地把它改回主窗口），所以一定是活指针，可以拿来"还焦点"。
// 修法：按键按下时，若"最上层模态对话框"就是当前活动窗口、但键盘不在它身上
//   （且它内部的子控件——编辑框/列表——也没拿着键盘），就用原生 SetFocus 把键盘还给
//   这个对话框。只在"模态对话框 == m_pActiveWnd"时动手：不碰商城/预览这类非模态窗口，
//   也不会去抢对话框内部子控件的键盘。
// ============================================================================
extern void* QuestAlert_TopModalDialog();

namespace {

unsigned s_nKbdFixLogs = 0;

// 该指针看起来还像一个活着的 CWnd 吗？只读 vtable / m_pLayer 两个字段，用来过滤悬空值。
static bool LooksLikeLiveWnd(const void* p) {
    if (!p || IsBadReadPtr(p, 0x20)) {
        return false;
    }
    const void* pVt = *reinterpret_cast<const void* const*>(p);
    if (!pVt || IsBadReadPtr(pVt, 4)) {
        return false;
    }
    const uintptr_t uVt = reinterpret_cast<uintptr_t>(pVt);
    const uintptr_t uBase = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    if (uVt < uBase + 0x1000 || uVt >= uBase + 0xA95000) {
        return false;   // 不在主模块代码段 -> 不是本游戏的窗口对象
    }
    const void* pLayer = *reinterpret_cast<const void* const*>(
            reinterpret_cast<const char*>(p) + 0x18);   // CWnd::m_pLayer
    return pLayer != nullptr;
}

static void RepairKeyboardFocus(CWndMan* pMan, unsigned int vk) {
    if (!pMan) {
        return;
    }
    char* pBase = reinterpret_cast<char*>(pMan);
    void* pFocus  = *reinterpret_cast<void**>(pBase + 0x88);   // CWndMan::m_pFocus
    void* pActive = *reinterpret_cast<void**>(pBase + 0x80);   // CWndMan::m_pActiveWnd
    void* pModal  = QuestAlert_TopModalDialog();
    if (!pModal) {
        return;   // 没有模态对话框时不参与键盘投递
    }

    const bool bModalAlive  = LooksLikeLiveWnd(pModal);
    char* pDlgHandler = reinterpret_cast<char*>(pModal) + 4;   // CWnd 的 IUIMsgHandler 子对象
    const bool bModalActive = bModalAlive && (pActive == pModal);
    const bool bFocusOnDlg  = (pFocus == pDlgHandler);
    void* pChild = bModalAlive
            ? *reinterpret_cast<void**>(reinterpret_cast<char*>(pModal) + 0x60)  // 已取得焦点的子控件
            : nullptr;
    const bool bChildOwns = (pChild != nullptr && pChild == reinterpret_cast<char*>(pFocus) - 4);

    if (s_nKbdFixLogs < 80) {
        ++s_nKbdFixLogs;
        LOG_INFO("[KbdFix] vk=%u dlg=%p active=%p focus=%p child=%p", vk, pModal, pActive, pFocus, pChild);
    }

    if (!bModalActive || bFocusOnDlg || bChildOwns) {
        return;
    }

    typedef void (__thiscall* t_SetFocus)(CWndMan*, void*);
    reinterpret_cast<t_SetFocus>(0x009E3264)(pMan, pDlgHandler);

    if (s_nKbdFixLogs < 80) {
        LOG_INFO("[KbdFix] vk=%u -> keyboard handed back to modal dialog %p", vk, pModal);
    }
}

} // anonymous namespace

// [2026-09-27] equipview.cpp：窗口就绪后延迟重设复选框视觉（每帧轮询，内部有挂起检查）
void EquipView_PollDeferredRecheck();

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
    // HUD gate: never forward HUD / damage-rank mouse input outside a game scene,
    // otherwise the invisible left-side buttons stay clickable on login / cash shop.
    if (HudBar_InGame()) {
        DamageRank_HandleMouseMessage(msg, wParam, lParam, plResult);
        CheckinButton_HandleMouseMessage(msg, wParam, lParam, plResult);
        CashShopButton_HandleMouseMessage(msg, wParam, lParam, plResult);
        QuestAlertButton_HandleMouseMessage(msg, wParam, lParam, plResult);
        BattleStats_HandleMouseMessage(msg, wParam, lParam, plResult);
    }
    EquipView_PollDeferredRecheck();   // [2026-09-27] 装备查看：窗口就绪后的延迟视觉校正（每帧轮询）

    // [2026-09-23] 键盘焦点自愈（见本函数上方注释块）
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        RepairKeyboardFocus(this, static_cast<unsigned int>(wParam));
    }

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