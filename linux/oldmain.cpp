// Complete main.cpp for Linux - Pure Binary Network Integration
#include "MainInterface.h"
//#include "ScreenCapture.h"

#include "capture.h"
#include <chrono>
#include <thread>
#include <iostream>
#include <csignal>
#include <arpa/inet.h>
#include "frameComp.h"
#include "udp.h"
#include "kbm.h"
#include "SetSettings.h"
#include <atomic>
#include <fstream>
#include "memoryServer.h"
#include <atomic>
#include "main.h"
#include "Controls.h"
#include "udpClient.h"
#include "udpServer.h"
#include "threadStructures.h"
#include "config.h"
#include "protocol.h"

void signalHandler(int signum) {
    std::cout << "Interrupt signal (" << signum << ") received.\n";
    //trip capture to shutdown 
    shutdownApplication();
    exit(signum);
}

void shutdownApplication() {
    
}

void handshake(udpServer &server, udpClient &client){//temporary until real handshake is added
    while(!udpServerGet(server)){usleep(1000);}//maintain blockingio
    //right after hand shake send settings below is temporary
    char testsignal[8];
    memcpy(&testsignal, server.buf, sizeof(testsignal));
    if(testsignal[0] == 't' && testsignal[7] == '9' && testsignal[6] == '6'){
        udpSend(reinterpret_cast<const char*>(&g_config->toWin), sizeof(ConfigToWin), client);
        std::cout << "sent handshake to port: ";
    }//receive winfaults
    return;
}
ToLinux incoming;
FromLinux outgoing;
void handleTelementry(){
    if(g_mainData.back()->displayPort != 0 && g_captureData.back()->signals[0] == 0){
        g_captureData.back()->signals[0] = 1;        // mark capture as running
        g_captureData.swap();
        *g_captureData.back() = *g_captureData.front();

        g_mainData.back()->signals[1] = 1;           // tell capture() to start its loop
        g_mainData.swap();
        *g_mainData.back() = *g_mainData.front();

        std::thread capture_t(capture);
        capture_t.detach();
    }
}


int main(int argc, char** argv) {//do not allow flipping in open gl settings it creates an error during pulling frames and they show up on the veiw port side
    InitConfig();//will be loading backend data;
    InitThreadStructures();
    // Register signal handler for clean shutdown
    //signal(SIGINT, signalHandler);
    std::cout << "Inits completed" << "\n";
    LinuxMain* vars = g_mainData.back();
    g_mainData.swap();
    *g_mainData.back() = *g_mainData.front();

    const char* socket_path = "/run/kallesync/kallesync.sock";//memory sockets to connect to lin ui
    /*
    to run the sock above the executable needs these commands after compiling
    sudo chown :kallesync ./kallesync
    sudo chmod g+s ./myapp
    for ui side it will need this sudo is sudo for back end
    */
    if(vars->startMain != true){
        int server_fd = create_server(socket_path);
        int client_fd = wait_for_client(server_fd);
        while(!vars->startMain == 0){
            read(client_fd, g_mainData.back(), sizeof(LinuxMain));
            g_mainData.swap();
            *g_mainData.back() = *g_mainData.front();
            vars = g_mainData.back();
            write(client_fd, vars, sizeof(LinuxMain));
        }
    }
    std::cout << "passed waiting for front end\n";
    *vars = *g_mainData.back();
    g_mainData.swap();
    *g_mainData.back() = *g_mainData.front();
    udpServer handshakeServer = udpServerStart("any", g_config->handshakePortRec, 1024);
    udpClient handshakeClient = udpClientStart((IntToIp(vars->winip)).c_str(), g_config->handshakePortSend);
    handshake(handshakeServer, handshakeClient);//temporary until real handshake is added
    //startEncryption(handshakeServer, handshakeClient);//would wait until handshake is completed before forwarding
    std::cout <<  vars->handshakePortRec << " passed hand shake\n";
    udpServer tServer = udpServerStart("any", vars->kbmSendPort, 1024);
    udpClient tClient = udpClientStart((IntToIp(vars->winip)).c_str(), vars->kbmRecvPort);
    std::cout << "entering tele loop\n";
    while (vars->startMain) {
        std::cout << "in tele loop\n";
        // 1. RECEIVE from Windows
        if(udpServerGet(tServer)) {
            memcpy(&incoming, tServer.buf, sizeof(ToLinux));
            Kbm(incoming.kbm);
            handleTelementry();
            // 2. SEND response (same every time for now)
            memcpy(&outgoing.capture, g_captureData.front(), sizeof(CaptureData));
            memcpy(&outgoing.main, g_mainData.front(), sizeof(LinuxMain));
            udpSend(reinterpret_cast<const char*>(&outgoing), sizeof(outgoing), tClient);
        }
    }
    std::cout << "\nShutdown initiated..." << std::endl;
    shutdownApplication();
    
    std::cout << "KalleSync shutdown complete.\n";
    return 0;
}