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
#define LOG_ONCE_PER_ID(ID, FORMAT, ...)                                   \
    do {                                                                   \
        static std::unordered_set<long long> _weather_once_ids;            \
        long long _id = (long long)(ID);                                   \
        if (_weather_once_ids.find(_id) == _weather_once_ids.end()) {      \
            _weather_once_ids.insert(_id);                                 \
            LOG_INFO(FORMAT, ##__VA_ARGS__);                               \
        }                                                                  \
    } while (0)
