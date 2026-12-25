/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's host check of Wine patch 1126: the media types the MPEG-1 splitter's input takes (The
 * King of Fighters XIII's intro, #991). tests/test.sh takes mpeg_splitter_sink_query_accept from
 * Wine's dlls/winegstreamer/quartz_parser.c with prospero-win's patches applied into
 * mpeg1_accept.c, and builds this around it, with DirectShow's GUIDs and media type of its own. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
typedef long HRESULT;
#define S_OK ((HRESULT)0)
#define S_FALSE ((HRESULT)1)
typedef struct { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID;
typedef struct { GUID majortype, subtype; } AM_MEDIA_TYPE;
struct strmbase_pin { int unused; };
static int IsEqualGUID(const GUID *a, const GUID *b) { return !memcmp(a, b, sizeof(*a)); }
static const char *wine_dbgstr_guid(const GUID *g) { (void)g; return "{guid}"; }
static int fixmes;
#define FIXME(...) (fixmes++)
#define MPEG1(n) { 0xe436eb00u + (n), 0x524f, 0x11ce, { 0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70 } }
static const GUID MEDIATYPE_Stream = MPEG1(0x83);
static const GUID MEDIATYPE_Video = { 0x73646976, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID MEDIASUBTYPE_MPEG1System = MPEG1(0x84);
static const GUID MEDIASUBTYPE_MPEG1VideoCD = MPEG1(0x85);
static const GUID MEDIASUBTYPE_MPEG1Video = MPEG1(0x86);
static const GUID MEDIASUBTYPE_MPEG1Audio = MPEG1(0x87);
static const GUID MEDIASUBTYPE_MPEG2_PROGRAM = { 0xe06d8022, 0xdb46, 0x11cf, { 0xb4, 0xd1, 0x00, 0x80, 0x5f, 0x6c, 0xbb, 0xea } };
#include "mpeg1_accept.c"
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static HRESULT accept(const GUID *major, const GUID *sub)
{
    AM_MEDIA_TYPE mt = { *major, *sub };
    struct strmbase_pin pin = { 0 };
    return mpeg_splitter_sink_query_accept(&pin, &mt);
}
int main(void)
{
    CHECK(accept(&MEDIATYPE_Stream, &MEDIASUBTYPE_MPEG1System) == S_OK, "a system stream");
    CHECK(accept(&MEDIATYPE_Stream, &MEDIASUBTYPE_MPEG1VideoCD) == S_OK, "a Video CD's stream (e436eb85)");
    CHECK(accept(&MEDIATYPE_Stream, &MEDIASUBTYPE_MPEG1Video) == S_OK, "an MPEG-1 video stream (e436eb86)");
    CHECK(accept(&MEDIATYPE_Stream, &MEDIASUBTYPE_MPEG1Audio) == S_OK, "an MPEG-1 audio stream");
    CHECK(accept(&MEDIATYPE_Stream, &MEDIASUBTYPE_MPEG2_PROGRAM) == S_FALSE, "not an MPEG-2 program stream");
    CHECK(accept(&MEDIATYPE_Video, &MEDIASUBTYPE_MPEG1Video) == S_FALSE, "not a video sample");
    CHECK(!fixmes, "no \"unsupported subtype\" for any of them: %d", fixmes);
    printf("test_wine_mpeg1: the MPEG-1 splitter takes system, Video CD, video and audio streams: %s\n",
           fails ? "FAILED" : "passed");
    return fails != 0;
}
