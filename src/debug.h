#pragma once

#include <cstdio>

#define LOG_INFO(FORMAT, ...) LogMessage(LOG_LEVEL_INFO, FORMAT, __VA_ARGS__)
#define LOG_DEBUG(FORMAT, ...) LogMessage(LOG_LEVEL_DEBUG, FORMAT, __VA_ARGS__)
#define LOG_ERROR(FORMAT, ...) LogMessage(LOG_LEVEL_ERROR, FORMAT, __VA_ARGS__)
#define LOG_WARN(FORMAT, ...) LogMessage(LOG_LEVEL_INFO, "[WARN] " FORMAT, __VA_ARGS__)

typedef enum {
    LOG_LEVEL_INFO,
    LOG_LEVEL_DEBUG,
    LOG_LEVEL_ERROR
} LogLevel;

void LogMessage(LogLevel level, const char* sFormat, ...);
void ErrorMessage(const char* sFormat, ...);

// --- compat shims for the ported MapleMoon weather / hair-sway modules ---
// MapleMoon's client sources log through these names; kaentake only ships
// LOG_INFO/LOG_DEBUG/LOG_ERROR. Map them here so the ported .cpp files compile
// unchanged. LOG_ONCE / LOG_ONCE_PER_ID suppress repeats to keep the log quiet.
#include <unordered_set>
#define DEBUG_MESSAGE(FORMAT, ...) LOG_DEBUG(FORMAT, ##__VA_ARGS__)
#define LOG_ONCE(FORMAT, ...)                                              \
    do {                                                                   \
        static bool _weather_once_flag = false;                            \
        if (!_weather_once_flag) { _weather_once_flag = true;              \
            LOG_INFO(FORMAT, ##__VA_ARGS__); }                             \
    } while (0)

// ---------------------------------------------------------------------------------------------------
// LOG_ONCE_PER_ID(id, fmt, ...) —— "每个调用点 + 每个 id 只打一次"(诊断降噪)
//
//   ★[2026-09-23 根因修复] 旧实现是**每个调用点一个函数局部静态 `std::unordered_set`**:
//        static std::unordered_set<long long> _weather_once_ids;   // 首次执行才构造
//     调用点分布在逐帧的渲染/更新路径上, 于是"首次构造"发生在任意运行时刻 —— 实测就在
//     ApplyGlows() 里那次首次执行时崩了客户端:
//        crash_veh: ACCESS_VIOLATION eip=kaentake.dll+0x98D90 = 该静态量的动态初始化 thunk
//        (map 符号: ??__F_weather_once_ids@?BB@??ApplyGlows@@YAXXZ@YAXXZ)
//     诊断代码不该有任何"能在热路径上惰性分配/失败"的东西。现改为:
//       · 去重表是一张 **POD 固定容量表**(debug.cpp), 放 .bss 由加载器零初始化:
//         无动态构造、无分配、无静态初始化顺序问题, 表满时退化为"不去重"而不是吞日志;
//       · 调用点用 `static const char` 的地址当唯一 token(零初始化, 无构造函数, 安全);
//       · 换地图时 LogOnceReset() 清空, 保持"每张图/每种状态只报一次"的原有语义。
// ---------------------------------------------------------------------------------------------------
#define LOG_ONCE_PER_ID(ID, FORMAT, ...)                                   \
    do {                                                                   \
        static const char _once_tok = 0;                                   \
        if (LogOnceMark(&_once_tok, (long long)(ID))) {                    \
            LOG_INFO(FORMAT, ##__VA_ARGS__);                               \
        }                                                                  \
    } while (0)

bool LogOnceMark(const void* pCallSiteToken, long long id);   // true = 该(调用点,id)首次
void LogOnceReset();                                          // 换地图时清空
