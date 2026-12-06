/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: native Steam Online session bridge (real Valve Auth Session Tickets over local 127.0.0.1
 * without running steam.exe). */
#ifndef PC5_STEAM_ONLINE_H
#define PC5_STEAM_ONLINE_H
#include "pc5.h"
#include <stdint.h>
#include <stddef.h>

typedef struct Pc5SteamOnline Pc5SteamOnline;

/* Starts a background Steam CM session for appid and a local loopback HTTP bridge on 127.0.0.1.
 * bind_port == 0 picks an ephemeral port (returned in *out_port).
 * If out_token is non-NULL, writes the per-session 32-char hex auth token.
 * If out_steamid / out_account are non-NULL, writes the logged-in SteamID64 and account name.
 * Returns NULL on error (with reason in error). */
Pc5SteamOnline *pc5_steam_online_start(uint32_t appid, uint16_t bind_port, uint16_t *out_port,
                                       char *out_token, size_t token_size,
                                       uint64_t *out_steamid, char *out_account, size_t account_size,
                                       char *error, size_t error_size);

/* Stops the local bridge, clears GamesPlayed, and closes the Steam CM connection. */
void pc5_steam_online_stop(Pc5SteamOnline *online);

#endif
