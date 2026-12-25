/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: parental control's PIN and locked games (pc5_parental.h). */
#include "pc5_parental.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int parental_path(const char *root, char *out, size_t size)
{
    return pc5_format(out, size, "%s/" PC5_PARENTAL_FILE, root);
}

void pc5_parental_clear(Pc5Parental *parental)
{
    memset(parental, 0, sizeof(*parental));
}

int pc5_pin_valid(const char *pin)
{
    if (!pin || strlen(pin) != PC5_PIN_DIGITS) return 0;
    for (int i = 0; i < PC5_PIN_DIGITS; i++)
        if (pin[i] < '0' || pin[i] > '9') return 0;
    return 1;
}

static void pin_hash(const uint8_t salt[PC5_PIN_SALT], const char *pin, uint8_t out[32])
{
    Pc5Sha256 sha;
    pc5_sha256_init(&sha);
    pc5_sha256_update(&sha, salt, PC5_PIN_SALT);
    pc5_sha256_update(&sha, pin, strlen(pin));
    pc5_sha256_final(&sha, out);
    for (int i = 1; i < PC5_PIN_ROUNDS; i++) {
        pc5_sha256_init(&sha);
        pc5_sha256_update(&sha, salt, PC5_PIN_SALT);
        pc5_sha256_update(&sha, out, 32);
        pc5_sha256_final(&sha, out);
    }
}

static int hex_value(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Exactly size bytes of hex digits at text: 0, or -1. */
static int hex_read(const char *text, uint8_t *out, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        int high = hex_value((unsigned char)text[2 * i]), low = high < 0 ? -1 : hex_value((unsigned char)text[2 * i + 1]);
        if (high < 0 || low < 0) return -1;
        out[i] = (uint8_t)(high << 4 | low);
    }
    return 0;
}

static void hex_put(Pc5Buf *buf, const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < size; i++) pc5_buf_printf(buf, "%02x", data[i]);
}

int pc5_parental_locked(const Pc5Parental *parental, const char *id)
{
    if (!parental->on || !id || !id[0]) return 0;
    for (int i = 0; i < parental->lock_count; i++)
        if (!strcmp(parental->locks[i], id)) return 1;
    return 0;
}

int pc5_parental_lock(Pc5Parental *parental, const char *id, int locked)
{
    int at = -1;
    if (!id || !id[0] || strlen(id) >= PC5_ID) return -1;
    for (int i = 0; i < parental->lock_count; i++)
        if (!strcmp(parental->locks[i], id)) at = i;
    if (locked && at < 0) {
        if (parental->lock_count >= PC5_MAX_GAMES) return -1;
        pc5_copy(parental->locks[parental->lock_count++], PC5_ID, id);
    } else if (!locked && at >= 0) {
        parental->lock_count--;
        if (at != parental->lock_count) memcpy(parental->locks[at], parental->locks[parental->lock_count], PC5_ID);
        parental->locks[parental->lock_count][0] = 0;
    }
    return 0;
}

int pc5_parental_load(const char *root, Pc5Parental *parental)
{
    char file[PC5_PATH];
    Pc5Buf text = { 0 };

    pc5_parental_clear(parental);
    if (parental_path(root, file, sizeof(file)) || pc5_read_file(file, &text, 64 * 1024)) return -1;
    for (char *line = (char *)text.data, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        line[strcspn(line, "\r")] = 0;
        char *equals = strchr(line, '=');
        if (line[0] == '#' || !equals) continue;
        char *name = line, *value = equals + 1;
        for (char *end = equals; end > name && (end[-1] == ' ' || end[-1] == '\t'); end--) end[-1] = 0;
        *equals = 0;
        while (*value == ' ' || *value == '\t') value++;
        for (size_t n = strlen(value); n && (value[n - 1] == ' ' || value[n - 1] == '\t'); n--) value[n - 1] = 0;
        if (!strcmp(name, "pin")) {
            if (strlen(value) == 2 * PC5_PIN_SALT + 1 + 64 && value[2 * PC5_PIN_SALT] == ':' &&
                !hex_read(value, parental->salt, PC5_PIN_SALT) && !hex_read(value + 2 * PC5_PIN_SALT + 1, parental->hash, 32))
                parental->on = 1;
        } else if (!strcmp(name, "lock")) {
            pc5_parental_lock(parental, value, 1);
        }
    }
    pc5_buf_free(&text);
    if (!parental->on) pc5_parental_clear(parental);
    return parental->on ? 0 : -1;
}

int pc5_parental_save(const char *root, const Pc5Parental *parental)
{
    char file[PC5_PATH], dir[PC5_PATH];
    Pc5Buf text = { 0 };
    int rc;

    if (parental_path(root, file, sizeof(file))) return -1;
    if (!parental->on) return unlink(file) && pc5_exists(file) ? -1 : 0;
    if (pc5_format(dir, sizeof(dir), "%s/pc5", root) || (!pc5_is_dir(dir) && pc5_mkdirs(dir))) return -1;
    pc5_buf_puts(&text, "# PC5's parental control (Settings > Parental control). The PIN is kept as a salted hash.\n"
                        "# Forgot the PIN? Delete this file: parental control is off, and no game is locked.\n");
    pc5_buf_puts(&text, "pin = ");
    hex_put(&text, parental->salt, PC5_PIN_SALT);
    pc5_buf_puts(&text, ":");
    hex_put(&text, parental->hash, 32);
    pc5_buf_puts(&text, "\n");
    for (int i = 0; i < parental->lock_count; i++) pc5_buf_printf(&text, "lock = %s\n", parental->locks[i]);
    rc = text.data ? pc5_write_file(file, text.data, text.len) : -1;
    pc5_buf_free(&text);
    return rc;
}

int pc5_parental_set_pin(Pc5Parental *parental, const char *pin, int (*random)(void *data, size_t size))
{
    uint8_t salt[PC5_PIN_SALT];
    if (!pc5_pin_valid(pin) || !random || random(salt, sizeof(salt))) return -1;
    memcpy(parental->salt, salt, sizeof(salt));
    pin_hash(parental->salt, pin, parental->hash);
    parental->on = 1;
    return 0;
}

int pc5_parental_check(const Pc5Parental *parental, const char *pin)
{
    uint8_t hash[32];
    unsigned differ = 0;
    if (!parental->on || !pc5_pin_valid(pin)) return 0;
    pin_hash(parental->salt, pin, hash);
    for (int i = 0; i < 32; i++) differ |= (unsigned)(hash[i] ^ parental->hash[i]);
    return !differ;
}

int pc5_pin_wait(const Pc5PinTries *tries, uint64_t now_ms)
{
    if (now_ms >= tries->wait_until) return 0;
    return (int)((tries->wait_until - now_ms + 999) / 1000);
}

int pc5_pin_tried(Pc5PinTries *tries, int right, uint64_t now_ms)
{
    if (right) {
        tries->wrong = 0;
        tries->wait_until = 0;
        return 0;
    }
    if (++tries->wrong >= PC5_PIN_TRIES) {
        tries->wrong = 0;
        tries->wait_until = now_ms + PC5_PIN_WAIT_S * 1000u;
    }
    return pc5_pin_wait(tries, now_ms);
}
