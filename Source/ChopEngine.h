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
    AudioData::Ptr source;              // the loop the chops play: `original` at SPEED (the same object at 1x)
    AudioData::Ptr original;            // 1.6: the loaded loop (quantised to 24-bit so sessions restore bit-exact; what's saved)
    float speed = 1.0f;                 // 1.6 SPEED the source was made at
    bool keepPitch = false;             //   ... and whether it kept its pitch (time-stretch) or went up/down like tape
    double contentBpm() const { return loopBpm * speed; }   // the tempo of what's in `source` (the slicer's beat)
    AudioData::Ptr stretched;           // source time-stretched to `stretchedBpm` (STRETCH mode), may be null
    double stretchedBpm = 0.0;
    std::vector<Slice> slices;
    int sliceSize = sizeSyllable;       // CHOP SIZE the slices were made at
    // 1.8 MIXED: `slices` are the syllables; wordOf[i] = the word syllable i is in, words = those words (empty when not
    // MIXED). wordsFor = the syllable edges they were found for (the processor regroups when the syllables change).
    std::vector<int> wordOf;
    std::vector<Slice> words;
    std::vector<int> wordsFor;
    bool mixed() const { return sliceSize == sizeMixed && wordOf.size() == slices.size() && ! words.empty(); }
    // What a chop plays: its syllable, or (a WORD chop in MIXED) the whole word around it.
    const Slice& sliceFor (const Event& e) const
    {
        const int i = juce::jlimit (0, (int) slices.size() - 1, e.slice);
        if (e.word && mixed()) { const int w = wordOf[(size_t) i]; if (w >= 0 && w < (int) words.size()) return words[(size_t) w]; }
        return slices[(size_t) i];
    }
    Pattern pattern;
    int picker = pickerSpread;          // 1.5 slice picker the pattern was made with (1 = a 1.4-or-older session: RANDOM as before)
    std::vector<Pattern> fills;         // 1.4 FILLS: one-bar variations (see makeFills), made when the pattern changes
    // 1.4 FORMANT: the loop with its formants moved, one per total pitch used (key = semitones x 4), on the
    // buffer it was made from (base = the stretch tempo, or 0 for the original). Made in the background.
    struct Variant { int key = 0; double base = 0.0; float shift = 0.0f; AudioData::Ptr data; };
    std::vector<Variant> variants;
    // 1.7 TRACK KEY: `source` pitched by keySemis (same length, formants kept); `unshifted` is what it was made
    // from (null = source isn't shifted). The key is found on `original` in the background (-2 = not yet, -1 = none).
    AudioData::Ptr unshifted;
    int keySemis = 0;
    int keyMethod = 2;                  // 1.8: 2 = AutoFind's reader + detector; 1 = 1.7's (a 1.7 session with its key on keeps it)
    int detectedKey = -2;
    bool keyFromName = false;           // the file name said the key (Splice-style "_Amin"), so no guessing
    float keyConfidence = 0.0f;         // the found key's lead over the next-best key with other notes (1 = from the name)
    std::array<float, 12> chroma {};    // how much of each note the vocal sings (C..B), for the screen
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
    // 1.4
    float formant = 0.0f;   // semitones the formants move
    bool chipmunk = true;   // formants follow the pitch (the classic pitched-up garage sound); off = natural voice
    bool fills = false; int fillType = fillAuto, fillEvery = 4; bool fillHalf = true;
    float random = 0.0f;    // % RANDOM
    float speedSemis = 0.0f;   // 1.6: pitch the tape-style SPEED added to the vocal (2x = +12); CHIPMUNK off keeps the voice
    bool keyHold = false, keyChoke = true;
    // 1.8 PLAY off / PATTERN ON NOTES with no note held: the chops fade out (and back in) but the pattern keeps its place.
    bool gateOpen = true;
};

class ChopEngine
{
public:
    void prepare (double sampleRate);
    void reset();
    // Plays one slice now, whole (click a slice on the screen to hear it). Audio thread.
    void audition (const Snapshot* snap, const EngineParams& p, int slice, double bpm, bool word = false);
    // 1.4 PLAY ON KEYBOARD (audio thread): a key plays a slice (velocity 0..1); key up lets it go (HOLD mode).
    void noteOn (const Snapshot* snap, const EngineParams& p, int slice, float velocity, int note, double bpm);
    void noteOff (int note);
    // Which formant shift a chop at this total pitch needs (0 = none), shared with the background renderer.
    static float formantShiftFor (const EngineParams& p, double totalSemis) { return p.chipmunk ? p.formant : p.formant - (float) totalSemis - p.speedSemis; }
    static int formantKey (double totalSemis) { return (int) std::lround (totalSemis * 4.0); }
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
        int note = -1;                              // KEYS: the key that plays it
        bool gated = true;                          // 1.8: false = played by hand (a key, a click): PLAY / PATTERN ON NOTES don't mute it
        bool tape = false; double tapeT = 0.0, tapeLen = 1.0;   // FILLS tape stop
        float gL = 1.0f, gR = 1.0f;                 // pan (exactly 1, 1 when centred)
        bool gater = false;                         // 1/32 volume chop (MOVE shape GATER)
        float gaterLow = 1.0f, gaterEnv = 1.0f;
        double gaterPeriod = 1.0, gaterPos = 0.0;
        juce::int64 age = 0;
    };
    // sub / nsub: which hit of a per-chop REPEAT this is (0 / 1 when the chop has no repeat).
    void startVoice (const Snapshot& s, const EngineParams& p, int eventIndex, int sub, int nsub, double bpm,
                     const Pattern* pat = nullptr, const Vary* vary = nullptr);
    bool inFill (const EngineParams& p, double beat) const;
    int fillIndex (const Snapshot& s, const EngineParams& p, juce::int64 bar) const;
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
    float gateG = 1.0f, gateUp = 0.01f, gateDown = 0.001f;   // 1.8 PLAY / PATTERN ON NOTES gate (2 ms in, 12 ms out)
    // Tone: TPT state-variable low-pass then high-pass
    struct Svf { float ic1 = 0, ic2 = 0; };
    Svf lp[2], hp[2];
    Svf hlp[2], hhp[2];   // 1.8: TONE for hand-played chops while the gate is moving / shut
    int handTail = 0;
    float lpG = 1.0f, hpG = 0.0f, lastLpHz = -1.0f, lastHpHz = -1.0f;
    // Echo (dotted 1/8) + reverb on the SPACE send
    std::vector<float> dl[2];
    int dlPos = 0;
    float dlTime = 0.0f, echoLp[2] = {};
    juce::Reverb reverb;
    std::vector<float> sendL, sendR;
};
} // namespace ac
