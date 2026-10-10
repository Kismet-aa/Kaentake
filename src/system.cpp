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
#include <stdarg.h>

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

// ---- [2026-09-01] VEH 诊断增强: 定位 C++ 异常(0xE06D7363) 的抛出点与抛出类型 ----
// 现象: 双刀普攻闪退, crash_veh.txt 只有 KERNELBASE!RaiseException 一条,
// 日志停在最后一行 -> 看不出是谁抛的、抛的什么.
// 根因之一: 未捕获的 C++ 异常走 std::terminate -> abort() -> STATUS_FATAL_APP_EXIT,
// 该退出码原先不在记录列表里, 于是连第二条记录都没有, 看上去像"没崩".
// 本段补三件事:
//   1) 把 abort(0x40000015) / fail-fast(0xC0000409) 纳入记录;
//   2) 记录线程号与异常标志(判断是否主线程);
//   3) 从 ThrowInfo 解析抛出类型名, 并做 EBP 链栈回溯(每帧模块名+RVA),
//      一眼看出抛异常的是游戏 EXE 还是 kaentake.dll, 栈上有没有我们的 naked cave.
struct VeHThrowInfo {
    unsigned attributes;
    unsigned pmfnUnwind;
    unsigned pForwardCompat;
    unsigned pCatchableTypeArray;
};

// 追加格式化输出 (VEH 内只用 strsafe / kernel32, 不做堆分配)
static void VeHAppend(char* buf, size_t cap, const char* fmt, ...) {
    size_t len = 0;
    if (FAILED(StringCchLengthA(buf, cap, &len))) return;
    va_list args;
    va_start(args, fmt);
    StringCchVPrintfA(buf + len, cap - len, fmt, args);
    va_end(args);
}

// [2026-09-06] VEH 内安全的"可读"判定: 只查页表, 绝不真的去读目标地址。
// 旧实现用 IsBadReadPtr —— 它的实现方式是"故意触发一次 AV 再用自己的 SEH 接住",
// 在 VEH 回调里调用会二次进入本 handler(VEH 对嵌套异常同样触发), 于是 crash_veh.txt
// 里凭空多出 KERNEL32!strlen 的假 AV(如 target=0x22551000), 嵌套展开还把 CONTEXT
// 污染到 eip 落在数据页(整页 00), 掩盖了真正的第一现场。微软已将 IsBadReadPtr 标为
// deprecated。改为纯 VirtualQuery: 无副作用、不触发异常、不重入。
// 保守策略: 要求 [p, p+n) 完整落在同一个已提交 region 内, 跨 region 一律判不可读。
static bool VeHReadable(const void* p, size_t n) {
    if (!p || n == 0) return false;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    uintptr_t a    = reinterpret_cast<uintptr_t>(p);
    uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    uintptr_t end  = base + static_cast<uintptr_t>(mbi.RegionSize);
    if (a < base) return false;
    if (a + n > end || a + n < a) return false;   // 跨 region / 溢出
    return true;
}

// 地址 -> 所属模块名 + 模块基址 (VirtualQuery + GetModuleFileNameA, VEH 内安全)
static unsigned long VeHModuleOf(unsigned long addr, char* name, size_t nameCap) {
    strncpy_s(name, nameCap, "?", _TRUNCATE);
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) || !mbi.AllocationBase) return 0;
    unsigned long base = reinterpret_cast<unsigned long>(mbi.AllocationBase);
    char full[MAX_PATH];
    if (GetModuleFileNameA(reinterpret_cast<HMODULE>(base), full, MAX_PATH)) {
        char* p = strrchr(full, '\\');
        if (p) p++; else p = full;
        strncpy_s(name, nameCap, p, _TRUNCATE);
    }
    return base;
}

// EBP 链栈回溯 (x86; 不用 StackWalk, 避免 VEH 内死锁或加载符号)
static void VeHAppendStack(char* buf, size_t cap, unsigned long ebp) {
    VeHAppend(buf, cap, "  callstack:\r\n");
    for (int i = 0; i < 24; i++) {
        if (!ebp || !VeHReadable(reinterpret_cast<const void*>(ebp), 8)) break;
        unsigned long ret  = *reinterpret_cast<unsigned long*>(ebp + 4);
        unsigned long next = *reinterpret_cast<unsigned long*>(ebp);
        if (!ret) break;
        char mod[MAX_PATH];
        unsigned long base = VeHModuleOf(ret, mod, sizeof(mod));
        unsigned long rva = base ? (ret - base) : ret;
        VeHAppend(buf, cap, "    #%02d %08X %s+0x%X\r\n", i, ret, mod, rva);
        if (next <= ebp) break;
        ebp = next;
    }
}

// 从 ThrowInfo 解析抛出类型名 (如 ".?AV_com_error@@" -> "_com_error")
static void VeHAppendThrowType(char* buf, size_t cap, unsigned long pThrowInfo) {
    if (!pThrowInfo || !VeHReadable(reinterpret_cast<const void*>(pThrowInfo), sizeof(VeHThrowInfo))) return;
    VeHThrowInfo ti = *reinterpret_cast<VeHThrowInfo*>(pThrowInfo);
    unsigned long arr = ti.pCatchableTypeArray;
    if (!arr || !VeHReadable(reinterpret_cast<const void*>(arr), 8)) return;
    int nTypes = *reinterpret_cast<int*>(arr);
    if (nTypes <= 0) return;
    int off = *reinterpret_cast<int*>(arr + 4);
    unsigned long ct = arr + static_cast<unsigned long>(off);
    if (!VeHReadable(reinterpret_cast<const void*>(ct), 16)) return;
    unsigned long pType = *reinterpret_cast<unsigned long*>(ct + 4);   // CatchableType.pType
    if (!pType || !VeHReadable(reinterpret_cast<const void*>(pType), 16)) return;
    const char* raw = reinterpret_cast<const char*>(pType + 8);        // TypeDescriptor.name
    char shown[160] = {0};
    if (raw[0] == '.' && raw[1] == '?') {
        const char* p = raw + 2;
        if (p[0] == 'A' && (p[1] == 'V' || p[1] == 'U')) p += 2;
        strncpy_s(shown, sizeof(shown), p, _TRUNCATE);
        size_t l = strlen(shown);
        if (l >= 2 && shown[l - 1] == '@' && shown[l - 2] == '@') shown[l - 2] = '\0';
    } else {
        strncpy_s(shown, sizeof(shown), raw, _TRUNCATE);
    }
    VeHAppend(buf, cap, "  throwType='%s' raw='%s' throwInfo=0x%08X\r\n", shown, raw, pThrowInfo);
}

static LONG CrashVectoredHandlerImpl(PEXCEPTION_POINTERS ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;

    // 只记录崩溃类异常
    // (0xE06D7363 = MSVC C++ 异常, _com_issue_error 等抛出的未捕获异常会导致进程终止,
    //  之前 Init 预载双刀动作时 GetItem 失败即此类, crash_veh 无记录难定位)
    // [2026-09-01] 0x40000015 = STATUS_FATAL_APP_EXIT (abort, 未捕获 C++ 异常的终态)
    //              0xC0000409 = STATUS_FAIL_FAST (CRT 安全检查 / terminate)
    if (code != EXCEPTION_ACCESS_VIOLATION &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO &&
        // 0xC0000374 = STATUS_HEAP_CORRUPTION (堆被写坏, 裸写/重复释放的典型终态)
        code != 0x40000015 &&
        code != 0xC0000409 &&
        code != 0xC0000374 &&
        code != 0xE06D7363) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    uintptr_t addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    uintptr_t target = 0;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        target = ep->ExceptionRecord->ExceptionInformation[1];
    }


    // 去重：同一 (addr, code, target) 只打一条 + 尾计数
    uintptr_t fingerprint = addr ^ static_cast<uintptr_t>(code) ^ target;
    // [2026-09-01] 同指纹最多记 5 条 (分析"每次攻击都抛"这类重复模式需要看到多条)
    bool bSameFingerprint = (fingerprint == s_lastCrashAddr &&
                             code == s_lastCrashCode &&
                             target == s_lastCrashTarget);
    if (bSameFingerprint) {
        s_lastCrashCount++;
        if (s_lastCrashCount > 5) return EXCEPTION_CONTINUE_SEARCH;
    } else {
        // 新的崩溃指纹，先刷新上一个的重复计数
        FlushVeHDuplicate();
        s_lastCrashAddr  = fingerprint;
        s_lastCrashCode  = code;
        s_lastCrashTarget = target;
        s_lastCrashCount = 1;
    }

    const char* codeName = "UNKNOWN";
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: codeName = "ACCESS_VIOLATION"; break;
        case EXCEPTION_ILLEGAL_INSTRUCTION: codeName = "ILLEGAL_INSTRUCTION"; break;
        case EXCEPTION_STACK_OVERFLOW: codeName = "STACK_OVERFLOW"; break;
        case EXCEPTION_INT_DIVIDE_BY_ZERO: codeName = "DIVIDE_BY_ZERO"; break;
        case 0xE06D7363: codeName = "MSVC_CPP_EXCEPTION"; break;
        case 0x40000015: codeName = "FATAL_APP_EXIT(abort)"; break;
        case 0xC0000409: codeName = "FAIL_FAST(terminate)"; break;
        case 0xC0000374: codeName = "HEAP_CORRUPTION"; break;
    }

    // [2026-09-23] C++ exceptions (0xE06D7363) are NORMAL control flow here: the client and
    //   our own code all use try/catch, and /EHsc makes every throw a first-chance VEH event.
    //   Logging each one as FATAL buried the real fault: in the 09-23 15:11 dump, four
    //   identical MSVC_CPP_EXCEPTION stacks (all from lamps' __catch$FindObjList) drowned out
    //   the single ACCESS_VIOLATION that actually killed the process.
    //   An UNCAUGHT C++ exception does not disappear: it ends in abort()/terminate, which we
    //   still record as 0x40000015 / 0xC0000409. So skipping the throw itself loses nothing.
    if (code == 0xE06D7363) {
        return EXCEPTION_CONTINUE_SEARCH;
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

    // 崩溃现场: 寄存器 + EIP 指令字节 + 栈顶 + SEH 链 (定位野 EIP / 栈破坏)
    PCONTEXT ctx = ep->ContextRecord;
    uintptr_t eip = ctx ? ctx->Eip : 0;
    uintptr_t esp = ctx ? ctx->Esp : 0;
    unsigned char codeBytes[16] = {0};
    if (eip && VeHReadable((const void*)eip, 16)) {
        memcpy(codeBytes, (const void*)eip, 16);
    }
    unsigned long seh[4] = {0};
    {
        NT_TIB* tib = (NT_TIB*)__readfsdword(0x18);
        EXCEPTION_REGISTRATION_RECORD* rec = tib ? tib->ExceptionList : nullptr;
        for (int i = 0; i < 4 && rec; i++) {
            if (!VeHReadable(rec, sizeof(*rec))) break;
            seh[i] = (unsigned long)rec->Handler;
            rec = rec->Next;
        }
    }
    unsigned long stack[16] = {0};
    if (esp && VeHReadable((const void*)esp, 64)) {
        memcpy(stack, (const void*)esp, 64);
    }
    // [2026-08-30] MSVC_CPP_EXCEPTION: ExceptionInformation[1] = 抛出对象指针
    // (_com_error 等), 记录对象地址和 vtable, 定位哪个 COM 操作抛异常.
    unsigned long excObj = 0, excVtbl = 0;
    if (code == 0xE06D7363 && ep->ExceptionRecord->NumberParameters >= 2) {
        excObj = (unsigned long)ep->ExceptionRecord->ExceptionInformation[1];
        if (excObj && VeHReadable((const void*)excObj, 4)) {
            excVtbl = *(unsigned long*)excObj;
        }
    }
    char buf[4096] = {0};   // [2026-09-01] 放大: 需要容纳抛出类型名 + 栈回溯
    uintptr_t rva = (modBase != 0) ? (addr - modBase) : 0;
    int len = wsprintfA(buf,
        "[FATAL] VEH: %s code=0x%08X addr=0x%08X(%s+0x%X) target=0x%08X\r\n"
        "  eip=0x%08X eax=0x%08X ebx=0x%08X ecx=0x%08X edx=0x%08X esi=0x%08X edi=0x%08X ebp=0x%08X esp=0x%08X\r\n"
        "  eipbytes=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\r\n"
        "  seh=%08X %08X %08X %08X\r\n"
        "  excObj=0x%08X excVtbl=0x%08X\r\n"
        "  stack=%08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X\r\n",
        codeName, static_cast<unsigned>(code),
        static_cast<unsigned>(addr), modName,
        static_cast<unsigned>(rva),
        static_cast<unsigned>(target),
        static_cast<unsigned>(eip),
        ctx ? static_cast<unsigned>(ctx->Eax) : 0,
        ctx ? static_cast<unsigned>(ctx->Ebx) : 0,
        ctx ? static_cast<unsigned>(ctx->Ecx) : 0,
        ctx ? static_cast<unsigned>(ctx->Edx) : 0,
        ctx ? static_cast<unsigned>(ctx->Esi) : 0,
        ctx ? static_cast<unsigned>(ctx->Edi) : 0,
        ctx ? static_cast<unsigned>(ctx->Ebp) : 0,
        static_cast<unsigned>(esp),
        codeBytes[0], codeBytes[1], codeBytes[2], codeBytes[3],
        codeBytes[4], codeBytes[5], codeBytes[6], codeBytes[7],
        codeBytes[8], codeBytes[9], codeBytes[10], codeBytes[11],
        codeBytes[12], codeBytes[13], codeBytes[14], codeBytes[15],
        seh[0], seh[1], seh[2], seh[3],
        excObj, excVtbl,
        stack[0], stack[1], stack[2], stack[3], stack[4], stack[5], stack[6], stack[7],
        stack[8], stack[9], stack[10], stack[11], stack[12], stack[13], stack[14], stack[15]);

    // [2026-09-01] C++ 异常补充信息: 线程号 / 异常标志 / 抛出类型 / 栈回溯
    VeHAppend(buf, sizeof(buf), "  tid=%u flags=0x%X obj=0x%08X\r\n",
              GetCurrentThreadId(),
              static_cast<unsigned>(ep->ExceptionRecord->ExceptionFlags),
              excObj);
    if (code == 0xE06D7363) {
        if (ep->ExceptionRecord->NumberParameters >= 4) {
            unsigned long pThrowInfo = static_cast<unsigned long>(ep->ExceptionRecord->ExceptionInformation[3]);
            if (pThrowInfo) VeHAppendThrowType(buf, sizeof(buf), pThrowInfo);
            else VeHAppend(buf, sizeof(buf), "  throwInfo=<null>\r\n");
        }
    }
    VeHAppendStack(buf, sizeof(buf), static_cast<unsigned long>(ctx ? ctx->Ebp : 0));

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

// [2026-09-06] 重入锁: VEH 回调里若再次触发异常(任何原因), 直接放行, 绝不在异常
// 上下文里二次展开我们的诊断逻辑 —— 这条是"crash_veh 里一堆假记录"的总闸。
static volatile LONG g_vehBusy = 0;

static LONG CALLBACK CrashVectoredHandler(PEXCEPTION_POINTERS ep) {
    if (InterlockedCompareExchange(&g_vehBusy, 1, 0) != 0)
        return EXCEPTION_CONTINUE_SEARCH;
    LONG r = EXCEPTION_CONTINUE_SEARCH;
    __try {
        r = CrashVectoredHandlerImpl(ep);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        r = EXCEPTION_CONTINUE_SEARCH;
    }
    InterlockedExchange(&g_vehBusy, 0);
    return r;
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
        // HTCLOSE 不在这里发 WM_QUIT: 退出流程抓到这里 PostQuitMessage 就是
        // 主循环收到 WM_QUIT 才退的来源。关闭本来该由游戏自己的窗口过程
        // (下面 CallWindowProcA 转交) 处理, 我们再发一次等于多杀一次进程。
        if (wParam == HTMINBUTTON && !(GetAsyncKeyState(VK_CONTROL) & 0x8000)) {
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

    // 天气/昼夜 + 风 + 灯 系统（定义于 PacketDispatcher.cpp）
    extern void AttachWeatherSystemsMod();
    AttachWeatherSystemsMod();
    // 双刀任务: nSubJob 消费 + subJobFlags 可接性判定(quest_subjob.cpp)
    AttachQuestSubJobMod();

    LOG_INFO("AttachSystemHooks - Completed");
}
