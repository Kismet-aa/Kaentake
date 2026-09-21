#include "pch.h"
#include "debug.h"
#include <windows.h>
#include <intrin.h>
#include <strsafe.h>
#include <time.h>

static FILE* g_pLogFile = nullptr;
static CRITICAL_SECTION g_csLog;

static void EnsureLogFile() {
    if (g_pLogFile != nullptr) return;

    InitializeCriticalSection(&g_csLog);
    EnterCriticalSection(&g_csLog);

    if (g_pLogFile != nullptr) {
        LeaveCriticalSection(&g_csLog);
        return;
    }

    char sModulePath[MAX_PATH];
    char sLogPath[MAX_PATH];
    GetModuleFileNameA(nullptr, sModulePath, MAX_PATH);
    
    char* pLastSlash = strrchr(sModulePath, '\\');
    if (pLastSlash != nullptr) {
        *pLastSlash = '\0';
    }
    
    StringCbPrintfA(sLogPath, MAX_PATH, "%s\\kaentake.log", sModulePath);
    
    errno_t err = fopen_s(&g_pLogFile, sLogPath, "w");
    if (g_pLogFile != nullptr) {
        time_t now = time(nullptr);
        char timeStr[26];
        ctime_s(timeStr, sizeof(timeStr), &now);
        timeStr[strcspn(timeStr, "\n")] = '\0';
        fprintf(g_pLogFile, "[%s] Log started\n", timeStr);
        fflush(g_pLogFile);
    }

    LeaveCriticalSection(&g_csLog);
}

// [2026-09-22] 日志降噪 ---- 集中在这里挡, 不动任何调用点。
//   下面这些是逐帧 / 逐动作打的(动作表查表、镜像层渲染、残影、技能分发、各模块常规输出),
//   一次进游戏能刷掉几万行, 排查"伤害 / 统计"问题时全是噪音。
//   想看全量日志: 把 kQuietLogs 改成 0 重新编译即可。
static const int kQuietLogs = 1;

static bool LogIsMuted(const char* sFormat) {
    if (!kQuietLogs || sFormat == nullptr) return false;
    static const char* const kMuted[] = {
        // 动作表扩展(97 处, 最大的噪音源)
        "[ActionTable]", "[Probe]", "[WpnAction]",
        // 镜像层渲染 / 残影 / 技能分发 —— 与伤害数值无关
        "[DBMirror]", "[DBTDM]", "[DBSound]", "[DBDoActive]",
        "fterimage", "AI-diag", "main weapon",
        // 其它功能模块的常规输出
        "[SixRings]", "[ChatEmoticon]", "[BossHP]",
        "[UserInfoDetail]", "[EquipView]", "[SetItem]",
        "[QA]", "[HUD]",
        // 以下已完成任务, 留着只是重复:
        //   [DBMIRROR-RATIO] 影子比例已定位 = 70
        //   "shadow ratio source" 已确认是 4331002
        //   "twohit state" 常态开关
        //   "mirror report:" 与 [DBMIRROR-DMG] 里的 shadow 是同一个数
        "[DBMIRROR-RATIO]",
        "shadow ratio source", "twohit state", "mirror report:",
    };
    for (const char* p : kMuted) {
        if (strstr(sFormat, p) != nullptr) return true;
    }
    return false;
}

void LogMessage(LogLevel level, const char* sFormat, ...) {
    if (LogIsMuted(sFormat)) return;

    EnsureLogFile();
    
    char sBuffer[2048];
    va_list args;
    va_start(args, sFormat);
    // [2026-08-30] _TRUNCATE semantics: truncate when a single log line exceeds
    //   the buffer, instead of firing the invalid parameter handler and throwing
    //   a C++ exception (that made the client crash on every startup).
    vsnprintf_s(sBuffer, sizeof(sBuffer), _TRUNCATE, sFormat, args);
    va_end(args);

    time_t now = time(nullptr);
    char timeStr[26];
    ctime_s(timeStr, sizeof(timeStr), &now);
    timeStr[strcspn(timeStr, "\n")] = '\0';

    const char* levelStr;
    switch (level) {
        case LOG_LEVEL_INFO:  levelStr = "INFO";  break;
        case LOG_LEVEL_DEBUG: levelStr = "DEBUG"; break;
        case LOG_LEVEL_ERROR: levelStr = "ERROR"; break;
        default:              levelStr = "UNKNOWN";
    }

    EnterCriticalSection(&g_csLog);
    if (g_pLogFile != nullptr) {
        fprintf(g_pLogFile, "[%s][%s] %s\n", timeStr, levelStr, sBuffer);
        // [diag] empty-message probe: identify the caller that produced no output
        if (sBuffer[0] == '\0') {
            void* pRA = _ReturnAddress();
            char sMod[MAX_PATH] = "?";
            uintptr_t uBase = 0;
            HMODULE hMod = nullptr;
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)pRA, &hMod) && hMod) {
                char sFull[MAX_PATH];
                if (GetModuleFileNameA(hMod, sFull, MAX_PATH)) {
                    char* pName = strrchr(sFull, '\\');
                    strncpy_s(sMod, pName ? pName + 1 : sFull, _TRUNCATE);
                }
                uBase = (uintptr_t)hMod;
            }
            fprintf(g_pLogFile, "[%s][%s] <EMPTY %s+0x%X>\n",
                    timeStr, levelStr, sMod, (unsigned)((uintptr_t)pRA - uBase));
        }
        fflush(g_pLogFile);
    }
    LeaveCriticalSection(&g_csLog);

    OutputDebugStringA(sBuffer);
}

void ErrorMessage(const char* sFormat, ...) {
    char sBuffer[1024];
    va_list args;
    va_start(args, sFormat);
    vsnprintf_s(sBuffer, sizeof(sBuffer), _TRUNCATE, sFormat, args);
    va_end(args);

    LOG_ERROR("%s", sBuffer);
    MessageBoxA(nullptr, sBuffer, "Error", MB_ICONERROR);
}