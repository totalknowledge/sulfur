#include <sulfur/format/webm.h>

#include "common/webmids.h"
#include "mkvmuxer/mkvmuxer.h"
#include "mkvparser/mkvparser.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <new>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#define fseeko _fseeki64
#define ftello _ftelli64
#define O_CLOEXEC (_O_NOINHERIT | _O_BINARY)
#define O_NONBLOCK 0
#define S_ISREG(mode) (((mode) & _S_IFMT) == _S_IFREG)
#define stat _stat64
#define fstat _fstat64
#else
#include <unistd.h>
#endif
#include <vector>

namespace {

constexpr uint64_t timestamp_scale = 10000;

struct input final : mkvparser::IMkvReader {
    FILE *file = nullptr;
    const unsigned char *data = nullptr;
    sulfur_asset_resource resource{};
    long long size = 0, accessible = 0;
    bool failure = false;

    ~input() override
    {
        if (file) {
            fclose(file);
        }
        sulfur_asset_resource_release(&resource);
    }

    int Read(long long position, long count, unsigned char *buffer) override
    {
        if (position < 0 || count < 0 || position > accessible || count > accessible - position) {
            return mkvparser::E_BUFFER_NOT_FULL;
        }
        if (count == 0) {
            return 0;
        }
        if (data) {
            memcpy(buffer, data + position, count);
            return 0;
        }
        if (fseeko(file, position, SEEK_SET) || fread(buffer, 1, count, file) != static_cast<size_t>(count)) {
            failure = true;
            return -1;
        }
        return 0;
    }

    int Length(long long *total, long long *available) override
    {
        *total = size;
        *available = accessible;
        return 0;
    }
};

struct output final : mkvmuxer::IMkvWriter {
    FILE *file = nullptr;
    uint64_t limit = 0;
    mutable bool failure = false;

    ~output() override
    {
        if (file) {
            fclose(file);
        }
    }

    mkvmuxer::int32 Write(const void *data, mkvmuxer::uint32 count) override
    {
        const auto offset = Position();
        if (offset < 0 || static_cast<uint64_t>(offset) > limit ||
            count > limit - static_cast<uint64_t>(offset) || fwrite(data, 1, count, file) != count) {
            failure = true;
            return -1;
        }
        return 0;
    }

    mkvmuxer::int64 Position() const override
    {
        const int64_t position = failure ? -1 : ftello(file);
        failure = position < 0;
        return position;
    }

    mkvmuxer::int32 Position(mkvmuxer::int64 position) override
    {
        if (failure || position < 0 || static_cast<uint64_t>(position) > limit || fseeko(file, position, SEEK_SET)) {
            failure = true;
            return -1;
        }
        return 0;
    }

    bool Seekable() const override { return true; }
    void ElementStartNotify(mkvmuxer::uint64, mkvmuxer::int64) override {}
};

struct cursor {
    const mkvparser::Cluster *cluster = nullptr;
    const mkvparser::BlockEntry *block = nullptr;
    int lace = 0;
    bool eof = false;
};

struct seek_point {
    uint64_t track, timestamp;
    cursor position;
};

bool valid_limits(const sulfur_webm_limits *limits)
{
    return limits && limits->max_source_bytes && limits->max_source_bytes <= LLONG_MAX / 2 &&
        limits->max_header_bytes && limits->max_packet_bytes && limits->max_tracks &&
        limits->max_blocks && limits->max_blocks <= INT_MAX / 2;
}

uint16_t opus_preskip(const unsigned char *data)
{
    return static_cast<uint16_t>(data[10] | (data[11] << 8));
}

bool valid_opus_private(const sulfur_webm_track &track)
{
    const auto *data = static_cast<const unsigned char *>(track.codec_private);
    if (!data || track.codec_private_size < 19 || memcmp(data, "OpusHead", 8) ||
        !data[8] || data[8] > 15 || !track.channels || track.channels != data[9]) {
        return false;
    }
    if (!data[18]) {
        return track.channels <= 2;
    }
    if (track.codec_private_size < 21 + track.channels || !data[19] || data[20] > data[19] ||
        static_cast<unsigned>(data[19]) + data[20] > 255) {
        return false;
    }
    for (size_t i = 0; i < track.channels; ++i) {
        if (data[21 + i] != 255 && data[21 + i] >= static_cast<unsigned>(data[19]) + data[20]) {
            return false;
        }
    }
    return true;
}

}

struct sulfur_webm_reader {
    input source;
    std::unique_ptr<mkvparser::Segment> segment;
    sulfur_webm_limits limits{};
    sulfur_webm_information info{};
    std::vector<sulfur_webm_track> tracks;
    std::vector<unsigned char> packet;
    std::vector<seek_point> index;
    cursor position, index_position;
    size_t parsed_blocks = 0;
    uint64_t selected = 0;
    bool consumed = false, failed = false;
};

struct sulfur_webm_writer {
    output file;
    mkvmuxer::Segment segment;
    sulfur_webm_limits limits{};
    uint64_t video = 0, audio = 0, last = 0, end = 0;
    size_t count = 0, audio_count = 0, audio_bytes = 0, last_audio_bytes = 0;
    bool started = false, failed = false, finalized = false;
};

extern "C" void sulfur_webm_limits_default(sulfur_webm_limits *limits)
{
    if (limits) {
        *limits = {size_t{1} << 30, size_t{1} << 20, size_t{16} << 20, 32, 1000000, 512, size_t{8} << 20};
    }
}

namespace {

sulfur_status read_header(sulfur_webm_reader &reader)
{
    auto &source = reader.source;
    source.accessible = std::min(source.size, static_cast<long long>(
        std::min(reader.limits.max_header_bytes, reader.limits.max_source_bytes)));
    long long position = 0;
    mkvparser::EBMLHeader header;
    if (header.Parse(&source, position) || !header.m_docType) {
        return source.failure ? SULFUR_STATUS_TRANSFER_FAILED : SULFUR_STATUS_INVALID_PROGRAM;
    }
    if (strcmp(header.m_docType, "webm")) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    mkvparser::Segment *segment = nullptr;
    const auto result = mkvparser::Segment::CreateInstance(&source, position, segment);
    reader.segment.reset(segment);
    if (result || !segment || segment->ParseHeaders()) {
        return source.failure ? SULFUR_STATUS_TRANSFER_FAILED : SULFUR_STATUS_INVALID_PROGRAM;
    }
    source.accessible = source.size;
    const auto *tracks = segment->GetTracks();
    auto count = tracks->GetTracksCount();
    if (!count || count > reader.limits.max_tracks) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const auto *info = segment->GetInfo();
    const auto scale = info->GetTimeCodeScale(), duration = info->GetDuration();
    if (scale <= 0) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    reader.info = {duration > 0 ? static_cast<uint64_t>(duration) : 0, static_cast<uint64_t>(scale),
        count, info->GetTitleAsUTF8(), info->GetWritingAppAsUTF8()};
    reader.tracks.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const auto *track = tracks->GetTrackByIndex(i);
        if (!track || track->GetNumber() <= 0) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        sulfur_webm_track desc{};
        desc.number = track->GetNumber();
        if (std::any_of(reader.tracks.begin(), reader.tracks.end(),
            [&desc](const sulfur_webm_track &other) { return desc.number == other.number; })) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        desc.uid = track->GetUid();
        desc.name = track->GetNameAsUTF8();
        desc.language = track->GetLanguage();
        desc.default_duration_ns = track->GetDefaultDuration();
        desc.codec_delay_ns = track->GetCodecDelay();
        desc.seek_preroll_ns = track->GetSeekPreRoll();
        desc.codec_private = track->GetCodecPrivate(desc.codec_private_size);
        const char *id = track->GetCodecId();
        if (id && !track->GetContentEncodingCount() && track->GetType() == mkvparser::Track::kVideo && !strcmp(id, "V_AV1")) {
            const auto *video = static_cast<const mkvparser::VideoTrack *>(track);
            if (video->GetWidth() <= 0 || video->GetWidth() > UINT32_MAX ||
                video->GetHeight() <= 0 || video->GetHeight() > UINT32_MAX) {
                return SULFUR_STATUS_INVALID_PROGRAM;
            }
            desc.codec = SULFUR_WEBM_AV1;
            desc.width = video->GetWidth();
            desc.height = video->GetHeight();
        } else if (id && !track->GetContentEncodingCount() && track->GetType() == mkvparser::Track::kAudio && !strcmp(id, "A_OPUS")) {
            const auto *audio = static_cast<const mkvparser::AudioTrack *>(track);
            if (!std::isfinite(audio->GetSamplingRate()) || audio->GetSamplingRate() <= 0 ||
                audio->GetSamplingRate() > UINT32_MAX || audio->GetChannels() <= 0 || audio->GetChannels() > 255) {
                return SULFUR_STATUS_INVALID_PROGRAM;
            }
            desc.codec = SULFUR_WEBM_OPUS;
            desc.sample_rate = static_cast<uint32_t>(audio->GetSamplingRate());
            desc.channels = audio->GetChannels();
            if (!valid_opus_private(desc)) {
                return SULFUR_STATUS_INVALID_PROGRAM;
            }
        }
        reader.tracks.push_back(desc);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status finish_open(std::unique_ptr<sulfur_webm_reader> &reader, sulfur_webm_reader **result)
{
    const auto status = read_header(*reader);
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = reader.release();
    }
    return status;
}

const sulfur_webm_track *find_track(const sulfur_webm_reader &reader, uint64_t number)
{
    for (const auto &track : reader.tracks) {
        if (track.number == number) {
            return &track;
        }
    }
    return nullptr;
}

sulfur_status walk(sulfur_webm_reader &reader, cursor &position)
{
    for (;;) {
        if (position.eof) {
            return SULFUR_STATUS_SUCCESS;
        }
        const long entry = position.block ? position.block->GetIndex() + 1 : 0;
        if (position.cluster && !position.cluster->EOS()) {
            for (;;) {
                const mkvparser::BlockEntry *next = nullptr;
                long result = position.cluster->GetEntry(entry, next);
                if (result == 1) {
                    position.block = next;
                    position.lace = 0;
                    return SULFUR_STATUS_SUCCESS;
                }
                if (!result) {
                    break;
                }
                if (result != mkvparser::E_BUFFER_NOT_FULL) {
                    return SULFUR_STATUS_INVALID_PROGRAM;
                }
                if (reader.parsed_blocks == reader.limits.max_blocks) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                long long offset;
                long size;
                result = position.cluster->Parse(offset, size);
                if (result < 0) {
                    return reader.source.failure ? SULFUR_STATUS_TRANSFER_FAILED : SULFUR_STATUS_INVALID_PROGRAM;
                }
                if (result > 0) {
                    break;
                }
                ++reader.parsed_blocks;
            }
        }
        auto next = position.cluster ? reader.segment->GetNext(position.cluster) : reader.segment->GetFirst();
        if (next->EOS()) {
            long long offset;
            long size;
            long loaded = reader.segment->LoadCluster(offset, size);
            if (loaded == 1) {
                position.eof = true;
                return SULFUR_STATUS_SUCCESS;
            }
            if (loaded) {
                return reader.source.failure ? SULFUR_STATUS_TRANSFER_FAILED : SULFUR_STATUS_INVALID_PROGRAM;
            }
            next = position.cluster ? reader.segment->GetNext(position.cluster) : reader.segment->GetFirst();
            if (next->EOS()) {
                return SULFUR_STATUS_INVALID_PROGRAM;
            }
        }
        position.cluster = next;
        position.block = nullptr;
    }
}

}

extern "C" sulfur_status sulfur_webm_reader_open(const char *location, const sulfur_webm_limits *limits,
    sulfur_webm_reader **reader) try
{
    if (!location || !valid_limits(limits) || !reader) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *reader = nullptr;
    if (location[std::strcspn(location, ":/")] != ':') {
        return sulfur_webm_reader_open_file(location, limits, reader);
    }
    auto created = std::make_unique<sulfur_webm_reader>();
    created->limits = *limits;
    const auto status = sulfur_asset_load(location, limits->max_source_bytes, &created->source.resource);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    created->source.data = static_cast<const unsigned char *>(created->source.resource.data);
    created->source.size = created->source.resource.size;
    return created->source.size > 0 ? finish_open(created, reader) : SULFUR_STATUS_INVALID_RANGE;
} catch (const std::bad_alloc &) {
    return SULFUR_STATUS_ALLOCATION_FAILED;
}

extern "C" sulfur_status sulfur_webm_reader_open_file(const char *path, const sulfur_webm_limits *limits,
    sulfur_webm_reader **reader) try
{
    if (!path || !valid_limits(limits) || !reader) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *reader = nullptr;
    if (path[std::strcspn(path, ":/")] == ':') {
        return sulfur_webm_reader_open(path, limits, reader);
    }
    auto created = std::make_unique<sulfur_webm_reader>();
    created->limits = *limits;
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    struct stat stat_info{};
    if (fstat(fd, &stat_info) || !S_ISREG(stat_info.st_mode)) {
        close(fd);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    created->source.file = fdopen(fd, "rb");
    if (!created->source.file) {
        close(fd);
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (stat_info.st_size <= 0 || static_cast<uint64_t>(stat_info.st_size) > limits->max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    created->source.size = stat_info.st_size;
    return finish_open(created, reader);
} catch (const std::bad_alloc &) {
    return SULFUR_STATUS_ALLOCATION_FAILED;
}

extern "C" sulfur_status sulfur_webm_reader_open_memory(const void *data, size_t size, const sulfur_webm_limits *limits,
    sulfur_webm_reader **reader) try
{
    if (!data || !size || !valid_limits(limits) || !reader) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *reader = nullptr;
    if (size > limits->max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    auto created = std::make_unique<sulfur_webm_reader>();
    created->limits = *limits;
    created->source.data = static_cast<const unsigned char *>(data);
    created->source.size = size;
    return finish_open(created, reader);
} catch (const std::bad_alloc &) {
    return SULFUR_STATUS_ALLOCATION_FAILED;
}

extern "C" sulfur_status sulfur_webm_reader_resolve(const sulfur_asset_resolver *resolver, sulfur_asset_transfer_budget *budget,
    sulfur_asset_transfer_scope *scope, const char *source, const char *reference, const sulfur_webm_limits *limits,
    sulfur_asset_diagnostic *diagnostic, sulfur_webm_reader **reader) try
{
    if (!resolver || !reference || !valid_limits(limits) || !reader) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *reader = nullptr;
    if (diagnostic) {
        *diagnostic = {};
    }
    auto created = std::make_unique<sulfur_webm_reader>();
    created->limits = *limits;
    sulfur_asset_location location{};
    auto status = sulfur_asset_transfer_resolve(budget, scope, resolver, source, reference, limits->max_source_bytes,
        false, &created->source.resource, &location);
    const bool resolved = status == SULFUR_STATUS_SUCCESS;
    if (resolved) {
        created->source.data = static_cast<const unsigned char *>(created->source.resource.data);
        created->source.size = created->source.resource.size;
        status = finish_open(created, reader);
    }
    if (status != SULFUR_STATUS_SUCCESS && diagnostic) {
        diagnostic->status = status;
        diagnostic->kind = resolved ? SULFUR_ASSET_INVALID_RESPONSE : SULFUR_ASSET_TRANSFER_FAILED;
        snprintf(diagnostic->source, sizeof(diagnostic->source), "%s", source ? source : "");
        snprintf(diagnostic->reference, sizeof(diagnostic->reference), "%s", reference);
        snprintf(diagnostic->reason, sizeof(diagnostic->reason), "%s",
            location.failure_reason[0] ? location.failure_reason : sulfur_status_string(status));
    }
    return status;
} catch (const std::bad_alloc &) {
    return SULFUR_STATUS_ALLOCATION_FAILED;
}

extern "C" void sulfur_webm_reader_destroy(sulfur_webm_reader *reader)
{
    delete reader;
}

extern "C" const sulfur_webm_information *sulfur_webm_reader_information(const sulfur_webm_reader *reader)
{
    return reader ? &reader->info : nullptr;
}

extern "C" const sulfur_webm_track *sulfur_webm_reader_track(const sulfur_webm_reader *reader, size_t index)
{
    return reader && index < reader->tracks.size() ? &reader->tracks[index] : nullptr;
}

extern "C" sulfur_status sulfur_webm_reader_select(sulfur_webm_reader *reader, uint64_t track)
{
    if (!reader || (track && !find_track(*reader, track))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    reader->selected = track;
    return SULFUR_STATUS_SUCCESS;
}

extern "C" sulfur_status sulfur_webm_reader_next(sulfur_webm_reader *reader, sulfur_webm_packet *packet, bool *eof) try
{
    if (!reader || !packet || !eof) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *packet = {};
    *eof = false;
    if (reader->failed) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    auto &pos = reader->position;
    for (;;) {
        if (reader->consumed) {
            reader->consumed = false;
            if (!pos.eof && ++pos.lace >= pos.block->GetBlock()->GetFrameCount()) {
                const auto status = walk(*reader, pos);
                if (status != SULFUR_STATUS_SUCCESS) {
                    reader->failed = true;
                    return status;
                }
            }
        } else if (!pos.block && !pos.eof) {
            const auto status = walk(*reader, pos);
            if (status != SULFUR_STATUS_SUCCESS) {
                reader->failed = true;
                return status;
            }
        }
        if (pos.eof) {
            *eof = true;
            return SULFUR_STATUS_SUCCESS;
        }
        const auto *block = pos.block->GetBlock();
        const auto number = static_cast<uint64_t>(block->GetTrackNumber());
        if (reader->selected && number != reader->selected) {
            pos.lace = block->GetFrameCount() - 1;
            reader->consumed = true;
            continue;
        }
        const auto *track = find_track(*reader, number);
        const auto &frame = block->GetFrame(pos.lace);
        const auto time = block->GetTime(pos.cluster);
        if (!track || frame.len <= 0 || time < 0 || static_cast<size_t>(frame.len) > reader->limits.max_packet_bytes) {
            reader->failed = true;
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        const uint64_t count = block->GetFrameCount();
        uint64_t duration = track->default_duration_ns;
        if (pos.block->GetKind() == mkvparser::BlockEntry::kBlockGroup) {
            const auto ticks = static_cast<const mkvparser::BlockGroup *>(pos.block)->GetDurationTimeCode();
            if (ticks > 0 && static_cast<uint64_t>(ticks) <= UINT64_MAX / reader->info.timestamp_scale_ns) {
                duration = static_cast<uint64_t>(ticks) * reader->info.timestamp_scale_ns / count;
            }
        }
        if (duration > (UINT64_MAX - static_cast<uint64_t>(time)) / count) {
            reader->failed = true;
            return SULFUR_STATUS_INVALID_RANGE;
        }
        reader->packet.resize(frame.len);
        if (frame.Read(&reader->source, reader->packet.data())) {
            reader->failed = true;
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        *packet = {reader->packet.data(), reader->packet.size(), number,
            static_cast<uint64_t>(time) + pos.lace * duration, duration,
            pos.lace + 1 == static_cast<int>(count) ? block->GetDiscardPadding() : 0,
            block->IsKey(), block->IsInvisible(), static_cast<uint16_t>(pos.lace), static_cast<uint16_t>(count)};
        reader->consumed = true;
        return SULFUR_STATUS_SUCCESS;
    }
} catch (const std::bad_alloc &) {
    reader->failed = true;
    return SULFUR_STATUS_ALLOCATION_FAILED;
}

extern "C" sulfur_status sulfur_webm_reader_seek(sulfur_webm_reader *reader, uint64_t track_number,
    uint64_t timestamp_ns, uint64_t *actual_ns) try
{
    if (!reader || !actual_ns || reader->failed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const auto *track = find_track(*reader, track_number);
    if (!track || track->codec == SULFUR_WEBM_OTHER) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t target = timestamp_ns > track->seek_preroll_ns ? timestamp_ns - track->seek_preroll_ns : 0;
    auto &scan = reader->index_position;
    while (!scan.eof) {
        if (scan.block) {
            const auto time = scan.block->GetBlock()->GetTime(scan.cluster);
            if (time < 0) {
                reader->failed = true;
                return SULFUR_STATUS_INVALID_PROGRAM;
            }
            if (static_cast<uint64_t>(time) > target) {
                break;
            }
        }
        const auto status = walk(*reader, scan);
        if (status != SULFUR_STATUS_SUCCESS) {
            reader->failed = true;
            return status;
        }
        if (scan.eof) {
            break;
        }
        const auto *block = scan.block->GetBlock();
        const auto time = block->GetTime(scan.cluster);
        const auto *candidate = find_track(*reader, block->GetTrackNumber());
        if (time < 0 || !candidate) {
            reader->failed = true;
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        if (candidate->codec == SULFUR_WEBM_OPUS || (candidate->codec == SULFUR_WEBM_AV1 && block->IsKey())) {
            reader->index.push_back({candidate->number, static_cast<uint64_t>(time), scan});
        }
    }
    const seek_point *best = nullptr;
    for (const auto &point : reader->index) {
        if (point.track != track_number) {
            continue;
        }
        if (!best || (point.timestamp <= target && (best->timestamp > target || point.timestamp >= best->timestamp))) {
            best = &point;
        }
    }
    if (!best) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    reader->position = best->position;
    reader->consumed = false;
    *actual_ns = best->timestamp;
    return SULFUR_STATUS_SUCCESS;
} catch (const std::bad_alloc &) {
    reader->failed = true;
    return SULFUR_STATUS_ALLOCATION_FAILED;
}

extern "C" sulfur_status sulfur_webm_writer_open_file(const char *path, const sulfur_webm_track *tracks, size_t count,
    const sulfur_webm_limits *limits, sulfur_webm_writer **writer) try
{
    if (!path || !tracks || !count || count > 2 || !valid_limits(limits) || count > limits->max_tracks || !writer) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *writer = nullptr;
    auto created = std::make_unique<sulfur_webm_writer>();
    created->limits = *limits;
    created->file.limit = limits->max_source_bytes;
    if (!created->segment.Init(&created->file)) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    auto *info = created->segment.GetSegmentInfo();
    info->set_timecode_scale(timestamp_scale);
    info->set_writing_app("Sulfur");
    for (size_t i = 0; i < count; ++i) {
        const auto &desc = tracks[i];
        if (desc.number > 126 || desc.codec_private_size > limits->max_header_bytes ||
            desc.codec_private_size > limits->max_packet_bytes) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        uint64_t number, delay = desc.codec_delay_ns, preroll = desc.seek_preroll_ns;
        const char *codec;
        if (desc.codec == SULFUR_WEBM_AV1 && !created->video && desc.width && desc.height &&
            desc.width <= INT32_MAX && desc.height <= INT32_MAX && desc.codec_private && desc.codec_private_size >= 4 &&
            static_cast<const unsigned char *>(desc.codec_private)[0] == 0x81) {
            number = created->segment.AddVideoTrack(desc.width, desc.height, desc.number);
            created->video = number;
            codec = mkvmuxer::Tracks::kAv1CodecId;
        } else if (desc.codec == SULFUR_WEBM_OPUS && !created->audio && valid_opus_private(desc) &&
                   limits->max_queued_audio_packets && limits->max_queued_audio_bytes) {
            const auto *data = static_cast<const unsigned char *>(desc.codec_private);
            const uint64_t expected = opus_preskip(data) * 1000000000ULL / 48000;
            if (delay && (delay > expected ? delay - expected : expected - delay) > 1) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            delay = expected;
            preroll = preroll ? preroll : 80000000ULL;
            number = created->segment.AddAudioTrack(48000, desc.channels, desc.number);
            created->audio = number;
            codec = mkvmuxer::Tracks::kOpusCodecId;
        } else {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        auto *track = number ? created->segment.GetTrackByNumber(number) : nullptr;
        if (!track || !track->SetCodecPrivate(static_cast<const uint8_t *>(desc.codec_private), desc.codec_private_size)) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        track->set_codec_id(codec);
        if (desc.name) {
            track->set_name(desc.name);
        }
        if (desc.language) {
            track->set_language(desc.language);
        }
        if (desc.uid) {
            track->set_uid(desc.uid);
        }
        track->set_default_duration(desc.default_duration_ns);
        track->set_codec_delay(delay);
        track->set_seek_pre_roll(preroll);
    }
    if (!created->segment.CuesTrack(created->video ? created->video : created->audio)) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    created->file.file = fopen(path, "wb");
    if (!created->file.file) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    *writer = created.release();
    return SULFUR_STATUS_SUCCESS;
} catch (const std::bad_alloc &) {
    return SULFUR_STATUS_ALLOCATION_FAILED;
}

extern "C" sulfur_status sulfur_webm_writer_submit(sulfur_webm_writer *writer, const sulfur_webm_packet *packet) try
{
    if (!writer || !packet || !packet->data || !packet->size || !packet->track || writer->finalized ||
        packet->timestamp_ns > INT64_MAX || packet->duration_ns > INT64_MAX - packet->timestamp_ns ||
        (packet->track != writer->video && packet->track != writer->audio) ||
        (writer->started && packet->timestamp_ns < writer->last) || packet->invisible || packet->lace_count > 1) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (writer->failed) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (packet->size > writer->limits.max_packet_bytes || writer->count == writer->limits.max_blocks) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const bool audio = packet->track == writer->audio;
    if (audio && writer->video &&
        (writer->audio_count == writer->limits.max_queued_audio_packets ||
        packet->size > writer->limits.max_queued_audio_bytes - writer->audio_bytes)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    mkvmuxer::Frame frame;
    if (!frame.Init(static_cast<const uint8_t *>(packet->data), packet->size)) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    frame.set_track_number(packet->track);
    frame.set_timestamp(packet->timestamp_ns);
    frame.set_is_key(packet->keyframe || audio);
    frame.set_discard_padding(packet->discard_padding_ns);
    if (packet->duration_ns >= timestamp_scale) {
        frame.set_duration(packet->duration_ns);
    }
    const bool force_cluster = !audio && writer->audio_count > 1;
    if (force_cluster) {
        writer->segment.ForceNewClusterOnNextFrame();
    }
    if (!writer->segment.AddGenericFrame(&frame) || writer->file.failure) {
        writer->failed = true;
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (audio && writer->video) {
        ++writer->audio_count;
        writer->audio_bytes += packet->size;
        writer->last_audio_bytes = packet->size;
    } else if (force_cluster) {
        writer->audio_count = 1;
        writer->audio_bytes = writer->last_audio_bytes;
    }
    uint64_t end = packet->timestamp_ns + packet->duration_ns;
    if (audio) {
        const auto delay = writer->segment.GetTrackByNumber(writer->audio)->codec_delay();
        const uint64_t padding = packet->discard_padding_ns > 0 ? static_cast<uint64_t>(packet->discard_padding_ns) : 0;
        end -= std::min(end, delay);
        end -= std::min(end, padding);
    }
    writer->end = std::max(writer->end, end);
    writer->last = packet->timestamp_ns;
    writer->started = true;
    ++writer->count;
    return SULFUR_STATUS_SUCCESS;
} catch (const std::bad_alloc &) {
    writer->failed = true;
    return SULFUR_STATUS_ALLOCATION_FAILED;
}

extern "C" sulfur_status sulfur_webm_writer_finalize(sulfur_webm_writer *writer) try
{
    if (!writer || !writer->started) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (writer->failed) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (!writer->finalized) {
        writer->segment.set_duration(static_cast<double>(writer->end) / timestamp_scale);
        const bool finalized = writer->segment.Finalize();
        const int closed = fclose(writer->file.file);
        writer->file.file = nullptr;
        if (!finalized || closed || writer->file.failure) {
            writer->failed = true;
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
        writer->finalized = true;
    }
    return SULFUR_STATUS_SUCCESS;
} catch (const std::bad_alloc &) {
    writer->failed = true;
    return SULFUR_STATUS_ALLOCATION_FAILED;
}

extern "C" void sulfur_webm_writer_destroy(sulfur_webm_writer *writer)
{
    delete writer;
}
