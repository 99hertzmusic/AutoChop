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

// AutoChop: drop in a vocal loop (or RECORD bars from a side-chained track), it slices it and plays
// chopped patterns in a style, locked to the host tempo. Instrument with AUDIO output only: it never makes
// MIDI (held MIDI notes only transpose). The side chain is only recorded, never heard.
// No free tier: without a trial or key it outputs silence (Features.h, ac::gate).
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
    bool acceptsMidi() const override { return true; }      // optional: held notes transpose
    bool producesMidi() const override { return false; }    // never: audio out only
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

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

    // ── RECORD from the side chain (GRAB): N bars from the next bar line ───
    enum GrabState { grabIdle = 0, grabArmed, grabRecording, grabDone, grabCancelled };
    bool sidechainConnected() const;             // a side-chain input is enabled by the host
    bool armGrab();                              // message thread: RECORD pressed (again = cancel)
    void cancelGrab();
    void serviceGrab();                          // message thread (timer): a finished grab -> slices + pattern
    std::atomic<int> grabState { grabIdle };
    std::atomic<float> grabProgress { 0.0f };
    std::atomic<int> grabBarsUi { 2 };
    juce::String takeMessage() { const juce::SpinLock::ScopedLockType l (msgLock); auto m = pendingMessage; pendingMessage = {}; return m; }
    void chop();                                 // CHOP key: new random pattern in the current style
    // 1.5: slice picker for every new pattern (2 = spread; tests set 1 to reproduce 1.4 / 1.0 exactly).
    std::atomic<int> pickerForNew { ac::pickerSpread };
    ac::Picks picks() const { ac::Picks p; p.version = pickerForNew.load(); return p; }
    void chopWithSeed (uint32_t seed);
    // SLICES: new slices, same rhythm. RHYTHM: new rhythm, same slices. Both keep locked chops; both undo.
    bool swapSlices (std::optional<uint32_t> seed = {});
    bool newRhythm (std::optional<uint32_t> seed = {});
    // 1.8.1 STUTTER FILL (one key): the first strong word on a smooth re-trigger ramp, then whole with the echo (4 bars).
    bool stutterFill (bool slowing = true);

    // STYLE picked on the panel: sets the style + its SWING / SPACE / MOVE, and its CHOP SIZE unless the user
    // has set CHOP SIZE by hand (then it stays; "use the style's size" hands it back).
    void pickStyle (int style);
    void setSizeByHand (int size);
    void followStyleSize();
    std::atomic<bool> sizeHeld { false };
    std::atomic<float> uiScale { 1.0f };   // 1.5: the window size (saved with the session)

    // ── MY RHYTHMS: saved rhythms (JSON in Music/99Hertz/AutoChop/Rhythms) ──
    static juce::File rhythmFolder();
    juce::Array<juce::File> rhythmFiles() const;
    juce::var rhythmToJson (const juce::String& name) const;
    bool saveRhythm (const juce::String& name, juce::String& error);
    bool applyRhythm (const juce::var& json, juce::String& error);   // onto the loaded vocal (undoable)
    bool loadRhythm (const juce::File& f, juce::String& error);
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
    // 1.8 multi-select: one change on several chops (one UNDO step); SYL / WORD (MIXED); remove several.
    bool editChops (const std::vector<int>& eventIndices, const std::function<void (ac::Event&)>& change, bool undoable = true);
    bool setChopsWord (const std::vector<int>& eventIndices, bool word);
    bool removeChopsAt (const std::vector<int>& eventIndices);
    bool undo();
    bool canUndo() const { return ! undoStack.empty(); }
    bool redo();
    bool canRedo() const { return ! redoStack.empty(); }
    // Call BEFORE a knob / key / style change from the panel, so UNDO can put it back.
    void pushUndoNow();
    // plays the slice once (audio thread picks it up); word = the whole word around it (MIXED)
    void audition (int slice, bool word = false) { auditionReq.store (slice < 0 ? -1 : slice | (word ? 0x10000 : 0)); }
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
    std::atomic<bool> uiGateOpen { true };   // 1.8: false = PLAY off, or PATTERN ON NOTES with no note held (the chops are silent)

    // ── Test hooks ─────────────────────────────────────────────────────────
    ac::ChopEngine& engineForTest() { return engine; }
    void collectGarbage();

private:
    juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void timerCallback() override { serviceGrab(); }
    void say (const juce::String& m) { const juce::SpinLock::ScopedLockType l (msgLock); pendingMessage = m; }
    juce::SpinLock msgLock;
    juce::String pendingMessage;
    // Grab (audio thread writes the buffer only while armed / recording; the message thread owns it otherwise).
    juce::AudioBuffer<float> grabBuf;
    juce::int64 grabLen = 0, grabPos = 0;
    double grabBpm = 0.0, grabNextPpq = 0.0, grabBeats = 8.0;
    int grabBars = 2;
    void runGrab (const juce::AudioBuffer<float>& in, int numIn, int n, double ppq, double bpm, bool playing, double barBeats, std::optional<double> lastBar);
    void parameterChanged (const juce::String&, float) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override { regenerateIfNeeded(); collectGarbage(); }
    void publish (ac::Snapshot::Ptr s);
    static void rebuildWords (ac::Snapshot& s);   // 1.8 MIXED
    ac::Pattern makePattern (const ac::Snapshot& s, int style, int bars, uint32_t seed, const ac::Picks& pk) const;
    ac::Snapshot::Ptr copyCurrent() const;
    ac::EngineParams readParams() const;
    friend class StretchWorker;
    void runStretch();
public:
    // 1.4 FORMANT: makes the formant-moved copies the current pattern + PITCH need (background thread; tests call it).
    bool ensureVariants();
    // 1.4 EXPORT SLICES: every slice as its own WAV in Music/99Hertz/AutoChop/Slices/<vocal>/ (returns the folder).
    juce::File exportSlices (juce::String& error, const juce::File& baseFolder = {});
    int keysMode() const { return juce::jlimit (0, ac::numKeysModes - 1, (int) pKeys->load()); }
    // 1.7 TRACK KEY: finds the vocal's key (once per vocal) and pitches the whole vocal into the track's key
    // (background thread; render / export / tests call it directly). True when the source matches the settings.
    bool ensureKeyShift();
    int trackKeyParam() const { return (int) std::lround (pTrackKey->load()) - 1; }    // -1 = OFF
    int vocalKeyParam() const { return (int) std::lround (pVocalKey->load()) - 1; }    // -1 = AUTO (detected)
    int keyNudgeParam() const { return (int) std::lround (pKeyNudge->load()); }
    bool keyOnParam() const { return pKeyOn->load() > 0.5f; }   // 1.8 TRACK KEY on / off
    bool playParam() const { return pPlay->load() > 0.5f; }     // 1.8 PLAY
    // 1.8: the found key may be wrong (the UI says CHECK IT). Model: below 0.5 the key pair was right ~half the time on
    // the vocal benchmark (above: ~85 %). 1.7 detector: lead over the next key < 0.08.
    static bool keyNeedsCheck (const ac::Snapshot& s) { return s.detectedKey >= 0 && ! s.keyFromName && s.keyConfidence < (s.keyMethod == 1 ? 0.08f : 0.5f); }
    // The vocal's key as it plays before the shift (your pick, else the detected one, plus a tape-style SPEED). -1 unknown.
    int vocalKeyNow (const ac::Snapshot& s) const;
    int wantedKeyShift (const ac::Snapshot& s) const;   // TRACK KEY match + the -/+ keys, -12..+12
private:

    std::atomic<float>* pStyle = nullptr; std::atomic<float>* pBars = nullptr; std::atomic<float>* pPitch = nullptr;
    std::atomic<float>* pTone = nullptr; std::atomic<float>* pSwing = nullptr; std::atomic<float>* pGate = nullptr;
    std::atomic<float>* pSpace = nullptr; std::atomic<float>* pMix = nullptr; std::atomic<float>* pSync = nullptr;
    std::atomic<float>* pMove = nullptr; std::atomic<float>* pMoveShape = nullptr; std::atomic<float>* pSize = nullptr; std::atomic<float>* pFade = nullptr;
    // 1.4
    std::atomic<float>* pFormant = nullptr; std::atomic<float>* pChipmunk = nullptr; std::atomic<float>* pFills = nullptr;
    std::atomic<float>* pFillType = nullptr; std::atomic<float>* pFillEvery = nullptr; std::atomic<float>* pFillLen = nullptr;
    std::atomic<float>* pRandom = nullptr; std::atomic<float>* pKeys = nullptr; std::atomic<float>* pKeyPlay = nullptr; std::atomic<float>* pKeyChoke = nullptr;
    std::atomic<float>* pSpeed = nullptr; std::atomic<float>* pKeepPitch = nullptr;   // 1.6
    std::atomic<float>* pTrackKey = nullptr; std::atomic<float>* pVocalKey = nullptr; std::atomic<float>* pKeyNudge = nullptr;   // 1.7
    std::atomic<float>* pKeyOn = nullptr; std::atomic<float>* pPlay = nullptr;   // 1.8
    std::array<bool, 128> gateNotes {};   // 1.8 PATTERN ON NOTES: notes held now (audio thread)
    bool lastGateMode = false;
    struct KeyEvent { int at, note; float velocity; bool on; };
    std::array<KeyEvent, 128> keyEvents {};
    int sizeParam() const { return juce::jlimit (0, ac::numSizes - 1, (int) pSize->load()); }
    float speedParam() const { return ac::speedFor ((int) pSpeed->load()); }
    bool keepPitchParam() const { return pKeepPitch->load() > 0.5f; }
    // 1.6: the source at the current SPEED (shares `original` at 1x).
    static ac::AudioData::Ptr makeSpeedSource (const ac::AudioData::Ptr& original, float speed, bool keepPitch);
    static std::vector<ac::Slice> speedSlices (const ac::AudioData& original, const ac::AudioData& played, double loopBpm, float speed, int size, int count);
    static std::vector<ac::Slice> speedSlices (const ac::Snapshot& s, int size, int count);

    // UNDO / REDO history (message thread, under editLock): the whole snapshot (audio is shared, not copied)
    // plus every parameter, so knob, key and style changes undo too. 100 steps.
    struct UndoEntry { ac::Snapshot::Ptr snap; std::vector<float> params; };
    std::vector<UndoEntry> undoStack, redoStack;
    void pushUndo (const ac::Snapshot& s);
    UndoEntry captureNow (const ac::Snapshot& s) const;
    void restore (const UndoEntry& e);
    bool applyEdit (bool undoable, const std::function<bool (ac::Snapshot&)>& change);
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
    std::array<int, 16> held {}; int numHeld = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoChopAudioProcessor)
};
