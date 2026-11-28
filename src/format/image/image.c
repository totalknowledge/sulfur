#include "format/image/image_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

sulfur_status sulfur_image_internal_create(uint32_t width, uint32_t height,
                                           sulfur_image **image)
{
    if (image == NULL || width == 0U || height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    if ((size_t)width > SIZE_MAX / 4U ||
        (size_t)height > SIZE_MAX / ((size_t)width * 4U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_image *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t stride = (size_t)width * 4U;
    size_t byte_count = stride * (size_t)height;
    created->pixels = malloc(byte_count);
    if (created->pixels == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->info = (sulfur_image_info){
        .width = width,
        .height = height,
        .stride = stride,
        .byte_count = byte_count,
        .pixel_format = SULFUR_IMAGE_RGBA8,
        .alpha_mode = SULFUR_IMAGE_ALPHA_STRAIGHT,
        .color_encoding = SULFUR_IMAGE_COLOR_SRGB,
    };
    *image = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_info(const sulfur_image *image,
                                    sulfur_image_info *info)
{
    if (image == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = image->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_get_pixels(const sulfur_image *image,
                                      const uint8_t **pixels)
{
    if (image == NULL || pixels == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pixels = image->pixels;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_image_destroy(sulfur_image *image)
{
    if (image == NULL) {
        return;
    }
    free(image->pixels);
    free(image);
}

sulfur_status sulfur_image_alpha_hit_test(const sulfur_image *image, uint32_t x, uint32_t y,
                                           uint8_t alpha_threshold, bool *inside)
{
    if (image == NULL || inside == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *inside = x < image->info.width && y < image->info.height &&
              image->pixels[(size_t)y * image->info.stride + (size_t)x * 4U + 3U] >
                  alpha_threshold;
    return SULFUR_STATUS_SUCCESS;
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24U) | ((uint32_t)p[1] << 16U) |
           ((uint32_t)p[2] << 8U) | (uint32_t)p[3];
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8U));
}

static sulfur_status check_image_limits(uint32_t width, uint32_t height,
                                        uint32_t max_dimension,
                                        uint64_t max_pixels)
{
    if (width == 0U || height == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t dim_limit = max_dimension == 0U ? 16384U : max_dimension;
    uint64_t pix_limit = max_pixels == 0U ? (64ULL * 1024ULL * 1024ULL) : max_pixels;
    uint64_t total = (uint64_t)width * (uint64_t)height;
    if (width > dim_limit || height > dim_limit || total > pix_limit ||
        total > SIZE_MAX / 4U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

typedef struct deflate_bits {
    const uint8_t *data;
    size_t size;
    size_t byte_pos;
    uint32_t bit_buf;
    unsigned bit_count;
} deflate_bits;

static bool bits_ensure(deflate_bits *b, unsigned n)
{
    while (b->bit_count < n) {
        if (b->byte_pos >= b->size) {
            return false;
        }
        b->bit_buf |= (uint32_t)b->data[b->byte_pos++] << b->bit_count;
        b->bit_count += 8U;
    }
    return true;
}

static bool bits_read(deflate_bits *b, unsigned n, uint32_t *out)
{
    if (n == 0U) {
        *out = 0U;
        return true;
    }
    if (!bits_ensure(b, n)) {
        return false;
    }
    *out = b->bit_buf & ((1U << n) - 1U);
    b->bit_buf >>= n;
    b->bit_count -= n;
    return true;
}

typedef struct huff_table {
    uint16_t counts[16];
    uint16_t symbols[288];
} huff_table;

static bool huff_build(huff_table *h, const uint8_t *lengths, size_t num_syms,
                       bool allow_single, bool allow_empty)
{
    memset(h, 0, sizeof(*h));
    for (size_t i = 0U; i < num_syms; ++i) {
        if (lengths[i] > 15U) {
            return false;
        }
        if (lengths[i] > 0U) {
            ++h->counts[lengths[i]];
        }
    }
    uint16_t offsets[16] = {0};
    unsigned code = 0U;
    for (unsigned bits = 1U; bits <= 15U; ++bits) {
        code = (code + h->counts[bits - 1U]) << 1U;
        if (code + h->counts[bits] > (1U << bits)) {
            return false;
        }
        offsets[bits] = (uint16_t)(offsets[bits - 1U] + h->counts[bits - 1U]);
    }
    if (code + h->counts[15] != (1U << 15U)) {
        size_t symbol_count = (size_t)offsets[15] + h->counts[15];
        if (!(allow_single && symbol_count == 1U && h->counts[1] == 1U) &&
            !(allow_empty && symbol_count == 0U)) {
            return false;
        }
    }
    for (size_t i = 0U; i < num_syms; ++i) {
        uint8_t len = lengths[i];
        if (len != 0U) {
            h->symbols[offsets[len]++] = (uint16_t)i;
        }
    }
    return true;
}

static bool huff_decode(deflate_bits *b, const huff_table *h, uint16_t *sym)
{
    unsigned code = 0U;
    unsigned first = 0U;
    unsigned index = 0U;
    for (unsigned len = 1U; len <= 15U; ++len) {
        uint32_t bit = 0U;
        if (!bits_read(b, 1U, &bit)) {
            return false;
        }
        code |= bit;
        unsigned count = h->counts[len];
        if (code < first + count) {
            *sym = h->symbols[index + (code - first)];
            return true;
        }
        index += count;
        first = (first + count) << 1U;
        code <<= 1U;
    }
    return false;
}

static sulfur_status zlib_inflate(const uint8_t *src, size_t src_len,
                                  uint8_t *dst, size_t dst_cap,
                                  size_t *dst_len_out)
{
    if (src_len < 6U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint8_t cmf = src[0];
    uint8_t flg = src[1];
    if ((cmf & 0x0FU) != 8U || (cmf >> 4U) > 7U ||
        (((uint16_t)cmf * 256U + flg) % 31U) != 0U ||
        (flg & 0x20U) != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    deflate_bits bits = {.data = src, .size = src_len - 4U, .byte_pos = 2U};
    size_t window_size = (size_t)1U << ((cmf >> 4U) + 8U);
    size_t out_pos = 0U;

    static const uint16_t len_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t len_extra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const uint8_t dist_extra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static const uint8_t clen_order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    uint32_t bfinal = 0U;
    do {
        uint32_t btype = 0U;
        if (!bits_read(&bits, 1U, &bfinal) || !bits_read(&bits, 2U, &btype)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (btype == 0U) {
            bits.bit_buf = 0U;
            bits.bit_count = 0U;
            if (bits.size - bits.byte_pos < 4U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            uint16_t len = read_le16(&bits.data[bits.byte_pos]);
            uint16_t nlen = read_le16(&bits.data[bits.byte_pos + 2U]);
            bits.byte_pos += 4U;
            if ((uint16_t)~nlen != len || len > bits.size - bits.byte_pos) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (len > dst_cap - out_pos) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            memcpy(&dst[out_pos], &bits.data[bits.byte_pos], len);
            bits.byte_pos += len;
            out_pos += len;
        } else if (btype == 1U || btype == 2U) {
            huff_table lit_huff;
            huff_table dist_huff;
            if (btype == 1U) {
                uint8_t lit_lens[288];
                uint8_t dist_lens[32];
                for (size_t i = 0U; i < 144U; ++i) lit_lens[i] = 8U;
                for (size_t i = 144U; i < 256U; ++i) lit_lens[i] = 9U;
                for (size_t i = 256U; i < 280U; ++i) lit_lens[i] = 7U;
                for (size_t i = 280U; i < 288U; ++i) lit_lens[i] = 8U;
                for (size_t i = 0U; i < 32U; ++i) dist_lens[i] = 5U;
                if (!huff_build(&lit_huff, lit_lens, 288U, false, false) ||
                    !huff_build(&dist_huff, dist_lens, 32U, false, false)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            } else {
                uint32_t hlit = 0U, hdist = 0U, hclen = 0U;
                if (!bits_read(&bits, 5U, &hlit) ||
                    !bits_read(&bits, 5U, &hdist) ||
                    !bits_read(&bits, 4U, &hclen)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                hlit += 257U;
                hdist += 1U;
                hclen += 4U;
                if (hlit > 286U || hdist > 32U) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                uint8_t clens[19] = {0};
                for (uint32_t i = 0U; i < hclen; ++i) {
                    uint32_t v = 0U;
                    if (!bits_read(&bits, 3U, &v)) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    clens[clen_order[i]] = (uint8_t)v;
                }
                huff_table code_huff;
                if (!huff_build(&code_huff, clens, 19U, false, false)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                uint8_t all_lens[320] = {0};
                uint32_t total_codes = hlit + hdist;
                uint32_t idx = 0U;
                while (idx < total_codes) {
                    uint16_t s = 0U;
                    if (!huff_decode(&bits, &code_huff, &s)) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    if (s < 16U) {
                        all_lens[idx++] = (uint8_t)s;
                    } else {
                        uint32_t rep = 0U;
                        uint8_t val = 0U;
                        if (s == 16U) {
                            if (idx == 0U || !bits_read(&bits, 2U, &rep)) {
                                return SULFUR_STATUS_INVALID_ARGUMENT;
                            }
                            rep += 3U;
                            val = all_lens[idx - 1U];
                        } else if (s == 17U) {
                            if (!bits_read(&bits, 3U, &rep)) {
                                return SULFUR_STATUS_INVALID_ARGUMENT;
                            }
                            rep += 3U;
                        } else if (s == 18U) {
                            if (!bits_read(&bits, 7U, &rep)) {
                                return SULFUR_STATUS_INVALID_ARGUMENT;
                            }
                            rep += 11U;
                        } else {
                            return SULFUR_STATUS_INVALID_ARGUMENT;
                        }
                        if (idx + rep > total_codes) {
                            return SULFUR_STATUS_INVALID_ARGUMENT;
                        }
                        for (uint32_t r = 0U; r < rep; ++r) {
                            all_lens[idx++] = val;
                        }
                    }
                }
                if (all_lens[256] == 0U || !huff_build(&lit_huff, all_lens, hlit, true, false) ||
                    !huff_build(&dist_huff, &all_lens[hlit], hdist, true, true)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
            for (;;) {
                uint16_t sym = 0U;
                if (!huff_decode(&bits, &lit_huff, &sym)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                if (sym < 256U) {
                    if (out_pos >= dst_cap) {
                        return SULFUR_STATUS_INVALID_RANGE;
                    }
                    dst[out_pos++] = (uint8_t)sym;
                } else if (sym == 256U) {
                    break;
                } else if (sym <= 285U) {
                    uint32_t extra = 0U;
                    if (!bits_read(&bits, len_extra[sym - 257U], &extra)) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    size_t length = (size_t)len_base[sym - 257U] + extra;
                    uint16_t dsym = 0U;
                    if (!huff_decode(&bits, &dist_huff, &dsym) || dsym >= 30U) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    uint32_t dextra = 0U;
                    if (!bits_read(&bits, dist_extra[dsym], &dextra)) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    size_t distance = (size_t)dist_base[dsym] + dextra;
                    if (distance > window_size || distance > out_pos ||
                        length > dst_cap - out_pos) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    for (size_t k = 0U; k < length; ++k) {
                        dst[out_pos] = dst[out_pos - distance];
                        ++out_pos;
                    }
                } else {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
        } else {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } while (bfinal == 0U);

    if (bits.byte_pos != bits.size) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t s1 = 1U, s2 = 0U;
    for (size_t i = 0U; i < out_pos; ++i) {
        s1 = (s1 + dst[i]) % 65521U;
        s2 = (s2 + s1) % 65521U;
    }
    if (((s2 << 16U) | s1) != read_be32(&src[src_len - 4U])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *dst_len_out = out_pos;
    return SULFUR_STATUS_SUCCESS;
}

static uint8_t paeth_predictor(int a, int b, int c)
{
    int p = a + b - c;
    int pa = abs(p - a);
    int pb = abs(p - b);
    int pc = abs(p - c);
    if (pa <= pb && pa <= pc) return (uint8_t)a;
    if (pb <= pc) return (uint8_t)b;
    return (uint8_t)c;
}

static uint32_t png_crc(const uint8_t *bytes, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0U; i < size; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0U; bit < 8U; ++bit) {
            crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xedb88320U : 0U);
        }
    }
    return ~crc;
}

static sulfur_status decode_png(const uint8_t *bytes, size_t size,
                                uint32_t max_dimension, uint64_t max_pixels,
                                sulfur_image **image)
{
    if (size < 33U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t pos = 8U;
    bool have_ihdr = false, seen_iend = false;
    bool have_palette = false, have_transparency = false, have_idat = false, end_idat = false;
    uint32_t width = 0U, height = 0U;
    uint8_t bit_depth = 0U, color_type = 0U, interlace = 0U;
    uint8_t palette[256][4];
    size_t palette_count = 0U;
    bool has_trns_gray = false, has_trns_rgb = false;
    uint16_t trns_gray = 0U, trns_r = 0U, trns_g = 0U, trns_b = 0U;
    for (size_t i = 0U; i < 256U; ++i) {
        palette[i][0] = palette[i][1] = palette[i][2] = 0U;
        palette[i][3] = 255U;
    }
    uint8_t *idat = NULL;
    size_t idat_len = 0U, idat_cap = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;

    while (size - pos >= 12U) {
        uint32_t chunk_len = read_be32(&bytes[pos]);
        const uint8_t *type = &bytes[pos + 4U];
        pos += 8U;
        if (chunk_len > INT32_MAX || chunk_len > size - pos - 4U) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        const uint8_t *cdata = &bytes[pos];
        if (png_crc(type, (size_t)chunk_len + 4U) != read_be32(cdata + chunk_len) ||
            (!have_ihdr && memcmp(type, "IHDR", 4U) != 0)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        if (have_idat && memcmp(type, "IDAT", 4U) != 0) {
            end_idat = true;
        }
        if (memcmp(type, "IHDR", 4U) == 0) {
            if (have_ihdr || chunk_len != 13U) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            width = read_be32(&cdata[0]);
            height = read_be32(&cdata[4]);
            bit_depth = cdata[8];
            color_type = cdata[9];
            uint8_t comp = cdata[10];
            uint8_t filt = cdata[11];
            interlace = cdata[12];
            if (comp != 0U || filt != 0U || interlace > 1U ||
                width > INT32_MAX || height > INT32_MAX) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            if (interlace != 0U || bit_depth > 8U) {
                status = SULFUR_STATUS_UNSUPPORTED;
                break;
            }
            status = check_image_limits(width, height, max_dimension, max_pixels);
            if (status != SULFUR_STATUS_SUCCESS) break;
            bool depth_ok = false;
            if (color_type == 0U || color_type == 3U) {
                depth_ok = (bit_depth == 1U || bit_depth == 2U ||
                            bit_depth == 4U || bit_depth == 8U);
            } else if (color_type == 2U || color_type == 4U || color_type == 6U) {
                depth_ok = (bit_depth == 8U);
            }
            if (!depth_ok) {
                status = SULFUR_STATUS_UNSUPPORTED;
                break;
            }
            have_ihdr = true;
        } else if (memcmp(type, "PLTE", 4U) == 0) {
            if (have_palette || have_transparency || have_idat || color_type == 0U ||
                color_type == 4U || chunk_len == 0U || chunk_len % 3U != 0U ||
                chunk_len / 3U > (color_type == 3U ? 1U << bit_depth : 256U)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            palette_count = chunk_len / 3U;
            for (size_t i = 0U; i < palette_count; ++i) {
                palette[i][0] = cdata[i * 3U];
                palette[i][1] = cdata[i * 3U + 1U];
                palette[i][2] = cdata[i * 3U + 2U];
            }
            have_palette = true;
        } else if (memcmp(type, "tRNS", 4U) == 0) {
            if (have_transparency || have_idat) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            if (color_type == 3U) {
                if (!have_palette || chunk_len == 0U || chunk_len > palette_count) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                    break;
                }
                for (size_t i = 0U; i < chunk_len; ++i) {
                    palette[i][3] = cdata[i];
                }
            } else if (color_type == 0U && chunk_len == 2U) {
                has_trns_gray = true;
                trns_gray = (uint16_t)((cdata[0] << 8U) | cdata[1]);
            } else if (color_type == 2U && chunk_len == 6U) {
                has_trns_rgb = true;
                trns_r = (uint16_t)((cdata[0] << 8U) | cdata[1]);
                trns_g = (uint16_t)((cdata[2] << 8U) | cdata[3]);
                trns_b = (uint16_t)((cdata[4] << 8U) | cdata[5]);
            } else {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            have_transparency = true;
        } else if (memcmp(type, "IDAT", 4U) == 0) {
            if (end_idat || (color_type == 3U && !have_palette)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            have_idat = true;
            if (chunk_len > SIZE_MAX - idat_len) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            if (idat_len + chunk_len > idat_cap) {
                size_t next = idat_cap == 0U ? 4096U : idat_cap;
                while (next < idat_len + chunk_len) {
                    next = next > SIZE_MAX / 2U ? idat_len + chunk_len : next * 2U;
                }
                uint8_t *grown = realloc(idat, next);
                if (grown == NULL) {
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
                idat = grown;
                idat_cap = next;
            }
            if (chunk_len != 0U) {
                memcpy(&idat[idat_len], cdata, chunk_len);
                idat_len += chunk_len;
            }
        } else if (memcmp(type, "IEND", 4U) == 0) {
            seen_iend = chunk_len == 0U && size - pos == 4U;
            break;
        } else if ((type[0] & 0x20U) == 0U) {
            status = SULFUR_STATUS_UNSUPPORTED;
            break;
        }
        pos += chunk_len + 4U;
    }

    if (status == SULFUR_STATUS_SUCCESS &&
        (!have_ihdr || !seen_iend || idat_len == 0U ||
         (color_type == 3U && palette_count == 0U))) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(idat);
        return status;
    }

    size_t channels = color_type == 2U ? 3U : color_type == 4U ? 2U
                    : color_type == 6U ? 4U : 1U;
    size_t bits_per_pixel = channels * bit_depth;
    size_t filter_bpp = (bits_per_pixel + 7U) / 8U;
    size_t row_bytes = (size_t)(width / 8U) * bits_per_pixel +
        (((size_t)(width % 8U) * bits_per_pixel + 7U) / 8U);
    if ((size_t)height > SIZE_MAX / (row_bytes + 1U)) {
        free(idat);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t raw_cap = (row_bytes + 1U) * (size_t)height;
    uint8_t *raw = malloc(raw_cap);
    if (raw == NULL) {
        free(idat);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t raw_len = 0U;
    status = zlib_inflate(idat, idat_len, raw, raw_cap, &raw_len);
    free(idat);
    if (status == SULFUR_STATUS_SUCCESS && raw_len != raw_cap) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(raw);
        return status;
    }

    status = sulfur_image_internal_create(width, height, image);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(raw);
        return status;
    }

    for (uint32_t y = 0U; y < height; ++y) {
        uint8_t *scan = &raw[(size_t)y * (row_bytes + 1U)];
        uint8_t ftype = scan[0];
        uint8_t *cur = &scan[1];
        const uint8_t *prev = y > 0U ? &raw[(size_t)(y - 1U) * (row_bytes + 1U) + 1U] : NULL;
        for (size_t x = 0U; x < row_bytes; ++x) {
            int a = x >= filter_bpp ? cur[x - filter_bpp] : 0;
            int b = prev != NULL ? prev[x] : 0;
            int c = (prev != NULL && x >= filter_bpp) ? prev[x - filter_bpp] : 0;
            if (ftype == 0U) {
                /* None */
            } else if (ftype == 1U) {
                cur[x] = (uint8_t)(cur[x] + a);
            } else if (ftype == 2U) {
                cur[x] = (uint8_t)(cur[x] + b);
            } else if (ftype == 3U) {
                cur[x] = (uint8_t)(cur[x] + ((a + b) >> 1));
            } else if (ftype == 4U) {
                cur[x] = (uint8_t)(cur[x] + paeth_predictor(a, b, c));
            } else {
                free(raw);
                sulfur_image_destroy(*image);
                *image = NULL;
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        uint8_t *dst = &(*image)->pixels[(size_t)y * (size_t)width * 4U];
        for (uint32_t x = 0U; x < width; ++x) {
            uint8_t *out = &dst[(size_t)x * 4U];
            if (color_type == 6U) {
                memcpy(out, &cur[(size_t)x * 4U], 4U);
            } else if (color_type == 2U) {
                out[0] = cur[(size_t)x * 3U];
                out[1] = cur[(size_t)x * 3U + 1U];
                out[2] = cur[(size_t)x * 3U + 2U];
                out[3] = (has_trns_rgb && out[0] == trns_r &&
                          out[1] == trns_g && out[2] == trns_b) ? 0U : 255U;
            } else if (color_type == 4U) {
                out[0] = out[1] = out[2] = cur[(size_t)x * 2U];
                out[3] = cur[(size_t)x * 2U + 1U];
            } else {
                size_t bit_idx = (size_t)x * bit_depth;
                unsigned shift = 8U - bit_depth - (unsigned)(bit_idx & 7U);
                uint8_t mask = (uint8_t)((1U << bit_depth) - 1U);
                uint8_t sample = (uint8_t)((cur[bit_idx >> 3U] >> shift) & mask);
                if (color_type == 3U) {
                    if (sample >= palette_count) {
                        free(raw);
                        sulfur_image_destroy(*image);
                        *image = NULL;
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    memcpy(out, palette[sample], 4U);
                } else {
                    uint8_t scale = bit_depth == 1U ? 255U : bit_depth == 2U ? 85U
                                  : bit_depth == 4U ? 17U : 1U;
                    out[0] = out[1] = out[2] = (uint8_t)(sample * scale);
                    out[3] = (has_trns_gray && sample == trns_gray) ? 0U : 255U;
                }
            }
        }
    }
    free(raw);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_bmp(const uint8_t *bytes, size_t size,
                                uint32_t max_dimension, uint64_t max_pixels,
                                sulfur_image **image)
{
    if (size < 54U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t pixel_offset = read_le32(&bytes[10]);
    uint32_t header_size = read_le32(&bytes[14]);
    if (header_size < 40U || pixel_offset < 14U || header_size > pixel_offset - 14U ||
        pixel_offset >= size) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    int32_t raw_w = (int32_t)read_le32(&bytes[18]);
    int32_t raw_h = (int32_t)read_le32(&bytes[22]);
    uint16_t planes = read_le16(&bytes[26]);
    uint16_t bpp = read_le16(&bytes[28]);
    uint32_t compression = read_le32(&bytes[30]);
    if (raw_w <= 0 || raw_h == 0 || raw_h == INT32_MIN || planes != 1U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((bpp != 24U && bpp != 32U) || compression != 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    bool top_down = raw_h < 0;
    uint32_t width = (uint32_t)raw_w;
    uint32_t height = (uint32_t)(top_down ? -raw_h : raw_h);
    sulfur_status status = check_image_limits(width, height, max_dimension, max_pixels);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t row_stride = (((size_t)width * (bpp / 8U)) + 3U) & ~(size_t)3U;
    if ((size_t)height > (size - pixel_offset) / row_stride) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    status = sulfur_image_internal_create(width, height, image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (uint32_t y = 0U; y < height; ++y) {
        uint32_t src_y = top_down ? y : (height - 1U - y);
        const uint8_t *row = &bytes[pixel_offset + (size_t)src_y * row_stride];
        uint8_t *dst = &(*image)->pixels[(size_t)y * (size_t)width * 4U];
        for (uint32_t x = 0U; x < width; ++x) {
            const uint8_t *px = &row[(size_t)x * (bpp / 8U)];
            dst[(size_t)x * 4U] = px[2];
            dst[(size_t)x * 4U + 1U] = px[1];
            dst[(size_t)x * 4U + 2U] = px[0];
            dst[(size_t)x * 4U + 3U] = bpp == 32U ? px[3] : 255U;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool pnm_next_token(const uint8_t *bytes, size_t size, size_t *pos,
                           char *tok, size_t tok_cap)
{
    while (*pos < size) {
        if (bytes[*pos] == '#') {
            while (*pos < size && bytes[*pos] != '\n') ++(*pos);
        } else if (isspace(bytes[*pos])) {
            ++(*pos);
        } else {
            break;
        }
    }
    if (*pos >= size) return false;
    size_t len = 0U;
    while (*pos < size && !isspace(bytes[*pos]) && bytes[*pos] != '#') {
        if (len + 1U >= tok_cap) return false;
        if (bytes[*pos] == 0U) {
            return false;
        }
        tok[len++] = (char)bytes[(*pos)++];
    }
    tok[len] = '\0';
    return len > 0U;
}

static sulfur_status decode_pnm(const uint8_t *bytes, size_t size,
                                uint32_t max_dimension, uint64_t max_pixels,
                                sulfur_image **image)
{
    char magic[8];
    size_t pos = 0U;
    if (!pnm_next_token(bytes, size, &pos, magic, sizeof(magic))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (strcmp(magic, "P5") != 0 && strcmp(magic, "P6") != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    char w_tok[16], h_tok[16], m_tok[16];
    if (!pnm_next_token(bytes, size, &pos, w_tok, sizeof(w_tok)) ||
        !pnm_next_token(bytes, size, &pos, h_tok, sizeof(h_tok)) ||
        !pnm_next_token(bytes, size, &pos, m_tok, sizeof(m_tok)) ||
        pos >= size || !isspace(bytes[pos])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ++pos;
    if (w_tok[strspn(w_tok, "0123456789")] != '\0' ||
        h_tok[strspn(h_tok, "0123456789")] != '\0' ||
        m_tok[strspn(m_tok, "0123456789")] != '\0') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    errno = 0;
    unsigned long w_ul = strtoul(w_tok, NULL, 10);
    unsigned long h_ul = strtoul(h_tok, NULL, 10);
    unsigned long maxv = strtoul(m_tok, NULL, 10);
    if (errno == ERANGE || w_ul > UINT32_MAX || h_ul > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (w_ul == 0UL || h_ul == 0UL || maxv != 255UL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t width = (uint32_t)w_ul, height = (uint32_t)h_ul;
    sulfur_status status = check_image_limits(width, height, max_dimension, max_pixels);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    size_t channels = magic[1] == '6' ? 3U : 1U;
    size_t needed = (size_t)width * (size_t)height * channels;
    if (size - pos < needed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    status = sulfur_image_internal_create(width, height, image);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint8_t *src = &bytes[pos];
    size_t count = (size_t)width * (size_t)height;
    for (size_t i = 0U; i < count; ++i) {
        uint8_t *dst = &(*image)->pixels[i * 4U];
        if (channels == 3U) {
            dst[0] = src[i * 3U];
            dst[1] = src[i * 3U + 1U];
            dst[2] = src[i * 3U + 2U];
        } else {
            dst[0] = dst[1] = dst[2] = src[i];
        }
        dst[3] = 255U;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_decode_memory(const void *data, size_t byte_count,
                                         uint32_t max_dimension,
                                         uint64_t max_pixels,
                                         sulfur_image **image)
{
    if (data == NULL || byte_count == 0U || image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    const uint8_t *bytes = data;
    static const uint8_t png_sig[8] = {137U, 80U, 78U, 71U, 13U, 10U, 26U, 10U};
    if (byte_count >= 8U && memcmp(bytes, png_sig, 8U) == 0) {
        return decode_png(bytes, byte_count, max_dimension, max_pixels, image);
    }
    if (byte_count >= 2U && bytes[0] == 'B' && bytes[1] == 'M') {
        return decode_bmp(bytes, byte_count, max_dimension, max_pixels, image);
    }
    if (byte_count >= 2U && bytes[0] == 'P' &&
        (bytes[1] == '5' || bytes[1] == '6')) {
        return decode_pnm(bytes, byte_count, max_dimension, max_pixels, image);
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

static int b64_val(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

sulfur_status sulfur_data_uri_decode(const char *uri, size_t max_bytes,
                                     char media_out[64], uint8_t **bytes_out,
                                     size_t *length_out)
{
    if (uri == NULL || media_out == NULL || bytes_out == NULL ||
        length_out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *bytes_out = NULL;
    *length_out = 0U;
    media_out[0] = '\0';
    while (isspace((unsigned char)*uri)) ++uri;
    if (strncmp(uri, "data:", 5U) != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *comma = strchr(uri + 5U, ',');
    if (comma == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const char *header = uri + 5U;
    size_t header_len = (size_t)(comma - header);
    bool is_base64 = false;
    const char *semi = memchr(header, ';', header_len);
    size_t media_len = semi != NULL ? (size_t)(semi - header) : header_len;
    if (media_len >= 64U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    memcpy(media_out, header, media_len);
    media_out[media_len] = '\0';
    if (semi != NULL) {
        const char *p = semi;
        while (p < comma) {
            if ((size_t)(comma - p) >= 7U && strncmp(p, ";base64", 7U) == 0 &&
                (p + 7U == comma || p[7] == ';')) {
                is_base64 = true;
            }
            const char *next = memchr(p + 1U, ';', (size_t)(comma - (p + 1U)));
            p = next != NULL ? next : comma;
        }
    }
    const char *payload = comma + 1U;
    size_t payload_len = strlen(payload);
    size_t limit = max_bytes == 0U ? (64U * 1024U * 1024U) : max_bytes;

    if (is_base64) {
        size_t capacity = (payload_len / 4U) * 3U + 3U;
        if (capacity > limit) {
            capacity = limit;
        }
        uint8_t *buf = malloc(capacity + 1U);
        if (buf == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        size_t out = 0U;
        uint32_t quad = 0U;
        unsigned qcount = 0U, pad = 0U;
        for (size_t i = 0U; i < payload_len; ++i) {
            unsigned char ch = (unsigned char)payload[i];
            if (isspace(ch)) continue;
            if (ch == '=') {
                quad <<= 6U;
                ++qcount;
                ++pad;
            } else {
                int v = b64_val(ch);
                if (v < 0 || pad > 0U) {
                    free(buf);
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                quad = (quad << 6U) | (uint32_t)v;
                ++qcount;
            }
            if (qcount == 4U) {
                if (pad > 2U || (pad != 0U &&
                    (quad & (pad == 2U ? 0xffffU : 0xffU)) != 0U)) {
                    free(buf);
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                if (3U - pad > capacity - out) {
                    free(buf);
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                buf[out++] = (uint8_t)((quad >> 16U) & 0xFFU);
                if (pad < 2U) buf[out++] = (uint8_t)((quad >> 8U) & 0xFFU);
                if (pad < 1U) buf[out++] = (uint8_t)(quad & 0xFFU);
                quad = 0U;
                qcount = 0U;
                if (pad > 0U) {
                    for (size_t rem = i + 1U; rem < payload_len; ++rem) {
                        if (!isspace((unsigned char)payload[rem])) {
                            free(buf);
                            return SULFUR_STATUS_INVALID_ARGUMENT;
                        }
                    }
                    break;
                }
            }
        }
        if (qcount == 1U || (qcount != 0U && pad != 0U) ||
            (qcount == 2U && (quad & 15U) != 0U) ||
            (qcount == 3U && (quad & 3U) != 0U)) {
            free(buf);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (qcount == 2U) {
            if (capacity - out < 1U) { free(buf); return SULFUR_STATUS_INVALID_RANGE; }
            buf[out++] = (uint8_t)((quad >> 4U) & 0xFFU);
        } else if (qcount == 3U) {
            if (capacity - out < 2U) { free(buf); return SULFUR_STATUS_INVALID_RANGE; }
            buf[out++] = (uint8_t)((quad >> 10U) & 0xFFU);
            buf[out++] = (uint8_t)((quad >> 2U) & 0xFFU);
        }
        buf[out] = 0U;
        *bytes_out = buf;
        *length_out = out;
        return SULFUR_STATUS_SUCCESS;
    }

    size_t capacity = payload_len < limit ? payload_len : limit;
    uint8_t *buf = malloc(capacity + 1U);
    if (buf == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t out = 0U;
    for (size_t i = 0U; i < payload_len; ++i) {
        if (out == capacity) {
            free(buf);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (payload[i] == '%') {
            if (payload_len - i < 3U || !isxdigit((unsigned char)payload[i + 1U]) ||
                !isxdigit((unsigned char)payload[i + 2U])) {
                free(buf);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            unsigned hi = isdigit((unsigned char)payload[i + 1U])
                ? (unsigned)(payload[i + 1U] - '0')
                : (unsigned)(tolower((unsigned char)payload[i + 1U]) - 'a' + 10);
            unsigned lo = isdigit((unsigned char)payload[i + 2U])
                ? (unsigned)(payload[i + 2U] - '0')
                : (unsigned)(tolower((unsigned char)payload[i + 2U]) - 'a' + 10);
            buf[out++] = (uint8_t)((hi << 4U) | lo);
            i += 2U;
        } else {
            buf[out++] = (uint8_t)payload[i];
        }
    }
    buf[out] = 0U;
    *bytes_out = buf;
    *length_out = out;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_image_decode_data_uri(const char *uri,
                                           uint32_t max_dimension,
                                           uint64_t max_pixels,
                                           sulfur_image **image)
{
    if (uri == NULL || image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    char media[64];
    uint8_t *bytes = NULL;
    size_t len = 0U;
    sulfur_status status = sulfur_data_uri_decode(uri, 64U * 1024U * 1024U,
                                                  media, &bytes, &len);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (strcmp(media, "image/svg+xml") == 0) {
        free(bytes);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    status = sulfur_image_decode_memory(bytes, len, max_dimension, max_pixels,
                                        image);
    free(bytes);
    return status;
}
