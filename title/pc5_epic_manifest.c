/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: Epic Games binary manifest (0x44BEC00C) and chunk (0xB1FE3AA2) decoder (pc5_epic.h). */
#include "pc5_epic.h"
#include "pc5_gog.h"

#include "mbedtls/sha1.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EPIC_MANIFEST_MAGIC 0x44BEC00Cu
#define EPIC_CHUNK_MAGIC    0xB1FE3AA2u

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

void pc5_epic_sha1(const void *data, size_t size, uint8_t out[20])
{
    mbedtls_sha1((const unsigned char *)data, size, out);
}

long pc5_epic_chunk_decode(const uint8_t *in, size_t size, uint8_t *out, size_t out_size)
{
    if (!in || !out || size < 41) return -1;
    if (rd32(in) != EPIC_CHUNK_MAGIC) return -1;
    uint32_t header_size = rd32(in + 8);
    uint32_t data_size = rd32(in + 12);
    uint8_t stored_as = in[40];
    if (header_size < 41 || header_size > size || (size_t)header_size + data_size > size) return -1;
    const uint8_t *payload = in + header_size;
    long n;
    if (stored_as & 1) {
        n = pc5_gog_zlib(payload, data_size, out, out_size);   /* zlib checks its Adler-32 */
    } else {
        if (data_size > out_size) return -1;
        memcpy(out, payload, data_size);
        n = (long)data_size;
    }
    /* A version 2 header or later carries the data's SHA-1 when its hash type says so (bit 2). */
    if (n >= 0 && rd32(in + 4) >= 2 && header_size >= 62 && (in[61] & 2)) {
        uint8_t got[20];
        pc5_epic_sha1(out, (size_t)n, got);
        if (memcmp(got, in + 41, 20)) return -1;
    }
    return n;
}

int pc5_epic_chunk_path(const Pc5EpicManifest *m, const Pc5EpicChunk *c, char *out, size_t size)
{
    if (!m || !c || !out) return -1;
    const char *dir = m->version >= 15 ? "ChunksV4" : m->version >= 6 ? "ChunksV3" : m->version >= 3 ? "ChunksV2" : "Chunks";
    return pc5_format(out, size, "%s/%02u/%016llX_%08X%08X%08X%08X.chunk", dir, (unsigned)c->group,
                      (unsigned long long)c->hash, c->guid[0], c->guid[1], c->guid[2], c->guid[3])
               ? -1 : 0;
}

typedef struct Reader {
    const uint8_t *p;
    size_t len, pos;
} Reader;

static int r_skip(Reader *r, size_t n)
{
    if (n > r->len - r->pos) return -1;
    r->pos += n;
    return 0;
}

static int r_u8(Reader *r, uint8_t *out)
{
    if (r->pos >= r->len) return -1;
    *out = r->p[r->pos++];
    return 0;
}

static int r_u32(Reader *r, uint32_t *out)
{
    if (4 > r->len - r->pos) return -1;
    *out = rd32(r->p + r->pos);
    r->pos += 4;
    return 0;
}

static int r_u64(Reader *r, uint64_t *out)
{
    if (8 > r->len - r->pos) return -1;
    *out = rd64(r->p + r->pos);
    r->pos += 8;
    return 0;
}

static int r_bytes(Reader *r, uint8_t *out, size_t n)
{
    if (n > r->len - r->pos) return -1;
    memcpy(out, r->p + r->pos, n);
    r->pos += n;
    return 0;
}

/* Unreal FString: int32 length (0 = empty, >0 = UTF-8/ASCII including NUL, <0 = UTF-16LE chars including NUL). */
static int r_fstring(Reader *r, char *out, size_t out_size)
{
    uint32_t raw = 0;
    if (r_u32(r, &raw)) return -1;
    int32_t len = (int32_t)raw;
    if (out && out_size) out[0] = 0;
    if (len == 0) return 0;
    if (len > 0) {
        size_t n = (size_t)len;
        if (n > r->len - r->pos) return -1;
        if (out && out_size) {
            size_t copy = n > 0 ? n - 1 : 0;
            if (copy >= out_size) copy = out_size - 1;
            memcpy(out, r->p + r->pos, copy);
            out[copy] = 0;
        }
        r->pos += n;
        return 0;
    }
    /* UTF-16LE */
    size_t chars = (size_t)(-(int64_t)len);
    if (chars > (r->len - r->pos) / 2) return -1;
    if (out && out_size) {
        size_t j = 0;
        for (size_t i = 0; i + 1 < chars && j + 1 < out_size; i++) {
            uint16_t ch = (uint16_t)r->p[r->pos + i * 2] | ((uint16_t)r->p[r->pos + i * 2 + 1] << 8);
            out[j++] = ch < 128 ? (char)ch : '?';
        }
        out[j] = 0;
    }
    r->pos += chars * 2;
    return 0;
}

/* The chunks by GUID, sorted, so a part's chunk is found without going through them all (a big
 * game has 100 000 chunks and more parts). */
typedef struct GuidIndex {
    uint32_t guid[4];
    uint32_t index;
} GuidIndex;

static int guid_order(const void *a, const void *b)
{
    const GuidIndex *x = a, *y = b;
    for (int g = 0; g < 4; g++)
        if (x->guid[g] != y->guid[g]) return x->guid[g] < y->guid[g] ? -1 : 1;
    return 0;
}

static GuidIndex *guid_index(const Pc5EpicManifest *m)
{
    GuidIndex *index = pc5_alloc(sizeof(GuidIndex) * ((size_t)m->chunk_count + 1));
    if (!index) return NULL;
    for (uint32_t i = 0; i < m->chunk_count; i++) {
        memcpy(index[i].guid, m->chunks[i].guid, sizeof(index[i].guid));
        index[i].index = i;
    }
    qsort(index, m->chunk_count, sizeof(GuidIndex), guid_order);
    return index;
}

static int find_chunk_by_guid(const Pc5EpicManifest *m, const GuidIndex *index, const uint32_t guid[4], uint32_t *out_idx)
{
    GuidIndex key;
    memcpy(key.guid, guid, sizeof(key.guid));
    const GuidIndex *hit = m->chunk_count ? bsearch(&key, index, m->chunk_count, sizeof(GuidIndex), guid_order) : NULL;
    if (!hit) return -1;
    *out_idx = hit->index;
    return 0;
}

void pc5_epic_manifest_free(Pc5EpicManifest *m)
{
    if (!m) return;
    pc5_free(m->chunks);
    pc5_free(m->files);
    pc5_free(m->parts);
    memset(m, 0, sizeof(*m));
}

int pc5_epic_manifest_parse(const uint8_t *data, size_t size, Pc5EpicManifest *out, char *error, size_t error_size)
{
    memset(out, 0, sizeof(*out));
    if (!data || size < 41) {
        snprintf(error, error_size, "Epic manifest is too short.");
        return -1;
    }
    if (rd32(data) != EPIC_MANIFEST_MAGIC) {
        snprintf(error, error_size, "Unsupported Epic manifest format.");
        return -1;
    }
    uint32_t header_size = rd32(data + 4);
    uint32_t uncomp_size = rd32(data + 8);
    uint32_t comp_size = rd32(data + 12);
    uint8_t stored_as = data[36];
    out->version = rd32(data + 37);

    if (header_size < 41 || header_size > size || (size_t)header_size + comp_size > size || uncomp_size > (128u << 20)) {
        snprintf(error, error_size, "Epic manifest header is invalid.");
        return -1;
    }

    uint8_t *owned_body = NULL;
    GuidIndex *index = NULL;
    const uint8_t *body = data + header_size;
    size_t body_len = comp_size;
    if (stored_as & 1) {
        owned_body = pc5_alloc(uncomp_size);
        if (!owned_body) { snprintf(error, error_size, "Out of memory."); return -1; }
        long got = pc5_gog_zlib(body, comp_size, owned_body, uncomp_size);
        if (got != (long)uncomp_size) {
            pc5_free(owned_body);
            snprintf(error, error_size, "Couldn't decompress Epic manifest.");
            return -1;
        }
        body = owned_body;
        body_len = uncomp_size;
    }

    Reader r = { body, body_len, 0 };

    /* 1. ManifestMeta */
    size_t meta_start = r.pos;
    uint32_t meta_size = 0, feature_level = 0, app_id = 0;
    uint8_t meta_ver = 0, is_file_data = 0;
    if (r_u32(&r, &meta_size) || meta_size < 10 || meta_start + meta_size > r.len ||
        r_u8(&r, &meta_ver) || r_u32(&r, &feature_level) || r_u8(&r, &is_file_data) || r_u32(&r, &app_id) ||
        r_fstring(&r, out->app_name, sizeof(out->app_name)) ||
        r_fstring(&r, out->build_version, sizeof(out->build_version)) ||
        r_fstring(&r, out->launch_exe, sizeof(out->launch_exe))) {
        snprintf(error, error_size, "Epic manifest metadata is truncated.");
        goto fail;
    }
    r.pos = meta_start + meta_size;

    /* 2. ChunkDataList */
    size_t cdl_start = r.pos;
    uint32_t cdl_size = 0, chunk_count = 0;
    uint8_t cdl_ver = 0;
    if (r_u32(&r, &cdl_size) || cdl_size < 9 || cdl_start + cdl_size > r.len ||
        r_u8(&r, &cdl_ver) || r_u32(&r, &chunk_count) || chunk_count > 500000) {
        snprintf(error, error_size, "Epic manifest chunk list is invalid.");
        goto fail;
    }
    if (chunk_count) {
        out->chunks = pc5_alloc((size_t)chunk_count * sizeof(*out->chunks));
        if (!out->chunks) { snprintf(error, error_size, "Out of memory."); goto fail; }
        memset(out->chunks, 0, (size_t)chunk_count * sizeof(*out->chunks));
        out->chunk_count = chunk_count;
        for (uint32_t i = 0; i < chunk_count; i++)
            for (int g = 0; g < 4; g++)
                if (r_u32(&r, &out->chunks[i].guid[g])) goto trunc;
        for (uint32_t i = 0; i < chunk_count; i++)
            if (r_u64(&r, &out->chunks[i].hash)) goto trunc;
        for (uint32_t i = 0; i < chunk_count; i++)
            if (r_bytes(&r, out->chunks[i].sha1, 20)) goto trunc;
        for (uint32_t i = 0; i < chunk_count; i++)
            if (r_u8(&r, &out->chunks[i].group)) goto trunc;
        for (uint32_t i = 0; i < chunk_count; i++)
            if (r_u32(&r, &out->chunks[i].window_size)) goto trunc;
        for (uint32_t i = 0; i < chunk_count; i++) {
            if (r_u64(&r, &out->chunks[i].file_size)) goto trunc;
            out->total_download += out->chunks[i].file_size;
        }
    }
    r.pos = cdl_start + cdl_size;

    /* 3. FileManifestList */
    size_t fml_start = r.pos;
    uint32_t fml_size = 0, file_count = 0;
    uint8_t fml_ver = 0;
    if (r_u32(&r, &fml_size) || fml_size < 9 || fml_start + fml_size > r.len ||
        r_u8(&r, &fml_ver) || r_u32(&r, &file_count) || file_count > 500000) {
        snprintf(error, error_size, "Epic manifest file list is invalid.");
        goto fail;
    }
    if (file_count) {
        out->files = pc5_alloc((size_t)file_count * sizeof(*out->files));
        if (!out->files) { snprintf(error, error_size, "Out of memory."); goto fail; }
        memset(out->files, 0, (size_t)file_count * sizeof(*out->files));
        out->file_count = file_count;

        for (uint32_t i = 0; i < file_count; i++) {
            char raw[PC5_PATH];
            if (r_fstring(&r, raw, sizeof(raw))) goto trunc;
            if (pc5_gog_path(raw, out->files[i].path, sizeof(out->files[i].path))) {
                snprintf(error, error_size, "Epic manifest contains an unsafe file path.");
                goto fail;
            }
        }
        /* symlink targets (skip) */
        for (uint32_t i = 0; i < file_count; i++)
            if (r_fstring(&r, NULL, 0)) goto trunc;
        /* file SHA-1 hashes */
        for (uint32_t i = 0; i < file_count; i++)
            if (r_bytes(&r, out->files[i].sha1, 20)) goto trunc;
        /* file flags (skip) */
        if (r_skip(&r, file_count)) goto trunc;
        /* install tags (skip) */
        for (uint32_t i = 0; i < file_count; i++) {
            uint32_t tc = 0;
            if (r_u32(&r, &tc)) goto trunc;
            for (uint32_t t = 0; t < tc; t++)
                if (r_fstring(&r, NULL, 0)) goto trunc;
        }
        /* chunk parts per file */
        if (!(index = guid_index(out))) { snprintf(error, error_size, "Out of memory."); goto fail; }
        uint32_t parts_cap = file_count < 64 ? 64 : file_count;
        out->parts = pc5_alloc((size_t)parts_cap * sizeof(*out->parts));
        if (!out->parts) { snprintf(error, error_size, "Out of memory."); goto fail; }
        for (uint32_t i = 0; i < file_count; i++) {
            uint32_t pc = 0;
            if (r_u32(&r, &pc) || pc > 100000) goto trunc;
            out->files[i].first_part = out->part_count;
            out->files[i].part_count = pc;
            if (out->part_count + pc > parts_cap) {
                while (out->part_count + pc > parts_cap) parts_cap *= 2;
                Pc5EpicChunkPart *grown = pc5_realloc(out->parts, (size_t)parts_cap * sizeof(*out->parts));
                if (!grown) { snprintf(error, error_size, "Out of memory."); goto fail; }
                out->parts = grown;
            }
            for (uint32_t p = 0; p < pc; p++) {
                size_t ps = r.pos;
                uint32_t part_size = 0, guid[4] = { 0 }, offset = 0, sz = 0, cidx = 0;
                if (r_u32(&r, &part_size) || part_size < 28 || ps + part_size > r.len ||
                    r_u32(&r, &guid[0]) || r_u32(&r, &guid[1]) || r_u32(&r, &guid[2]) || r_u32(&r, &guid[3]) ||
                    r_u32(&r, &offset) || r_u32(&r, &sz))
                    goto trunc;
                if (find_chunk_by_guid(out, index, guid, &cidx)) {
                    snprintf(error, error_size, "Epic manifest references an unknown chunk.");
                    goto fail;
                }
                out->parts[out->part_count++] = (Pc5EpicChunkPart){ cidx, offset, sz };
                out->files[i].size += sz;
                out->total_install += sz;
                r.pos = ps + part_size;
            }
        }
    }

    pc5_free(index);
    pc5_free(owned_body);
    return 0;

trunc:
    snprintf(error, error_size, "Epic manifest ended unexpectedly.");
fail:
    pc5_free(index);
    pc5_free(owned_body);
    pc5_epic_manifest_free(out);
    return -1;
}
