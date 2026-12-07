// Creates the auth key the Linux backend checks Windows logins against.
// install.sh installs it as /usr/local/sbin/kallesync-setup-auth and runs it when no key
// exists. Run it by hand to change the password:
//   sudo kallesync-setup-auth          writes /etc/kallesync/auth.key
//   kallesync-setup-auth FILE          writes FILE instead (point authKey= in the config at it)
//
// It picks a random salt, derives the key with Argon2id and writes salt, cost and key
// (crypto::AuthKeyFile, 64 bytes), readable by the owner only (mode 0600). The password
// itself is never stored. The Windows user enters the same password at runtime. Linux only.
//
// Build (compile.sh does this, from linux/):
//   g++ -std=c++17 -O2 -o setup_auth ../shared/crypto/setup_auth.cpp -lsodium

#include "crypto.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <fcntl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

// Keep in step with DEFAULT_AUTH_KEY_PATH in linux/config.h.
static const char* DEFAULT_KEY_DIR  = "/etc/kallesync";
static const char* DEFAULT_KEY_PATH = "/etc/kallesync/auth.key";

static void read_password(char* buf, size_t max) {
    struct termios old, noecho;
    bool tty = tcgetattr(STDIN_FILENO, &old) == 0;
    if (tty) {
        noecho = old;
        noecho.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(STDIN_FILENO, TCSANOW, &noecho);
    }
    if (fgets(buf, (int)max, stdin)) {
        size_t len = strlen(buf);
        if (len > 0 && buf[len-1] == '\n') buf[len-1] = '\0';
    }
    if (tty) tcsetattr(STDIN_FILENO, TCSANOW, &old);
    printf("\n");
}

// Writes the key to a temp file with mode 0600, then renames it over path, so a failed
// write never leaves a broken or half-written key behind.
static bool write_key(const char* path, const crypto::AuthKeyFile& key) {
    std::string tmp = std::string(path) + ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        fprintf(stderr, "Can't write %s: %s\n", tmp.c_str(), strerror(errno));
        return false;
    }
    bool ok = fchmod(fd, 0600) == 0
           && write(fd, &key, sizeof(key)) == (ssize_t)sizeof(key)
           && fsync(fd) == 0;
    if (!ok) fprintf(stderr, "Failed writing %s: %s\n", tmp.c_str(), strerror(errno));
    if (close(fd) != 0) ok = false;
    if (ok && rename(tmp.c_str(), path) != 0) {
        fprintf(stderr, "Can't replace %s: %s\n", path, strerror(errno));
        ok = false;
    }
    if (!ok) unlink(tmp.c_str());
    return ok;
}

int main(int argc, char** argv) {
    if (argc > 2 || (argc == 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")))) {
        printf("Usage: %s [FILE]   (default %s)\n", argv[0], DEFAULT_KEY_PATH);
        return argc > 2 ? 2 : 0;
    }
    const char* path = argc == 2 ? argv[1] : DEFAULT_KEY_PATH;

    if (!crypto::init()) {
        fprintf(stderr, "libsodium failed to start.\n");
        return 1;
    }

    // Check the default location is writable before asking for the password.
    if (argc < 2) {
        if (geteuid() != 0) {
            fprintf(stderr, "Writing %s needs root: sudo %s\n", path, argv[0]);
            return 1;
        }
        if (mkdir(DEFAULT_KEY_DIR, 0755) != 0 && errno != EEXIST) {
            fprintf(stderr, "Can't create %s: %s\n", DEFAULT_KEY_DIR, strerror(errno));
            return 1;
        }
    }

    printf("KalleSync auth key setup\n");
    printf("Enter password: ");
    fflush(stdout);

    char password[256] = {};
    read_password(password, sizeof(password));

    printf("Confirm password: ");
    fflush(stdout);

    char confirm[256] = {};
    read_password(confirm, sizeof(confirm));

    bool match = strcmp(password, confirm) == 0;
    bool empty = password[0] == '\0';
    explicit_bzero(confirm, sizeof(confirm));
    if (!match || empty) {
        explicit_bzero(password, sizeof(password));
        fprintf(stderr, empty ? "Password can't be empty.\n" : "Passwords do not match.\n");
        return 1;
    }

    crypto::AuthKeyFile key;
    bool derived = crypto::make_auth_key_file(password, key);
    explicit_bzero(password, sizeof(password));
    if (!derived) {
        explicit_bzero(&key, sizeof(key));
        fprintf(stderr, "Argon2id failed: not enough memory (it needs %u MiB).\n",
                crypto::KDF_MEMLIMIT >> 20);
        return 1;
    }

    bool ok = write_key(path, key);
    explicit_bzero(&key, sizeof(key));
    if (!ok) return 1;

    printf("Auth key written to %s (mode 0600).\n", path);
    printf("Give the password to the Windows user. Linux never needs it again.\n");
    return 0;
}
