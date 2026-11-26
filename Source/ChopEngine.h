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
    Pattern pattern;                    // GRAB: chops of the loaded / grabbed audio
    Pattern livePattern;                // LIVE: the pattern run over the incoming audio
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
};

class ChopEngine
{
public:
    void prepare (double sampleRate);
    void reset();
    // Plays one slice now, whole (click a slice on the screen to hear it). Audio thread.
    void audition (const Snapshot* snap, const EngineParams& p, int slice, double bpm);
    // LIVE mode (1.2): the pattern runs over the incoming audio (zero latency). Steps with a chop let the
    // input through (a gate, smooth edges); repeats re-trigger a piece of the input just heard (rolling
    // buffer, captured where the run started); empty steps are gated off. MIX blends the untouched input back in.
    void processLive (const Pattern& pat, int style, const EngineParams& p, const float* inL, const float* inR,
                      float* L, float* R, int n, double ppq, double bpm, bool playing);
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
        float gL = 1.0f, gR = 1.0f;                 // pan (exactly 1, 1 when centred)
        bool gater = false;                         // 1/32 volume chop (MOVE shape GATER)
        float gaterLow = 1.0f, gaterEnv = 1.0f;
        double gaterPeriod = 1.0, gaterPos = 0.0;
        juce::int64 age = 0;
        bool ring = false;                          // LIVE repeat: reads the rolling input buffer (a, b, pos = absolute samples)
    };
    struct Move { float pan = 0.0f, gainDb = 0.0f; bool gater = false; float gaterLow = 1.0f; double gaterPeriod = 1.0; };
    static Move moveFor (int style, const EngineParams& p, int rep, int run, double bpm, double sr);
    void startLive (const Pattern& pat, int style, const EngineParams& p, int idx, int sub, int nsub, int offset, double bpm);
    void renderSpanLive (const EngineParams& p, const float* inL, const float* inR, float* L, float* R, int from, int to);
    float readRing (const std::vector<float>& r, double pos) const;
    // LIVE state
    std::vector<float> ringL, ringR;
    juce::int64 ringMask = 0, liveClock = 0;
    struct LiveGate { float gL = 0, gR = 0, mL = 0, mR = 0, tL = 0, tR = 0; juce::int64 gateLeft = 0; bool gater = false;
                      float gaterLow = 1.0f, gaterEnv = 1.0f; double gaterPeriod = 1.0, gaterPos = 0.0; } lg;
    std::vector<juce::int64> captureAt;            // per event: where its run's first hit started (absolute sample)
    juce::int64 rollCapture = -1;
    const void* captureFor = nullptr;
    float edge = 0.1f;
    bool reverbBusy = false;
    // sub / nsub: which hit of a per-chop REPEAT this is (0 / 1 when the chop has no repeat).
    void startVoice (const Snapshot& s, const EngineParams& p, int eventIndex, int sub, int nsub, double bpm);
    void startVoiceFor (const Snapshot& s, const EngineParams& p, const Event& e, int rep, int run, int gateTicks, double bpm);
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
