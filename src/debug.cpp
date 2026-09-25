#include "pch.h"
#include "debug.h"
#include <windows.h>
#include <intrin.h>
#include <strsafe.h>
#include <time.h>

static FILE* g_pLogFile = nullptr;
static CRITICAL_SECTION g_csLog;

// ===================================================================================================
// LOG_ONCE_PER_ID 的去重表(见 debug.h 的详细说明)
//
//   ★[2026-09-23 根因修复] 旧实现是**每个调用点一个函数局部 static std::unordered_set**:
//     首次执行才做动态构造, 而调用点在逐帧渲染/更新路径上 => 首次构造发生在任意时刻,
//     实测就在 ApplyGlows() 处崩了客户端:
//        crash_veh: ACCESS_VIOLATION eip=kaentake.dll+0x98D90
//        map 符号: ??__F_weather_once_ids@?BB@??ApplyGlows@@YAXXZ@YAXXZ (该静态量的初始化 thunk)
//
//   现在改成 **POD 固定容量开放寻址表**: 放在 .bss 由加载器零初始化 ——
//     · 没有任何动态构造(不存在"首次执行才构造"的窗口, 也没有静态初始化顺序问题);
//     · 不分配内存, 不会因分配/失败把客户端搞崩;
//     · 表满时退化为"不去重"(仍打日志), 绝不吞诊断信息。
//   语义与原来一致: (调用点, id) 各打一次; 换地图由 LogOnceReset() 清空。
// ===================================================================================================
namespace {
    struct OnceEntry {                 // POD: pToken == nullptr 表示空槽
        const void* pToken;
        long long   id;
    };
    constexpr int kOnceCap = 4096;     // 2 的幂, 供掩码取模
    OnceEntry g_aOnceIds[kOnceCap];    // .bss 零初始化, 无动态构造

    CRITICAL_SECTION g_csOnceIds;
    struct OnceIdsCsGuard { OnceIdsCsGuard() { InitializeCriticalSection(&g_csOnceIds); } };
    OnceIdsCsGuard g_onceIdsCsGuard;

    inline unsigned HashOnce(const void* pToken, long long id) {
        unsigned long long h = (unsigned long long)(uintptr_t)pToken;
        h ^= (unsigned long long)id + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        return (unsigned)(h & (kOnceCap - 1));
    }
}

bool LogOnceMark(const void* pCallSiteToken, long long id) {
    bool bSeen = false;

    EnterCriticalSection(&g_csOnceIds);
    const unsigned uStart = HashOnce(pCallSiteToken, id);
    for (int i = 0; i < kOnceCap; ++i) {
        OnceEntry& e = g_aOnceIds[(uStart + i) & (kOnceCap - 1)];
        if (e.pToken == nullptr) {                 // 空槽 => 首次
            e.pToken = pCallSiteToken;
            e.id = id;
            break;
        }
        if (e.pToken == pCallSiteToken && e.id == id) {   // 已打过
            bSeen = true;
            break;
        }
    }
    // 表满(循环走完且没插入): bSeen 仍为 false => 返回 true(退化为不去重), 不吞日志。
    LeaveCriticalSection(&g_csOnceIds);

    return !bSeen;
}

void LogOnceReset() {
    EnterCriticalSection(&g_csOnceIds);
    memset(g_aOnceIds, 0, sizeof(g_aOnceIds));
    LeaveCriticalSection(&g_csOnceIds);
}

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
        // [2026-09-24] [ActionTable] / [WpnAction] 解除静音：注册结果、每项可用性、
        //   普攻/技能行的实际码表是排查"某式不进随机池"的唯一直接证据（每局只打几十行）。
        //   [Probe] 保持静音（逐帧探针，量大）。
        // [2026-09-24] 解禁 [Probe]：逐帧探针是查"身体部件错位"的唯一数据源
        //   （非 armed 段原来在 kDiagVerbose=false 时直接 return，原生普攻一行都看不到）。
        //   [Probe] / [ProbeOT] 都靠这条解禁。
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