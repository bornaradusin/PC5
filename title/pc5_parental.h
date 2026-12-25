/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: parental control (Settings › Parental control). A 4-digit PIN locks the games chosen:
 * starting one, opening its menu or uninstalling it asks for the PIN, and so does Parental
 * control itself and the file manager. It is a family lock, not a guard against the console's
 * owner: deleting the file (PC5_PARENTAL_FILE, over FTP) turns it off, PIN and locks.
 *
 * The file, <root>/pc5/parental.txt, holds the PIN as a salted hash, never the PIN:
 *   pin = <salt, 32 hex digits>:<hash, 64 hex digits>
 *   lock = <a game's profile id>          (one line for each game locked)
 * The hash is SHA-256 of the salt's bytes and the PIN, taken again PC5_PIN_ROUNDS times. */
#ifndef PC5_PARENTAL_H
#define PC5_PARENTAL_H
#include "pc5.h"

#define PC5_PARENTAL_FILE "pc5/parental.txt"

enum {
    PC5_PIN_DIGITS = 4,
    PC5_PIN_TRIES = 3,        /* wrong PINs in a row before a wait */
    PC5_PIN_WAIT_S = 30,      /* the wait, in seconds */
    PC5_PIN_ROUNDS = 10000,
    PC5_PIN_SALT = 16,        /* bytes */
};

typedef struct Pc5Parental {
    int on;                              /* a PIN is set: parental control is on */
    uint8_t salt[PC5_PIN_SALT];
    uint8_t hash[32];
    int lock_count;
    char locks[PC5_MAX_GAMES][PC5_ID];   /* the games locked, by profile id */
} Pc5Parental;

/* Always fills parental (off, nothing locked, when there is no file or its PIN line is
 * unreadable). 0 when it is on, -1 when off. */
int pc5_parental_load(const char *root, Pc5Parental *parental);
/* Writes the file; when parental control is off, deletes it. 0, or -1. */
int pc5_parental_save(const char *root, const Pc5Parental *parental);
/* 1 when pin is PC5_PIN_DIGITS digits, 0 when not. */
int pc5_pin_valid(const char *pin);
/* Sets a new PIN (a new salt from random, which fills its buffer and returns 0): parental
 * control is on. The locks stay. 0, or -1 for a PIN that isn't valid or no random bytes. */
int pc5_parental_set_pin(Pc5Parental *parental, const char *pin, int (*random)(void *data, size_t size));
/* 1 when parental control is on and pin is its PIN. */
int pc5_parental_check(const Pc5Parental *parental, const char *pin);
/* 1 when parental control is on and the game is locked. */
int pc5_parental_locked(const Pc5Parental *parental, const char *id);
/* Locks the game (locked 1) or unlocks it (0). 0, or -1 when no more games can be locked. */
int pc5_parental_lock(Pc5Parental *parental, const char *id, int locked);
/* Off: no PIN, nothing locked. */
void pc5_parental_clear(Pc5Parental *parental);

/* Wrong PINs: after PC5_PIN_TRIES in a row, PC5_PIN_WAIT_S seconds before the next one. */
typedef struct Pc5PinTries {
    int wrong;               /* wrong in a row */
    uint64_t wait_until;     /* ms (the screens' clock): no PIN taken before it */
} Pc5PinTries;
/* A PIN given at now_ms: right (1) or wrong (0). Returns the seconds to wait now (0 none). */
int pc5_pin_tried(Pc5PinTries *tries, int right, uint64_t now_ms);
/* The whole seconds left to wait at now_ms, 0 when a PIN can be given. */
int pc5_pin_wait(const Pc5PinTries *tries, uint64_t now_ms);

#endif
