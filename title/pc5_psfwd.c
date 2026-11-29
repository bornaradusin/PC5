/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The PS5 Forwarder Format's library, psfwd (third_party/psfwd, unchanged,
 * GPL 3.0 or later, from github.com/heydemoura/ps5-forwarder-format): the home
 * screen tiles PC5 makes for its games (pc5_home.c). Its own warnings are not
 * PC5's to fix, so they are switched off for this file alone. */
#if defined(__clang__)
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wstringop-overflow"
#endif
#include "third_party/psfwd/psfwd.c"
