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

// 1.6 SPEED: plays the vocal `speed` times as fast. keepPitch = time-stretch (same pitch); otherwise tape-style
// (resampled: 2x is an octave up, with an anti-alias low-pass when speeding up). Deterministic, so a saved
// session rebuilds exactly the same audio. speed 1 copies.
void changeSpeed (const juce::AudioBuffer<float>& in, double sr, double speed, bool keepPitch, juce::AudioBuffer<float>& out);

// ── Patterns ───────────────────────────────────────────────────────────────────
inline constexpr int ticksPerBeat = 48, ticksPerStep = 12, ticksPerBar = 192;

struct Event
{
    int tick = 0, len = ticksPerStep;   // position + length in ticks (48 per beat), before swing / gate
    int slice = 0;
    int semis = 0;
    bool reverse = false;
    int level = 100;                    // percent
    int pan = 0;                        // -100 (left) .. +100 (right); 0 = centre, MOVE pans the repeats
    int roll = rollOff;                 // per-chop REPEAT: re-trigger at this rate for the chop's length
    int offset = 0;                     // ticks into the slice to start from (a gated vowel keeps moving on)
    bool locked = false;                // right-click > Lock: CHOP / SLICES / RHYTHM leave this chop alone
    bool tape = false;                  // FILLS only (never saved): this chop slows to a stop (tape stop)
    // 1.8 MIXED chop size: play the whole WORD that contains syllable `slice` (slice is always a syllable index, and for a
    // word chop it is the word's first syllable). Only means something when the slices are MIXED (Snapshot::wordOf).
    bool word = false;
    // 1.8.1 RAMP (roll == rollRamp): the gap between re-triggers moves smoothly from rampFrom to rampTo (thousandths of a
    // beat; from < to = slows down, from > to = speeds up) over the chop, and the level rises rampDb from the first
    // re-trigger to the last (the last plays at the chop's level). Defaults = the tech house "fire" stutter fill.
    int rampFrom = 111, rampTo = 698, rampDb = 6;
    // Derived (annotateRepeats, never saved): position in a run of the same chop played back to back.
    int rep = 0, run = 1;
    bool operator== (const Event& o) const
    {
        return tick == o.tick && len == o.len && slice == o.slice && semis == o.semis && reverse == o.reverse && level == o.level
            && pan == o.pan && roll == o.roll && offset == o.offset && locked == o.locked && word == o.word
            && (roll != rollRamp || (rampFrom == o.rampFrom && rampTo == o.rampTo && rampDb == o.rampDb));
    }
};

// ── Per-chop REPEAT re-triggers (no allocation: the audio thread uses these) ──
// RAMP: the re-trigger rate moves exponentially (in time) from 1 / rampFrom to 1 / rampTo over the chop's length L, so
// re-trigger k starts at t_k = L / ln q * ln (1 + k ln q / (r0 L)) (r0 = start rate, q = end rate / start rate); there are
// floor (rate integral over L) of them, and the last one plays on to the chop's end. Measured on a Zenhiser tech house
// "fire" fill (130 BPM): 60 re-triggers from beat 0, gaps 0.111 -> 0.698 beats over 699 ticks, land within 4 ms of every
// onset of the reference (its level climbs about 6 dB).
inline constexpr int rampGapMin = 20, rampGapMax = 2000, rampDbMax = 24, rampMaxRepeats = 256;
int rampCount (const Event& e);
double rampAt (const Event& e, int k);          // ticks after the chop's tick
double rampLength (const Event& e, int k, int n); // ticks, to the next re-trigger (the last: to the chop's end)
float rampGainDb (const Event& e, int k, int n);  // 0 for the last, -rampDb for the first, smooth (in time) between
int repeatCount (const Event& e);               // how many times the chop starts (1 = no REPEAT)
double repeatAt (const Event& e, int k);        // ticks after the chop's tick (fixed rolls: k * rollTicks)

struct Pattern
{
    int style = deepHouse, bars = 2;
    uint32_t seed = 0;
    int numSlices = 0;            // slice count it was made for
    bool edited = false;          // changed by hand (a bars change then repeats / trims it instead of re-rolling)
    bool words = false;           // made for WORD / PHRASE slices (repeats may be up to a beat apart)
    std::vector<Event> events;    // sorted by tick, one event per tick
    int lengthTicks() const { return bars * ticksPerBar; }
    bool operator== (const Pattern& o) const
    {
        return style == o.style && bars == o.bars && seed == o.seed && numSlices == o.numSlices && edited == o.edited && words == o.words && events == o.events;
    }
    juce::String toString() const;
    static Pattern fromString (const juce::String&);
};

// 1.5 SLICE PICKER. 1 = 1.0-1.4: the strongest slice ("hook") always leads and the rest are weighted towards the same
// few loud slices, so every CHOP / SLICES press landed on nearly the same slices. 2 (1.5, the default): the hook is
// picked per seed among the strong slices, the others come from different parts of the vocal, bars 3-4 and 7-8 answer
// with new slices, a re-roll steers away from the slices you just had, and RANDOM can reach any slice.
#define AC_PICKER_V2 1
inline constexpr int pickerLegacy = 1, pickerSpread = 2;
struct Picks
{
    int version = pickerSpread;
    std::vector<int> avoid;       // slices the last pattern played (CHOP / SLICES steer away from them)
};

// size = CHOP SIZE: SYLLABLE uses the 1.0 / 1.1 style patterns; WORD / PHRASE use word patterns.
// With picks.version = pickerLegacy it is exactly 1.4 (1.0 at SYL: the original five styles bit-for-bit).
Pattern generatePattern (const std::vector<Slice>& slices, double sr, int style, int bars, uint32_t seed, int size = sizeSyllable,
                         const Picks& picks = {});

// Slices at a CHOP SIZE: syllables (sliceAudio), or syllables grouped into words / phrases at pauses and dips.
std::vector<Slice> sliceAudioSized (const juce::AudioBuffer<float>& audio, double sr, double loopBpm, int size);
// groupOf (optional): which group (word / phrase) each syllable ends up in. MIXED slices = syllables (as SYLLABLE).
std::vector<Slice> groupSlices (const juce::AudioBuffer<float>& audio, double sr, double loopBpm, const std::vector<Slice>& syllables, int size,
                                std::vector<int>* groupOf = nullptr);

// ── 1.8 MIXED: words over the syllables ──
// wordOf[i] = the word syllable i belongs to (0, 0, 1, 1, 1, 2 ...). Words are whole runs of syllables.
std::vector<int> wordGroups (const juce::AudioBuffer<float>& audio, double sr, double loopBpm, const std::vector<Slice>& syllables);
// Word slices from the groups: first syllable's start to last syllable's end (rms = length-weighted, peak = max).
std::vector<Slice> wordsFromGroups (const std::vector<Slice>& syllables, const std::vector<int>& wordOf);
int firstSyllableOf (const std::vector<int>& wordOf, int word);   // -1 if no such word
// Word chops point at their word's first syllable; with no words (not MIXED) every chop is a syllable chop.
void canonWords (Pattern& p, const std::vector<int>& wordOf);
// The chop's SYL / WORD switch. SYL -> WORD: the word containing its syllable. WORD -> SYL: the syllable the chop's
// offset lands in (offset then 0), else the word's first syllable. Returns false if nothing changed.
bool setChopWord (Event& e, bool word, const std::vector<Slice>& syllables, const std::vector<int>& wordOf, const std::vector<Slice>& words,
                  double sr, double contentBpm);
// A MIXED pattern: the style's WORD pattern (on the words), with the last beat of every bar taken from the style's
// SYLLABLE pattern (its stabs, rolls and stutters), where it has chops there. Deterministic per seed.
Pattern generateMixed (const std::vector<Slice>& syllables, const std::vector<int>& wordOf, const std::vector<Slice>& words, double sr,
                       int style, int bars, uint32_t seed, const Picks& picks = {});

// SLICES (1.3.1): new slices, same rhythm. Every chop keeps its step, length, repeats, pitch, pan, volume, reverse;
// only WHICH slice plays changes. A slice used several times maps to one new slice, so repeats stay repeats.
// Uses the style pickers' weighting (the hook first). Locked chops keep theirs.
// 1.8 MIXED (wordOf / words given): word chops get new words, syllable chops new syllables.
Pattern swapSlices (const Pattern& p, const std::vector<Slice>& slices, double sr, uint32_t seed, int picker = pickerSpread,
                    const std::vector<int>* wordOf = nullptr, const std::vector<Slice>* words = nullptr);
// RHYTHM (1.3.1): a new rhythm in the style, playing the slices the pattern uses now. Locked chops stay.
Pattern newRhythm (const Pattern& p, const std::vector<Slice>& slices, double sr, int style, int bars, uint32_t seed, int size, int picker = pickerSpread,
                   const std::vector<int>* wordOf = nullptr, const std::vector<Slice>* words = nullptr);
// Put the locked chops of `from` back into `p` (they replace whatever is on their step).
void keepLocked (Pattern& p, const Pattern& from);
// The strongest slice (what the styles treat as the hook).
int hookSlice (const std::vector<Slice>& slices, double sr);

// ── 1.4 ──
// FILLS: one-bar variations made from the pattern's last bar. Index = (type - 1) * 2 + (half bar ? 1 : 0);
// only events inside the fill (the whole bar, or its second half) are kept.
std::vector<Pattern> makeFills (const Pattern& p, const std::vector<Slice>& slices, double sr);
// RANDOM: a small, repeatable change to one chop in one bar (the same bar always gets the same change).
struct Vary { bool skip = false; int rollSubs = 0, slice = -1, semis = 0, pan = 0; };
// picker 2 (1.5): the swapped slice can be any slice of the vocal; 1 (1.4 sessions): only slices the pattern plays.
Vary varyChop (const Pattern& p, int eventIndex, juce::int64 bar, float amount, int picker = pickerLegacy, const std::vector<Slice>* slices = nullptr);
// FORMANT: moves the vocal's formants (the "size" of the voice) by `semitones`, keeping its pitch and timing.
void formantShift (const juce::AudioBuffer<float>& in, double sr, double semitones, juce::AudioBuffer<float>& out);

// Marks runs: the same slice (same direction) played again within one 16th of the last hit is a repeat.
void annotateRepeats (Pattern& p);

// Sorted by tick, one event per tick, every event inside the loop and on a valid slice. Re-annotates.
void tidyPattern (Pattern& p, int numSlices);

// A hand-edited pattern changing length: 1 -> 2 -> 4 bars repeats it, shorter trims it.
Pattern resizePattern (const Pattern& p, int bars);

// ── Manual editing (pure: the processor wraps these with undo + publish) ──────
void measureSlice (const juce::AudioBuffer<float>& audio, Slice& s);                      // rms + peak
// Exactly n slices (clamped to what fits): starts from the detected slices, then merges the shortest
// pair or splits the longest slice at its quietest point near the middle.
std::vector<Slice> resliceTo (const juce::AudioBuffer<float>& audio, double sr, double loopBpm, int n);
// Move slice i's start marker (the slice before follows when they touch). Returns false if nothing moved.
bool moveSliceStart (std::vector<Slice>& slices, const juce::AudioBuffer<float>& audio, double sr, int i, int newStart);
// New marker at `sample`: splits the slice under it (or starts a new slice in a gap). Events keep playing the
// same audio: indices after the split move up by one. Returns the new slice's index or -1.
int addSliceMarker (std::vector<Slice>& slices, Pattern& p, const juce::AudioBuffer<float>& audio, double sr, int sample);
// Remove slice i's marker: it joins the slice before (the first one joins the next). Events follow.
bool removeSliceMarker (std::vector<Slice>& slices, Pattern& p, const juce::AudioBuffer<float>& audio, int i);
// Pattern lane: add a chop on a 16th step (plays `slice` until the next chop, max one beat) / remove
// every chop that starts inside that step / move one chop to another step. All return false if nothing changed.
bool addChopAtStep (Pattern& p, int step, int slice);
bool removeChopsAtStep (Pattern& p, int step);
bool moveChopToStep (Pattern& p, int eventIndex, int step);
int  eventAtStep (const Pattern& p, int step);   // first event starting inside the step, or -1

// Swing: warps a tick position inside each 8th-note pair (MPC style, 50 = straight, 66.7 = triplet).
double tickToBeats (double tick, float swingPercent);
} // namespace ac
