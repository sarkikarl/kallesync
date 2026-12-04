#pragma once
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cstring>

int create_server(const char* socket_path);
int wait_for_client(int server_fd);
void cleanup(int server_fd, int client_fd, const char* socket_path);
