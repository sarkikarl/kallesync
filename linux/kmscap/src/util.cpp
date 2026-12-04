// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
#include "util.h"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

#include <pthread.h>

namespace kmscap {

namespace {
std::atomic<int> g_level{static_cast<int>(LogLevel::Info)};
std::mutex g_log_mutex;
}  // namespace

std::string strfmt(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    const int n = std::vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    std::string out;
    if (n > 0) {
        out.resize(static_cast<size_t>(n) + 1);
        std::vsnprintf(out.data(), out.size(), fmt, ap2);
        out.resize(static_cast<size_t>(n));
    }
    va_end(ap2);
    return out;
}

std::string fourcc_name(uint32_t f) {
    char s[5];
    for (int i = 0; i < 4; ++i) {
        const char c = static_cast<char>((f >> (8 * i)) & 0xff);
        s[i] = (c >= 0x20 && c < 0x7f) ? c : '?';
    }
    s[4] = 0;
    return s;
}

std::string modifier_name(uint64_t m) {
    if (m == 0) return "LINEAR";
    if (m == 0x00ffffffffffffffull) return "INVALID(implicit)";
    const unsigned vendor = static_cast<unsigned>(m >> 56);
    const char* v = "vendor?";
    switch (vendor) {
        case 0x01: v = "INTEL"; break;
        case 0x02: v = "AMD"; break;
        case 0x03: v = "NVIDIA"; break;
        case 0x04: v = "SAMSUNG"; break;
        case 0x05: v = "QCOM"; break;
        case 0x06: v = "VIVANTE"; break;
        case 0x07: v = "BROADCOM"; break;
        case 0x08: v = "ARM"; break;
        case 0x09: v = "ALLWINNER"; break;
        case 0x0a: v = "AMLOGIC"; break;
        default: break;
    }
    return strfmt("%s:0x%014llx", v, static_cast<unsigned long long>(m & 0x00ffffffffffffffull));
}

void set_log_level(LogLevel level) { g_level.store(static_cast<int>(level)); }
LogLevel log_level() { return static_cast<LogLevel>(g_level.load()); }

void log_msg(LogLevel level, const char* fmt, ...) {
    if (static_cast<int>(level) > g_level.load()) return;
    static const char* names[] = {"error", "warn ", "info ", "debug"};

    char thread[16] = {0};
    pthread_getname_np(pthread_self(), thread, sizeof(thread));

    va_list ap;
    va_start(ap, fmt);
    char msg[1024];
    std::vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    std::lock_guard<std::mutex> lock(g_log_mutex);
    std::fprintf(stderr, "[%6lld.%03ld] %s [%s] %s\n", static_cast<long long>(ts.tv_sec), ts.tv_nsec / 1000000,
                 names[static_cast<int>(level)], thread, msg);
}

}  // namespace kmscap
