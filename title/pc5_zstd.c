/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: Zstandard decoding, for Steam's VSZa chunks (pc5_steam.h): zstd's single-file decoder
 * (Meta, BSD licence, title/third_party/zstd), unchanged, its warnings left to it. */
#include "pc5.h"
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wcast-function-type"
#pragma GCC diagnostic ignored "-Wdeclaration-after-statement"
#endif
#define ZSTD_NO_INTRINSICS 0
#define ZSTD_DISABLE_ASM 1
#include "third_party/zstd/zstddeclib.c"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

long pc5_zstd_decompress(const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size)
{
    size_t made = ZSTD_decompress(out, out_size, in, in_size);
    if (ZSTD_isError(made)) return -1;
    return (long)made;
}
