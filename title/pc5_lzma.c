/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: raw LZMA1 decoding, for Steam's VZ chunks (pc5_steam.h): the LZMA SDK's decoder (Igor
 * Pavlov, public domain, title/third_party/lzma), unchanged, its warnings left to it. */
#include "pc5.h"
#include <stdlib.h>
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
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include "third_party/lzma/LzmaDec.c"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static void *lzma_alloc(ISzAllocPtr p, size_t size) { (void)p; return malloc(size); }
static void lzma_free(ISzAllocPtr p, void *address) { (void)p; free(address); }

long pc5_lzma_raw(const uint8_t props[5], const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size)
{
    const ISzAlloc alloc = { lzma_alloc, lzma_free };
    SizeT dest = out_size, src = in_size;
    ELzmaStatus status;
    if (LzmaDecode(out, &dest, in, &src, props, LZMA_PROPS_SIZE, LZMA_FINISH_ANY, &status, &alloc) != SZ_OK) return -1;
    return (long)dest;
}
