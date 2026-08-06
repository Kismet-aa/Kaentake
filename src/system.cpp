#include "pch.h"
#include "hook.h"
#include "constants.h"
#include "debug.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <strsafe.h>
#include <ws2spi.h>
#include <ws2tcpip.h>
#include <intrin.h>
#include <excpt.h>

#pragma comment(lib, "ws2_32.lib")

// resolution.cpp 的全局变量，patch 中需要引用其地址
extern int g_nScreenWidth;
extern int g_nScreenHeight;

// VEH 去重：同地址同异常只处理首条，避免重复计数洪水
static uintptr_t s_lastCrashAddr  = 0;
static DWORD    s_lastCrashCode   = 0;
static uintptr_t s_lastCrashTarget = 0;
static DWORD    s_lastCrashCount  = 0;

void FlushVeHDuplicate() {
    s_lastCrashCount = 0;
}

static LONG CALLBACK CrashVectoredHandler(PEXCEPTION_POINTERS ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;

    // 只记录崩溃类异常
    if (code != EXCEPTION_ACCESS_VIOLATION &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    uintptr_t addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    uintptr_t target = 0;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        target = ep->ExceptionRecord->ExceptionInformation[1];
    }


    // 去重：同一 (addr, code, target) 只打一条 + 尾计数
    uintptr_t fingerprint = addr ^ static_cast<uintptr_t>(code) ^ target;
    if (fingerprint == s_lastCrashAddr && code == s_lastCrashCode && target == s_lastCrashTarget) {
        s_lastCrashCount++;
        return EXCEPTION_CONTINUE_SEARCH;
    }
    // 新的崩溃指纹，先刷新上一个的重复计数
    FlushVeHDuplicate();
    s_lastCrashAddr  = fingerprint;
    s_lastCrashCode  = code;
    s_lastCrashTarget = target;
    s_lastCrashCount = 1;

    const char* codeName = "UNKNOWN";
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: codeName = "ACCESS_VIOLATION"; break;
        case EXCEPTION_ILLEGAL_INSTRUCTION: codeName = "ILLEGAL_INSTRUCTION"; break;
        case EXCEPTION_STACK_OVERFLOW: codeName = "STACK_OVERFLOW"; break;
        case EXCEPTION_INT_DIVIDE_BY_ZERO: codeName = "DIVIDE_BY_ZERO"; break;
    }

    // 定位崩溃地址所属模块（VirtualQuery + GetModuleFileNameA，VEH 内安全）
    char modName[MAX_PATH] = "?";
    uintptr_t modBase = 0;
    {
        MEMORY_BASIC_INFORMATION mbi = {};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) && mbi.AllocationBase) {
            modBase = reinterpret_cast<uintptr_t>(mbi.AllocationBase);
            char fullPath[MAX_PATH];
            if (GetModuleFileNameA(reinterpret_cast<HMODULE>(modBase), fullPath, MAX_PATH)) {
                char* pName = strrchr(fullPath, '\\');
                if (pName) pName++; else pName = fullPath;
                size_t n = strlen(pName);
                if (n >= MAX_PATH) n = MAX_PATH - 1;
                memmove(modName, pName, n + 1);
            }
        }
    }

    char buf[640];
    uintptr_t rva = (modBase != 0) ? (addr - modBase) : 0;
    int len = wsprintfA(buf, "[FATAL] VEH: %s code=0x%08X addr=0x%08X(%s+0x%X) target=0x%08X\r\n",
                        codeName, static_cast<unsigned>(code),
                        static_cast<unsigned>(addr), modName,
                        static_cast<unsigned>(rva),
                        static_cast<unsigned>(target));

    OutputDebugStringA(buf);

    // 落盘到独立文件，避免日志缓冲未 flush 导致崩溃信息丢失（VEH 内用 CreateFileA/WriteFile 安全）
    {
        char path[MAX_PATH] = {0};
        GetModuleFileNameA(nullptr, path, MAX_PATH);
        char* slash = strrchr(path, '\\');
        if (slash) *(slash + 1) = '\0';
        strcat_s(path, MAX_PATH, "crash_veh.txt");
        HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            SetFilePointer(h, 0, nullptr, FILE_END);
            DWORD written = 0;
            WriteFile(h, buf, (DWORD)strlen(buf), &written, nullptr);
            CloseHandle(h);
        }
    }

    return EXCEPTION_CONTINUE_SEARCH; // 让游戏自己的异常处理器接管（弹框或退出）
}


typedef decltype(&SetUnhandledExceptionFilter) SetUnhandledExceptionFilter_t;
static SetUnhandledExceptionFilter_t SetUnhandledExceptionFilter_orig = reinterpret_cast<SetUnhandledExceptionFilter_t>(GetAddress("KERNEL32", "SetUnhandledExceptionFilter"));

LPTOP_LEVEL_EXCEPTION_FILTER WINAPI SetUnhandledExceptionFilter_hook(LPTOP_LEVEL_EXCEPTION_FILTER lpTopLevelExceptionFilter) {
    if (reinterpret_cast<uintptr_t>(_ReturnAddress()) == 0x00796FDD) {
        LOG_INFO("SetUnhandledExceptionFilter_hook - Attaching client hooks");
        AttachClientHooks();
        LOG_INFO("SetUnhandledExceptionFilter_hook - Client hooks attached");
    }
    return SetUnhandledExceptionFilter_orig(lpTopLevelExceptionFilter);
}


typedef decltype(&CreateMutexA) CreateMutexA_t;
static CreateMutexA_t CreateMutexA_orig = reinterpret_cast<CreateMutexA_t>(GetAddress("KERNEL32", "CreateMutexA"));

HANDLE WINAPI CreateMutexA_hook(LPSECURITY_ATTRIBUTES lpMutexAttributes, BOOL bInitialOwner, LPCSTR lpName) {
    LOG_INFO("CreateMutexA : %s", lpName ? lpName : "(null)");
    if (lpName && !strcmp(lpName, "WvsClientMtx")) {
        char sMutex[1024];
        sprintf_s(sMutex, 1024, "%s-%d", lpName, GetCurrentProcessId());
        lpName = sMutex;
        return CreateMutexA_orig(lpMutexAttributes, bInitialOwner, sMutex);
    }
    return CreateMutexA_orig(lpMutexAttributes, bInitialOwner, lpName);
}


typedef decltype(&CreateWindowExA) CreateWindowExA_t;
static CreateWindowExA_t CreateWindowExA_orig = reinterpret_cast<CreateWindowExA_t>(GetAddress("USER32", "CreateWindowExA"));
static WNDPROC g_WndProc;

LRESULT WndProc_hook(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static POINT ptOffset;
    static bool bMoving;
    switch (msg) {
    case WM_SETCURSOR: {
        if (LOWORD(lParam) != HTCLIENT) {
            while (ShowCursor(TRUE) < 0)
                ;
            SetCursor(LoadCursor(NULL, IDC_ARROW));
            return 0;
        }
        break;
    }
    case WM_NCMOUSEMOVE:
    case WM_MOUSEMOVE:
        if (bMoving) {
            if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) {
                POINT ptCursor;
                GetCursorPos(&ptCursor);
                SetWindowPos(hWnd, NULL, ptCursor.x - ptOffset.x, ptCursor.y - ptOffset.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            } else {
                bMoving = false;
                ReleaseCapture();
            }
        }
        break;
    case WM_NCLBUTTONDOWN:
        if (wParam == HTMENU || wParam == HTLEFT) {
            break;
        } else if (wParam == HTCAPTION) {
            RECT rcWnd;
            POINT ptCursor;
            GetWindowRect(hWnd, &rcWnd);
            GetCursorPos(&ptCursor);
            ptOffset.x = ptCursor.x - rcWnd.left;
            ptOffset.y = ptCursor.y - rcWnd.top;
            SetCapture(hWnd);
            SetForegroundWindow(hWnd);
            bMoving = true;
            return 0;
        }
        break;
    case WM_NCLBUTTONUP:
        if (wParam == HTCLOSE) {
            PostQuitMessage(0);
        } else if (wParam == HTMINBUTTON && !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) {
            ShowWindow(hWnd, SW_MINIMIZE);
        }
        if (bMoving) {
            bMoving = false;
            ReleaseCapture();
        }
        break;
    case WM_LBUTTONUP:
        if (bMoving) {
            bMoving = false;
            ReleaseCapture();
        }
        break;
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONUP:
        return 0;
    case WM_RBUTTONUP:
        if (!bMoving) {
            break;
        }
        return 0;
    }
    return CallWindowProcA(g_WndProc, hWnd, msg, wParam, lParam);
}

HWND WINAPI CreateWindowExA_hook(DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName, DWORD dwStyle, int X, int Y, int nWidth, int nHeight, HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam) {
    LOG_INFO("CreateWindowExA_hook - Class: %s, Name: %s", lpClassName ? lpClassName : "(null)", lpWindowName ? lpWindowName : "(null)");
    if (!lpClassName || strcmp(lpClassName, "MapleStoryClass") != 0) {
        return CreateWindowExA_orig(dwExStyle, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam);
    }

    // Calculate center for main window
    RECT rcWork;
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &rcWork, 0);
    int workWidth = rcWork.right - rcWork.left;
    int workHeight = rcWork.bottom - rcWork.top;

    int centerX = rcWork.left + (workWidth - nWidth) / 2;
    int centerY = rcWork.top + (workHeight - nHeight) / 2;
    if (centerX < rcWork.left) centerX = rcWork.left;
    if (centerY < rcWork.top) centerY = rcWork.top;

    HWND hWnd = CreateWindowExA_orig(dwExStyle, lpClassName, lpWindowName, 0xCA0000, centerX, centerY, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam);
    g_WndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(hWnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProc_hook)));
    return hWnd;
}


typedef decltype(&RegCreateKeyExA) RegCreateKeyExA_t;
static RegCreateKeyExA_t RegCreateKeyExA_orig = reinterpret_cast<RegCreateKeyExA_t>(GetAddress("ADVAPI32", "RegCreateKeyExA"));

LSTATUS WINAPI RegCreateKeyExA_hook(HKEY hKey, LPCSTR lpSubKey, DWORD Reserved, LPSTR lpClass, DWORD dwOptions, REGSAM samDesired, const LPSECURITY_ATTRIBUTES lpSecurityAttributes, PHKEY phkResult, LPDWORD lpdwDisposition) {
    return RegCreateKeyExA_orig(HKEY_CURRENT_USER, lpSubKey, Reserved, lpClass, dwOptions, samDesired, lpSecurityAttributes, phkResult, lpdwDisposition);
}


typedef decltype(&WSPStartup) WSPStartup_t;
static WSPStartup_t WSPStartup_orig = reinterpret_cast<WSPStartup_t>(GetAddress("MSWSOCK", "WSPStartup"));
static WSPPROC_TABLE g_ProcTable;
static ULONG g_uNexonAddress;

constexpr const char* g_asOriginalAddress[] = {
    "63.251.217.2",
    "63.251.217.3",
    "63.251.217.4",
};

int WSPAPI WSPConnect_hook(SOCKET s, const struct sockaddr FAR* name, int namelen, LPWSABUF lpCallerData, LPWSABUF lpCalleeData, LPQOS lpSQOS, LPQOS lpGQOS, LPINT lpErrno) {
    char sName[INET_ADDRSTRLEN];
    InetNtopA(AF_INET, &((sockaddr_in*)name)->sin_addr, sName, INET_ADDRSTRLEN);
    LOG_INFO("WSPConnect_hook - Connecting to: %s", sName);
    for (auto sAddress : g_asOriginalAddress) {
        if (strcmp(sName, sAddress)) {
            continue;
        }
        g_uNexonAddress = ((sockaddr_in*)name)->sin_addr.S_un.S_addr;
        InetPtonA(AF_INET, g_sServerHost ? g_sServerHost : CONSTANTS_DEFAULT_HOST, &((sockaddr_in*)name)->sin_addr.S_un.S_addr);
        if (g_nServerPort) {
            ((sockaddr_in*)name)->sin_port = htons(static_cast<u_short>(g_nServerPort));
        }
        char sNewName[INET_ADDRSTRLEN];
        InetNtopA(AF_INET, &((sockaddr_in*)name)->sin_addr, sNewName, INET_ADDRSTRLEN);
        LOG_INFO("WSPConnect_hook - Redirected to: %s:%d", sNewName, ntohs(((sockaddr_in*)name)->sin_port));
        break;
    }
    return g_ProcTable.lpWSPConnect(s, name, namelen, lpCallerData, lpCalleeData, lpSQOS, lpGQOS, lpErrno);
}

int WSPAPI WSPGetPeerName_hook(SOCKET s, struct sockaddr* name, LPINT namelen, LPINT lpErrNo) {
    int result = g_ProcTable.lpWSPGetPeerName(s, name, namelen, lpErrNo);
    ((sockaddr_in*)name)->sin_addr.S_un.S_addr = g_uNexonAddress;
    return result;
}

int WSPAPI WSPStartup_hook(WORD wVersionRequested, LPWSPDATA lpWSPData, LPWSAPROTOCOL_INFOW lpProtocolInfo, WSPUPCALLTABLE UpcallTable, LPWSPPROC_TABLE lpProcTable) {
    LOG_INFO("WSPStartup_hook - Version requested: 0x%04X", wVersionRequested);
    int result = WSPStartup_orig(wVersionRequested, lpWSPData, lpProtocolInfo, UpcallTable, lpProcTable);
    g_ProcTable = *lpProcTable;
    lpProcTable->lpWSPConnect = &WSPConnect_hook;
    lpProcTable->lpWSPGetPeerName = &WSPGetPeerName_hook;
    LOG_INFO("WSPStartup_hook - Hooks installed");
    return result;
}


void AttachSystemHooks() {
    LOG_INFO("AttachSystemHooks - Starting");

    // 注册 VEH（最高优先级，先于 UnhandledExceptionFilter 触发）
    AddVectoredExceptionHandler(1, CrashVectoredHandler);

    ATTACH_HOOK(SetUnhandledExceptionFilter_orig, SetUnhandledExceptionFilter_hook);
    ATTACH_HOOK(CreateMutexA_orig, CreateMutexA_hook);
    ATTACH_HOOK(CreateWindowExA_orig, CreateWindowExA_hook);
    ATTACH_HOOK(RegCreateKeyExA_orig, RegCreateKeyExA_hook);
    ATTACH_HOOK(WSPStartup_orig, WSPStartup_hook);
    LOG_INFO("AttachSystemHooks - Completed");
}
