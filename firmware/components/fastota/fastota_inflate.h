// Single zlib or optional XZ stream, no scratch partition. Only the OTA task owns this state.
// The native tests use libz in place of the ESP32-C3 ROM inflater.
#pragma once
#ifdef CONFIG_FASTOTA_XZ
#include "xz/xz.h"
#endif
#ifdef FASTOTA_HOST_TEST
#include <zlib.h>
typedef z_stream Decoder;
#else
#include "miniz.h"
typedef tinfl_decompressor Decoder;
#endif

enum { DICTIONARY = 32768 };
typedef struct {
    Decoder *decoder;
#ifdef CONFIG_FASTOTA_XZ
    struct xz_dec *xz;
    const void *history;
    esp_partition_mmap_handle_t mapping;
    uint8_t header_bytes;
    bool history_fault;
#endif
    uint32_t expected, produced, flashed, consumed;
    uint32_t out_pos, out_left;
    bool ended, complete;
    uint8_t *fifo;
    bool delta, compact, copy;
    uint32_t assembled, source, remaining, records;
    uint8_t header[6], header_used;
    uint8_t *fallback, *page, *dict;
    size_t group;
} OtaInflate;

// One allocation per session. Do not keep the ROM miniz Huffman tables or
// the DEFLATE fallback page alive when a separate XZ decoder is in use.
enum { XZ_OUTPUT = 8192 };
typedef struct {
    OtaInflate state;
    Decoder decoder;
    uint8_t dictionary[DICTIONARY];
    uint8_t fallback[4096];
} DeflateWorkspace;
#ifdef CONFIG_FASTOTA_XZ
typedef struct {
    OtaInflate state;
    uint8_t output[XZ_OUTPUT];
} XzWorkspace;
#endif

static OtaInflate *decoder_create(bool xz) {
#ifdef CONFIG_FASTOTA_XZ
    if (xz) {
        XzWorkspace *w = calloc(1, sizeof *w);
        if (!w)
            return NULL;
        w->state.dict = w->output;
        return &w->state;
    }
#else
    if (xz)
        return NULL;
#endif
    DeflateWorkspace *w = calloc(1, sizeof *w);
    if (!w)
        return NULL;
    w->state.decoder = &w->decoder;
    w->state.dict = w->dictionary;
    w->state.fallback = w->fallback;
    return &w->state;
}
static bool decoder_init(OtaInflate *z, bool use_xz) {
#ifdef CONFIG_FASTOTA_XZ
    if (use_xz) {
        xz_crc32_init();
        z->xz = xz_dec_init(XZ_PREALLOC, 2u << 20);
        return z->xz != NULL;
    }
#else
    if (use_xz)
        return false;
#endif
#ifdef FASTOTA_HOST_TEST
    return inflateInit(z->decoder) == Z_OK;
#else
    tinfl_init(z->decoder);
    return true;
#endif
}
static void decoder_free(OtaInflate *z) {
#ifdef CONFIG_FASTOTA_XZ
    if (z && z->xz)
        xz_dec_end(z->xz);
    if (z && z->history)
        esp_partition_munmap(z->mapping);
#endif
#ifdef FASTOTA_HOST_TEST
    if (z && z->decoder)
        inflateEnd(z->decoder);
#endif
    if (z)
        free(z->fifo);
    if (z && z->page != z->fallback && z->page != z->dict)
        free(z->page);
    free(z);
}

// Return 0 for end of stream, positive for more work, negative on corruption.
static int decoder_step(OtaInflate *z, const uint8_t *p, size_t *in, size_t *out, bool final) {
#ifdef CONFIG_FASTOTA_XZ
    if (z->xz) {
        const uint8_t magic[] = {0xfd, 0x37, 0x7a, 0x58, 0x5a, 0, 0, 1};
        size_t header = sizeof magic - z->header_bytes;
        if (header > *in)
            header = *in;
        if (header && memcmp(p, magic + z->header_bytes, header))
            return -1;
        // Decode into the same page later handed to the flash writer.
        uint32_t at = z->assembled - z->flashed;
        if (at >= XZ_OUTPUT)
            return -1;
        struct xz_buf buf = {.in = p, .in_size = *in, .out = z->dict + at, .out_size = XZ_OUTPUT - at};
        enum xz_ret rc = xz_dec_run(z->xz, &buf);
        z->header_bytes += buf.in_pos < header ? buf.in_pos : header;
        *in = buf.in_pos;
        *out = buf.out_pos;
        if (z->history_fault)
            return -1;
        return rc == XZ_STREAM_END ? 0 : rc == XZ_OK ? 1 : -1;
    }
#endif
    size_t pos = z->produced % DICTIONARY;
    *out = DICTIONARY - pos;
#ifdef FASTOTA_HOST_TEST
    (void)final;
    z->decoder->next_in = (Bytef *)p;
    z->decoder->avail_in = *in;
    z->decoder->next_out = z->dict + pos;
    z->decoder->avail_out = *out;
    int rc = inflate(z->decoder, Z_NO_FLUSH);
    *in -= z->decoder->avail_in;
    *out -= z->decoder->avail_out;
    return rc == Z_STREAM_END ? 0 : rc == Z_OK ? 1 : -1;
#else
    return tinfl_decompress(z->decoder, p, in, z->dict, z->dict + pos, out,
                            TINFL_FLAG_PARSE_ZLIB_HEADER | (final ? 0 : TINFL_FLAG_HAS_MORE_INPUT));
#endif
}
