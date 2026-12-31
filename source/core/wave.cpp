// SPDX-License-Identifier: GPL-3.0-or-later
//
// The formats are described at https://github.com/Kinnay/Nintendo-File-Formats/wiki; what the fields
// of BWAV and BFSTM mean is known from vgmstream.
#include "wave.hpp"

#include <algorithm>

namespace yadt {

namespace {

constexpr u32 FrameBytes = 8, FrameSamples = 14; ///< Of the ADPCM.
constexpr u32 ChunkSamples = FrameSamples * 1024;

u64 bytesFor(Wave::Codec codec, u64 samples)
{
    if (codec == Wave::Codec::Adpcm) {
        const u64 rest = samples % FrameSamples;
        return samples / FrameSamples * FrameBytes + (rest ? 1 + (rest + 1) / 2 : 0);
    }
    return codec == Wave::Codec::Pcm16 ? samples * 2 : samples;
}

/// Reads numbers out of the start of a file. Past its end there are zeros, and `ok` tells.
struct Fields {
    const Bytes& data;
    bool ok = true;
    template <typename T>
    T get(u64 at)
    {
        if (at > data.size() || data.size() - at < sizeof(T)) {
            ok = false;
            return 0;
        }
        return getLe<T>(&data[at]);
    }
    bool is(u64 at, const char* text) { return at <= data.size() && data.size() - at >= 4 && !std::memcmp(&data[at], text, 4); }
};

Wave::Codec codecOf(u32 number)
{
    return number == 0 ? Wave::Codec::Pcm8 : number == 1 ? Wave::Codec::Pcm16 : number == 2 ? Wave::Codec::Adpcm : Wave::Codec::Unknown;
}

/// The blocks of a BFWAV or BFSTM by their number, as offsets from its start; 0 for none.
u64 blockOf(Fields& in, u64 at, u16 id)
{
    const u32 count = std::min<u32>(in.get<u16>(at + 0x10), 16);
    for (u32 i = 0; i < count; i++)
        if (in.get<u16>(at + 0x14 + i * 12) == id)
            return in.get<u32>(at + 0x18 + i * 12);
    return 0;
}

void readFactors(Fields& in, u64 at, Wave::Channel& channel)
{
    for (int i = 0; i < 16; i++)
        channel.factors[i] = static_cast<std::int16_t>(in.get<u16>(at + 2 * i));
}

bool readBfwav(Fields& in, u64 at, Wave& wave)
{
    const u64 info = at + blockOf(in, at, 0x7000), data = at + blockOf(in, at, 0x7001);
    if (info == at || data == at || !in.is(info, "INFO"))
        return false;
    wave.format = "BFWAV";
    wave.codecNumber = in.get<u8>(info + 8);
    wave.codec = codecOf(wave.codecNumber);
    wave.loops = in.get<u8>(info + 9);
    wave.rate = in.get<u32>(info + 0x0c);
    wave.loopStart = in.get<u32>(info + 0x10);
    wave.samples = wave.loopEnd = in.get<u32>(info + 0x14);
    wave.end = at + in.get<u32>(at + 0x0c);
    const u64 table = info + 0x1c;
    const u32 channels = in.get<u32>(table);
    if (!channels || channels > 16)
        return false;
    for (u32 i = 0; i < channels; i++) {
        const u64 entry = table + in.get<u32>(table + 4 + i * 8 + 4);
        Wave::Channel channel;
        channel.start = data + 8 + in.get<u32>(entry + 4);
        if (wave.codec == Wave::Codec::Adpcm)
            readFactors(in, entry + in.get<u32>(entry + 0x0c), channel);
        wave.channels.push_back(channel);
    }
    return true;
}

bool readBfstm(Fields& in, u64 at, Wave& wave)
{
    const u64 info = at + blockOf(in, at, 0x4000), data = at + blockOf(in, at, 0x4002);
    if (info == at || data == at || !in.is(info, "INFO"))
        return false;
    const u64 stream = info + 8 + in.get<u32>(info + 0x0c), table = info + 8 + in.get<u32>(info + 0x1c);
    wave.format = "BFSTM";
    wave.codecNumber = in.get<u8>(stream);
    wave.codec = codecOf(wave.codecNumber);
    wave.loops = in.get<u8>(stream + 1);
    const u32 channels = in.get<u8>(stream + 2);
    wave.rate = in.get<u32>(stream + 4);
    wave.loopStart = in.get<u32>(stream + 8);
    wave.samples = wave.loopEnd = in.get<u32>(stream + 0x0c);
    wave.block = in.get<u32>(stream + 0x14);
    wave.lastBlock = in.get<u32>(stream + 0x24);
    wave.end = at + in.get<u32>(at + 0x0c);
    if (!channels || channels > 16 || !wave.block)
        return false;
    for (u32 i = 0; i < channels; i++) {
        Wave::Channel channel;
        channel.start = data + 0x20;
        if (wave.codec == Wave::Codec::Adpcm) {
            const u64 entry = table + in.get<u32>(table + 4 + i * 8 + 4);
            readFactors(in, entry + in.get<u32>(entry + 4), channel);
        }
        wave.channels.push_back(channel);
    }
    return true;
}

bool readBwav(Fields& in, u64 at, Wave& wave)
{
    wave.format = "BWAV";
    wave.beginning = in.get<u16>(at + 0x0c);
    const u32 channels = in.get<u16>(at + 0x0e);
    if (!channels || channels > 16)
        return false;
    const u64 first = at + 0x10;
    const u16 number = in.get<u16>(first);
    wave.codecNumber = number;
    wave.codec = number == 0 ? Wave::Codec::Pcm16 : number == 1 ? Wave::Codec::Adpcm : Wave::Codec::Unknown;
    wave.rate = in.get<u32>(first + 4);
    wave.samples = in.get<u32>(first + 0x0c);
    wave.loopEnd = in.get<u32>(first + 0x3c);
    wave.loopStart = in.get<u32>(first + 0x40);
    wave.loops = wave.loopEnd != 0xffffffff;
    for (u32 i = 0; i < channels; i++) {
        const u64 entry = first + i * 0x4c;
        if (in.get<u16>(entry) != number)
            return false;
        Wave::Channel channel;
        channel.start = at + in.get<u32>(entry + 0x34);
        readFactors(in, entry + 0x10, channel);
        for (int k = 0; k < 2; k++)
            channel.before[k] = static_cast<std::int16_t>(in.get<u16>(entry + 0x46 + 2 * k));
        wave.channels.push_back(channel);
        if (wave.codec != Wave::Codec::Unknown)
            wave.end = std::max(wave.end, channel.start + bytesFor(wave.codec, wave.samples));
    }
    return true;
}

/// Where byte `at` of a channel is in the file, and how many follow it there.
std::pair<u64, u64> placeOf(const Wave& wave, std::size_t channel, u64 at)
{
    const u64 start = wave.channels[channel].start;
    if (!wave.block)
        return { start + at, ~0ULL };
    const u64 index = at / wave.block, inside = at % wave.block;
    const bool last = index == (bytesFor(wave.codec, wave.samples) - 1) / wave.block;
    return { start + index * wave.block * wave.channels.size() + channel * (last ? wave.lastBlock : wave.block) + inside, wave.block - inside };
}

class WavReader : public Reader {
public:
    WavReader(ReaderPtr file, std::shared_ptr<const Wave> wave, std::shared_ptr<const Bytes> head, std::shared_ptr<const Bytes> tail)
        : file_(std::move(file)), wave_(std::move(wave)), head_(std::move(head)), tail_(std::move(tail))
    {
    }

    void read(u64 offset, void* data, std::size_t size) override
    {
        const u64 step = wave_->channels.size() * 2, samples = wave_->samples * step;
        u8* out = static_cast<u8*>(data);
        while (size) {
            const u8* from;
            u64 left;
            if (offset < head_->size()) {
                from = head_->data() + offset;
                left = head_->size() - offset;
            } else if (offset - head_->size() < samples) {
                const u64 at = offset - head_->size(), chunk = at / step / ChunkSamples;
                decode(chunk);
                const u64 inside = at - chunk * ChunkSamples * step;
                from = pcm_.data() + inside;
                left = pcm_.size() - inside;
            } else {
                const u64 at = offset - head_->size() - samples;
                if (at >= tail_->size())
                    throw Error("Read past the end");
                from = tail_->data() + at;
                left = tail_->size() - at;
            }
            const std::size_t count = std::min<u64>(size, left);
            std::memcpy(out, from, count);
            out += count;
            offset += count;
            size -= count;
        }
    }

private:
    /// Makes `pcm_` the samples of this chunk. In the ADPCM, each sample depends on the two before it.
    void decode(u64 chunk)
    {
        if (chunk == chunk_)
            return;
        const bool chained = wave_->codec == Wave::Codec::Adpcm;
        if (chained && (chunk_ == None || chunk < chunk_)) {
            for (std::size_t i = 0; i < wave_->channels.size(); i++)
                before_[i][0] = wave_->channels[i].before[0], before_[i][1] = wave_->channels[i].before[1];
            for (u64 i = 0; i < chunk; i++)
                decodeOnly(i);
        } else if (chained)
            for (u64 i = chunk_ + 1; i < chunk; i++)
                decodeOnly(i);
        decodeOnly(chunk);
        chunk_ = chunk;
    }

    void decodeOnly(u64 chunk)
    {
        chunk_ = None; // For the case that reading fails.
        const std::size_t channels = wave_->channels.size();
        const u64 first = chunk * ChunkSamples;
        const u32 count = std::min<u64>(ChunkSamples, wave_->samples - first);
        pcm_.resize(count * channels * 2);
        for (std::size_t channel = 0; channel < channels; channel++) {
            const u64 start = bytesFor(wave_->codec, first);
            coded_.assign(bytesFor(wave_->codec, first + count) - start, 0);
            for (std::size_t done = 0; done < coded_.size();) {
                const auto [place, following] = placeOf(*wave_, channel, start + done);
                const std::size_t part = std::min<u64>(coded_.size() - done, following);
                file_->read(place, &coded_[done], part);
                done += part;
            }
            u8* out = &pcm_[channel * 2];
            const auto put = [&out, channels](int sample) {
                putLe<u16>(out, static_cast<u16>(sample));
                out += channels * 2;
            };
            if (wave_->codec == Wave::Codec::Adpcm)
                decodeAdpcm(channel, count, put);
            else
                for (u32 i = 0; i < count; i++)
                    put(wave_->codec == Wave::Codec::Pcm8 ? static_cast<std::int8_t>(coded_[i]) * 256 : static_cast<int>(getLe<u16>(&coded_[2 * i])));
        }
    }

    template <typename Put>
    void decodeAdpcm(std::size_t channel, u32 count, const Put& put)
    {
        auto& before = before_[channel];
        for (u32 i = 0; i < count; i++) {
            const u8* frame = &coded_[i / FrameSamples * FrameBytes];
            const u32 inside = i % FrameSamples;
            const u8 both = frame[1 + inside / 2];
            const int nibble = inside & 1 ? both & 15 : both >> 4;
            const std::int16_t* factors = &wave_->channels[channel].factors[(frame[0] >> 4 & 7) * 2];
            const s64 value = static_cast<s64>(nibble < 8 ? nibble : nibble - 16) * (1 << (frame[0] & 15)) * 2048 + 1024
                + static_cast<s64>(factors[0]) * before[0] + static_cast<s64>(factors[1]) * before[1];
            const int sample = static_cast<int>(std::clamp<s64>(value >> 11, -32768, 32767));
            put(sample);
            before[1] = before[0];
            before[0] = sample;
        }
    }

    static constexpr u64 None = ~0ULL;
    ReaderPtr file_;
    std::shared_ptr<const Wave> wave_;
    std::shared_ptr<const Bytes> head_, tail_;
    Bytes coded_, pcm_;
    int before_[16][2] = {};
    u64 chunk_ = None;
};

} // namespace

bool readWave(const Bytes& start, u64 at, u64 fileSize, Wave& wave)
{
    wave = Wave();
    Fields in { start };
    if (in.get<u16>(at + 4) != 0xfeff) // Only consoles before the Switch store it the other way round.
        return false;
    const bool known = in.is(at, "FWAV") ? readBfwav(in, at, wave) : in.is(at, "BWAV") ? readBwav(in, at, wave) : in.is(at, "FSTM") && readBfstm(in, at, wave);
    if (!known || !in.ok || !wave.samples || !wave.rate || wave.rate > 768000 || wave.end > fileSize)
        return false;
    if (wave.loops && (wave.loopEnd > wave.samples || wave.loopStart >= wave.loopEnd))
        wave.loops = false;
    if (wave.codec == Wave::Codec::Unknown)
        return true;
    const u64 size = bytesFor(wave.codec, wave.samples);
    if (wave.samples * wave.channels.size() * 2 > 0xf0000000) // More than a WAV can hold.
        return false;
    for (std::size_t i = 0; i < wave.channels.size(); i++) {
        const u64 last = placeOf(wave, i, size - 1).first;
        if (wave.channels[i].start < at || last >= fileSize)
            return false;
    }
    return true;
}

NodePtr wavOf(std::string name, const NodePtr& file, const Wave& wave)
{
    const u32 channels = wave.channels.size(), size = wave.samples * channels * 2;
    Bytes tail;
    const auto text = [](Bytes& out, const char* four) { out.insert(out.end(), four, four + 4); };
    if (wave.loops) { // Programs for music know from this where to start over.
        text(tail, "smpl");
        for (const u32 value : { 60u, 0u, 0u, 1000000000 / wave.rate, 60u, 0u, 0u, 0u, 1u, 0u, 0u, 0u, wave.loopStart, wave.loopEnd - 1, 0u, 0u })
            appendLe<u32>(tail, value);
    }
    Bytes head;
    text(head, "RIFF");
    appendLe<u32>(head, 36 + size + tail.size());
    text(head, "WAVE");
    text(head, "fmt ");
    appendLe<u32>(head, 16);
    appendLe<u16>(head, 1); // PCM
    appendLe<u16>(head, channels);
    appendLe<u32>(head, wave.rate);
    appendLe<u32>(head, wave.rate * channels * 2);
    appendLe<u16>(head, channels * 2);
    appendLe<u16>(head, 16);
    text(head, "data");
    appendLe<u32>(head, size);
    const u64 whole = head.size() + u64(size) + tail.size();
    return Node::file(std::move(name), whole,
        [file, wave = std::make_shared<const Wave>(wave), head = std::make_shared<const Bytes>(std::move(head)), tail = std::make_shared<const Bytes>(std::move(tail))] {
            return std::make_unique<WavReader>(file->open(), wave, head, tail);
        });
}

} // namespace yadt
