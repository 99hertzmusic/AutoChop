// Copied unchanged from AutoFind 1.2.3 (~/Desktop/Business/Plugins/AutoFind/Source/Analysis.h, commit c13875c) for AutoChop 1.8
// key detection. There is no shared library: if AutoFind's key model or file-name reader changes, copy it again.
#pragma once
// AutoFind: key + tempo detection. Pure maths on a mono buffer (no JUCE audio classes), so the same code runs on the
// LEARN worker, on dropped files and in the benchmark. Not real-time: never call it on the audio thread.
//
// KEY: tuning-corrected spectral peaks per ~0.37 s frame -> a note-salience chroma (harmonics credited to their note) and a
// bass-root chroma (the bass line tells you the home note far more often than the top line) -> a small sequence network
// (KeyModel.h, 1.2) that scores all 24 keys the same way, key pair first, then major vs relative minor.
// TEMPO: spectral-flux onset envelope -> autocorrelation -> comb over 60..200 BPM with a 70-180 prior; a dropped loop
// also snaps to whole bars of its length, and a BPM in the file name wins if the audio agrees.
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace af
{
// profLoops (the default) is the small key network in KeyModel.h (1.0.1); profLoopsV1 the 1.0.0 linear model; the others are
// the published key profiles, kept for the benchmark comparison.
enum Profile { profLoops = 0, profEdma, profBgate, profTemperley, profKrumhansl, profShaath, profBraw, profMix, profLoopsV1, numProfiles };
inline const char* profileName (int p)
{
    static const char* n[] = { "loops (AutoFind)", "edma", "bgate", "temperley", "krumhansl", "shaath", "braw", "edma+bgate+temperley", "loops v1.0 (linear)" };
    return n[p >= 0 && p < numProfiles ? p : 0];
}

struct KeyOptions
{
    int profile = profLoops;
    int harmonics = 1;          // spectral peak counts towards f/h too (h = 1..harmonics)
    float bassWeight = 0.5f;    // bass chroma (peaks under bassMaxHz) added on top of the full chroma
    float bassMaxHz = 260.0f;
    float minHz = 40.0f, maxHz = 4000.0f;
    bool tuning = true;         // estimate tuning (A = 440 +- 50 cents) before folding to 12 notes
    bool compress = true;       // sqrt of peak magnitudes (quieter notes count more)
    float harmonicCut = 1.0f;   // a peak that sits on the 3rd / 5th / 6th / 7th harmonic of a lower peak counts this much (1 = off)
    float harmonicRatio = 0.1f; // ... if that lower peak is at least this loud relative to it
    std::vector<std::array<float, 27>>* frameDump = nullptr;   // dev / benchmark: receives the key model's per-frame input
};

struct KeyResult
{
    int root = -1;              // 0 = C .. 11 = B; -1 = not found
    bool minor = false;
    float confidence = 0.0f;    // 0..1: how sure (the winner + its relative, which shifts the same)
    float tuningCents = 0.0f;
    float tonality = 0.0f;      // 0 (noise / drums) .. 1 (clearly pitched)
    std::array<float, 12> chroma {};   // 0..1, C first
    std::array<float, 24> scores {};   // score per key: 0..11 major, 12..23 minor
    std::array<float, 24> prob {};     // the same as probabilities (sum 1): the key wheel
    // TWO GUESSES: the runner-up is the best key from ANOTHER pair (a key and its relative minor count as one).
    int altRoot = -1; bool altMinor = false;
    float pairSure = 0.0f, altSure = 0.0f;   // probability of each guess's pair
    std::array<float, 12> full {}, bass {};   // the two raw chromas (each 0..1) before they're combined
    std::array<float, 12> salience {};   // 1.2: note salience (harmonics credited to their note), 0..1
    std::array<float, 12> start {}, end {}, lowest {}, roots {};   // roots: bass notes (< 400 Hz) with harmonics given back to their fundamental
    std::array<float, 24> chords {};   // how long each triad sounds (major C..B, then minor C..B)
      // chroma of the first / last ~1.3 s (a loop usually starts on its home chord)
    bool valid() const { return root >= 0; }
};

struct TempoOptions
{
    double minBpm = 60.0, maxBpm = 200.0;
    double priorCentre = 120.0, priorOctaves = 0.7;    // log-normal tempo prior: 70..180 all likely, 120 most
    bool loopLength = false;    // the audio is a whole loop: snap to a whole number of bars of its length
    double filenameBpm = 0.0;   // BPM found in the file name (0 = none)
    double hostBpm = 0.0;       // the song tempo (0 = unknown): only used to settle half / double time
    float beatW[4] = { 1.0f, 0.4f, 0.0f, 0.4f };     // comb: autocorrelation at 1, 2, 3, 4 beats ...
    float halfW = 0.8f;                             // ... and at half a beat
};

struct TempoResult
{
    double bpm = 0.0;
    float confidence = 0.0f;    // 0..1
    int bars = 0;               // loopLength: whole bars at that tempo (0 = not a clean loop)
    bool fromFilename = false;
    bool valid() const { return bpm > 0.0; }
};

// Low-pass + decimate to ~11-12 kHz (an integer factor). Returns the new rate in outRate.
std::vector<float> downsample (const float* x, int n, double sr, double& outRate);

KeyResult detectKey (const std::vector<float>& mono, double rate, const KeyOptions& o = {});
TempoResult detectTempo (const std::vector<float>& mono, double rate, const TempoOptions& o = {});

// ── Hits (one-shots, drums) ─────────────────────────────────────────────────
// A drum hit has a pitch, not a key: the body of a kick / tom / 808 / clap after its click.
struct HitOptions { double skipMs = 30.0, maxBodyMs = 900.0, minHz = 28.0, maxHz = 700.0; int harmonics = 6; float flatten = 1.0f; };   // flatten 0..1: how much the quiet tail counts as much as the loud start
struct HitResult
{
    double midi = -1.0;       // e.g. 37.2 = a little above C#2; -1 = no pitch
    float clarity = 0.0f;     // 0..1: how clearly pitched the body is
    double hz() const { return midi < 0 ? 0.0 : 440.0 * std::pow (2.0, (midi - 69.0) / 12.0); }
    int pitchClass() const { return midi < 0 ? -1 : ((int) std::lround (midi) % 12 + 12) % 12; }
    bool valid() const { return midi >= 0; }
};
HitResult detectHitPitch (const std::vector<float>& mono, double rate, const HitOptions& o = {});

// What kind of audio this is: a single hit (one-shot), a drum loop, or tonal music (a key makes sense).
enum class Material { tonal = 0, oneShot, drumLoop };
struct MaterialInfo { Material kind = Material::tonal; float percussive = 0.0f, hitShare = 0.0f, hitShareAbove = 0.0f, hitAgreement = 0.0f; int strongNotes = 0; double onsetsPerSecond = 0.0; double seconds = 0.0; };
// key = detectKey's result for the same audio (its chroma says how many notes are really there).
MaterialInfo classifyMaterial (const std::vector<float>& mono, double rate, const KeyResult& key, float drumShare = 0.55f);
// A drum loop's pitch: the pitch of its most prominent pitched hits (usually the kick).
HitResult detectLoopHitPitch (const std::vector<float>& mono, double rate);

// Dev / benchmark only: the spectral peaks detectKey works from (freq Hz, magnitude per frame) + each frame's energy.
void keyFramePeaks (const std::vector<float>& mono, double rate, std::vector<std::vector<std::pair<float, float>>>& frames,
                    std::vector<float>& energy, double& hopSeconds);

// Key from a 12-bin chroma (also used by the live display while LEARN listens).
// One analysis frame for the 1.2 key model: note-salience chroma (12, max 1), bass-root chroma (12, max 1), loudness weight,
// onset (energy rise), 1 = sounding (0 = silent frame).
using KeyFrame = std::array<float, 27>;
// salience: the note-salience chroma; frames: the per-frame model input (without frames the loops profile falls back to
// the published-profile mix).
KeyResult keyFromChroma (const std::array<float, 12>& full, const std::array<float, 12>& bass, const KeyOptions& o,
                         const std::array<float, 12>& roots = {}, const std::array<float, 12>& salience = {},
                         const std::vector<KeyFrame>* frames = nullptr);

// "Loop_128_Fm.wav" -> 128; "90bpm" -> 90; 0 when there's no believable tempo (60..200) in the name.
double bpmFromFilename (const std::string& name);
// "Pad_F#m_120" -> root 6, minor. Returns false if no key in the name.
bool keyFromFilename (const std::string& name, int& root, bool& minor);
} // namespace af
