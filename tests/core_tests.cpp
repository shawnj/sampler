// Minimal self-contained tests for the engine core (no test framework needed).

#include "MidiMap.h"
#include "Timing.h"

#include <cmath>
#include <cstdio>

using namespace sampler;

static int failures = 0;

#define CHECK(cond)                                                       \
    do                                                                    \
    {                                                                     \
        if (! (cond))                                                     \
        {                                                                 \
            std::printf ("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                   \
        }                                                                 \
    } while (false)

static bool near (double a, double b, double eps = 1e-9) { return std::abs (a - b) < eps; }

static void testStepLengths()
{
    // 120 BPM: quarter = 0.5 s, eighth = 0.25 s, sixteenth = 0.125 s.
    CHECK (near (stepLengthSeconds (120.0, NoteValue::quarter), 0.5));
    CHECK (near (stepLengthSeconds (120.0, NoteValue::eighth), 0.25));
    CHECK (near (stepLengthSeconds (120.0, NoteValue::sixteenth), 0.125));

    // 48 kHz at 120 BPM: a sixteenth is 6000 samples.
    CHECK (near (stepLengthSamples (120.0, NoteValue::sixteenth, 48000.0), 6000.0));

    // 44.1 kHz at 90 BPM: an eighth is 14700 samples.
    CHECK (near (stepLengthSamples (90.0, NoteValue::eighth, 44100.0), 14700.0));
}

static void testLanesStayAligned()
{
    // At an awkward tempo, a bar of 16ths, 8ths and 4ths must all end on
    // exactly the same sample, so lanes never drift apart.
    const double bpm = 133.0, sr = 44100.0;
    const auto bar16 = stepStartSample (16, bpm, NoteValue::sixteenth, sr);
    const auto bar8 = stepStartSample (8, bpm, NoteValue::eighth, sr);
    const auto bar4 = stepStartSample (4, bpm, NoteValue::quarter, sr);
    CHECK (bar16 == bar8);
    CHECK (bar8 == bar4);

    // 100 bars later they still agree.
    CHECK (stepStartSample (1600, bpm, NoteValue::sixteenth, sr) == stepStartSample (400, bpm, NoteValue::quarter, sr));
}

static void testClamps()
{
    CHECK (stepsPerBar (NoteValue::eighth) == 8);
    CHECK (clampSteps (0) == 1);
    CHECK (clampSteps (64) == 32);
    CHECK (clampSteps (12) == 12);
    CHECK (near (clampBpm (5.0), 20.0));
    CHECK (near (clampBpm (999.0), 300.0));
}

static void testMidiMap()
{
    MidiMap map;
    CHECK (map.trackForNote (36, 1) == 0);
    CHECK (map.trackForNote (39, 10) == 3);
    CHECK (map.trackForNote (40, 1) == -1);

    map.channel = 10;
    CHECK (map.trackForNote (36, 1) == -1);
    CHECK (map.trackForNote (36, 10) == 0);
}

int main()
{
    testStepLengths();
    testLanesStayAligned();
    testClamps();
    testMidiMap();

    if (failures == 0)
        std::printf ("All core tests passed\n");

    return failures == 0 ? 0 : 1;
}
