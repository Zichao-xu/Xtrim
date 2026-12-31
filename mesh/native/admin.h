// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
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
    if (tty) fputs(prompt, stderr);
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
#ifdef AXIS_PACKET_FLOW
// The phone keeps a random key in its system keychain. There is no passphrase to
// guess, and the memory-hard step below exceeds what iOS lets an extension use.
#define VAULT "AXVLT02"
static const uint8_t *host_key;
static int vault_key(uint8_t key[32], const Vault *v, int create) {
    CHECK(host_key, "administrator locked: the device key is unavailable");
    axis_hmac(key, host_key, 32, VAULT, sizeof VAULT, v->salt, sizeof v->salt);
    return 0;
}
#else
#define VAULT "AXVLT01"
static int vault_key(uint8_t key[32], const Vault *v, int create) {
    char pass[1024], repeat[sizeof pass];
    password(pass, sizeof pass, create ? "New admin passphrase: " : "Unlock administrator: ");
    if (create && isatty(0)) {
        password(repeat, sizeof repeat, "Repeat passphrase: ");
        CHECK(!strcmp(pass, repeat), "passphrases differ");
        axis_wipe(repeat, sizeof repeat);
    }
    // Vault v1: 64 MiB, three passes, one lane for the portable serial build.
    int rc = argon2id_hash_raw(3, 64*1024, 1, pass, strlen(pass), v->salt, sizeof v->salt, key, 32);
    axis_wipe(pass, sizeof pass);
    return rc;
}
#endif
static Vault admin_key(SigningKey *k, const char *source, int create) {
    Vault v = {.magic = VAULT};
    if (create) randombytes(v.salt, sizeof v.salt);
    else {
        read_exact(source, &v, sizeof v, 1);
        CHECK(!memcmp(v.magic, VAULT, 8), "invalid admin backup");
    }
    uint8_t key[32];
    axis_aead a;
    int rc = vault_key(key, &v, create);
    CHECK(!rc && !axis_aead_init(&a, key), "admin key derivation failed");
    axis_wipe(key, sizeof key);
    if (create) {
        generate_key(k);
        axis_aead_seal(&a, 0, v.magic, sizeof v.magic, v.data, (uint8_t *)k, sizeof *k, v.tag);
    } else
        rc = axis_aead_open(&a, 0, v.magic, sizeof v.magic, (uint8_t *)k, v.data, sizeof *k, v.tag);
    axis_aead_wipe(&a);
    CHECK(!rc, "administrator locked: incorrect passphrase or damaged backup");
    if (create) save_exact("admin.vault", &v, sizeof v);
    return v;
}
static void administrator(SigningKey *k) {
    struct stat st;
    int fresh = lstat("admin.vault", &st);
    CHECK(!fresh || errno == ENOENT, "cannot inspect admin vault");
    admin_key(k, "admin.vault", fresh);
}
