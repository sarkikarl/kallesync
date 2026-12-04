#include "memoryServer.h"
#include <grp.h>

int create_server(const char* socket_path) {
    int server_fd = socket(AF_UNIX, SOCK_STREAM, 0);

    unlink(socket_path);

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);

    bind(server_fd, (sockaddr*)&addr, sizeof(addr));

    // Lock socket to kallesync group only — no world access
    struct group *grp = getgrnam("kallesync");
    if (grp) {
        chown(socket_path, 0, grp->gr_gid);  // root:kallesync
        chmod(socket_path, 0770);
    }

    listen(server_fd, 1);

    return server_fd;
}

int wait_for_client(int server_fd) {
    return accept(server_fd, nullptr, nullptr);
}

void cleanup(int server_fd, int client_fd, const char* socket_path) {
    close(client_fd);
    close(server_fd);
    unlink(socket_path);
}
