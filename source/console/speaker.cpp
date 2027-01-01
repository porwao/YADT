// SPDX-License-Identifier: GPL-3.0-or-later
#include "speaker.hpp"

#include "connection.hpp"

#include <cstring>
#include <switch.h>

namespace yadt::console {

struct Speaker::Queue {
    static constexpr std::size_t Size = Piece * 4; // Whole pages, which the system wants.
    alignas(0x1000) std::uint8_t memory[Pieces][Size];
    AudioOutBuffer buffers[Pieces];
    bool busy[Pieces];

    /// Asks which pieces have been heard. Never waits.
    void update()
    {
        for (;;) {
            AudioOutBuffer* released = nullptr;
            u32 count = 0;
            if (R_FAILED(audoutGetReleasedAudioOutBuffer(&released, &count)) || !count || !released)
                return;
            for (std::size_t i = 0; i < Pieces; i++)
                if (released == &buffers[i])
                    busy[i] = false;
        }
    }
};

Speaker::Speaker() : queue_(new Queue())
{
    static_assert(Queue::Size % 0x1000 == 0);
    check(audoutInitialize(), "The console does not let YADT play sounds");
    const Result result = audoutStartAudioOut();
    if (R_FAILED(result))
        audoutExit();
    check(result, "The console does not let YADT play sounds");
}

Speaker::~Speaker()
{
    audoutStopAudioOut(); // Gives all of the memory back.
    audoutExit();
}

bool Speaker::play(const std::int16_t* samples, std::size_t count)
{
    queue_->update();
    for (std::size_t i = 0; i < Pieces; i++) {
        if (queue_->busy[i])
            continue;
        std::memset(queue_->memory[i], 0, Queue::Size);
        std::memcpy(queue_->memory[i], samples, std::min(count, Piece) * 4);
        AudioOutBuffer& buffer = queue_->buffers[i];
        buffer = {};
        buffer.buffer = queue_->memory[i];
        buffer.buffer_size = buffer.data_size = Queue::Size;
        check(audoutAppendAudioOutBuffer(&buffer), "The console stopped playing sounds");
        queue_->busy[i] = true;
        return true;
    }
    return false;
}

std::size_t Speaker::waiting()
{
    queue_->update();
    std::size_t count = 0;
    for (const bool busy : queue_->busy)
        count += busy ? Piece : 0;
    return count;
}

} // namespace yadt::console
