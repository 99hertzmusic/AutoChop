#pragma once
// AutoChop core: slicing, loop tempo, time-stretch and pattern generation.
// Pure functions (no audio thread, no UI), so the tests can hit every piece directly.
// Ported from the VocalChop Python app: spectral-flux onsets (SuperFlux max-filter trick),
// Euclidean rhythm skeletons, weighted slice picks with a hook accent and a recency cooldown,
// tempo from the file name, tempo-synced echo (see ChopEngine).

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_data_structures/juce_data_structures.h>
#include <cstdint>
#include <vector>
#include "Features.h"

namespace ac
{
// ── Deterministic random numbers (same seed = same pattern on every machine) ──
struct Rng
{
    explicit Rng (uint64_t seed) : s (seed * 0x9E3779B97F4A7C15ull + 0x2545F4914F6CDD1Dull) {}
    uint64_t next()
    {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    double uniform() { return (double) (next() >> 11) * (1.0 / 9007199254740992.0); }
    int below (int n) { return n <= 1 ? 0 : (int) (next() % (uint64_t) n); }
    bool chance (double p) { return uniform() < p; }
    int pick (const std::vector<double>& w);   // weighted index, -1 if all zero
private:
    uint64_t s;
};

// Bjorklund: `pulses` hits spread as evenly as possible over `steps` (3, 8 -> x..x..x.).
std::vector<bool> euclid (int pulses, int steps, int rotation = 0);

// ── Slices ─────────────────────────────────────────────────────────────────────
struct Slice
{
    int start = 0, end = 0;     // source samples, [start, end)
    float rms = 0.0f, peak = 0.0f;
    int length() const { return end - start; }
};

// Sort, drop duplicates, merge any two markers closer than minLen (the earlier one wins) and fold a
// too-short last slice into the one before. Returns slice START markers, all >= 0 and < total.
std::vector<int> cleanMarkers (std::vector<int> markers, int total, int minLen);

// Onset times (samples) via spectral flux + adaptive peak picking, plus silence -> sound edges.
std::vector<int> detectOnsets (const float* mono, int n, double sr, double sensitivity = 1.5);

// Full slicer: onsets -> tidy markers -> split very long phrases -> trim silent tails -> drop silent slices.
// The result is sorted, never overlaps (end <= next start) and every slice is >= minSliceSeconds.
std::vector<Slice> sliceAudio (const juce::AudioBuffer<float>& audio, double sr, double loopBpm);

// ── Loop tempo ─────────────────────────────────────────────────────────────────
double bpmFromFilename (const juce::String& fileName);                 // 0 = none found
double estimateLoopBpm (const juce::AudioBuffer<float>& audio, double sr); // 0 = unknown
int    loopBeatsFor (int numSamples, double sr, double bpm);              // whole beats the loop lasts (>= 1)

// ── Time-stretch (WSOLA, keeps pitch). factor = output length / input length. ──
void stretch (const juce::AudioBuffer<float>& in, double sr, double factor, juce::AudioBuffer<float>& out);

// ── Patterns ───────────────────────────────────────────────────────────────────
inline constexpr int ticksPerBeat = 48, ticksPerStep = 12, ticksPerBar = 192;

struct Event
{
    int tick = 0, len = ticksPerStep;   // position + length in ticks (48 per beat), before swing / gate
    int slice = 0;
    int semis = 0;
    bool reverse = false;
    int level = 100;                    // percent
    bool operator== (const Event& o) const
    {
        return tick == o.tick && len == o.len && slice == o.slice && semis == o.semis && reverse == o.reverse && level == o.level;
    }
};

struct Pattern
{
    int style = deepHouse, bars = 2;
    uint32_t seed = 0;
    int numSlices = 0;            // slice count it was made for
    std::vector<Event> events;    // sorted by tick, one event per tick
    int lengthTicks() const { return bars * ticksPerBar; }
    bool operator== (const Pattern& o) const
    {
        return style == o.style && bars == o.bars && seed == o.seed && numSlices == o.numSlices && events == o.events;
    }
    juce::String toString() const;
    static Pattern fromString (const juce::String&);
};

Pattern generatePattern (const std::vector<Slice>& slices, double sr, int style, int bars, uint32_t seed);

// Swing: warps a tick position inside each 8th-note pair (MPC style, 50 = straight, 66.7 = triplet).
double tickToBeats (double tick, float swingPercent);
} // namespace ac
