/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: raw LZMA1 decoding, for Steam's VZ chunks (pc5_steam.h), and LZMA1 and LZMA2 streams, for
 * Inno Setup installers (pc5_inno.h): the LZMA SDK's decoders (Igor Pavlov, public domain,
 * title/third_party/lzma), unchanged, their warnings left to them. */
#include "pc5.h"
#include "pc5_inno.h"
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
#include "third_party/lzma/Lzma2Dec.c"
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

struct Pc5LzmaStream {
    int lzma2;
    CLzmaDec one;
    CLzma2Dec two;
};

static const ISzAlloc stream_alloc = { lzma_alloc, lzma_free };

Pc5LzmaStream *pc5_lzma_stream_new(int lzma2, const uint8_t *props)
{
    Pc5LzmaStream *s = pc5_alloc(sizeof(*s));
    if (!s) return NULL;
    s->lzma2 = lzma2;
    if (lzma2) {
        Lzma2Dec_CONSTRUCT(&s->two)
        if (props[0] > 40 || Lzma2Dec_Allocate(&s->two, props[0], &stream_alloc) != SZ_OK) {
            pc5_free(s);
            return NULL;
        }
        Lzma2Dec_Init(&s->two);
    } else {
        LzmaDec_CONSTRUCT(&s->one)
        if (LzmaDec_Allocate(&s->one, props, LZMA_PROPS_SIZE, &stream_alloc) != SZ_OK) {
            pc5_free(s);
            return NULL;
        }
        LzmaDec_Init(&s->one);
    }
    return s;
}

int pc5_lzma_stream_run(Pc5LzmaStream *s, const uint8_t *in, size_t *in_size, uint8_t *out, size_t *out_size)
{
    SizeT src = *in_size, dest = *out_size;
    ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
    SRes r = s->lzma2 ? Lzma2Dec_DecodeToBuf(&s->two, out, &dest, in, &src, LZMA_FINISH_ANY, &status)
                      : LzmaDec_DecodeToBuf(&s->one, out, &dest, in, &src, LZMA_FINISH_ANY, &status);
    *in_size = src;
    *out_size = dest;
    if (r != SZ_OK) return -1;
    return status == LZMA_STATUS_FINISHED_WITH_MARK;
}

void pc5_lzma_stream_free(Pc5LzmaStream *s)
{
    if (!s) return;
    if (s->lzma2) Lzma2Dec_Free(&s->two, &stream_alloc);
    else LzmaDec_Free(&s->one, &stream_alloc);
    pc5_free(s);
}
