// Run once on Linux to create the auth.key file:
//   g++ -o setup_auth crypto/setup_auth.cpp && ./setup_auth
//
// This derives SHA256(password) and writes 32 raw bytes to auth.key.
// Linux loads auth.key at startup. The password itself is never stored.
// Windows user enters the same password at runtime.

#include "crypto.hpp"
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#  include <conio.h>
static void read_password(char* buf, size_t max) {
    size_t i = 0;
    int c;
    while (i < max - 1 && (c = _getch()) != '\r' && c != '\n') {
        buf[i++] = (char)c;
    }
    buf[i] = '\0';
}
#else
#  include <termios.h>
#  include <unistd.h>
static void read_password(char* buf, size_t max) {
    struct termios old, noecho;
    tcgetattr(STDIN_FILENO, &old);
    noecho = old;
    noecho.c_lflag &= ~(tcflag_t)ECHO;
    tcsetattr(STDIN_FILENO, TCSANOW, &noecho);
    if (fgets(buf, (int)max, stdin)) {
        size_t len = strlen(buf);
        if (len > 0 && buf[len-1] == '\n') buf[len-1] = '\0';
    }
    tcsetattr(STDIN_FILENO, TCSANOW, &old);
    printf("\n");
}
#endif

int main() {
    printf("KalleSync auth key setup\n");
    printf("Enter password: ");
    fflush(stdout);

    char password[256] = {};
    read_password(password, sizeof(password));

    printf("Confirm password: ");
    fflush(stdout);

    char confirm[256] = {};
    read_password(confirm, sizeof(confirm));

    if (strcmp(password, confirm) != 0) {
        fprintf(stderr, "Passwords do not match.\n");
        return 1;
    }

    uint8_t auth_key[crypto::KEY_SIZE];
    crypto::derive_auth_key(password, auth_key);

    // Zero password from memory
    memset(password, 0, sizeof(password));
    memset(confirm,  0, sizeof(confirm));

    FILE* f = fopen("auth.key", "wb");
    if (!f) {
        fprintf(stderr, "Failed to write auth.key\n");
        return 1;
    }
    fwrite(auth_key, 1, crypto::KEY_SIZE, f);
    fclose(f);

    // Zero key from memory
    memset(auth_key, 0, sizeof(auth_key));

    printf("auth.key written (32 bytes).\n");
    printf("Keep auth.key on Linux. Give the password to the Windows user.\n");
    printf("Linux never needs the password again.\n");
    return 0;
}
