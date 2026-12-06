#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <cstdlib>
#include <iostream>

pid_t launch_audio_capture(uid_t user_uid, gid_t user_gid, char* ip, char* port) {
    pid_t pid = fork();
    
    if (pid == 0) {
        // Child process - drop to user privileges
        setgid(user_gid);
        setuid(user_uid);
        
        execl("./audio", ip, port, nullptr);
        
        // If exec fails
        _exit(1);
    }
    
    return pid;  // Parent gets child PID
}





int main(int argc, char* argv[]) {
    if (geteuid() != 0) {
        // Re-execute with sudo -E
        char** new_argv = new char*[argc + 3];
        new_argv[0] = (char*)"sudo";
        new_argv[1] = (char*)"-E";
        for (int i = 0; i < argc; i++) {
            new_argv[i + 2] = argv[i];
        }
        new_argv[argc + 2] = nullptr;
        
        execvp("sudo", new_argv);
        // If exec fails
        perror("Failed to elevate privileges");
        std::cerr << "Error: This program must be run with sudo -E, not as root directly\n";
        return 1;
    }
    
    const char* home = std::getenv("HOME");
    const char* sudo_user = std::getenv("SUDO_USER");
    
    if (!sudo_user) {
        std::cerr << "Error: This program must be run with sudo -E, not as root directly\n";
        return 1;
    }
    
    if (!home || std::string(home) == "/root") {
        std::cerr << "Error: This program must be run with sudo -E (environment not preserved)\n";
        return 1;
    }

    


    // Get the real user (who invoked sudo)
    uid_t real_uid = getuid();   // Will be 0 if running as root
    gid_t real_gid = getgid();
    
    // If started with sudo, get the original user from env
    const char* sudo_uid = getenv("SUDO_UID");
    const char* sudo_gid = getenv("SUDO_GID");
    
    if (sudo_uid) real_uid = atoi(sudo_uid);
    if (sudo_gid) real_gid = atoi(sudo_gid);

    char ip[]= "192.168.1.17";
    char port[] = "54069";
    
    pid_t audio_pid = launch_audio_capture(real_uid, real_gid, ip, port);
    
    // ... rest of your root-privileged code ...
    char e;
    
    std::cin >> e;
    
    // When done, clean up child
    kill(audio_pid, SIGTERM);
    waitpid(audio_pid, nullptr, 0);
}