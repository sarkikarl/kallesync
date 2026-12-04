/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 sarkikarl (https://github.com/sarkikarl)
 *
 * Send and receive one kmscap message (one SOCK_SEQPACKET packet) with optional file
 * descriptors. Header-only, MIT, shared by the server and clients.
 */
#ifndef KMSCAP_IPC_H
#define KMSCAP_IPC_H

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "kmscap_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns 0 on success, -errno on failure. Never raises SIGPIPE. */
static inline int kmscap_send(int sock, const void* msg, size_t len, const int* fds, int nfds) {
    struct iovec iov;
    struct msghdr mh;
    union {
        char buf[CMSG_SPACE(sizeof(int) * KMSCAP_MAX_BUFFERS)];
        struct cmsghdr align;
    } ctrl;

    if (nfds < 0 || nfds > KMSCAP_MAX_BUFFERS) return -EINVAL;

    iov.iov_base = (void*)msg;
    iov.iov_len = len;
    memset(&mh, 0, sizeof(mh));
    mh.msg_iov = &iov;
    mh.msg_iovlen = 1;
    if (nfds > 0) {
        struct cmsghdr* cm;
        memset(&ctrl, 0, sizeof(ctrl));
        mh.msg_control = ctrl.buf;
        mh.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)nfds);
        cm = CMSG_FIRSTHDR(&mh);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)nfds);
        memcpy(CMSG_DATA(cm), fds, sizeof(int) * (size_t)nfds);
    }
    for (;;) {
        ssize_t n = sendmsg(sock, &mh, MSG_NOSIGNAL);
        if (n == (ssize_t)len) return 0;
        if (n >= 0) return -EMSGSIZE;
        if (errno == EINTR) continue;
        return -errno;
    }
}

/* Receives one packet into buf (capacity cap). Received fds are stored in fds (up to
 * max_fds, close-on-exec) and their count in *nfds; any beyond max_fds are closed.
 * Returns the packet length, 0 on orderly shutdown, or -errno. A packet longer than cap
 * gives -EMSGSIZE (and its fds are closed). */
static inline ssize_t kmscap_recv(int sock, void* buf, size_t cap, int* fds, int max_fds, int* nfds, int flags) {
    struct iovec iov;
    struct msghdr mh;
    struct cmsghdr* cm;
    union {
        char buf[CMSG_SPACE(sizeof(int) * KMSCAP_MAX_BUFFERS)];
        struct cmsghdr align;
    } ctrl;
    ssize_t n;
    int got = 0;

    *nfds = 0;
    iov.iov_base = buf;
    iov.iov_len = cap;
    memset(&mh, 0, sizeof(mh));
    mh.msg_iov = &iov;
    mh.msg_iovlen = 1;
    mh.msg_control = ctrl.buf;
    mh.msg_controllen = sizeof(ctrl.buf);

    do {
        n = recvmsg(sock, &mh, MSG_CMSG_CLOEXEC | flags);
    } while (n < 0 && errno == EINTR);
    if (n < 0) return -errno;

    for (cm = CMSG_FIRSTHDR(&mh); cm; cm = CMSG_NXTHDR(&mh, cm)) {
        if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
            int count = (int)((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            int i;
            for (i = 0; i < count; ++i) {
                int fd;
                memcpy(&fd, CMSG_DATA(cm) + sizeof(int) * (size_t)i, sizeof(int));
                if (fds && got < max_fds) {
                    fds[got++] = fd;
                } else {
                    close(fd);
                }
            }
        }
    }
    *nfds = got;

    if ((mh.msg_flags & MSG_TRUNC) || (mh.msg_flags & MSG_CTRUNC)) {
        int i;
        for (i = 0; i < got; ++i) close(fds[i]);
        *nfds = 0;
        return -EMSGSIZE;
    }
    return n;
}

/* Checks magic, version, type and exact size of a received message. */
static inline int kmscap_check(const void* buf, ssize_t len, uint16_t type, size_t expected) {
    const struct kmscap_header* h = (const struct kmscap_header*)buf;
    if (len < (ssize_t)sizeof(*h)) return 0;
    if (h->magic != KMSCAP_MAGIC || h->version != KMSCAP_PROTOCOL_VERSION) return 0;
    if (h->type != type || h->size != (uint32_t)len || (size_t)len != expected) return 0;
    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* KMSCAP_IPC_H */
