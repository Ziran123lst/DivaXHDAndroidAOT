#pragma once
#include <cstdio>

namespace Ngs2LogShim {
inline void swallow(...) {}
} // namespace Ngs2LogShim

#define LOG_TRACE(cls, ...)    Ngs2LogShim::swallow(__VA_ARGS__)
#define LOG_DEBUG(cls, ...)    Ngs2LogShim::swallow(__VA_ARGS__)
#define LOG_INFO(cls, ...)     Ngs2LogShim::swallow(__VA_ARGS__)
#define LOG_WARNING(cls, ...)  Ngs2LogShim::swallow(__VA_ARGS__)
#define LOG_ERROR(cls, fmt, ...) do { \
    static int _ngs2_err_count = 0; \
    if (_ngs2_err_count++ < 32) std::fprintf(stderr, "Ngs2[ERR]: %s: %s\n", __func__, fmt); \
    Ngs2LogShim::swallow(__VA_ARGS__); \
} while (0)
#define LOG_CRITICAL(cls, fmt, ...) LOG_ERROR(cls, fmt, ##__VA_ARGS__)
