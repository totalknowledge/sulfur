#include "format/image/image_internal.h"
#include "format/asset_io_internal.h"

#include <stdlib.h>
#include <string.h>

enum { JPEG_CHANNELS = 4, JPEG_TABLES = 4, JPEG_BLOCK = 64, JPEG_SIDE = 8 };

static const uint8_t jpeg_zigzag[JPEG_BLOCK] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

typedef struct jpeg_stream {
    const uint8_t *bytes;
    size_t size;
    size_t position;
    uint32_t bits;
    unsigned available;
} jpeg_stream;

typedef struct jpeg_huffman {
    uint16_t fast[256];
    int first[17];
    int last[17];
    unsigned indices[17];
    uint8_t values[256];
    bool defined;
} jpeg_huffman;

typedef struct jpeg_component {
    size_t width, height;
    size_t blocks_x, blocks_y, stride;
    double x_sampling, y_sampling;
    uint8_t quantizer;
    uint16_t quantization[JPEG_BLOCK];
    int8_t approximation[JPEG_BLOCK];
    int16_t *coefficients;
    uint8_t *samples;
} jpeg_component;

typedef struct jpeg_decoder {
    jpeg_stream stream;
    const asset_deadline *deadline;
    sulfur_image_jpeg_information info;
    jpeg_component components[JPEG_CHANNELS];
    jpeg_huffman huffman[2][JPEG_TABLES];
    uint16_t quantization[JPEG_TABLES][JPEG_BLOCK];
    bool wide_quantizer[JPEG_TABLES];
    bool icc_segments[256];
    unsigned icc_expected, icc_count;
    unsigned horizontal, vertical;
    unsigned restart_interval;
    bool cosited;
    size_t columns, rows, coefficient_bytes, sample_bytes;
} jpeg_decoder;

typedef struct jpeg_scan_component {
    jpeg_component *data;
    const jpeg_huffman *dc;
    const jpeg_huffman *ac;
    unsigned horizontal, vertical;
    int predictor;
} jpeg_scan_component;

typedef struct jpeg_scan {
    jpeg_scan_component components[JPEG_CHANNELS];
    unsigned count, start, end, high, low;
    unsigned eob;
    bool progressive;
} jpeg_scan;

static uint16_t jpeg_u16(const uint8_t *bytes, bool little)
{
    return little ? (uint16_t)(((unsigned)bytes[1] << 8U) | bytes[0]) :
        (uint16_t)(((unsigned)bytes[0] << 8U) | bytes[1]);
}

static uint32_t jpeg_u32(const uint8_t *bytes, bool little)
{
    return little ? ((uint32_t)jpeg_u16(bytes + 2U, true) << 16U) | jpeg_u16(bytes, true) :
        ((uint32_t)jpeg_u16(bytes, false) << 16U) | jpeg_u16(bytes + 2U, false);
}

static size_t jpeg_ceil_div(size_t value, size_t divisor)
{
    return value / divisor + (value % divisor != 0U);
}

static unsigned jpeg_marker(jpeg_stream *stream)
{
    if (stream->position == stream->size || stream->bytes[stream->position++] != 0xffU) {
        return 0U;
    }
    while (stream->position < stream->size) {
        const unsigned marker = stream->bytes[stream->position++];
        if (marker != 0xffU) {
            return marker;
        }
    }
    return 0U;
}

static bool jpeg_fill(jpeg_stream *stream, unsigned count)
{
    while (stream->available < count) {
        if (stream->position == stream->size) {
            return false;
        }
        const uint8_t byte = stream->bytes[stream->position];
        if (byte == 0xffU) {
            if (stream->size - stream->position < 2U || stream->bytes[stream->position + 1U] != 0U) {
                return false;
            }
            ++stream->position;
        }
        ++stream->position;
        stream->bits = (stream->bits << 8U) | byte;
        stream->available += 8U;
    }
    return true;
}

static bool jpeg_bits(jpeg_stream *stream, unsigned count, unsigned *value)
{
    if (!jpeg_fill(stream, count)) {
        return false;
    }
    stream->available -= count;
    *value = (stream->bits >> stream->available) & ((1U << count) - 1U);
    return true;
}

static bool jpeg_align(jpeg_stream *stream)
{
    const uint32_t mask = (1U << stream->available) - 1U;
    if (stream->available > 7U || (stream->bits & mask) != mask ||
        stream->position == stream->size || stream->bytes[stream->position] != 0xffU) {
        return false;
    }
    stream->bits = 0U;
    stream->available = 0U;
    return true;
}

static bool jpeg_huffman_symbol(jpeg_stream *stream, const jpeg_huffman *table, unsigned *symbol)
{
    if (jpeg_fill(stream, 8U)) {
        const uint16_t entry = table->fast[(stream->bits >> (stream->available - 8U)) & 255U];
        if (entry != 0U) {
            stream->available -= entry >> 8U;
            *symbol = entry & 255U;
            return true;
        }
    }
    int code = 0;
    for (unsigned length = 1U; length <= 16U; ++length) {
        unsigned bit;
        if (!jpeg_bits(stream, 1U, &bit)) {
            return false;
        }
        code = 2 * code + (int)bit;
        if (code >= table->first[length] && code <= table->last[length]) {
            *symbol = table->values[table->indices[length] + (unsigned)(code - table->first[length])];
            return true;
        }
    }
    return false;
}

static bool jpeg_huffman_tables(jpeg_decoder *decoder, const uint8_t *data, size_t size)
{
    if (size == 0U) {
        return false;
    }
    while (size != 0U) {
        if (size < 17U || (data[0] >> 4U) > 1U || (data[0] & 15U) >= JPEG_TABLES) {
            return false;
        }
        jpeg_huffman table = {0};
        int code = 0;
        unsigned symbols = 0U;
        for (unsigned length = 1U; length <= 16U; ++length) {
            const unsigned count = data[length];
            const int end = code + (int)count;
            if (end >= (1 << length) || count > 256U - symbols || count > size - 17U - symbols) {
                return false;
            }
            table.first[length] = code;
            table.last[length] = end - 1;
            table.indices[length] = symbols;
            if (length <= 8U) {
                const unsigned repeats = 1U << (8U - length);
                for (unsigned i = 0U; i < count; ++i) {
                    const uint16_t value = (uint16_t)((length << 8U) | data[17U + symbols + i]);
                    for (unsigned j = 0U; j < repeats; ++j) {
                        table.fast[((unsigned)code + i) * repeats + j] = value;
                    }
                }
            }
            symbols += count;
            code = end * 2;
        }
        if (symbols == 0U) {
            return false;
        }
        memcpy(table.values, data + 17U, symbols);
        table.defined = true;
        decoder->huffman[data[0] >> 4U][data[0] & 15U] = table;
        size -= 17U + symbols;
        data += 17U + symbols;
    }
    return true;
}

static bool jpeg_quantization_tables(jpeg_decoder *decoder, const uint8_t *data, size_t size)
{
    if (size == 0U) {
        return false;
    }
    while (size != 0U) {
        const unsigned precision = data[0] >> 4U, table = data[0] & 15U;
        const size_t step = (size_t)precision + 1U;
        if (precision > 1U || table >= JPEG_TABLES || size - 1U < JPEG_BLOCK * step) {
            return false;
        }
        for (size_t i = 0U; i < JPEG_BLOCK; ++i) {
            const uint16_t value = precision == 0U ? data[1U + i] : jpeg_u16(data + 1U + 2U * i, false);
            if (value == 0U) {
                return false;
            }
            decoder->quantization[table][jpeg_zigzag[i]] = value;
        }
        decoder->wide_quantizer[table] = precision != 0U;
        size -= 1U + JPEG_BLOCK * step;
        data += 1U + JPEG_BLOCK * step;
    }
    return true;
}

static int jpeg_component_index(const jpeg_decoder *decoder, unsigned id)
{
    for (unsigned i = 0U; i < decoder->info.component_count; ++i) {
        if (decoder->info.components[i].id == id) {
            return (int)i;
        }
    }
    return -1;
}

static sulfur_status jpeg_frame(jpeg_decoder *decoder, const uint8_t *data, size_t size,
    bool progressive, const sulfur_image_limits *limits)
{
    if (decoder->info.precision != 0U || size < 6U || size != 6U + (size_t)data[5] * 3U || data[5] == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t height = jpeg_u16(data + 1U, false), width = jpeg_u16(data + 3U, false);
    if (data[0] != 8U || height == 0U || (data[5] != 1U && data[5] != 3U && data[5] != 4U)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = check_image_limits(width, height, limits);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    decoder->info.precision = data[0];
    decoder->info.progressive = progressive;
    decoder->info.source_width = width;
    decoder->info.source_height = height;
    for (unsigned i = 0U; i < data[5]; ++i) {
        const uint8_t *record = data + 6U + 3U * i;
        const unsigned horizontal = record[1] >> 4U, vertical = record[1] & 15U;
        if (horizontal == 0U || horizontal > 4U || vertical == 0U || vertical > 4U ||
            record[2] >= JPEG_TABLES || jpeg_component_index(decoder, record[0]) >= 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        decoder->info.components[i] = (sulfur_image_jpeg_component){record[0], (uint8_t)horizontal, (uint8_t)vertical};
        ++decoder->info.component_count;
        if (horizontal > decoder->horizontal) {
            decoder->horizontal = horizontal;
        }
        if (vertical > decoder->vertical) {
            decoder->vertical = vertical;
        }
        decoder->components[i].quantizer = record[2];
        for (size_t k = 0U; k < JPEG_BLOCK; ++k) {
            decoder->components[i].approximation[k] = -1;
        }
    }
    decoder->columns = jpeg_ceil_div(width, JPEG_SIDE * decoder->horizontal);
    decoder->rows = jpeg_ceil_div(height, JPEG_SIDE * decoder->vertical);
    const size_t block_bytes = JPEG_BLOCK * sizeof(int16_t);
    for (unsigned i = 0U; i < decoder->info.component_count; ++i) {
        const sulfur_image_jpeg_component factors = decoder->info.components[i];
        jpeg_component *component = &decoder->components[i];
        component->width = jpeg_ceil_div((size_t)width * factors.horizontal_sampling, decoder->horizontal);
        component->height = jpeg_ceil_div((size_t)height * factors.vertical_sampling, decoder->vertical);
        component->x_sampling = (double)factors.horizontal_sampling / decoder->horizontal;
        component->y_sampling = (double)factors.vertical_sampling / decoder->vertical;
        component->blocks_x = jpeg_ceil_div(component->width, JPEG_SIDE);
        component->blocks_y = jpeg_ceil_div(component->height, JPEG_SIDE);
        component->stride = decoder->info.component_count == 1U ? component->blocks_x :
            decoder->columns * factors.horizontal_sampling;
        const size_t rows = decoder->info.component_count == 1U ? component->blocks_y :
            decoder->rows * factors.vertical_sampling;
        if (rows > (limits->max_jpeg_coefficient_bytes - decoder->coefficient_bytes) / block_bytes / component->stride ||
            rows > (limits->max_temporary_bytes - decoder->coefficient_bytes) / block_bytes / component->stride ||
            component->height > (limits->max_temporary_bytes - decoder->sample_bytes) / component->width) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        decoder->coefficient_bytes += component->stride * rows * block_bytes;
        decoder->sample_bytes += component->width * component->height;
    }
    if (decoder->sample_bytes > limits->max_temporary_bytes - decoder->coefficient_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool jpeg_extend(jpeg_stream *stream, unsigned count, int *value)
{
    unsigned bits;
    if (!jpeg_bits(stream, count, &bits)) {
        return false;
    }
    *value = (int)bits;
    if (count != 0U && bits < (1U << (count - 1U))) {
        *value += 1 - (1 << count);
    }
    return true;
}

static bool jpeg_dc(jpeg_stream *stream, jpeg_scan_component *component, int16_t *block, unsigned shift)
{
    unsigned symbol;
    int difference;
    if (!jpeg_huffman_symbol(stream, component->dc, &symbol) || symbol > 11U || !jpeg_extend(stream, symbol, &difference)) {
        return false;
    }
    const int predictor = component->predictor + difference;
    const int coefficient = predictor * (1 << shift);
    if (coefficient < -1024 || coefficient > 1023) {
        return false;
    }
    component->predictor = predictor;
    block[0] = (int16_t)coefficient;
    return true;
}

static bool jpeg_eob(jpeg_stream *stream, unsigned prefix, unsigned *remaining)
{
    unsigned suffix;
    if (!jpeg_bits(stream, prefix, &suffix)) {
        return false;
    }
    *remaining = (1U << prefix) + suffix;
    return true;
}

static bool jpeg_ac_first(jpeg_stream *stream, jpeg_scan *scan, const jpeg_huffman *table, int16_t *block)
{
    if (scan->eob != 0U) {
        --scan->eob;
        return true;
    }
    unsigned k = scan->start == 0U ? 1U : scan->start;
    while (k <= scan->end) {
        unsigned symbol;
        if (!jpeg_huffman_symbol(stream, table, &symbol)) {
            return false;
        }
        const unsigned zeros = symbol >> 4U, length = symbol & 15U;
        if (length != 0U) {
            int value;
            if (length > 10U || zeros > scan->end - k || !jpeg_extend(stream, length, &value)) {
                return false;
            }
            k += zeros;
            const int coefficient = value * (1 << scan->low);
            if (coefficient < -1023 || coefficient > 1023) {
                return false;
            }
            block[jpeg_zigzag[k++]] = (int16_t)coefficient;
        } else if (zeros == 15U) {
            if (scan->end + 1U - k < 16U) {
                return false;
            }
            k += 16U;
        } else {
            if (!scan->progressive) {
                return zeros == 0U;
            }
            if (!jpeg_eob(stream, zeros, &scan->eob)) {
                return false;
            }
            --scan->eob;
            return true;
        }
    }
    return true;
}

static bool jpeg_refine(jpeg_stream *stream, int16_t *coefficient, int bit)
{
    unsigned correction;
    if (!jpeg_bits(stream, 1U, &correction)) {
        return false;
    }
    const int magnitude = abs((int)*coefficient);
    if (correction != 0U && (magnitude & bit) == 0) {
        if (magnitude + bit > 1023) {
            return false;
        }
        *coefficient = (int16_t)(*coefficient + (*coefficient < 0 ? -bit : bit));
    }
    return true;
}

static bool jpeg_ac_refine(jpeg_stream *stream, jpeg_scan *scan, const jpeg_huffman *table, int16_t *block)
{
    unsigned k = scan->start;
    const int bit = 1 << scan->low;
    if (scan->eob == 0U) {
        while (k <= scan->end) {
            unsigned symbol;
            if (!jpeg_huffman_symbol(stream, table, &symbol)) {
                return false;
            }
            unsigned zeros = symbol >> 4U;
            const unsigned length = symbol & 15U;
            int value = 0;
            if (length != 0U) {
                if (length != 1U || !jpeg_extend(stream, 1U, &value) || bit > 1023) {
                    return false;
                }
                value *= bit;
            } else if (zeros != 15U) {
                if (!jpeg_eob(stream, zeros, &scan->eob)) {
                    return false;
                }
                break;
            } else {
                zeros = 16U;
            }
            while (k <= scan->end) {
                int16_t *coefficient = &block[jpeg_zigzag[k]];
                if (*coefficient != 0) {
                    if (!jpeg_refine(stream, coefficient, bit)) {
                        return false;
                    }
                } else if (zeros == 0U) {
                    break;
                } else {
                    --zeros;
                }
                ++k;
                if (value == 0 && zeros == 0U) {
                    break;
                }
            }
            if (zeros != 0U || (value != 0 && k > scan->end)) {
                return false;
            }
            if (value != 0) {
                block[jpeg_zigzag[k++]] = (int16_t)value;
            }
        }
    }
    if (scan->eob != 0U) {
        for (; k <= scan->end; ++k) {
            int16_t *coefficient = &block[jpeg_zigzag[k]];
            if (*coefficient != 0 && !jpeg_refine(stream, coefficient, bit)) {
                return false;
            }
        }
        --scan->eob;
    }
    return true;
}

static bool jpeg_decode_block(jpeg_stream *stream, jpeg_scan *scan,
    jpeg_scan_component *component, int16_t *block)
{
    if (!scan->progressive) {
        return jpeg_dc(stream, component, block, 0U) && jpeg_ac_first(stream, scan, component->ac, block);
    }
    if (scan->start != 0U) {
        return scan->high == 0U ? jpeg_ac_first(stream, scan, component->ac, block) :
            jpeg_ac_refine(stream, scan, component->ac, block);
    }
    if (scan->high == 0U) {
        return jpeg_dc(stream, component, block, scan->low);
    }
    unsigned bit;
    if (!jpeg_bits(stream, 1U, &bit)) {
        return false;
    }
    const int coefficient = block[0] | (int)(bit << scan->low);
    if (coefficient < -1024 || coefficient > 1023) {
        return false;
    }
    block[0] = (int16_t)coefficient;
    return true;
}

static sulfur_status jpeg_read_scan(jpeg_decoder *decoder, const uint8_t *data, size_t size,
    const sulfur_image_limits *limits, int16_t **storage)
{
    if (decoder->info.precision == 0U || size < 6U || data[0] == 0U ||
        data[0] > decoder->info.component_count || size != 4U + 2U * data[0]) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (decoder->info.scans == limits->max_jpeg_scans) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    jpeg_scan scan = {.count = data[0], .start = data[size - 3U], .end = data[size - 2U],
        .high = data[size - 1U] >> 4U, .low = data[size - 1U] & 15U, .progressive = decoder->info.progressive};
    if (!scan.progressive) {
        if (scan.start != 0U || scan.end != 63U || scan.high != 0U || scan.low != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } else if (scan.end >= JPEG_BLOCK || scan.start > scan.end ||
        (scan.start == 0U ? scan.end != 0U : scan.count != 1U) ||
        scan.low > 13U || (scan.high != 0U && scan.high != scan.low + 1U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool interleaved = scan.count > 1U;
    unsigned blocks_per_unit = 0U;
    int previous = -1;
    for (unsigned i = 0U; i < scan.count; ++i) {
        const int index = jpeg_component_index(decoder, data[1U + 2U * i]);
        const unsigned dc_index = data[2U + 2U * i] >> 4U, ac_index = data[2U + 2U * i] & 15U;
        if (index <= previous || dc_index >= JPEG_TABLES || ac_index >= JPEG_TABLES ||
            (!scan.progressive && (dc_index > 1U || ac_index > 1U))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        previous = index;
        jpeg_component *component = &decoder->components[index];
        const unsigned table = component->quantizer;
        if (decoder->quantization[table][0] == 0U || decoder->wide_quantizer[table]) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (component->quantization[0] == 0U) {
            memcpy(component->quantization, decoder->quantization[table], sizeof(component->quantization));
        } else if (memcmp(component->quantization, decoder->quantization[table], sizeof(component->quantization)) != 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (scan.start != 0U && component->approximation[0] < 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const int expected = scan.high == 0U ? -1 : (int)scan.high;
        for (unsigned k = scan.start; k <= scan.end; ++k) {
            if (component->approximation[k] != expected) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            component->approximation[k] = (int8_t)scan.low;
        }
        const sulfur_image_jpeg_component factors = decoder->info.components[index];
        const jpeg_scan_component selected = {
            .data = component,
            .dc = &decoder->huffman[0][dc_index],
            .ac = &decoder->huffman[1][ac_index],
            .horizontal = interleaved ? factors.horizontal_sampling : 1U,
            .vertical = interleaved ? factors.vertical_sampling : 1U,
        };
        if ((scan.start == 0U && scan.high == 0U && !selected.dc->defined) ||
            (scan.end != 0U && !selected.ac->defined)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        scan.components[i] = selected;
        blocks_per_unit += selected.horizontal * selected.vertical;
    }
    if (blocks_per_unit > 10U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (*storage == NULL) {
        *storage = calloc(decoder->coefficient_bytes / sizeof(int16_t), sizeof(int16_t));
        if (*storage == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        int16_t *next = *storage;
        for (unsigned i = 0U; i < decoder->info.component_count; ++i) {
            jpeg_component *component = &decoder->components[i];
            component->coefficients = next;
            const size_t rows = decoder->info.component_count == 1U ? component->blocks_y :
                decoder->rows * decoder->info.components[i].vertical_sampling;
            next += component->stride * rows * JPEG_BLOCK;
        }
    }
    const size_t columns = interleaved ? decoder->columns : scan.components[0].data->blocks_x;
    const size_t rows = interleaved ? decoder->rows : scan.components[0].data->blocks_y;
    jpeg_stream *stream = &decoder->stream;
    unsigned until_restart = decoder->restart_interval;
    unsigned next_restart = 0U;
    for (size_t y = 0U; y < rows; ++y) {
        const sulfur_status interrupted = asset_deadline_status(decoder->deadline);
        if (interrupted != SULFUR_STATUS_SUCCESS) return interrupted;
        for (size_t x = 0U; x < columns; ++x) {
            for (unsigned i = 0U; i < scan.count; ++i) {
                jpeg_scan_component *selected = &scan.components[i];
                jpeg_component *component = selected->data;
                for (unsigned block_y = 0U; block_y < selected->vertical; ++block_y) {
                    const size_t row = (y * selected->vertical + block_y) * component->stride;
                    for (unsigned block_x = 0U; block_x < selected->horizontal; ++block_x) {
                        int16_t *block = component->coefficients + (row + x * selected->horizontal + block_x) * JPEG_BLOCK;
                        if (!jpeg_decode_block(stream, &scan, selected, block)) {
                            return SULFUR_STATUS_INVALID_ARGUMENT;
                        }
                    }
                }
            }
            if (decoder->restart_interval != 0U && --until_restart == 0U && (y + 1U < rows || x + 1U < columns)) {
                if (scan.eob != 0U || !jpeg_align(stream) || jpeg_marker(stream) != 0xd0U + next_restart) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                next_restart = (next_restart + 1U) % 8U;
                until_restart = decoder->restart_interval;
                for (unsigned i = 0U; i < scan.count; ++i) {
                    scan.components[i].predictor = 0;
                }
            }
        }
    }
    if (scan.eob != 0U || !jpeg_align(stream)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ++decoder->info.scans;
    return SULFUR_STATUS_SUCCESS;
}

static bool jpeg_exif(jpeg_decoder *decoder, const uint8_t *data, size_t size)
{
    if (decoder->info.exif || size < 8U) {
        return false;
    }
    const bool little = data[0] == 'I' && data[1] == 'I';
    if ((!little && (data[0] != 'M' || data[1] != 'M')) || jpeg_u16(data + 2U, little) != 42U) {
        return false;
    }
    const size_t offset = jpeg_u32(data + 4U, little);
    if (offset < 8U || offset > size || size - offset < 6U) {
        return false;
    }
    const unsigned entries = jpeg_u16(data + offset, little);
    if (entries > (size - offset - 6U) / 12U) {
        return false;
    }
    unsigned density_unit = SULFUR_IMAGE_JPEG_DENSITY_INCH;
    double density[2] = {0};
    bool seen_orientation = false, seen_siting = false, seen_density_unit = false;
    const uint8_t *entry = data + offset + 2U;
    for (unsigned i = 0U; i < entries; ++i, entry += 12U) {
        const unsigned tag = jpeg_u16(entry, little);
        if (tag == 0x0112U || tag == 0x0128U || tag == 0x0213U) {
            if (jpeg_u16(entry + 2U, little) != 3U || jpeg_u32(entry + 4U, little) != 1U) {
                return false;
            }
            const uint16_t value = jpeg_u16(entry + 8U, little);
            if (tag == 0x0112U) {
                if (seen_orientation || value < 1U || value > 8U) {
                    return false;
                }
                seen_orientation = true;
                decoder->info.orientation = (uint8_t)value;
            } else if (tag == 0x0213U) {
                if (seen_siting || (value != 1U && value != 2U)) {
                    return false;
                }
                seen_siting = true;
                decoder->cosited = value == 2U;
            } else {
                if (seen_density_unit || value < 1U || value > 3U) {
                    return false;
                }
                seen_density_unit = true;
                density_unit = value - 1U;
            }
        } else if (tag == 0x011aU || tag == 0x011bU) {
            const size_t value = jpeg_u32(entry + 8U, little);
            const unsigned axis = tag - 0x011aU;
            if (density[axis] != 0.0 || jpeg_u16(entry + 2U, little) != 5U ||
                jpeg_u32(entry + 4U, little) != 1U || value < 8U || value > size || size - value < 8U) {
                return false;
            }
            const uint32_t numerator = jpeg_u32(data + value, little), denominator = jpeg_u32(data + value + 4U, little);
            if (numerator == 0U || denominator == 0U) {
                return false;
            }
            density[axis] = (double)numerator / denominator;
        }
    }
    if (density[0] > 0.0 && density[1] > 0.0 &&
        (!decoder->info.jfif || decoder->info.density_unit == SULFUR_IMAGE_JPEG_DENSITY_ASPECT)) {
        decoder->info.density_unit = (sulfur_image_jpeg_density_unit)density_unit;
        decoder->info.horizontal_density = density[0];
        decoder->info.vertical_density = density[1];
    }
    decoder->info.exif = true;
    return true;
}

static bool jpeg_metadata(jpeg_decoder *decoder, unsigned marker, const uint8_t *data, size_t size)
{
    if (marker == 0xe0U && size >= 5U && memcmp(data, "JFIF\0", 5U) == 0) {
        if (decoder->info.jfif || size < 14U || data[7] > 2U ||
            size != 14U + 3U * data[12] * data[13]) {
            return false;
        }
        const unsigned x = jpeg_u16(data + 8U, false), y = jpeg_u16(data + 10U, false);
        if (x == 0U || y == 0U) {
            return false;
        }
        decoder->info.jfif = true;
        if (data[7] != 0U || decoder->info.density_unit == SULFUR_IMAGE_JPEG_DENSITY_ASPECT) {
            decoder->info.density_unit = (sulfur_image_jpeg_density_unit)data[7];
            decoder->info.horizontal_density = x;
            decoder->info.vertical_density = y;
        }
    } else if (marker == 0xe1U && size >= 6U && memcmp(data, "Exif\0\0", 6U) == 0) {
        return jpeg_exif(decoder, data + 6U, size - 6U);
    } else if (marker == 0xe2U && size >= 12U && memcmp(data, "ICC_PROFILE\0", 12U) == 0) {
        if (size <= 14U || data[12] == 0U || data[12] > data[13] ||
            (decoder->icc_expected != 0U && decoder->icc_expected != data[13]) || decoder->icc_segments[data[12]]) {
            return false;
        }
        decoder->icc_expected = data[13];
        decoder->icc_segments[data[12]] = true;
        ++decoder->icc_count;
    } else if (marker == 0xeeU && size >= 5U && memcmp(data, "Adobe", 5U) == 0) {
        if (decoder->info.adobe || size < 12U) {
            return false;
        }
        decoder->info.adobe = true;
        decoder->info.adobe_transform = data[11];
    }
    return true;
}

static bool jpeg_channel_order(const jpeg_decoder *decoder, const uint8_t *ids, unsigned order[JPEG_CHANNELS])
{
    unsigned found[JPEG_CHANNELS];
    for (unsigned i = 0U; i < decoder->info.component_count; ++i) {
        const int index = jpeg_component_index(decoder, ids[i]);
        if (index < 0) {
            return false;
        }
        found[i] = (unsigned)index;
    }
    memcpy(order, found, decoder->info.component_count * sizeof(*order));
    return true;
}

static sulfur_status jpeg_color(jpeg_decoder *decoder, unsigned order[JPEG_CHANNELS])
{
    const unsigned count = decoder->info.component_count;
    const unsigned transform = decoder->info.adobe_transform;
    const bool adobe = decoder->info.adobe;
    if (count == 1U && (!adobe || transform == 0U)) {
        decoder->info.color = SULFUR_IMAGE_JPEG_GRAYSCALE;
    } else if (count == 3U && (!adobe || transform <= 1U)) {
        const bool rgb = jpeg_channel_order(decoder, (const uint8_t[]){'R', 'G', 'B'}, order);
        if (adobe ? transform == 0U : !decoder->info.jfif && rgb) {
            decoder->info.color = SULFUR_IMAGE_JPEG_RGB;
        } else {
            decoder->info.color = SULFUR_IMAGE_JPEG_YCBCR;
            memcpy(order, (const unsigned[]){0U, 1U, 2U}, 3U * sizeof(*order));
            (void)jpeg_channel_order(decoder, (const uint8_t[]){1U, 2U, 3U}, order);
        }
    } else if (count == 4U) {
        if (adobe && transform == 2U) {
            decoder->info.color = SULFUR_IMAGE_JPEG_YCCK;
            (void)jpeg_channel_order(decoder, (const uint8_t[]){1U, 2U, 3U, 4U}, order);
        } else {
            const bool cmyk = jpeg_channel_order(decoder, (const uint8_t[]){'C', 'M', 'Y', 'K'}, order);
            if (adobe ? transform != 0U : !cmyk) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            decoder->info.color = SULFUR_IMAGE_JPEG_CMYK;
        }
    } else {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return SULFUR_STATUS_SUCCESS;
}

static const double jpeg_idct_basis[JPEG_SIDE][JPEG_SIDE] = {
    {0.353553390593, 0.490392640202, 0.461939766256, 0.415734806151, 0.353553390593, 0.277785116510, 0.191341716183, 0.097545161008},
    {0.353553390593, 0.415734806151, 0.191341716183, -0.097545161008, -0.353553390593, -0.490392640202, -0.461939766256, -0.277785116510},
    {0.353553390593, 0.277785116510, -0.191341716183, -0.490392640202, -0.353553390593, 0.097545161008, 0.461939766256, 0.415734806151},
    {0.353553390593, 0.097545161008, -0.461939766256, -0.277785116510, 0.353553390593, 0.415734806151, -0.191341716183, -0.490392640202},
    {0.353553390593, -0.097545161008, -0.461939766256, 0.277785116510, 0.353553390593, -0.415734806151, -0.191341716183, 0.490392640202},
    {0.353553390593, -0.277785116510, -0.191341716183, 0.490392640202, -0.353553390593, -0.097545161008, 0.461939766256, -0.415734806151},
    {0.353553390593, -0.415734806151, 0.191341716183, 0.097545161008, -0.353553390593, 0.490392640202, -0.461939766256, 0.277785116510},
    {0.353553390593, -0.490392640202, 0.461939766256, -0.415734806151, 0.353553390593, -0.277785116510, 0.191341716183, -0.097545161008},
};

static uint8_t jpeg_sample_byte(double value)
{
    return value <= 0.0 ? 0U : value >= 255.0 ? 255U : (uint8_t)(value + .5);
}

static void jpeg_reconstruct_block(const int16_t *block, const uint16_t *quantization,
    uint8_t *samples, size_t stride, size_t width, size_t height)
{
    bool only_dc = true;
    for (size_t i = 1U; i < JPEG_BLOCK; ++i) {
        if (block[i] != 0) {
            only_dc = false;
            break;
        }
    }
    if (only_dc) {
        const uint8_t value = jpeg_sample_byte(128.0 + (double)block[0] * quantization[0] / 8.0);
        for (size_t y = 0U; y < height; ++y) {
            memset(samples + y * stride, value, width);
        }
        return;
    }
    double horizontal[JPEG_SIDE][JPEG_SIDE] = {{0}};
    for (size_t row = 0U; row < JPEG_SIDE; ++row) {
        for (size_t k = 0U; k < JPEG_SIDE; ++k) {
            const size_t index = row * JPEG_SIDE + k;
            if (block[index] != 0) {
                const double value = (double)block[index] * quantization[index];
                for (size_t x = 0U; x < width; ++x) {
                    horizontal[row][x] += value * jpeg_idct_basis[x][k];
                }
            }
        }
    }
    for (size_t y = 0U; y < height; ++y) {
        for (size_t x = 0U; x < width; ++x) {
            double value = 128.0;
            for (size_t k = 0U; k < JPEG_SIDE; ++k) {
                value += horizontal[k][x] * jpeg_idct_basis[y][k];
            }
            samples[y * stride + x] = jpeg_sample_byte(value);
        }
    }
}

static double jpeg_sample(const jpeg_decoder *decoder, unsigned channel, size_t x, size_t y)
{
    const jpeg_component *component = &decoder->components[channel];
    if (component->x_sampling == 1.0 && component->y_sampling == 1.0) {
        return component->samples[y * component->width + x];
    }
    const double center = decoder->cosited ? 0.0 : .5;
    double sx = ((double)x + center) * component->x_sampling - center;
    double sy = ((double)y + center) * component->y_sampling - center;
    sx = sx < 0.0 ? 0.0 : sx;
    sy = sy < 0.0 ? 0.0 : sy;
    const size_t left = (size_t)sx < component->width ? (size_t)sx : component->width - 1U;
    const size_t top = (size_t)sy < component->height ? (size_t)sy : component->height - 1U;
    const size_t right = left + 1U < component->width ? left + 1U : left;
    const size_t bottom = top + 1U < component->height ? top + 1U : top;
    const double u = sx - (double)left, v = sy - (double)top;
    const uint8_t *upper = component->samples + top * component->width;
    const uint8_t *lower = component->samples + bottom * component->width;
    const double a = upper[left] + u * ((double)upper[right] - upper[left]);
    const double b = lower[left] + u * ((double)lower[right] - lower[left]);
    return a + v * (b - a);
}

static size_t jpeg_pixel_offset(const sulfur_image_jpeg_information *info, size_t x, size_t y)
{
    const size_t width = info->source_width, height = info->source_height;
    switch (info->orientation) {
    case 2: return y * width + (width - 1U - x);
    case 3: return (height - 1U - y) * width + (width - 1U - x);
    case 4: return (height - 1U - y) * width + x;
    case 5: return x * height + y;
    case 6: return x * height + (height - 1U - y);
    case 7: return (width - 1U - x) * height + (height - 1U - y);
    case 8: return (width - 1U - x) * height + y;
    default: return y * width + x;
    }
}

static void jpeg_color_pixel(const jpeg_decoder *decoder, const unsigned order[JPEG_CHANNELS],
    size_t x, size_t y, uint8_t *pixel)
{
    const sulfur_image_jpeg_color color = decoder->info.color;
    const double first = jpeg_sample(decoder, order[0], x, y);
    double channels[3] = {first, first, first};
    if (color != SULFUR_IMAGE_JPEG_GRAYSCALE) {
        channels[1] = jpeg_sample(decoder, order[1], x, y);
        channels[2] = jpeg_sample(decoder, order[2], x, y);
    }
    if (color == SULFUR_IMAGE_JPEG_YCBCR || color == SULFUR_IMAGE_JPEG_YCCK) {
        const double cb = channels[1] - 128.0, cr = channels[2] - 128.0;
        channels[0] = first + 1.402 * cr;
        channels[1] = first - .344136 * cb - .714136 * cr;
        channels[2] = first + 1.772 * cb;
    }
    if (color == SULFUR_IMAGE_JPEG_CMYK || color == SULFUR_IMAGE_JPEG_YCCK) {
        const double black = jpeg_sample(decoder, order[3], x, y);
        const double light = (decoder->info.adobe ? black : 255.0 - black) / 255.0;
        for (unsigned channel = 0U; channel < 3U; ++channel) {
            const uint8_t value = jpeg_sample_byte(channels[channel]);
            channels[channel] = (color == SULFUR_IMAGE_JPEG_YCCK || !decoder->info.adobe ? 255U - value : value) * light;
        }
    }
    for (unsigned channel = 0U; channel < 3U; ++channel) {
        pixel[channel] = jpeg_sample_byte(channels[channel]);
    }
    pixel[3] = 255U;
}

static sulfur_status jpeg_reconstruct(jpeg_decoder *decoder, const unsigned order[JPEG_CHANNELS],
    sulfur_image **image)
{
    uint8_t *storage = malloc(decoder->sample_bytes);
    if (storage == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint8_t *next = storage;
    for (unsigned i = 0U; i < decoder->info.component_count; ++i) {
        jpeg_component *component = &decoder->components[i];
        component->samples = next;
        next += component->width * component->height;
        for (size_t y = 0U; y < component->blocks_y; ++y) {
            const sulfur_status interrupted = asset_deadline_status(decoder->deadline);
            if (interrupted != SULFUR_STATUS_SUCCESS) {
                free(storage);
                return interrupted;
            }
            const size_t sy = y * JPEG_SIDE;
            const size_t height = component->height - sy < JPEG_SIDE ? component->height - sy : JPEG_SIDE;
            for (size_t x = 0U; x < component->blocks_x; ++x) {
                const size_t sx = x * JPEG_SIDE;
                const size_t width = component->width - sx < JPEG_SIDE ? component->width - sx : JPEG_SIDE;
                const int16_t *block = component->coefficients + (y * component->stride + x) * JPEG_BLOCK;
                jpeg_reconstruct_block(block, component->quantization, component->samples + sy * component->width + sx,
                    component->width, width, height);
            }
        }
    }
    const uint32_t width = decoder->info.source_width, height = decoder->info.source_height;
    const bool transpose = decoder->info.orientation >= 5U;
    const sulfur_status status = sulfur_image_internal_create(transpose ? height : width, transpose ? width : height, image);
    if (status == SULFUR_STATUS_SUCCESS) {
        (*image)->jpeg = decoder->info;
        for (size_t y = 0U; y < height; ++y) {
            const sulfur_status interrupted = asset_deadline_status(decoder->deadline);
            if (interrupted != SULFUR_STATUS_SUCCESS) {
                free(storage);
                sulfur_image_destroy(*image);
                *image = NULL;
                return interrupted;
            }
            for (size_t x = 0U; x < width; ++x) {
                uint8_t *pixel = (*image)->pixels + 4U * jpeg_pixel_offset(&decoder->info, x, y);
                jpeg_color_pixel(decoder, order, x, y, pixel);
            }
        }
    }
    free(storage);
    return status;
}

sulfur_status sulfur_image_decode_jpeg(const uint8_t *bytes, size_t size, const sulfur_image_limits *limits,
    const asset_deadline *deadline, bool ignore_color_metadata, sulfur_image **image)
{
    jpeg_decoder decoder = {.stream = {.bytes = bytes, .size = size, .position = 2U},
        .info = {.orientation = 1U}, .deadline = deadline};
    jpeg_stream *stream = &decoder.stream;
    int16_t *coefficients = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    bool ended = false;
    while (!ended && status == SULFUR_STATUS_SUCCESS) {
        status = asset_deadline_status(deadline);
        if (status != SULFUR_STATUS_SUCCESS) break;
        const unsigned marker = jpeg_marker(stream);
        if (marker == 0xd9U) {
            ended = true;
            break;
        }
        if (marker < 0xc0U || (marker >= 0xd0U && marker <= 0xd8U) || stream->size - stream->position < 2U) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        const size_t length = jpeg_u16(bytes + stream->position, false);
        if (length < 2U || length > size - stream->position) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        const uint8_t *payload = bytes + stream->position + 2U;
        const size_t payload_size = length - 2U;
        stream->position += length;
        switch (marker) {
        case 0xc0U:
        case 0xc2U:
            status = jpeg_frame(&decoder, payload, payload_size, marker == 0xc2U, limits);
            break;
        case 0xc4U:
            status = jpeg_huffman_tables(&decoder, payload, payload_size) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        case 0xdaU:
            status = jpeg_read_scan(&decoder, payload, payload_size, limits, &coefficients);
            break;
        case 0xdbU:
            status = jpeg_quantization_tables(&decoder, payload, payload_size) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        case 0xddU:
            if (payload_size != 2U) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
            } else {
                decoder.restart_interval = jpeg_u16(payload, false);
            }
            break;
        case 0xfeU:
            break;
        default:
            if (ignore_color_metadata && marker == 0xe2U) {
                break;
            }
            if (marker >= 0xe0U && marker <= 0xefU) {
                status = jpeg_metadata(&decoder, marker, payload, payload_size) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
            } else {
                status = SULFUR_STATUS_UNSUPPORTED;
            }
            break;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && (!ended || decoder.info.scans == 0U || decoder.icc_count != decoder.icc_expected)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (unsigned i = 0U; i < decoder.info.component_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (decoder.components[i].approximation[0] < 0) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && decoder.icc_count != 0U) {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    unsigned order[JPEG_CHANNELS] = {0U, 1U, 2U, 3U};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = jpeg_color(&decoder, order);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = jpeg_reconstruct(&decoder, order, image);
    }
    free(coefficients);
    return status;
}

