// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 sarkikarl (https://github.com/sarkikarl)
#include <gtest/gtest.h>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "kmscap_ipc.h"
#include "kmscap_protocol.h"

TEST(Protocol, SendReceiveWithFds) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv), 0);

    kmscap_buffers b{};
    kmscap_init_header(&b.h, KMSCAP_MSG_BUFFERS, sizeof(b));
    b.count = 2;
    b.width = 1920;
    int pipes[2];
    ASSERT_EQ(pipe(pipes), 0);
    ASSERT_EQ(kmscap_send(sv[0], &b, sizeof(b), pipes, 2), 0);

    unsigned char buf[512];
    int fds[KMSCAP_MAX_BUFFERS];
    int n = 0;
    const ssize_t len = kmscap_recv(sv[1], buf, sizeof(buf), fds, KMSCAP_MAX_BUFFERS, &n, 0);
    ASSERT_EQ(len, static_cast<ssize_t>(sizeof(b)));
    ASSERT_EQ(n, 2);
    EXPECT_TRUE(kmscap_check(buf, len, KMSCAP_MSG_BUFFERS, sizeof(kmscap_buffers)));
    EXPECT_FALSE(kmscap_check(buf, len, KMSCAP_MSG_FRAME, sizeof(kmscap_frame)));

    // The received fds are new descriptors for the same pipe ends, close-on-exec.
    struct stat a{}, c{};
    fstat(pipes[0], &a);
    fstat(fds[0], &c);
    EXPECT_EQ(a.st_ino, c.st_ino);
    EXPECT_TRUE(fcntl(fds[0], F_GETFD) & FD_CLOEXEC);
    for (int i = 0; i < n; ++i) close(fds[i]);
    close(pipes[0]);
    close(pipes[1]);
    close(sv[0]);
    close(sv[1]);
}

TEST(Protocol, TruncatedPacketIsRejected) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv), 0);
    kmscap_monitor_list big{};
    kmscap_init_header(&big.h, KMSCAP_MSG_MONITOR_LIST, sizeof(big));
    ASSERT_EQ(kmscap_send(sv[0], &big, sizeof(big), nullptr, 0), 0);
    unsigned char small[64];
    int n = 0;
    EXPECT_EQ(kmscap_recv(sv[1], small, sizeof(small), nullptr, 0, &n, 0), -EMSGSIZE);
    close(sv[0]);
    close(sv[1]);
}

TEST(Protocol, CheckRejectsBadHeaders) {
    kmscap_hello h{};
    kmscap_init_header(&h.h, KMSCAP_MSG_HELLO, sizeof(h));
    EXPECT_TRUE(kmscap_check(&h, sizeof(h), KMSCAP_MSG_HELLO, sizeof(h)));
    h.h.version = 99;
    EXPECT_FALSE(kmscap_check(&h, sizeof(h), KMSCAP_MSG_HELLO, sizeof(h)));
    h.h.version = KMSCAP_PROTOCOL_VERSION;
    h.h.size = 8;
    EXPECT_FALSE(kmscap_check(&h, sizeof(h), KMSCAP_MSG_HELLO, sizeof(h)));
    EXPECT_FALSE(kmscap_check(&h, 4, KMSCAP_MSG_HELLO, sizeof(h)));
}

TEST(Protocol, FourccMatchesDrm) {
    EXPECT_EQ(KMSCAP_FOURCC_XRGB8888, 0x34325258u);  // DRM_FORMAT_XRGB8888
}
