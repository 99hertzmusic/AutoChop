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
};

class ChopEngine
{
public:
    void prepare (double sampleRate);
    void reset();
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
        juce::int64 age = 0;
    };
    void startVoice (const Snapshot& s, const EngineParams& p, int eventIndex, double bpm);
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
    float sMix = 1.0f, sSpace = 0.0f, sCut = 0.0f, smooth = 0.001f;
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
