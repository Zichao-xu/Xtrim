// A random admin identity, unlocked for one operation only. The node
// credential is never part of this backup. Every seal gets a fresh salt.
#include <argon2.h>
#ifndef _WIN32
#include <termios.h>
#endif
typedef struct {
    uint8_t magic[8], salt[16], data[sizeof(SigningKey)], tag[16];
} Vault;
static void password(char *s, size_t cap, const char *prompt) {
    int tty = isatty(0);
    if (tty) fputs(prompt, stderr);
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    CHECK(!tty || (GetConsoleMode(h, &mode) && SetConsoleMode(h, mode & ~ENABLE_ECHO_INPUT)),
          "cannot disable console echo");
#else
    struct termios mode, hidden;
    if (tty) {
        CHECK(!tcgetattr(0, &mode), "cannot inspect terminal");
        hidden = mode;
        hidden.c_lflag &= ~ECHO;
        CHECK(!tcsetattr(0, TCSAFLUSH, &hidden), "cannot disable terminal echo");
    }
#endif
    char *line = fgets(s, cap, stdin);
#ifdef _WIN32
    if (tty) SetConsoleMode(h, mode);
#else
    if (tty) tcsetattr(0, TCSANOW, &mode);
#endif
    if (tty) fputc('\n', stderr);
    CHECK(line && strchr(s, '\n'), "administrator locked: supply a passphrase line on stdin");
    s[strcspn(s, "\r\n")] = 0;
    CHECK(*s, "empty passphrase");
}
static Vault admin_key(SigningKey *k, const char *source, int create) {
    Vault v = {.magic = "AXVLT01"};
    if (create) randombytes(v.salt, sizeof v.salt);
    else {
        read_exact(source, &v, sizeof v, 1);
        CHECK(!memcmp(v.magic, "AXVLT01", 8), "invalid admin backup");
    }
    char pass[1024], repeat[sizeof pass];
    password(pass, sizeof pass, create ? "New admin passphrase: " : "Unlock administrator: ");
    if (create && isatty(0)) {
        password(repeat, sizeof repeat, "Repeat passphrase: ");
        CHECK(!strcmp(pass, repeat), "passphrases differ");
        axis_wipe(repeat, sizeof repeat);
    }
    uint8_t key[32];
    axis_aead a;
    // Vault v1: 64 MiB, three passes, one lane for the portable serial build.
    int rc = argon2id_hash_raw(3, 64*1024, 1, pass, strlen(pass), v.salt, sizeof v.salt, key, sizeof key);
    axis_wipe(pass, sizeof pass);
    CHECK(!rc && !axis_aead_init(&a, key), "admin key derivation failed");
    axis_wipe(key, sizeof key);
    if (create) {
        struct stat st;
        if (!lstat("admin.pq", &st)) read_exact("admin.pq", k, sizeof *k, 1);
        else {
            CHECK(errno == ENOENT, "cannot check legacy administrator");
            generate_key(k);
        }
        axis_aead_seal(&a, 0, v.magic, sizeof v.magic, v.data, (uint8_t *)k, sizeof *k, v.tag);
    } else
        rc = axis_aead_open(&a, 0, v.magic, sizeof v.magic, (uint8_t *)k, v.data, sizeof *k, v.tag);
    axis_aead_wipe(&a);
    CHECK(!rc, "administrator locked: incorrect passphrase or damaged backup");
    if (create) {
        save_exact("admin.vault", &v, sizeof v);
        if (!access("admin.pq", F_OK))
            fputs("Legacy admin.pq remains. Verify your backup and remove the plaintext securely.\n", stderr);
    }
    return v;
}
static void administrator(SigningKey *k) {
    struct stat st;
    int fresh = lstat("admin.vault", &st);
    CHECK(!fresh || errno == ENOENT, "cannot inspect admin vault");
    admin_key(k, "admin.vault", fresh);
}
