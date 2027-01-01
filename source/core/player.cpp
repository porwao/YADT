// SPDX-License-Identifier: GPL-3.0-or-later
#include "player.hpp"

#include <cmath>

namespace yadt {

namespace {
constexpr u64 PieceFrames = 0x4000;
}

Player::Player(const NodePtr& wav) : reader_(wav->open())
{
    const auto get = [&](u64 at, std::size_t size) {
        Bytes data(size);
        if (at > wav->size() || size > wav->size() - at)
            throw Error("The sound is damaged");
        reader_->read(at, data.data(), size);
        return data;
    };
    u32 bits = 0, kind = 0;
    for (u64 at = 12; !frames_;) {
        const Bytes head = get(at, 8);
        u64 size = getLe<u32>(&head[4]);
        if (!std::memcmp(head.data(), "fmt ", 4) && size >= 16) {
            const Bytes format = get(at + 8, std::min<u64>(size, 40));
            kind = getLe<u16>(&format[0]);
            channels_ = getLe<u16>(&format[2]);
            rate_ = getLe<u32>(&format[4]);
            bits = getLe<u16>(&format[14]);
            if (kind == 0xfffe && format.size() >= 26) // Says it in another place.
                kind = getLe<u16>(&format[24]);
        } else if (!std::memcmp(head.data(), "data", 4)) {
            if (kind != 1 || bits != 16 || !channels_ || channels_ > 16 || rate_ < 1000 || rate_ > 384000)
                throw Error("YADT cannot play this kind of WAV");
            size = std::min(size, wav->size() - at - 8);
            start_ = at + 8;
            frames_ = size / (2 * channels_);
            if (!frames_)
                throw Error("The sound is empty");
        }
        at += 8 + size + size % 2;
    }
}

void Player::moveTo(double seconds) { next_ = std::min(std::max(seconds, 0.0), length()) * rate_; }

void Player::at(s64 frame, double (&sides)[2])
{
    sides[0] = sides[1] = 0;
    if (frame < 0 || static_cast<u64>(frame) >= frames_)
        return;
    const std::size_t size = channels_ * 2;
    const u64 wanted = frame, end = nearStart_ + nearCount_;
    if (wanted < nearStart_ || wanted >= end) {
        u64 kept = 0;
        if (nearCount_ && wanted == end) { // Goes on. The curve needs a few of the samples before.
            kept = std::min<u64>(nearCount_, 4);
            std::memmove(near_.data(), near_.data() + (nearCount_ - kept) * size, kept * size);
        }
        nearCount_ = 0; // For the case that reading fails.
        const u64 count = std::min(PieceFrames, frames_ - wanted);
        near_.resize((kept + count) * size);
        reader_->read(start_ + wanted * size, near_.data() + kept * size, count * size);
        nearStart_ = wanted - kept;
        nearCount_ = kept + count;
    }
    const u8* samples = &near_[(wanted - nearStart_) * size];
    // Music for several speakers or in several layers: the even ones are left, the odd ones right.
    for (u32 i = 0; i < channels_; i++)
        sides[i % 2] += static_cast<std::int16_t>(getLe<u16>(samples + 2 * i));
    if (channels_ == 1)
        sides[1] = sides[0];
    else {
        sides[0] /= (channels_ + 1) / 2;
        sides[1] /= channels_ / 2;
    }
}

std::size_t Player::read(std::int16_t* out, std::size_t count)
{
    const double step = static_cast<double>(rate_) / Rate;
    std::size_t done = 0;
    for (; done < count && next_ < frames_; done++, next_ += step) {
        const s64 frame = static_cast<s64>(next_);
        const double part = next_ - frame;
        double near[4][2];
        if (part == 0)
            at(frame, near[0]);
        else
            for (int i = 0; i < 4; i++)
                at(frame - 1 + i, near[i]);
        for (int side = 0; side < 2; side++) {
            double value = near[0][side];
            if (part != 0) { // A smooth curve through the four samples around it.
                const double a = near[0][side], b = near[1][side], c = near[2][side], d = near[3][side];
                value = b + part / 2 * (c - a + part * (2 * a - 5 * b + 4 * c - d + part * (3 * (b - c) + d - a)));
            }
            *out++ = static_cast<std::int16_t>(std::lround(std::min(std::max(value, -32768.0), 32767.0)));
        }
    }
    return done;
}

} // namespace yadt
