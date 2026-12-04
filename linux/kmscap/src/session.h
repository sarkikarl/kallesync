// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
//
// One connected client, served on its own thread (which also owns its EGL context).
#pragma once

#include <atomic>
#include <memory>
#include <thread>

#include "stream.h"
#include "util.h"

namespace kmscap {

class Session final : public Outbox {
public:
    Session(Fd sock, int id, uid_t uid, pid_t pid, const ServerConfig& cfg, int reap_fd);
    ~Session() override;

    void start();
    void notify_hotplug();
    void request_stop();
    void join();
    bool finished() const { return finished_; }

    bool send(const void* msg, size_t len, const int* fds, int nfds) override;

private:
    void run();
    bool handle(const void* buf, ssize_t len);
    void reply_error(uint32_t code, const std::string& msg);
    void wake();

    Fd sock_;
    Fd wake_fd_;
    int id_;
    uid_t uid_;
    pid_t pid_;
    ServerConfig cfg_;
    int reap_fd_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> hotplug_{false};
    std::atomic<bool> finished_{false};
    bool hello_ = false;
    bool broken_ = false;
    std::unique_ptr<Stream> stream_;
};

}  // namespace kmscap
