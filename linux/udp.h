#ifndef UDP_H
#define UDP_H
#include <iostream>
#include <string>
#include <cstring>
#include "frameComp.h"
//#include "chacha12_crypt.hpp"

#ifdef _WIN32
    #include <ws2tcpip.h>
    #pragma comment (lib, "ws2_32.lib")
#else
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <unistd.h>
    #define SOCKET int
    #define INVALID_SOCKET -1
    #define SOCKET_ERROR -1
    #define closesocket close
    #define WSAGetLastError() errno
#endif




int SetUdp(std::string ip, int port);

void sendFrame(CompressedFrame frame/*, RollingKeyManager encyptor*/);

int udpClean();

#endif //UDP_H