#pragma once

#include <array>
#include <cstddef>

namespace sampler
{

constexpr int kNumTracks = 6;

// Which MIDI note triggers each track. Defaults to 36-41 (C1 to F1), the
// usual drum pad range. channel 0 means "any channel", otherwise 1-16.
struct MidiMap
{
    std::array<int, kNumTracks> notes { 36, 37, 38, 39, 40, 41 };
    int channel = 0;

    // Returns the track index for a note-on, or -1 if no track uses it.
    constexpr int trackForNote (int note, int noteChannel) const noexcept
    {
        if (channel != 0 && noteChannel != channel)
            return -1;

        for (int i = 0; i < kNumTracks; ++i)
            if (notes[static_cast<std::size_t> (i)] == note)
                return i;

        return -1;
    }
};

} // namespace sampler
