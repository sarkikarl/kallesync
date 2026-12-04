// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
//
// Small helpers: an owning file descriptor, clocks, logging.
#pragma once

#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <string>
#include <utility>

#include <unistd.h>

namespace kmscap {

// Owns a file descriptor and closes it once.
class Fd {
public:
    Fd() = default;
    explicit Fd(int fd) : fd_(fd) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& o) noexcept : fd_(std::exchange(o.fd_, -1)) {}
    Fd& operator=(Fd&& o) noexcept {
        if (this != &o) reset(std::exchange(o.fd_, -1));
        return *this;
    }
    ~Fd() { reset(); }

    int get() const { return fd_; }
    bool valid() const { return fd_ >= 0; }
    int release() { return std::exchange(fd_, -1); }
    void reset(int fd = -1) {
        if (fd_ >= 0) ::close(fd_);
        fd_ = fd;
    }

private:
    int fd_ = -1;
};

inline int64_t monotonic_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

// Copies a std::string into a fixed char array, always NUL-terminated.
template <size_t N>
void copy_str(char (&dst)[N], const std::string& src) {
    const size_t n = src.size() < N - 1 ? src.size() : N - 1;
    std::memcpy(dst, src.data(), n);
    std::memset(dst + n, 0, N - n);
}

template <size_t N>
std::string from_fixed(const char (&src)[N]) {
    return std::string(src, strnlen(src, N));
}

std::string strfmt(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::string fourcc_name(uint32_t fourcc);
std::string modifier_name(uint64_t modifier);

// ---- logging ------------------------------------------------------------------------------

enum class LogLevel { Error = 0, Warn = 1, Info = 2, Debug = 3 };

void set_log_level(LogLevel level);
LogLevel log_level();
void log_msg(LogLevel level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

#define LOG_E(...) ::kmscap::log_msg(::kmscap::LogLevel::Error, __VA_ARGS__)
#define LOG_W(...) ::kmscap::log_msg(::kmscap::LogLevel::Warn, __VA_ARGS__)
#define LOG_I(...) ::kmscap::log_msg(::kmscap::LogLevel::Info, __VA_ARGS__)
#define LOG_D(...)                                                                                  \
    do {                                                                                            \
        if (::kmscap::log_level() >= ::kmscap::LogLevel::Debug)                                     \
            ::kmscap::log_msg(::kmscap::LogLevel::Debug, __VA_ARGS__);                              \
    } while (0)

}  // namespace kmscap
