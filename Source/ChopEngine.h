#pragma once
// AutoChop playback engine: plays a pattern of slices locked to a beat clock (host PPQ or the
// standalone clock). The same code renders DRAG OUT / SAVE WAV, so the file always matches what plays.

#include <juce_audio_basics/juce_audio_basics.h>
#include "ChopCore.h"
#include <array>

namespace ac
{
struct AudioData : juce::ReferenceCountedObject
{
    using Ptr = juce::ReferenceCountedObjectPtr<AudioData>;
    juce::AudioBuffer<float> buf;
    double rate = 44100.0;
};

// Everything the audio thread needs, swapped in whole (never edited once published).
struct Snapshot : juce::ReferenceCountedObject
{
    using Ptr = juce::ReferenceCountedObjectPtr<Snapshot>;
    AudioData::Ptr source;              // the loaded loop (quantised to 24-bit so sessions restore bit-exact)
    AudioData::Ptr stretched;           // source time-stretched to `stretchedBpm` (STRETCH mode), may be null
    double stretchedBpm = 0.0;
    std::vector<Slice> slices;
    int sliceSize = sizeSyllable;       // CHOP SIZE the slices were made at
    Pattern pattern;
    double loopBpm = 120.0, detectedBpm = 0.0;
    int loopBeats = 4;
    float norm = 1.0f;                  // playback gain: loudest peak at -5 dBFS
    juce::String name, path;
    bool hasAudio() const { return source != nullptr && source->buf.getNumSamples() > 0 && ! slices.empty(); }
};

struct EngineParams
{
    float pitch = 0.0f;     // semitones
    float tone = 0.0f;      // -100 (dark) .. +100 (thin), 0 = off
    float swing = 50.0f;    // MPC %
    float gate = 100.0f;    // % of each chop's length
    float space = 0.0f;     // % send to echo + reverb
    float mix = 100.0f;     // % chops vs the original loop
    int sync = syncStretch;
    int transpose = 0;      // from held MIDI notes
    float move = 0.0f;      // % stutter movement (pan + volume on repeats), 0 = none
    int moveShape = moveAuto;
    float fade = 0.0f;      // % FADE: 0 = the 1.0 / 1.1 edges; up = softer, curved edges + chops ring into empty steps
};

class ChopEngine
{
public:
    void prepare (double sampleRate);
    void reset();
    // Plays one slice now, whole (click a slice on the screen to hear it). Audio thread.
    void audition (const Snapshot* snap, const EngineParams& p, int slice, double bpm);
    // Adds into nothing: writes n samples to L / R.
    void process (const Snapshot* snap, const EngineParams& p, float* L, float* R, int n,
                  double ppq, double bpm, bool playing);

    // Test hooks (not real-time safe when set).
    struct Trigger { juce::int64 sample; int event; double ppq; };
    std::vector<Trigger>* log = nullptr;
    juce::int64 totalSamples = 0;     // samples processed since reset
    int playingEvent() const { return currentEvent; }

private:
    struct Voice
    {
        bool active = false, releasing = false;
        AudioData::Ptr data;
        double pos = 0.0, rate = 1.0, a = 0.0, b = 0.0;
        int dir = 1;
        juce::int64 gateLeft = 0;
        int fadeIn = 0, fadeInLen = 1;
        float level = 1.0f, rel = 1.0f, relStep = 0.0f;
        float chokeStep = 0.0f, gateStep = 0.0f, endFade = 1.0f;   // this chop's own edges (FADE)
        bool curve = false;                         // equal-power (sine) edges instead of straight ones
        double startBeat = -1.0; juce::uint64 sig = 0;   // which chop this is, exactly (catch-up)
        float gL = 1.0f, gR = 1.0f;                 // pan (exactly 1, 1 when centred)
        bool gater = false;                         // 1/32 volume chop (MOVE shape GATER)
        float gaterLow = 1.0f, gaterEnv = 1.0f;
        double gaterPeriod = 1.0, gaterPos = 0.0;
        juce::int64 age = 0;
    };
    // sub / nsub: which hit of a per-chop REPEAT this is (0 / 1 when the chop has no repeat).
    void startVoice (const Snapshot& s, const EngineParams& p, int eventIndex, int sub, int nsub, double bpm);
    void startVoiceFor (const Snapshot& s, const EngineParams& p, const Event& e, int rep, int run, int gateTicks, double bpm, int ringTicks = 0,
                        juce::int64 elapsed = 0);
    // After an edit / a jump / starting mid-song: start the chop that should be sounding right now, part-way in,
    // exactly where it would be if it had been playing all along (so nothing "jumps out" of time).
    void catchUp (const Snapshot& s, const EngineParams& p, double nowPpq, double bpm, bool chokeOthers);
    static juce::uint64 patternHash (const Snapshot& s);
    static juce::uint64 chopSig (const Event& e, int rep, int run, int gateTicks, int ringTicks);
    const Snapshot* lastSnap = nullptr;
    double nextStartBeat = -1.0;
    juce::uint64 lastHash = 0;
    void renderSpan (const Snapshot* s, const EngineParams& p, float* L, float* R, int from, int to, double bpm);
    static float read (const juce::AudioBuffer<float>& b, int ch, double pos);

    double sr = 48000.0;
    std::array<Voice, 8> voices;
    juce::int64 voiceCounter = 0;
    int currentEvent = -1;

    // Clock
    bool anchorValid = false, wasPlaying = false;
    double anchorPpq = 0.0, anchorBpm = 120.0;
    juce::int64 sinceAnchor = 0;

    // Smoothed controls
    float sMix = 1.0f, sSpace = 0.0f, sCut = 0.0f, smooth = 0.001f, gaterSmooth = 0.01f;
    // Tone: TPT state-variable low-pass then high-pass
    struct Svf { float ic1 = 0, ic2 = 0; };
    Svf lp[2], hp[2];
    float lpG = 1.0f, hpG = 0.0f, lastLpHz = -1.0f, lastHpHz = -1.0f;
    // Echo (dotted 1/8) + reverb on the SPACE send
    std::vector<float> dl[2];
    int dlPos = 0;
    float dlTime = 0.0f, echoLp[2] = {};
    juce::Reverb reverb;
    std::vector<float> sendL, sendR;
};
} // namespace ac
