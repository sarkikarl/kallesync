#include "kbm.h"
#include "udpServer.h"
#include "udpClient.h"
#include "Controls.h"
#include "MainInterface.h"
#include <atomic>
#include "main.h"
#include "protocol.h"


void Kbm(KbmData& kbmstate) {
    moveMouse(kbmstate.mouseX, kbmstate.mouseY);
    
    //mouse buttons
    for(int i = 0; i < 5; i++){
        sendMouseButtons((i+1), kbmstate.buttons[i]);
        //std::cout << "Mouse button " << i+1 << " " << (kbmstate.buttons[i] ? "pressed" : "released") << std::endl;
    }
    scrollWheel(kbmstate.wheelDelta / 120);
    for(int i = 0; i < 140; i++){
        sendKeys(i, kbmstate.keys[i]);
    }
}