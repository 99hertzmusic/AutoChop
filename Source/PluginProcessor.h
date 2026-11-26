#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <optional>
#include <functional>
#include "Features.h"
#include "ChopCore.h"
#include "ChopEngine.h"
#include "Licence/Licence.h"

// AutoChop (1.2: an audio EFFECT for a vocal track, no MIDI in or out).
//   LIVE (default): the style's pattern runs over the incoming audio in time with the host.
//   GRAB: records N bars of the track from the next bar line (or a dropped file), slices it by syllable
//         and plays chopped patterns instead of the input.
// No free tier: without a trial or key the input passes through untouched (Features.h, ac::gate).
class AutoChopAudioProcessor : public juce::AudioProcessor,
                               private juce::AudioProcessorValueTreeState::Listener,
                               private juce::AsyncUpdater,
                               private juce::Timer
{
public:
    AutoChopAudioProcessor();
    ~AutoChopAudioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "AutoChop"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }    // never: audio out only
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }
    enum Mode { live = 0, grab = 1 };
    int mode() const { return juce::jlimit (0, 1, (int) pMode->load()); }
    void setMode (int m) { setChoice ("mode", m); }
    ac::Pattern& patternOf (ac::Snapshot& s) const { return mode() == live ? s.livePattern : s.pattern; }
    const ac::Pattern& patternOf (const ac::Snapshot& s) const { return mode() == live ? s.livePattern : s.pattern; }

    // ── GRAB from the track ────────────────────────────────────────────────
    enum GrabState { grabIdle = 0, grabArmed, grabRecording, grabDone, grabCancelled };
    bool armGrab();                              // message thread: GRAB pressed (again = cancel)
    void cancelGrab();
    void serviceGrab();                          // message thread (timer): a finished grab -> slices + pattern
    std::atomic<int> grabState { grabIdle };
    std::atomic<float> grabProgress { 0.0f };
    std::atomic<int> grabBarsUi { 2 };
    juce::String takeMessage() { const juce::SpinLock::ScopedLockType l (msgLock); auto m = pendingMessage; pendingMessage = {}; return m; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    // ── Licence ─────────────────────────────────────────────────────────────
    hz::Licence licence { ac::licenceProduct };
    hz::LicenceInfo licenceInfo;                 // message thread
    std::atomic<bool> unlocked { false };        // audio thread reads this
    std::atomic<int> licenceVersion { 0 };       // bumps on every change, so open editors can follow
    void setLicenceInfo (const hz::LicenceInfo& i) { licenceInfo = i; unlocked.store (i.unlocked()); ++licenceVersion; }
    std::unique_ptr<hz::LicenceWatcher> licenceWatcher;   // picks up keys saved by other instances / trial expiry

    // ── Loop + pattern (message thread) ────────────────────────────────────
    bool loadFile (const juce::File& f, juce::String& error);
    bool loadAudio (const juce::AudioBuffer<float>& audio, double rate, const juce::String& name,
                    const juce::String& path, std::optional<uint32_t> seed = {}, double knownBpm = 0.0);
    void chop();                                 // CHOP key: new random pattern in the current style
    void chopWithSeed (uint32_t seed);
    void regenerateIfNeeded();                   // style / bars changed -> same seed, new pattern
    void setLoopBpm (double bpm);                // 0 = back to the detected tempo
    ac::Snapshot::Ptr getSnapshot() const;

    // ── Manual editing (message thread). Every change can be undone (UNDO on the screen). ──
    // A drag calls with undoable = true once at the start, then false while it moves.
    bool moveMarker (int slice, int newStart, bool undoable = true);
    int  addMarker (int sample);                 // new slice index or -1
    bool removeMarker (int slice);
    bool setSliceCount (int n);                  // re-slices to n and re-rolls the pattern (same seed + style)
    bool resetSlices();                          // back to the detected slices
    bool addChop (int step, int slice);
    bool removeChops (int step);
    bool moveChop (int eventIndex, int step, bool undoable = true);
    bool editChop (int eventIndex, const std::function<void (ac::Event&)>& change, bool undoable = true);
    bool undo();
    bool canUndo() const { return ! undoStack.empty(); }
    void audition (int slice) { auditionReq.store (slice); }   // plays the slice once (audio thread picks it up)
    bool ensureStretched (double hostBpm);       // synchronous (render + tests)

    // Render one loop of the pattern exactly as it plays (second pass, so echo / reverb tails wrap).
    bool render (juce::AudioBuffer<float>& out, double sampleRate, double bpm);
    juce::File renderToFile (const juce::File& target, juce::String& error);
    juce::String suggestedFileName() const;
    double renderBpm() const;
    double renderRate() const;

    // ── UI feedback ─────────────────────────────────────────────────────────
    std::atomic<double> uiBpm { 120.0 }, uiPpq { 0.0 };
    std::atomic<bool> uiPlaying { false };
    std::atomic<int> uiEvent { -1 };
    std::atomic<float> uiPeak { 0.0f };

    // ── Test hooks ─────────────────────────────────────────────────────────
    ac::ChopEngine& engineForTest() { return engine; }
    void collectGarbage();

private:
    juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void timerCallback() override { serviceGrab(); }
    void say (const juce::String& m) { const juce::SpinLock::ScopedLockType l (msgLock); pendingMessage = m; }
    juce::SpinLock msgLock;
    juce::String pendingMessage;
    // Grab (audio thread writes the buffer only while armed / recording; message thread owns it otherwise).
    juce::AudioBuffer<float> grabBuf;
    juce::int64 grabLen = 0, grabPos = 0;
    double grabBpm = 0.0, grabNextPpq = 0.0, grabBeats = 8.0;
    int grabBars = 2;
    void runGrab (const juce::AudioBuffer<float>& in, int n, double ppq, double bpm, bool playing, double barBeats, std::optional<double> lastBar);
    // Wet / passthrough crossfade (two smoothing stages): 0 = input untouched, 1 = AutoChop's output.
    float wet = -1.0f, wetM = 0.0f, wetCoef = 0.01f;
    int lastMode = -1;
    std::vector<float> scratchL, scratchR, inCopyL, inCopyR;
    void parameterChanged (const juce::String&, float) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override { regenerateIfNeeded(); collectGarbage(); }
    void publish (ac::Snapshot::Ptr s);
    ac::Snapshot::Ptr copyCurrent() const;
    ac::EngineParams readParams() const;
    friend class StretchWorker;
    void runStretch();

    std::atomic<float>* pStyle = nullptr; std::atomic<float>* pBars = nullptr; std::atomic<float>* pPitch = nullptr;
    std::atomic<float>* pTone = nullptr; std::atomic<float>* pSwing = nullptr; std::atomic<float>* pGate = nullptr;
    std::atomic<float>* pSpace = nullptr; std::atomic<float>* pMix = nullptr; std::atomic<float>* pSync = nullptr;
    std::atomic<float>* pMove = nullptr; std::atomic<float>* pMoveShape = nullptr; std::atomic<float>* pMode = nullptr;

    std::vector<ac::Snapshot::Ptr> undoStack;    // message thread (under editLock): whole snapshots (audio is shared, not copied)
    void pushUndo (const ac::Snapshot& s);
    bool applyEdit (bool undoable, const std::function<bool (ac::Snapshot&)>& change, bool needsAudio = true);
    void setChoice (const char* id, int index);
    std::atomic<int> auditionReq { -1 };

    juce::CriticalSection editLock;              // writers (message thread, stretch worker, setState)
    mutable juce::SpinLock swapLock;             // guards `current` (the audio thread only try-locks)
    ac::Snapshot::Ptr current;
    ac::Snapshot::Ptr active;                    // audio thread's copy
    juce::CriticalSection garbageLock;
    juce::ReferenceCountedArray<ac::Snapshot> garbage;
    juce::ReferenceCountedArray<ac::AudioData> dataGarbage;

    ac::ChopEngine engine;
    double sr = 44100.0;
    double freePpq = 0.0;
    std::atomic<double> stretchRequest { 0.0 };
    std::unique_ptr<juce::Thread> worker;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoChopAudioProcessor)
};
