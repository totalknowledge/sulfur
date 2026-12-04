#include "mp4_internal.h"

#include <stdlib.h>
#include <string.h>

enum { BOX_HEADER = 8, FULL_BOX = 4, AUDIO_ENTRY = 28 };

typedef struct box_cursor {
    const unsigned char *data;
    size_t size;
    size_t offset;
} box_cursor;

static uint32_t read_u32(const unsigned char *bytes)
{
    return (uint32_t)bytes[0] << 24U | (uint32_t)bytes[1] << 16U | (uint32_t)bytes[2] << 8U | bytes[3];
}

static uint64_t read_u64(const unsigned char *bytes)
{
    return (uint64_t)read_u32(bytes) << 32U | read_u32(bytes + 4);
}

static bool next_box(box_cursor *cursor, char type[4], mp4_box *box)
{
    size_t remaining = cursor->size - cursor->offset;
    if (remaining < BOX_HEADER) {
        return false;
    }
    const unsigned char *header = cursor->data + cursor->offset;
    uint64_t length = read_u32(header);
    size_t header_size = BOX_HEADER;
    if (length == 1U) {
        if (remaining < 16U) {
            return false;
        }
        length = read_u64(header + 8);
        header_size = 16U;
    } else if (length == 0U) {
        length = remaining;
    }
    if (length < header_size || length > remaining) {
        return false;
    }
    memcpy(type, header + 4, 4);
    box->payload = header + header_size;
    box->size = (size_t)length - header_size;
    cursor->offset += (size_t)length;
    return true;
}

bool mp4_child(const unsigned char *data, size_t size, const char *type, mp4_box *box)
{
    box_cursor cursor = {.data = data, .size = size};
    char found[4];
    while (next_box(&cursor, found, box)) {
        if (memcmp(found, type, 4) == 0) {
            return true;
        }
    }
    return false;
}

static bool child_path(const unsigned char *data, size_t size, const char *const *path, size_t depth, mp4_box *box)
{
    mp4_box current = {.payload = data, .size = size};
    for (size_t level = 0U; level < depth; level++) {
        if (!mp4_child(current.payload, current.size, path[level], &current)) {
            return false;
        }
    }
    *box = current;
    return true;
}

bool mp4_recognize(const unsigned char *data, size_t size, const char *sample_entry)
{
    if (size < 12U || memcmp(data + 4, "ftyp", 4) != 0) {
        return false;
    }
    mp4_track track;
    if (mp4_find_track(data, size, sample_entry, &track) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    mp4_track_release(&track);
    return true;
}

size_t mp4_audio_entry_header(const unsigned char *entry, size_t size)
{
    if (size < AUDIO_ENTRY) {
        return 0U;
    }
    uint32_t version = (uint32_t)entry[8] << 8U | entry[9];
    size_t header = version == 1U ? AUDIO_ENTRY + 16U : version == 2U ? AUDIO_ENTRY + 36U : AUDIO_ENTRY;
    return header <= size ? header : 0U;
}

static bool time_fields(const mp4_box *box, uint32_t *timescale, uint64_t *duration)
{
    if (box->size < FULL_BOX + 20U) {
        return false;
    }
    bool wide = box->payload[0] == 1U;
    if (wide && box->size < FULL_BOX + 32U) {
        return false;
    }
    const unsigned char *fields = box->payload + FULL_BOX + (wide ? 16U : 8U);
    *timescale = read_u32(fields);
    *duration = wide ? read_u64(fields + 4) : read_u32(fields + 4);
    return *timescale != 0U;
}

static void read_edit(const unsigned char *trak, size_t trak_size, uint32_t movie_timescale, mp4_track *track)
{
    static const char *const path[] = {"edts", "elst"};
    mp4_box elst;
    if (movie_timescale == 0U || !child_path(trak, trak_size, path, 2U, &elst) || elst.size < FULL_BOX + 4U) {
        return;
    }
    bool wide = elst.payload[0] == 1U;
    size_t entry_size = wide ? 20U : 12U;
    uint32_t count = read_u32(elst.payload + FULL_BOX);
    for (uint32_t index = 0U; index < count; index++) {
        size_t at = FULL_BOX + 4U + (size_t)index * entry_size;
        if (at + entry_size > elst.size) {
            return;
        }
        const unsigned char *entry = elst.payload + at;
        uint64_t segment = wide ? read_u64(entry) : read_u32(entry);
        int64_t media_time = wide ? (int64_t)read_u64(entry + 8) : (int32_t)read_u32(entry + 4);
        if (media_time < 0) {
            continue;
        }
        track->media_start = (uint64_t)media_time;
        track->media_duration = segment * track->timescale / movie_timescale;
        track->edited = true;
        return;
    }
}

static sulfur_status build_samples(const mp4_box *stbl, mp4_track *track)
{
    mp4_box stsz;
    mp4_box stsc;
    mp4_box offsets;
    mp4_box stts;
    bool wide = false;
    if (!mp4_child(stbl->payload, stbl->size, "stsz", &stsz) || !mp4_child(stbl->payload, stbl->size, "stsc", &stsc) ||
        !mp4_child(stbl->payload, stbl->size, "stts", &stts)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!mp4_child(stbl->payload, stbl->size, "stco", &offsets)) {
        if (!mp4_child(stbl->payload, stbl->size, "co64", &offsets)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        wide = true;
    }
    if (stsz.size < FULL_BOX + 8U || stsc.size < FULL_BOX + 4U || offsets.size < FULL_BOX + 4U ||
        stts.size < FULL_BOX + 4U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t fixed = read_u32(stsz.payload + FULL_BOX);
    uint32_t count = read_u32(stsz.payload + FULL_BOX + 4U);
    uint32_t chunk_count = read_u32(offsets.payload + FULL_BOX);
    uint32_t run_count = read_u32(stsc.payload + FULL_BOX);
    uint32_t time_count = read_u32(stts.payload + FULL_BOX);
    if ((fixed == 0U && stsz.size < FULL_BOX + 8U + (size_t)count * 4U) ||
        offsets.size < FULL_BOX + 4U + (size_t)chunk_count * (wide ? 8U : 4U) ||
        stsc.size < FULL_BOX + 4U + (size_t)run_count * 12U || stts.size < FULL_BOX + 4U + (size_t)time_count * 8U ||
        count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    track->samples = calloc(count, sizeof(*track->samples));
    if (track->samples == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    track->sample_count = count;
    uint32_t sample = 0U;
    for (uint32_t run = 0U; run < run_count && sample < count; run++) {
        const unsigned char *entry = stsc.payload + FULL_BOX + 4U + (size_t)run * 12U;
        uint32_t first = read_u32(entry);
        uint32_t per_chunk = read_u32(entry + 4);
        uint32_t last = run + 1U < run_count ? read_u32(entry + 12) : chunk_count + 1U;
        if (first == 0U || last < first || last > chunk_count + 1U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (uint32_t chunk = first; chunk < last && sample < count; chunk++) {
            const unsigned char *at = offsets.payload + FULL_BOX + 4U + (size_t)(chunk - 1U) * (wide ? 8U : 4U);
            uint64_t offset = wide ? read_u64(at) : read_u32(at);
            for (uint32_t index = 0U; index < per_chunk && sample < count; index++, sample++) {
                uint32_t size = fixed != 0U ? fixed : read_u32(stsz.payload + FULL_BOX + 8U + (size_t)sample * 4U);
                track->samples[sample] = (mp4_sample){.offset = offset, .size = size};
                offset += size;
            }
        }
    }
    if (sample != count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sample = 0U;
    for (uint32_t run = 0U; run < time_count && sample < count; run++) {
        const unsigned char *entry = stts.payload + FULL_BOX + 4U + (size_t)run * 8U;
        uint32_t repeat = read_u32(entry);
        uint32_t delta = read_u32(entry + 4);
        for (uint32_t index = 0U; index < repeat && sample < count; index++) {
            track->samples[sample++].duration = delta;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool sound_track(const unsigned char *mdia, size_t size)
{
    mp4_box hdlr;
    return mp4_child(mdia, size, "hdlr", &hdlr) && hdlr.size >= FULL_BOX + 8U &&
           memcmp(hdlr.payload + FULL_BOX + 4U, "soun", 4) == 0;
}

sulfur_status mp4_find_track(const unsigned char *data, size_t size, const char *sample_entry, mp4_track *track)
{
    memset(track, 0, sizeof(*track));
    mp4_box moov;
    if (!mp4_child(data, size, "moov", &moov)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t movie_timescale = 0U;
    uint64_t movie_duration = 0U;
    mp4_box mvhd;
    if (mp4_child(moov.payload, moov.size, "mvhd", &mvhd)) {
        time_fields(&mvhd, &movie_timescale, &movie_duration);
    }
    box_cursor cursor = {.data = moov.payload, .size = moov.size};
    char type[4];
    mp4_box trak;
    while (next_box(&cursor, type, &trak)) {
        static const char *const stbl_path[] = {"mdia", "minf", "stbl"};
        mp4_box mdia;
        mp4_box mdhd;
        mp4_box stbl;
        mp4_box stsd;
        if (memcmp(type, "trak", 4) != 0 || !mp4_child(trak.payload, trak.size, "mdia", &mdia) ||
            !sound_track(mdia.payload, mdia.size) || !mp4_child(mdia.payload, mdia.size, "mdhd", &mdhd) ||
            !child_path(trak.payload, trak.size, stbl_path, 3U, &stbl) ||
            !mp4_child(stbl.payload, stbl.size, "stsd", &stsd) || stsd.size < FULL_BOX + 4U) {
            continue;
        }
        mp4_box entry;
        if (!mp4_child(stsd.payload + FULL_BOX + 4U, stsd.size - FULL_BOX - 4U, sample_entry, &entry)) {
            continue;
        }
        uint64_t duration = 0U;
        if (!time_fields(&mdhd, &track->timescale, &duration)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        track->entry = entry.payload;
        track->entry_size = entry.size;
        read_edit(trak.payload, trak.size, movie_timescale, track);
        sulfur_status status = build_samples(&stbl, track);
        if (status != SULFUR_STATUS_SUCCESS) {
            mp4_track_release(track);
            return status;
        }
        for (size_t index = 0U; index < track->sample_count; index++) {
            const mp4_sample *sample = &track->samples[index];
            if (sample->offset > size || sample->size > size - sample->offset) {
                mp4_track_release(track);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

void mp4_track_release(mp4_track *track)
{
    free(track->samples);
    memset(track, 0, sizeof(*track));
}
