/* PNG ancillary metadata and colour configuration (ISO/IEC 15948 and the
 * PNG Third Edition colour chunks).  See quirewise/png/png.h for the public
 * contract.  This file validates and retains ancillary chunks, supports
 * explicit loss-authorized removal, and inserts retained chunks into an
 * already encoded PNG without touching pixel bytes or structural chunks. */

#include "quirewise/png/png.h"

#include "quirewise/deflate/deflate.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PNG_SIGNATURE_SIZE 8u
#define PNG_CHUNK_OVERHEAD 12u
#define PNG_META_SKIP 0xFFFFFFFFu
#define PNG_META_VALID_MASK \
    ((UINT32_C(1) << (unsigned)QW_PNG_META_KIND_COUNT) - UINT32_C(1))

typedef struct PngMetaEntry {
    uint8_t type[4];
    uint32_t kind;
    uint32_t flags;
    uint8_t *payload;
    size_t payload_size;
    char keyword[80];
    uint8_t *decoded;
    size_t decoded_size;
    uint8_t *language;
    size_t language_size;
    uint8_t *translated;
    size_t translated_size;
} PngMetaEntry;

struct QwPngMetadata {
    QwPngMetaInfo info;
    PngMetaEntry *entries;
    size_t count;
    size_t capacity;
    uint8_t *icc_profile;
    size_t icc_size;
    size_t total_bytes;
    QwPngMetaLimits limits;
};

typedef struct PngMetaState {
    uint8_t color_type;
    uint8_t bit_depth;
    size_t plte_entries;
    int have_plte;
    int seen_idat;
    uint32_t present;
} PngMetaState;

static uint32_t png_meta_be32(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
}

static uint32_t png_meta_be16(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 8) | (uint32_t)bytes[1];
}

static void png_meta_put32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static uint32_t png_meta_kind_of(const uint8_t *type)
{
    static const struct {
        const char *name;
        uint32_t kind;
    } table[] = {
        {"cHRM", QW_PNG_META_CHRM}, {"gAMA", QW_PNG_META_GAMA},
        {"iCCP", QW_PNG_META_ICCP}, {"sBIT", QW_PNG_META_SBIT},
        {"sRGB", QW_PNG_META_SRGB}, {"cICP", QW_PNG_META_CICP},
        {"mDCV", QW_PNG_META_MDCV}, {"cLLI", QW_PNG_META_CLLI},
        {"bKGD", QW_PNG_META_BKGD}, {"hIST", QW_PNG_META_HIST},
        {"pHYs", QW_PNG_META_PHYS}, {"sPLT", QW_PNG_META_SPLT},
        {"tEXt", QW_PNG_META_TEXT}, {"zTXt", QW_PNG_META_ZTXT},
        {"iTXt", QW_PNG_META_ITXT}, {"eXIf", QW_PNG_META_EXIF},
        {"tIME", QW_PNG_META_TIME}
    };
    size_t index;

    if (memcmp(type, "acTL", 4u) == 0 || memcmp(type, "fcTL", 4u) == 0 ||
        memcmp(type, "fdAT", 4u) == 0) {
        return PNG_META_SKIP;
    }
    for (index = 0u; index < sizeof(table) / sizeof(table[0]); ++index) {
        if (memcmp(type, table[index].name, 4u) == 0) {
            return table[index].kind;
        }
    }
    if (type[0] >= 'a' && type[0] <= 'z') {
        return QW_PNG_META_UNKNOWN;
    }
    return PNG_META_SKIP;
}

static int png_meta_text_kind(uint32_t kind)
{
    return kind == QW_PNG_META_TEXT || kind == QW_PNG_META_ZTXT ||
           kind == QW_PNG_META_ITXT;
}

static int png_meta_single_kind(uint32_t kind)
{
    if (kind == QW_PNG_META_UNKNOWN || kind == QW_PNG_META_SPLT ||
        png_meta_text_kind(kind)) {
        return 0;
    }
    return kind > QW_PNG_META_UNKNOWN && kind < QW_PNG_META_KIND_COUNT;
}

static uint32_t png_meta_bit(uint32_t kind)
{
    return UINT32_C(1) << (unsigned)kind;
}

static uint32_t png_meta_sample_max(uint8_t bit_depth)
{
    if (bit_depth >= 16u) {
        return 65535u;
    }
    return (1u << (unsigned)bit_depth) - 1u;
}

static size_t png_meta_channels(uint8_t color_type)
{
    switch (color_type) {
    case 0u:
        return 1u;
    case 2u:
        return 3u;
    case 3u:
        return 3u;
    case 4u:
        return 2u;
    case 6u:
        return 4u;
    default:
        return 0u;
    }
}

static size_t png_meta_sbit_length(uint8_t color_type)
{
    switch (color_type) {
    case 0u:
        return 1u;
    case 2u:
    case 3u:
        return 3u;
    case 4u:
        return 2u;
    case 6u:
        return 4u;
    default:
        return 0u;
    }
}

/* PNG keyword rules: 1..79 bytes, printable Latin-1 (0x20-0x7E and
 * 0xA1-0xFF), no leading/trailing space and no consecutive spaces. */
static int png_meta_keyword_valid(const uint8_t *bytes, size_t size)
{
    size_t index;

    if (bytes == NULL || size < 1u || size > 79u) {
        return 0;
    }
    if (bytes[0] == ' ' || bytes[size - 1u] == ' ') {
        return 0;
    }
    for (index = 0u; index < size; ++index) {
        uint8_t value = bytes[index];
        if (!((value >= 0x20u && value <= 0x7Eu) ||
              (value >= 0xA1u))) {
            return 0;
        }
        if (value == ' ' && index > 0u && bytes[index - 1u] == ' ') {
            return 0;
        }
    }
    return 1;
}

/* RFC 3066-style language tags are printable ASCII without spaces. */
static int png_meta_language_valid(const uint8_t *bytes, size_t size)
{
    size_t index;

    for (index = 0u; index < size; ++index) {
        if (bytes[index] < 0x21u || bytes[index] > 0x7Eu) {
            return 0;
        }
    }
    return 1;
}

static QwStatus png_meta_reserve(QwPngMetadata *meta, size_t bytes)
{
    if (bytes > meta->limits.max_total_bytes - meta->total_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    meta->total_bytes += bytes;
    return QW_STATUS_OK;
}

/* Copies size bytes (plus a NUL terminator when nul is non-zero) into a
 * newly allocated buffer accounted against the total metadata budget. */
static QwStatus png_meta_copy(QwPngMetadata *meta, const uint8_t *source,
                              size_t size, int nul, uint8_t **out)
{
    size_t allocated = size + (nul ? 1u : 0u);
    uint8_t *buffer;
    QwStatus status;

    *out = NULL;
    if (allocated < size || allocated == 0u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    status = png_meta_reserve(meta, allocated);
    if (status != QW_STATUS_OK) {
        return status;
    }
    buffer = (uint8_t *)malloc(allocated);
    if (buffer == NULL) {
        meta->total_bytes -= allocated;
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (size > 0u) {
        memcpy(buffer, source, size);
    }
    if (nul) {
        buffer[size] = 0u;
    }
    *out = buffer;
    return QW_STATUS_OK;
}

static QwStatus png_meta_inflate_text(QwPngMetadata *meta, PngMetaEntry *entry,
                                      const uint8_t *compressed,
                                      size_t compressed_size)
{
    size_t available = meta->limits.max_total_bytes - meta->total_bytes;
    size_t capacity;
    size_t inflated = 0u;
    uint8_t *buffer;
    QwStatus status;

    if (available < 1u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    capacity = meta->limits.max_text_bytes;
    if (capacity > available - 1u) {
        capacity = available - 1u;
    }
    buffer = (uint8_t *)malloc(capacity + 1u);
    if (buffer == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    status = qwdeflate_inflate_zlib_bounded(compressed, compressed_size, buffer,
                                            capacity, &inflated);
    if (status != QW_STATUS_OK) {
        free(buffer);
        return status == QW_STATUS_ERR_RESOURCE_LIMIT
                   ? QW_STATUS_ERR_RESOURCE_LIMIT
                   : QW_STATUS_ERR_FORMAT;
    }
    buffer[inflated] = 0u;
    meta->total_bytes += inflated + 1u;
    entry->decoded = buffer;
    entry->decoded_size = inflated;
    return QW_STATUS_OK;
}

static QwStatus png_meta_parse_text(QwPngMetadata *meta, PngMetaEntry *entry,
                                    uint32_t kind, const uint8_t *payload,
                                    size_t size)
{
    const uint8_t *nul = (const uint8_t *)memchr(payload, 0, size);
    size_t keyword_size;
    const uint8_t *rest;
    size_t rest_size;
    QwStatus status;

    if (nul == NULL) {
        return QW_STATUS_ERR_FORMAT;
    }
    keyword_size = (size_t)(nul - payload);
    if (!png_meta_keyword_valid(payload, keyword_size)) {
        return QW_STATUS_ERR_FORMAT;
    }
    memcpy(entry->keyword, payload, keyword_size);
    entry->keyword[keyword_size] = '\0';
    rest = nul + 1;
    rest_size = size - keyword_size - 1u;

    if (kind == QW_PNG_META_TEXT) {
        if (rest_size > meta->limits.max_text_bytes) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        status = png_meta_copy(meta, rest, rest_size, 1, &entry->decoded);
        if (status != QW_STATUS_OK) {
            return status;
        }
        entry->decoded_size = rest_size;
        return QW_STATUS_OK;
    }
    if (rest_size < 1u) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (kind == QW_PNG_META_ZTXT) {
        if (rest[0] != 0u) {
            return QW_STATUS_ERR_FORMAT;
        }
        entry->flags = QW_PNG_META_FLAG_COMPRESSED;
        return png_meta_inflate_text(meta, entry, rest + 1, rest_size - 1u);
    }
    /* iTXt */
    {
        uint8_t flag;
        uint8_t method;
        const uint8_t *language;
        const uint8_t *translated;
        const uint8_t *text;
        const uint8_t *lang_end;
        const uint8_t *trans_end;
        size_t language_size;
        size_t translated_size;
        size_t text_size;

        if (rest_size < 2u) {
            return QW_STATUS_ERR_FORMAT;
        }
        flag = rest[0];
        method = rest[1];
        if (flag > 1u || method != 0u) {
            return QW_STATUS_ERR_FORMAT;
        }
        language = rest + 2;
        rest_size -= 2u;
        lang_end = (const uint8_t *)memchr(language, 0, rest_size);
        if (lang_end == NULL) {
            return QW_STATUS_ERR_FORMAT;
        }
        language_size = (size_t)(lang_end - language);
        if (!png_meta_language_valid(language, language_size)) {
            return QW_STATUS_ERR_FORMAT;
        }
        translated = lang_end + 1;
        rest_size -= language_size + 1u;
        trans_end = (const uint8_t *)memchr(translated, 0, rest_size);
        if (trans_end == NULL) {
            return QW_STATUS_ERR_FORMAT;
        }
        translated_size = (size_t)(trans_end - translated);
        text = trans_end + 1;
        rest_size -= translated_size + 1u;
        text_size = rest_size;
        status = png_meta_copy(meta, language, language_size, 1,
                               &entry->language);
        if (status != QW_STATUS_OK) {
            return status;
        }
        entry->language_size = language_size;
        status = png_meta_copy(meta, translated, translated_size, 1,
                               &entry->translated);
        if (status != QW_STATUS_OK) {
            return status;
        }
        entry->translated_size = translated_size;
        if (flag != 0u) {
            entry->flags = QW_PNG_META_FLAG_COMPRESSED;
            return png_meta_inflate_text(meta, entry, text, text_size);
        }
        if (text_size > meta->limits.max_text_bytes) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        status = png_meta_copy(meta, text, text_size, 1, &entry->decoded);
        if (status != QW_STATUS_OK) {
            return status;
        }
        entry->decoded_size = text_size;
        return QW_STATUS_OK;
    }
}

static QwStatus png_meta_parse_iccp(QwPngMetadata *meta, PngMetaEntry *entry,
                                    const uint8_t *payload, size_t size)
{
    const uint8_t *nul = (const uint8_t *)memchr(payload, 0, size);
    size_t keyword_size;
    const uint8_t *rest;
    size_t rest_size;
    size_t available;
    size_t capacity;
    size_t inflated = 0u;
    uint8_t *profile;
    QwStatus status;

    if (nul == NULL) {
        return QW_STATUS_ERR_FORMAT;
    }
    keyword_size = (size_t)(nul - payload);
    if (!png_meta_keyword_valid(payload, keyword_size)) {
        return QW_STATUS_ERR_FORMAT;
    }
    rest = nul + 1;
    rest_size = size - keyword_size - 1u;
    if (rest_size < 2u || rest[0] != 0u) {
        return QW_STATUS_ERR_FORMAT;
    }
    memcpy(entry->keyword, payload, keyword_size);
    entry->keyword[keyword_size] = '\0';

    available = meta->limits.max_total_bytes - meta->total_bytes;
    capacity = meta->limits.max_icc_profile;
    if (capacity > available) {
        capacity = available;
    }
    if (capacity == 0u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    profile = (uint8_t *)malloc(capacity);
    if (profile == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    status = qwdeflate_inflate_zlib_bounded(rest + 1, rest_size - 1u, profile,
                                            capacity, &inflated);
    if (status != QW_STATUS_OK) {
        free(profile);
        return status == QW_STATUS_ERR_RESOURCE_LIMIT
                   ? QW_STATUS_ERR_RESOURCE_LIMIT
                   : QW_STATUS_ERR_FORMAT;
    }
    if (inflated < 128u || (size_t)png_meta_be32(profile) != inflated ||
        memcmp(profile + 36u, "acsp", 4u) != 0) {
        free(profile);
        return QW_STATUS_ERR_FORMAT;
    }
    meta->total_bytes += inflated;
    meta->icc_profile = profile;
    meta->icc_size = inflated;
    return QW_STATUS_OK;
}

static int png_meta_sbit_valid(uint8_t color_type, uint8_t bit_depth,
                               const uint8_t *payload, size_t size)
{
    size_t expected = png_meta_sbit_length(color_type);
    uint32_t maximum = color_type == 3u ? 8u : (uint32_t)bit_depth;
    size_t index;

    if (expected == 0u || size != expected) {
        return 0;
    }
    for (index = 0u; index < size; ++index) {
        if (payload[index] == 0u || (uint32_t)payload[index] > maximum) {
            return 0;
        }
    }
    return 1;
}

static int png_meta_bkgd_valid(uint8_t color_type, uint8_t bit_depth,
                               const uint8_t *payload, size_t size,
                               int have_plte, size_t plte_entries)
{
    uint32_t maximum = png_meta_sample_max(bit_depth);
    size_t channels;
    size_t index;

    switch (color_type) {
    case 0u:
    case 4u:
        return size == 2u && png_meta_be16(payload) <= maximum;
    case 2u:
    case 6u:
        if (size != 6u) {
            return 0;
        }
        for (index = 0u; index < 3u; ++index) {
            if (png_meta_be16(payload + index * 2u) > maximum) {
                return 0;
            }
        }
        return 1;
    case 3u:
        return size == 1u && have_plte && (size_t)payload[0] < plte_entries;
    default:
        channels = png_meta_channels(color_type);
        (void)channels;
        return 0;
    }
}

static int png_meta_hist_valid(const uint8_t *payload, size_t size,
                               int have_plte, size_t plte_entries)
{
    (void)payload;
    return have_plte && plte_entries > 0u && size == plte_entries * 2u;
}

static int png_meta_exif_valid(const uint8_t *payload, size_t size)
{
    int little;
    uint32_t offset;

    if (size < 8u) {
        return 0;
    }
    if (payload[0] == 'I' && payload[1] == 'I') {
        little = 1;
    } else if (payload[0] == 'M' && payload[1] == 'M') {
        little = 0;
    } else {
        return 0;
    }
    if (little) {
        if (payload[2] != 42u || payload[3] != 0u) {
            return 0;
        }
        offset = (uint32_t)payload[4] | ((uint32_t)payload[5] << 8) |
                 ((uint32_t)payload[6] << 16) | ((uint32_t)payload[7] << 24);
    } else {
        if (payload[2] != 0u || payload[3] != 42u) {
            return 0;
        }
        offset = png_meta_be32(payload + 4u);
    }
    return offset >= 8u && (size_t)offset + 2u <= size;
}

/* Validates the payload of one known ancillary chunk against the IHDR/PLTE
 * state and stores it.  data holds the raw chunk payload. */
static QwStatus png_meta_add_entry(QwPngMetadata *meta, PngMetaState *state,
                                   uint32_t kind, const uint8_t *type,
                                   const uint8_t *payload, size_t size)
{
    PngMetaEntry *entry;
    QwStatus status;

    if (meta->count >= meta->limits.max_chunks) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (size > UINT32_C(0x7FFFFFFF)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (meta->count == meta->capacity) {
        size_t capacity = meta->capacity != 0u ? meta->capacity * 2u : 16u;
        PngMetaEntry *grown;
        if (capacity < meta->capacity || capacity > meta->limits.max_chunks) {
            capacity = meta->limits.max_chunks;
        }
        grown = (PngMetaEntry *)realloc(meta->entries,
                                        capacity * sizeof(*grown));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        meta->entries = grown;
        meta->capacity = capacity;
    }
    entry = &meta->entries[meta->count];
    memset(entry, 0, sizeof(*entry));
    memcpy(entry->type, type, 4u);
    entry->kind = kind;

    switch (kind) {
    case QW_PNG_META_CHRM:
        if (size != 32u) return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_GAMA:
        if (size != 4u || png_meta_be32(payload) == 0u)
            return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_ICCP:
        status = png_meta_parse_iccp(meta, entry, payload, size);
        if (status != QW_STATUS_OK) return status;
        break;
    case QW_PNG_META_SBIT:
        if (!png_meta_sbit_valid(state->color_type, state->bit_depth, payload,
                                 size))
            return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_SRGB:
        if (size != 1u || payload[0] > 3u) return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_CICP:
        if (size != 4u || payload[3] > 1u) return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_MDCV:
        if (size != 24u) return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_CLLI:
        if (size != 8u) return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_BKGD:
        if (!png_meta_bkgd_valid(state->color_type, state->bit_depth, payload,
                                 size, state->have_plte, state->plte_entries))
            return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_HIST:
        if (!png_meta_hist_valid(payload, size, state->have_plte,
                                 state->plte_entries))
            return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_PHYS:
        if (size != 9u || payload[8] > 1u) return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_SPLT: {
        const uint8_t *nul = (const uint8_t *)memchr(payload, 0, size);
        size_t keyword_size;
        size_t rest_size;
        size_t entry_size;
        if (nul == NULL) return QW_STATUS_ERR_FORMAT;
        keyword_size = (size_t)(nul - payload);
        if (!png_meta_keyword_valid(payload, keyword_size))
            return QW_STATUS_ERR_FORMAT;
        rest_size = size - keyword_size - 1u;
        if (rest_size < 3u) return QW_STATUS_ERR_FORMAT;
        if (nul[1] == 8u) {
            entry_size = 6u;
        } else if (nul[1] == 16u) {
            entry_size = 10u;
        } else {
            return QW_STATUS_ERR_FORMAT;
        }
        rest_size -= 1u;
        if (rest_size == 0u || rest_size % entry_size != 0u)
            return QW_STATUS_ERR_FORMAT;
        break;
    }
    case QW_PNG_META_TEXT:
    case QW_PNG_META_ZTXT:
    case QW_PNG_META_ITXT:
        status = png_meta_parse_text(meta, entry, kind, payload, size);
        if (status != QW_STATUS_OK) return status;
        break;
    case QW_PNG_META_EXIF:
        if (!png_meta_exif_valid(payload, size)) return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_TIME:
        if (size != 7u || payload[2] < 1u || payload[2] > 12u ||
            payload[3] < 1u || payload[3] > 31u || payload[4] > 23u ||
            payload[5] > 59u || payload[6] > 60u)
            return QW_STATUS_ERR_FORMAT;
        break;
    case QW_PNG_META_UNKNOWN:
        break;
    default:
        return QW_STATUS_ERR_FORMAT;
    }

    status = png_meta_copy(meta, payload, size, 0, &entry->payload);
    if (status != QW_STATUS_OK) {
        /* Undo text/profile allocations of this partially added entry. */
        free(entry->decoded);
        free(entry->language);
        free(entry->translated);
        if (kind == QW_PNG_META_ICCP) {
            free(meta->icc_profile);
            meta->icc_profile = NULL;
            meta->icc_size = 0u;
        }
        memset(entry, 0, sizeof(*entry));
        return status;
    }
    entry->payload_size = size;
    meta->count++;
    state->present |= png_meta_bit(kind);
    return QW_STATUS_OK;
}

static void png_meta_fill_summary(QwPngMetadata *meta)
{
    QwPngMetaInfo *info = &meta->info;
    size_t index;

    info->present_mask = 0u;
    info->has_gama = 0u;
    info->has_chrm = 0u;
    info->has_srgb = 0u;
    info->has_cicp = 0u;
    info->has_sbit = 0u;
    info->has_iccp = 0u;
    info->has_mdcv = 0u;
    info->has_clli = 0u;
    info->srgb_intent = 0u;
    info->sbit_count = 0u;
    info->gama = 0u;
    memset(info->chrm, 0, sizeof(info->chrm));
    memset(info->sbit, 0, sizeof(info->sbit));
    memset(info->cicp, 0, sizeof(info->cicp));
    memset(info->mdcv, 0, sizeof(info->mdcv));
    info->mdcv_max_luminance = 0u;
    info->mdcv_min_luminance = 0u;
    info->clli_max_cll = 0u;
    info->clli_max_fall = 0u;
    info->iccp_profile_size = 0u;
    info->iccp_name[0] = '\0';

    for (index = 0u; index < meta->count; ++index) {
        const PngMetaEntry *entry = &meta->entries[index];
        const uint8_t *payload = entry->payload;

        info->present_mask |= png_meta_bit(entry->kind);
        switch (entry->kind) {
        case QW_PNG_META_CHRM:
            info->has_chrm = 1u;
            {
                size_t word;
                for (word = 0u; word < 8u; ++word) {
                    info->chrm[word] = png_meta_be32(payload + word * 4u);
                }
            }
            break;
        case QW_PNG_META_GAMA:
            info->has_gama = 1u;
            info->gama = png_meta_be32(payload);
            break;
        case QW_PNG_META_SRGB:
            info->has_srgb = 1u;
            info->srgb_intent = payload[0];
            break;
        case QW_PNG_META_CICP:
            info->has_cicp = 1u;
            memcpy(info->cicp, payload, 4u);
            break;
        case QW_PNG_META_SBIT:
            info->has_sbit = 1u;
            info->sbit_count = (uint8_t)png_meta_sbit_length(info->color_type);
            memcpy(info->sbit, payload, info->sbit_count);
            break;
        case QW_PNG_META_MDCV:
            info->has_mdcv = 1u;
            {
                size_t word;
                for (word = 0u; word < 8u; ++word) {
                    info->mdcv[word] = (uint16_t)png_meta_be16(payload +
                                                               word * 2u);
                }
            }
            info->mdcv_max_luminance = png_meta_be32(payload + 16u);
            info->mdcv_min_luminance = png_meta_be32(payload + 20u);
            break;
        case QW_PNG_META_CLLI:
            info->has_clli = 1u;
            info->clli_max_cll = png_meta_be32(payload);
            info->clli_max_fall = png_meta_be32(payload + 4u);
            break;
        case QW_PNG_META_ICCP:
            info->has_iccp = 1u;
            memcpy(info->iccp_name, entry->keyword, sizeof(entry->keyword));
            info->iccp_name[79] = '\0';
            info->iccp_profile_size = meta->icc_size;
            break;
        default:
            break;
        }
    }
}

static QwStatus png_meta_resolve_limits(const QwPngMetaLimits *limits,
                                        QwPngMetaLimits *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->max_chunks = QW_PNG_META_DEFAULT_MAX_CHUNKS;
    out->max_total_bytes = QW_PNG_META_DEFAULT_MAX_TOTAL_BYTES;
    out->max_icc_profile = QW_PNG_META_DEFAULT_MAX_ICC_PROFILE;
    out->max_text_bytes = QW_PNG_META_DEFAULT_MAX_TEXT_BYTES;
    if (limits != NULL) {
        if (limits->struct_size != 0u && limits->struct_size != sizeof(*limits)) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (limits->max_chunks != 0u) out->max_chunks = limits->max_chunks;
        if (limits->max_total_bytes != 0u)
            out->max_total_bytes = limits->max_total_bytes;
        if (limits->max_icc_profile != 0u)
            out->max_icc_profile = limits->max_icc_profile;
        if (limits->max_text_bytes != 0u)
            out->max_text_bytes = limits->max_text_bytes;
    }
    if (out->max_chunks == 0u) out->max_chunks = 1u;
    return QW_STATUS_OK;
}

void qwpng_meta_limits_init(QwPngMetaLimits *limits)
{
    if (limits == NULL) {
        return;
    }
    memset(limits, 0, sizeof(*limits));
    limits->struct_size = sizeof(*limits);
}

static void png_meta_free_entries(QwPngMetadata *meta)
{
    size_t index;
    if (meta == NULL) {
        return;
    }
    for (index = 0u; index < meta->count; ++index) {
        free(meta->entries[index].payload);
        free(meta->entries[index].decoded);
        free(meta->entries[index].language);
        free(meta->entries[index].translated);
    }
    free(meta->entries);
    free(meta->icc_profile);
    meta->entries = NULL;
    meta->count = 0u;
    meta->capacity = 0u;
    meta->icc_profile = NULL;
    meta->icc_size = 0u;
}

void qwpng_meta_close(QwPngMetadata *meta)
{
    if (meta == NULL) {
        return;
    }
    png_meta_free_entries(meta);
    free(meta);
}

static QwStatus png_meta_open_impl(const uint8_t *data, size_t size,
                                   const QwPngMetaLimits *limits,
                                   QwPngMetadata **out_meta)
{
    QwPngMetadata *meta;
    PngMetaState state;
    QwStatus status;
    uint32_t width = 0u;
    uint32_t height = 0u;
    size_t position;
    size_t chunks_read = 0u;

    if (out_meta == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_meta = NULL;
    if (data == NULL || size == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = qwpng_peek_dimensions(data, size, &width, &height);
    if (status != QW_STATUS_OK) {
        return status;
    }
    meta = (QwPngMetadata *)calloc(1u, sizeof(*meta));
    if (meta == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    status = png_meta_resolve_limits(limits, &meta->limits);
    if (status != QW_STATUS_OK) {
        free(meta);
        return status;
    }
    memset(&state, 0, sizeof(state));
    meta->info.struct_size = sizeof(meta->info);
    meta->info.width = width;
    meta->info.height = height;

    position = PNG_SIGNATURE_SIZE;
    while (position + PNG_CHUNK_OVERHEAD <= size) {
        uint32_t length = png_meta_be32(data + position);
        const uint8_t *type = data + position + 4u;
        const uint8_t *payload = data + position + 8u;
        uint32_t kind;

        if ((size_t)length > size - position - PNG_CHUNK_OVERHEAD) {
            status = QW_STATUS_ERR_FORMAT;
            goto fail;
        }
        if (memcmp(type, "IHDR", 4u) == 0) {
            if (length != 13u) {
                status = QW_STATUS_ERR_FORMAT;
                goto fail;
            }
            state.bit_depth = payload[8];
            state.color_type = payload[9];
            meta->info.bit_depth = payload[8];
            meta->info.color_type = payload[9];
            meta->info.interlace = payload[12];
            position += PNG_CHUNK_OVERHEAD + (size_t)length;
            continue;
        }
        if (memcmp(type, "PLTE", 4u) == 0) {
            state.plte_entries = (size_t)length / 3u;
            state.have_plte = 1;
            position += PNG_CHUNK_OVERHEAD + (size_t)length;
            continue;
        }
        if (memcmp(type, "IDAT", 4u) == 0) {
            state.seen_idat = 1;
            position += PNG_CHUNK_OVERHEAD + (size_t)length;
            continue;
        }
        if (memcmp(type, "IEND", 4u) == 0) {
            break;
        }
        if (memcmp(type, "tRNS", 4u) == 0) {
            /* tRNS is structural transparency, not metadata. */
            position += PNG_CHUNK_OVERHEAD + (size_t)length;
            continue;
        }
        kind = png_meta_kind_of(type);
        if (kind == PNG_META_SKIP) {
            if (!(type[0] >= 'a' && type[0] <= 'z')) {
                status = QW_STATUS_ERR_UNSUPPORTED;
                goto fail;
            }
            position += PNG_CHUNK_OVERHEAD + (size_t)length;
            continue;
        }
        if (kind != QW_PNG_META_UNKNOWN) {
            int needs_before_plte =
                kind == QW_PNG_META_CHRM || kind == QW_PNG_META_GAMA ||
                kind == QW_PNG_META_ICCP || kind == QW_PNG_META_SBIT ||
                kind == QW_PNG_META_SRGB || kind == QW_PNG_META_CICP ||
                kind == QW_PNG_META_MDCV || kind == QW_PNG_META_CLLI;
            int needs_before_idat =
                needs_before_plte || kind == QW_PNG_META_BKGD ||
                kind == QW_PNG_META_HIST || kind == QW_PNG_META_PHYS ||
                kind == QW_PNG_META_SPLT;
            if ((needs_before_plte &&
                 (state.have_plte || state.seen_idat)) ||
                (needs_before_idat && state.seen_idat)) {
                status = QW_STATUS_ERR_FORMAT;
                goto fail;
            }
            if ((kind == QW_PNG_META_BKGD) && state.color_type == 3u &&
                !state.have_plte) {
                status = QW_STATUS_ERR_FORMAT;
                goto fail;
            }
            if (kind == QW_PNG_META_HIST && !state.have_plte) {
                status = QW_STATUS_ERR_FORMAT;
                goto fail;
            }
            if (png_meta_single_kind(kind) &&
                (state.present & png_meta_bit(kind)) != 0u) {
                status = QW_STATUS_ERR_FORMAT;
                goto fail;
            }
        }
        if (++chunks_read > meta->limits.max_chunks) {
            status = QW_STATUS_ERR_RESOURCE_LIMIT;
            goto fail;
        }
        status = png_meta_add_entry(meta, &state, kind, type, payload,
                                    (size_t)length);
        if (status != QW_STATUS_OK) {
            goto fail;
        }
        position += PNG_CHUNK_OVERHEAD + (size_t)length;
    }
    if ((state.present & png_meta_bit(QW_PNG_META_MDCV)) != 0u &&
        (state.present & png_meta_bit(QW_PNG_META_CICP)) == 0u) {
        status = QW_STATUS_ERR_FORMAT;
        goto fail;
    }
    png_meta_fill_summary(meta);
    *out_meta = meta;
    return QW_STATUS_OK;

fail:
    png_meta_free_entries(meta);
    free(meta);
    return status;
}

QwStatus qwpng_meta_open(const uint8_t *data, size_t size,
                         QwPngMetadata **out_meta)
{
    return png_meta_open_impl(data, size, NULL, out_meta);
}

QwStatus qwpng_meta_open_ex(const uint8_t *data, size_t size,
                            const QwPngMetaLimits *limits,
                            QwPngMetadata **out_meta)
{
    return png_meta_open_impl(data, size, limits, out_meta);
}

QwStatus qwpng_meta_count(const QwPngMetadata *meta, size_t *out_count)
{
    if (out_count == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_count = 0u;
    if (meta == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_count = meta->count;
    return QW_STATUS_OK;
}

QwStatus qwpng_meta_chunk(const QwPngMetadata *meta, size_t index,
                          QwPngMetaChunk *out_chunk)
{
    const PngMetaEntry *entry;
    size_t requested;

    if (out_chunk == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    requested = out_chunk->struct_size;
    memset(out_chunk, 0, sizeof(*out_chunk));
    if (meta == NULL || index >= meta->count) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (requested != 0u && requested != sizeof(*out_chunk)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    entry = &meta->entries[index];
    out_chunk->struct_size = sizeof(*out_chunk);
    out_chunk->kind = entry->kind;
    out_chunk->flags = entry->flags;
    memcpy(out_chunk->type, entry->type, 4u);
    out_chunk->payload = entry->payload;
    out_chunk->payload_size = entry->payload_size;
    return QW_STATUS_OK;
}

QwStatus qwpng_meta_text(const QwPngMetadata *meta, size_t index,
                         QwPngText *out_text)
{
    const PngMetaEntry *entry;
    size_t requested;

    if (out_text == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    requested = out_text->struct_size;
    memset(out_text, 0, sizeof(*out_text));
    if (meta == NULL || index >= meta->count) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (requested != 0u && requested != sizeof(*out_text)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    entry = &meta->entries[index];
    if (!png_meta_text_kind(entry->kind)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    out_text->struct_size = sizeof(*out_text);
    out_text->kind = entry->kind;
    out_text->compressed = (entry->flags & QW_PNG_META_FLAG_COMPRESSED) != 0u
                               ? 1u
                               : 0u;
    memcpy(out_text->keyword, entry->keyword, sizeof(entry->keyword));
    out_text->language = (const char *)entry->language;
    out_text->language_size = entry->language_size;
    out_text->translated_keyword = (const char *)entry->translated;
    out_text->translated_keyword_size = entry->translated_size;
    out_text->text = entry->decoded;
    out_text->text_size = entry->decoded_size;
    return QW_STATUS_OK;
}

QwStatus qwpng_meta_info(const QwPngMetadata *meta, QwPngMetaInfo *out_info)
{
    size_t requested;

    if (out_info == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    requested = out_info->struct_size;
    memset(out_info, 0, sizeof(*out_info));
    if (meta == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (requested != 0u && requested != sizeof(*out_info)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_info = meta->info;
    out_info->struct_size = sizeof(*out_info);
    return QW_STATUS_OK;
}

QwStatus qwpng_meta_icc_profile(const QwPngMetadata *meta,
                                const uint8_t **out_profile,
                                size_t *out_size)
{
    if (out_profile == NULL || out_size == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_profile = NULL;
    *out_size = 0u;
    if (meta == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (meta->icc_profile == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    *out_profile = meta->icc_profile;
    *out_size = meta->icc_size;
    return QW_STATUS_OK;
}

QwStatus qwpng_meta_remove(QwPngMetadata *meta, uint32_t remove_mask,
                           uint32_t allow_loss_mask, uint32_t *out_removed)
{
    uint32_t affected;
    uint32_t removed = 0u;
    size_t read_index;
    size_t write_index = 0u;

    if (out_removed != NULL) {
        *out_removed = 0u;
    }
    if (meta == NULL || (remove_mask & ~PNG_META_VALID_MASK) != 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    affected = meta->info.present_mask & remove_mask;
    if ((affected & ~allow_loss_mask) != 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (affected == 0u) {
        return QW_STATUS_OK;
    }
    for (read_index = 0u; read_index < meta->count; ++read_index) {
        PngMetaEntry *entry = &meta->entries[read_index];
        if ((png_meta_bit(entry->kind) & remove_mask) != 0u) {
            removed |= png_meta_bit(entry->kind);
            free(entry->payload);
            free(entry->decoded);
            free(entry->language);
            free(entry->translated);
            if (entry->kind == QW_PNG_META_ICCP) {
                free(meta->icc_profile);
                meta->icc_profile = NULL;
                meta->icc_size = 0u;
            }
            memset(entry, 0, sizeof(*entry));
            continue;
        }
        if (write_index != read_index) {
            meta->entries[write_index] = *entry;
        }
        write_index++;
    }
    meta->count = write_index;
    png_meta_fill_summary(meta);
    if (out_removed != NULL) {
        *out_removed = removed;
    }
    return QW_STATUS_OK;
}

static int png_meta_kind_pre_plte(uint32_t kind)
{
    return kind == QW_PNG_META_CHRM || kind == QW_PNG_META_GAMA ||
           kind == QW_PNG_META_ICCP || kind == QW_PNG_META_SBIT ||
           kind == QW_PNG_META_SRGB || kind == QW_PNG_META_CICP ||
           kind == QW_PNG_META_MDCV || kind == QW_PNG_META_CLLI ||
           kind == QW_PNG_META_UNKNOWN;
}

static QwStatus png_meta_embed_collect(const QwPngMetadata *meta,
                                       uint32_t flags, size_t *out_extra)
{
    size_t extra = 0u;
    size_t index;

    if (meta == NULL || (flags & ~QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS) != 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (index = 0u; index < meta->count; ++index) {
        const PngMetaEntry *entry = &meta->entries[index];
        if (!(entry->type[3] >= 'a' && entry->type[3] <= 'z') &&
            (flags & QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS) == 0u) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (entry->payload_size > UINT32_C(0x7FFFFFFF) ||
            entry->payload_size > SIZE_MAX - PNG_CHUNK_OVERHEAD ||
            extra > SIZE_MAX - (PNG_CHUNK_OVERHEAD + entry->payload_size)) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        extra += PNG_CHUNK_OVERHEAD + entry->payload_size;
    }
    *out_extra = extra;
    return QW_STATUS_OK;
}

size_t qwpng_meta_embed_bound(size_t png_size, const QwPngMetadata *meta,
                              uint32_t flags)
{
    size_t extra;
    if (png_size == 0u ||
        png_meta_embed_collect(meta, flags, &extra) != QW_STATUS_OK) {
        return 0u;
    }
    if (extra > SIZE_MAX - png_size) {
        return 0u;
    }
    return png_size + extra;
}

static void png_meta_write_chunk(uint8_t *out, size_t *position,
                                 const uint8_t type[4], const uint8_t *payload,
                                 size_t payload_size)
{
    uint8_t *chunk = out + *position;
    png_meta_put32(chunk, (uint32_t)payload_size);
    memcpy(chunk + 4u, type, 4u);
    if (payload_size > 0u) {
        memcpy(chunk + 8u, payload, payload_size);
    }
    png_meta_put32(chunk + 8u + payload_size,
                   qwdeflate_crc32(chunk + 4u, 4u + payload_size));
    *position += PNG_CHUNK_OVERHEAD + payload_size;
}

QwStatus qwpng_meta_embed(const uint8_t *png, size_t png_size,
                          const QwPngMetadata *meta, uint32_t flags,
                          uint8_t *out, size_t out_capacity, size_t *out_size)
{
    QwStatus status;
    size_t extra = 0u;
    size_t total;
    size_t position;
    size_t ihdr_end;
    size_t idat_position = 0u;
    size_t plte_entries = 0u;
    int have_plte = 0;
    uint8_t color_type = 0u;
    uint8_t bit_depth = 0u;
    uint32_t target_kinds = 0u;
    uint32_t conflict_mask;
    size_t index;
    uint32_t width = 0u;
    uint32_t height = 0u;

    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (png == NULL || meta == NULL || out == NULL || out_size == NULL ||
        png_size == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = png_meta_embed_collect(meta, flags, &extra);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qwpng_peek_dimensions(png, png_size, &width, &height);
    if (status != QW_STATUS_OK) {
        return status;
    }
    (void)width;
    (void)height;

    for (position = PNG_SIGNATURE_SIZE;
         position + PNG_CHUNK_OVERHEAD <= png_size;) {
        uint32_t length = png_meta_be32(png + position);
        const uint8_t *type = png + position + 4u;
        uint32_t kind;

        if ((size_t)length > png_size - position - PNG_CHUNK_OVERHEAD) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (memcmp(type, "IHDR", 4u) == 0) {
            bit_depth = png[position + 8u + 8u];
            color_type = png[position + 8u + 9u];
        } else if (memcmp(type, "PLTE", 4u) == 0) {
            plte_entries = (size_t)length / 3u;
            have_plte = 1;
        } else if (memcmp(type, "IDAT", 4u) == 0) {
            if (idat_position == 0u) {
                idat_position = position;
            }
        } else if (memcmp(type, "IEND", 4u) == 0) {
            break;
        } else if (memcmp(type, "tRNS", 4u) == 0) {
            /* structural, never metadata */
        } else {
            kind = png_meta_kind_of(type);
            if (kind != PNG_META_SKIP) {
                target_kinds |= png_meta_bit(kind);
            }
        }
        position += PNG_CHUNK_OVERHEAD + (size_t)length;
    }
    if (idat_position == 0u) {
        return QW_STATUS_ERR_FORMAT;
    }
    conflict_mask = png_meta_bit(QW_PNG_META_UNKNOWN) |
                    png_meta_bit(QW_PNG_META_SPLT) |
                    png_meta_bit(QW_PNG_META_TEXT) |
                    png_meta_bit(QW_PNG_META_ZTXT) |
                    png_meta_bit(QW_PNG_META_ITXT);
    if ((target_kinds & meta->info.present_mask & ~conflict_mask) != 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (index = 0u; index < meta->count; ++index) {
        const PngMetaEntry *entry = &meta->entries[index];
        if (entry->kind == QW_PNG_META_SBIT &&
            !png_meta_sbit_valid(color_type, bit_depth, entry->payload,
                                 entry->payload_size)) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (entry->kind == QW_PNG_META_BKGD &&
            !png_meta_bkgd_valid(color_type, bit_depth, entry->payload,
                                 entry->payload_size, have_plte,
                                 plte_entries)) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (entry->kind == QW_PNG_META_HIST &&
            !png_meta_hist_valid(entry->payload, entry->payload_size,
                                 have_plte, plte_entries)) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
    }
    if (extra > SIZE_MAX - png_size) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    total = png_size + extra;
    if (total > out_capacity) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    ihdr_end = PNG_SIGNATURE_SIZE + PNG_CHUNK_OVERHEAD + 13u;
    memcpy(out, png, ihdr_end);
    position = ihdr_end;
    for (index = 0u; index < meta->count; ++index) {
        const PngMetaEntry *entry = &meta->entries[index];
        if (png_meta_kind_pre_plte(entry->kind)) {
            png_meta_write_chunk(out, &position, entry->type, entry->payload,
                                 entry->payload_size);
        }
    }
    memcpy(out + position, png + ihdr_end, idat_position - ihdr_end);
    position += idat_position - ihdr_end;
    for (index = 0u; index < meta->count; ++index) {
        const PngMetaEntry *entry = &meta->entries[index];
        if (!png_meta_kind_pre_plte(entry->kind)) {
            png_meta_write_chunk(out, &position, entry->type, entry->payload,
                                 entry->payload_size);
        }
    }
    memcpy(out + position, png + idat_position, png_size - idat_position);
    position += png_size - idat_position;
    *out_size = position;
    return QW_STATUS_OK;
}
