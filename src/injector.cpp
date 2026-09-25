#include "pch.h"
#include "hook.h"
#include "constants.h"
#include "ztl/ztl.h"
#include "debug.h"
#include <windows.h>

ZALLOC_GLOBAL
ZALLOCEX(ZAllocAnonSelector, 0x00BF0B00)
ZALLOCEX(ZAllocStrSelector<char>, 0x00BF0A90)
ZALLOCEX(ZAllocStrSelector<wchar_t>, 0x00BF0BA8)

extern "C" __declspec(dllexport) VOID DummyExport() {}

char* g_sServerHost = nullptr;
long g_nServerPort = 0;

void ProcessCommandLine() {
    if (!CONSTANTS_USE_COMMAND_LINE) {
        return;
    }
    char sBuffer[1024];
    long nPort;
    if (sscanf_s(GetCommandLineA(), "%s %d", sBuffer, sizeof(sBuffer), &nPort) == 2) {
        g_sServerHost = _strdup(sBuffer);
        g_nServerPort = nPort;
        LOG_INFO("ProcessCommandLine - Host: %s, Port: %d", g_sServerHost, g_nServerPort);
    }
}

void ProcessConfigFile() {
    if (!CONSTANTS_USE_CONFIG_FILE || g_sServerHost) {
        return;
    }
    char sBuffer[1024];
    if (GetPrivateProfileStringA("config", "host", "", sBuffer, sizeof(sBuffer), ".\\" CONSTANTS_CONFIG_NAME) == 0) {
        return;
    }
    g_sServerHost = _strdup(sBuffer);
    if (GetPrivateProfileStringA("config", "port", "", sBuffer, sizeof(sBuffer), ".\\" CONSTANTS_CONFIG_NAME) == 0) {
        return;
    }
    g_nServerPort = atoi(sBuffer);
    LOG_INFO("ProcessConfigFile - Host: %s, Port: %d", g_sServerHost, g_nServerPort);
}


// ------------------------------------------------------------------------------------------------
// [2026-09-23] Stop the CRT from running THIS module's static destructors on process detach.
//
//   Evidence (crash_veh.txt, two independent builds - symbols resolved from Kaentake.map):
//     [FATAL] VEH: ACCESS_VIOLATION addr=kaentake.dll+0x98470 / +0x98460
//     callstack: +0x8D081 ___scrt_dllmain_uninitialize_c(+0x13)
//                +0x8DB3C dllmain_crt_dispatch(+0x4E)
//                +0x8DDB9 dllmain_dispatch(+0xB7)
//                +0x8DE57 __DllMainCRTStartup@12(+0x1C)
//     The faulting instruction writes 0 through a garbage pointer inside a container teardown,
//     and the victim is a DIFFERENT static object on every build (first g_targetSetCounts in
//     userinfodetail.cpp, then a function-local static inside GetSubJobFlagsInner). Leaking the
//     globals one at a time can therefore never cover them all - it is systemic.
//
//   Nothing of ours needs to be torn down: the process is going away and Windows reclaims the
//   memory. So the first byte of ___scrt_dllmain_uninitialize_c becomes a bare `ret` (it is
//   __cdecl, so the caller cleans the stack) and the destructor walk never starts.
//   Static INITIALISATION is untouched - only the detach path is skipped. Behaviour while the
//   game runs is unchanged, and our logger flushes every line, so no log text is lost by
//   skipping the stdio flush that would have happened at exit.
// ------------------------------------------------------------------------------------------------
extern "C" void __cdecl __scrt_dllmain_uninitialize_c(void);          // lives in this module (see map)
extern "C" void __cdecl __scrt_dllmain_uninitialize_critical(void);   // init_seg('.CRT$XCA') objects

static void NopOutUninit(const char* szName, void* pTarget) {
    unsigned char* p = reinterpret_cast<unsigned char*>(pTarget);
    if (p[0] == 0xC3) {
        LOG_INFO("CrtDetach: %s already a bare ret", szName);
        return;
    }
    DWORD flOld = 0;
    if (!VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &flOld)) {
        LOG_WARN("CrtDetach: VirtualProtect(%s) failed, err=%lu", szName, GetLastError());
        return;
    }
    p[0] = 0xC3;
    VirtualProtect(p, 1, flOld, &flOld);
    FlushInstructionCache(GetCurrentProcess(), p, 1);
    LOG_INFO("CrtDetach: %s neutralised at %p (no teardown at exit)", szName, p);
}

static void DisableCrtDetachTeardown() {
    NopOutUninit("___scrt_dllmain_uninitialize_c",
                 reinterpret_cast<void*>(&__scrt_dllmain_uninitialize_c));
    NopOutUninit("___scrt_dllmain_uninitialize_critical",
                 reinterpret_cast<void*>(&__scrt_dllmain_uninitialize_critical));
}

BOOL WINAPI DllMain(HINSTANCE hModule, DWORD fdwReason, LPVOID lpvReserved) {
    switch (fdwReason) {
    case DLL_PROCESS_ATTACH:
        LOG_INFO("DllMain - DLL_PROCESS_ATTACH");
        DisableCrtDetachTeardown();
        DisableThreadLibraryCalls(hModule);
        LOG_INFO("DllMain - Processing command line");
        ProcessCommandLine();
        LOG_INFO("DllMain - Processing config file");
        ProcessConfigFile();
        LOG_INFO("DllMain - Attaching system hooks");
        AttachSystemHooks();
        LOG_INFO("DllMain - System hooks attached");
        break;
    case DLL_PROCESS_DETACH:
        LOG_INFO("DllMain - DLL_PROCESS_DETACH");
        extern void FlushVeHDuplicate();
        FlushVeHDuplicate();
        break;
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
        break;
    }
    return TRUE;
}