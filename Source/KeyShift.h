#pragma once
// 1.7 TRACK KEY: find the vocal's key, work out the smallest shift into the track's key, and pitch the whole
// vocal by it without changing its length (so slices, the chop grid and the loop tempo stay exactly as they are).
// Pure functions (no audio thread, no UI): the processor runs them on its background thread, the tests directly.

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>

namespace ac
{
// Keys: 0..11 = C..B major, 12..23 = C..B minor. -1 = none / unknown.
inline constexpr int numKeys = 24;
inline int keyTonic (int key) { return ((key % 12) + 12) % 12; }
inline bool keyIsMinor (int key) { return key >= 12; }
// The major key with the same notes (A minor -> C major): what the shift matches, so relative keys need no shift.
inline int keyScaleRoot (int key) { return keyIsMinor (key) ? (keyTonic (key) + 3) % 12 : keyTonic (key); }
// The key moved by `semis` (same mode).
inline int keyTransposed (int key, int semis) { return key < 0 ? key : (keyIsMinor (key) ? 12 : 0) + ((keyTonic (key) + semis) % 12 + 12) % 12; }

juce::String keyName (int key);        // "A MIN", "F# MAJ", "OFF" for -1
juce::String noteName (int pitchClass);   // "C", "C#", "D", "EB", ...

// The smallest shift (-6..+5 semitones; a tritone goes down) that puts the vocal's notes in the track key.
// Relative keys match: A minor -> C major is 0. Either key unknown -> 0.
int keyShift (int vocalKey, int trackKey);

// A key written in a file name (Splice-style: "_Amin", "_C#m", "_Gbmin.wav", "_F#maj", "_E_Min"), else -1.
// 1.8: AutoFind 1.2.2's reader (a bare note = major: "Vocal_F.wav" -> F MAJ). Legacy = the 1.7 reader (1.7 sessions keep it).
int keyFromFilename (const juce::String& fileName);
int keyFromFilenameLegacy (const juce::String& fileName);

struct KeyResult
{
    int key = -1;                       // best of the 24 keys, -1 = not enough sung notes to tell
    float confidence = 0.0f;            // correlation of the best key (0..1)
    float margin = 0.0f;                // how far ahead of the best key with other notes (small = could be a fifth away)
    float tuningCents = 0.0f;           // how far the singer sits from A = 440 (-50..+50)
    std::array<float, 12> chroma {};    // how much of each note the vocal sings (sums to 1), C..B
    std::array<float, numKeys> scores {};
};

// Monophonic pitch track (YIN, ~11 kHz) folded into a note histogram (weighted by loudness and steadiness,
// corrected for the singer's tuning), scored against major / minor key profiles. Offline, ~50 ms per 10 s.
KeyResult detectKey (const juce::AudioBuffer<float>& audio, double sr);

// 1.8: AutoFind 1.2.2's key model on the vocal (Source/AutoFind). key / confidence / margin / chroma / scores (= probabilities).
KeyResult detectKeyModel (const juce::AudioBuffer<float>& audio, double sr);

// Single-frame YIN pitch in Hz (0 = unvoiced) of mono `x` (n samples), for the tests' pitch checks.
double yinPitch (const float* x, int n, double sr, double minHz = 60.0, double maxHz = 1200.0, float* clarity = nullptr);

// Pitch the whole vocal by `semitones` keeping its length and timing (WSOLA stretch + resample) and its
// formants (cepstral envelope put back), so +5 doesn't chipmunk and -5 doesn't go boomy. Deterministic.
void pitchShiftKeepLength (const juce::AudioBuffer<float>& in, double sr, int semitones, juce::AudioBuffer<float>& out);
} // namespace ac
