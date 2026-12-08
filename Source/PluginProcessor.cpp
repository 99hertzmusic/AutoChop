#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "KeyShift.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>

static constexpr int stateMagic = 0x31484341;   // "ACH1"
static constexpr double q24 = 8388607.0;

// Background thread: time-stretches the loop when the host tempo changes (STRETCH mode).
class StretchWorker : public juce::Thread
{
public:
    explicit StretchWorker (AutoChopAudioProcessor& p) : juce::Thread ("AutoChop stretch"), proc (p) {}
    void run() override
    {
        while (! threadShouldExit())
        {
            wait (20);   // polls: the audio thread only sets an atomic (never signals or locks)
            if (! threadShouldExit()) proc.runStretch();
        }
    }
private:
    AutoChopAudioProcessor& proc;
};

AutoChopAudioProcessor::AutoChopAudioProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                                       .withInput ("Side Chain", juce::AudioChannelSet::stereo(), false)),
      apvts (*this, nullptr, "AutoChopState", createParameterLayout())
{
    pStyle = apvts.getRawParameterValue ("style");
    pBars  = apvts.getRawParameterValue ("bars");
    pPitch = apvts.getRawParameterValue ("pitch");
    pTone  = apvts.getRawParameterValue ("tone");
    pSwing = apvts.getRawParameterValue ("swing");
    pGate  = apvts.getRawParameterValue ("gate");
    pSpace = apvts.getRawParameterValue ("space");
    pMix   = apvts.getRawParameterValue ("mix");
    pSync  = apvts.getRawParameterValue ("sync");
    pMove  = apvts.getRawParameterValue ("move");
    pMoveShape = apvts.getRawParameterValue ("moveShape");
    pSize = apvts.getRawParameterValue ("size");
    pFade = apvts.getRawParameterValue ("fade");
    pFormant = apvts.getRawParameterValue ("formant"); pChipmunk = apvts.getRawParameterValue ("chipmunk");
    pFills = apvts.getRawParameterValue ("fills"); pFillType = apvts.getRawParameterValue ("fillType");
    pFillEvery = apvts.getRawParameterValue ("fillEvery"); pFillLen = apvts.getRawParameterValue ("fillLen");
    pRandom = apvts.getRawParameterValue ("random"); pKeys = apvts.getRawParameterValue ("keys");
    pKeyPlay = apvts.getRawParameterValue ("keyPlay"); pKeyChoke = apvts.getRawParameterValue ("keyChoke");
    pSpeed = apvts.getRawParameterValue ("speed"); pKeepPitch = apvts.getRawParameterValue ("keepPitch");
    pTrackKey = apvts.getRawParameterValue ("trackKey"); pVocalKey = apvts.getRawParameterValue ("vocalKey"); pKeyNudge = apvts.getRawParameterValue ("keyNudge");
    pKeyOn = apvts.getRawParameterValue ("keyOn"); pPlay = apvts.getRawParameterValue ("play");
    apvts.addParameterListener ("size", this);
    apvts.addParameterListener ("style", this);
    apvts.addParameterListener ("bars", this);

    current = new ac::Snapshot();
    garbage.add (current);
    setLicenceInfo (licence.check());
    licenceWatcher = std::make_unique<hz::LicenceWatcher> (licence, licenceInfo, [this] (const hz::LicenceInfo& i) { setLicenceInfo (i); });
    engine.prepare (sr);
    worker = std::make_unique<StretchWorker> (*this);
    worker->startThread (juce::Thread::Priority::low);
    startTimerHz (20);
}

AutoChopAudioProcessor::~AutoChopAudioProcessor()
{
    stopTimer();
    cancelPendingUpdate();
    apvts.removeParameterListener ("style", this);
    apvts.removeParameterListener ("bars", this);
    apvts.removeParameterListener ("size", this);
    worker->signalThreadShouldExit();
    worker->notify();
    worker->stopThread (10000);
}

juce::AudioProcessorValueTreeState::ParameterLayout AutoChopAudioProcessor::createParameterLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    auto id = [] (const char* s) { return ParameterID { s, 1 }; };
    auto id2 = [] (const char* s) { return ParameterID { s, 2 }; };   // added in 1.1
    auto pct = AudioParameterFloatAttributes().withLabel ("%");

    // Host-facing names, same order as ac::Style (1.1 appended the last eleven).
    const StringArray styles { "Deep House", "Stutter House", "UK Garage", "Future Pop", "Ambient",
                               "Stutter Dark", "Flutter Gate", "Speed Garage", "Bassline", "Future Garage", "Jersey Club",
                               "Afro House", "Tech House", "Drum and Bass", "Trance Gate", "Trap" };
    jassert (styles.size() == ac::numStyles);
    l.add (std::make_unique<AudioParameterChoice> (id ("style"), "Style", styles, ac::deepHouse));
    l.add (std::make_unique<AudioParameterChoice> (id ("bars"), "Bars", StringArray { "1 Bar", "2 Bars", "4 Bars", "8 Bars" }, ac::defaultBarsIdx));
    l.add (std::make_unique<AudioParameterFloat> (id ("pitch"), "Pitch", NormalisableRange<float> (-12.0f, 12.0f, 1.0f), 0.0f,   // 1.5.1: whole semitones only (Sam)
               AudioParameterFloatAttributes().withLabel ("st")
                   .withStringFromValueFunction ([] (float v, int) { const int st = juce::roundToInt (v); return (st > 0 ? "+" : "") + String (st); })
                   .withValueFromStringFunction ([] (const String& t) { return (float) juce::roundToInt (t.getFloatValue()); })));
    l.add (std::make_unique<AudioParameterFloat> (id ("tone"), "Tone", NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f, pct));
    l.add (std::make_unique<AudioParameterFloat> (id ("swing"), "Swing", NormalisableRange<float> (50.0f, 75.0f, 0.5f), ac::styleSwing (ac::deepHouse), pct));
    l.add (std::make_unique<AudioParameterFloat> (id ("gate"), "Gate", NormalisableRange<float> (10.0f, 100.0f, 1.0f), 100.0f, pct));
    l.add (std::make_unique<AudioParameterFloat> (id ("space"), "Space", NormalisableRange<float> (0.0f, 100.0f, 1.0f), ac::styleSpace (ac::deepHouse), pct));
    l.add (std::make_unique<AudioParameterFloat> (id ("mix"), "Mix", NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f, pct));
    l.add (std::make_unique<AudioParameterChoice> (id ("sync"), "Tempo Sync", StringArray { "Stretch", "Varispeed", "Off" }, ac::syncStretch));
    // 1.1 (appended): stutter movement.
    l.add (std::make_unique<AudioParameterFloat> (id2 ("move"), "Move", NormalisableRange<float> (0.0f, 100.0f, 1.0f), ac::styleMove (ac::deepHouse), pct));
    l.add (std::make_unique<AudioParameterChoice> (id2 ("moveShape"), "Move Shape",
               StringArray { "Auto", "Fade Out", "Fade In", "Ping-Pong", "Gater" }, ac::moveAuto));
    // 1.3 (appended): CHOP SIZE. Sessions saved before 1.3 come back as SYLLABLE (setStateInformation).
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "fade", 3 }, "Fade", NormalisableRange<float> (0.0f, 100.0f, 1.0f), 60.0f, pct));
    // 1.4 (appended): formant, fills, random, play on keyboard.
    auto id4 = [] (const char* s) { return ParameterID { s, 4 }; };
    l.add (std::make_unique<AudioParameterFloat> (id4 ("formant"), "Formant", NormalisableRange<float> (-12.0f, 12.0f, 0.01f), 0.0f, AudioParameterFloatAttributes().withLabel ("st")));
    l.add (std::make_unique<AudioParameterBool> (id4 ("chipmunk"), "Chipmunk", true));
    l.add (std::make_unique<AudioParameterBool> (id4 ("fills"), "Fills", false));
    l.add (std::make_unique<AudioParameterChoice> (id4 ("fillType"), "Fill Type", StringArray { "Auto", "Roll", "Reverse", "Tape Stop", "Drop", "Rise", "Ramp" }, ac::fillAuto));   // 1.8.1 appended RAMP
    l.add (std::make_unique<AudioParameterChoice> (id4 ("fillEvery"), "Fill Every", StringArray { "4 Bars", "8 Bars" }, 0));
    l.add (std::make_unique<AudioParameterChoice> (id4 ("fillLen"), "Fill Length", StringArray { "Half Bar", "1 Bar" }, 0));
    l.add (std::make_unique<AudioParameterFloat> (id4 ("random"), "Random", NormalisableRange<float> (0.0f, 100.0f, 1.0f), 0.0f, pct));
    l.add (std::make_unique<AudioParameterChoice> (id4 ("keys"), "Keys", StringArray { "Off", "Keys", "Keys + Pattern", "Pattern On Notes" }, ac::keysOff));   // 1.8 appended PATTERN ON NOTES
    l.add (std::make_unique<AudioParameterChoice> (id4 ("keyPlay"), "Key Play", StringArray { "One-Shot", "Hold" }, 0));
    l.add (std::make_unique<AudioParameterBool> (id4 ("keyChoke"), "Key Choke", true));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "size", 3 }, "Chop Size", StringArray { "Syllable", "Word", "Phrase", "Mixed" }, ac::sizeWord));   // 1.8 appended MIXED
    // 1.6 (appended): SPEED of the vocal before it's chopped. Sessions from before 1.6 have neither, so they open at 1x.
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { "speed", 6 }, "Speed", StringArray { "1/2x", "1x", "1.5x", "2x" }, ac::speedNormalIdx));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "keepPitch", 6 }, "Keep Pitch", false));
    // 1.7 (appended): TRACK KEY. Off + the 24 keys; the vocal's key (AUTO = detected, or set by hand); and the
    // -/+ semitone keys on top. The whole vocal is pitched (same length, formants kept) in the background.
    {
        StringArray keys;
        for (int k = 0; k < ac::numKeys; ++k) keys.add (ac::keyName (k));
        StringArray track { "Off" }, vocal { "Auto" };
        track.addArray (keys); vocal.addArray (keys);
        l.add (std::make_unique<AudioParameterChoice> (ParameterID { "trackKey", 7 }, "Track Key", track, 0));
        l.add (std::make_unique<AudioParameterChoice> (ParameterID { "vocalKey", 7 }, "Vocal Key", vocal, 0));
        l.add (std::make_unique<AudioParameterInt> (ParameterID { "keyNudge", 7 }, "Key Shift By Hand", -12, 12, 0,
                   AudioParameterIntAttributes().withLabel ("st")
                       .withStringFromValueFunction ([] (int v, int) { return (v > 0 ? "+" : "") + String (v); })));
    }
    // 1.8 (appended): TRACK KEY on / off (off = the vocal exactly as loaded; a 1.7 session with a key set loads ON, see
    // setStateInformation), and PLAY (off = the chops fade out, the pattern keeps its place in the bar). Old sessions: PLAY on.
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "keyOn", 8 }, "Track Key On", false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "play", 8 }, "Play", true));
    return l;
}

bool AutoChopAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    const auto in = layouts.getMainInputChannelSet();   // the optional side chain (recorded, never heard)
    return in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

void AutoChopAudioProcessor::prepareToPlay (double sampleRate, int)
{
    sr = sampleRate > 0 ? sampleRate : 44100.0;
    engine.prepare (sr);
    freePpq = 0.0;
}

ac::EngineParams AutoChopAudioProcessor::readParams() const
{
    ac::EngineParams p;
    p.pitch = std::round (pPitch->load());   // 1.5.1: whole semitones (also catches float snapping like 2.7e-7)
    p.tone = pTone->load(); p.swing = pSwing->load(); p.gate = pGate->load();
    p.fade = pFade->load();
    p.space = pSpace->load(); p.mix = pMix->load(); p.sync = juce::jlimit (0, ac::numSync - 1, (int) pSync->load());
    p.move = pMove->load(); p.moveShape = juce::jlimit (0, ac::numMoveShapes - 1, (int) pMoveShape->load());
    p.formant = std::round (pFormant->load() * 100.0f) / 100.0f; p.chipmunk = pChipmunk->load() > 0.5f;
    p.fills = pFills->load() > 0.5f; p.fillType = juce::jlimit (0, ac::numFillTypes - 1, (int) pFillType->load());
    p.fillEvery = (int) pFillEvery->load() == 1 ? 8 : 4; p.fillHalf = (int) pFillLen->load() == 0;
    p.random = pRandom->load();
    p.keyHold = (int) pKeyPlay->load() == 1; p.keyChoke = pKeyChoke->load() > 0.5f;
    {
        const float sp = speedParam();
        p.speedSemis = keepPitchParam() || sp == 1.0f ? 0.0f : 12.0f * std::log2 (sp);
    }
    return p;
}

void AutoChopAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();

    // MIDI in: KEYS off = a held note transposes (C3 = none), as before. KEYS on: C3 and up play slices
    // (collected here, played at their exact sample below); below C3 transposes (C2 = none).
    // 1.8 PATTERN ON NOTES: every note opens the gate at its exact sample (collected the same way); no transpose.
    // Nothing is ever passed on or generated.
    const int km = juce::jlimit (0, ac::numKeysModes - 1, (int) pKeys->load());
    const bool gateMode = km == ac::keysGate;
    if (gateMode != lastGateMode) { gateNotes.fill (false); lastGateMode = gateMode; if (gateMode) numHeld = 0; }
    int numKeys = 0;
    for (const auto m : midi)
    {
        const auto msg = m.getMessage();
        if (gateMode)
        {
            const bool allOff = msg.isAllNotesOff() || msg.isAllSoundOff();
            if ((msg.isNoteOn() || msg.isNoteOff() || allOff) && numKeys < (int) keyEvents.size())
                keyEvents[(size_t) numKeys++] = { juce::jlimit (0, juce::jmax (0, buffer.getNumSamples() - 1), m.samplePosition),
                                                  allOff ? -1 : msg.getNoteNumber(), msg.getFloatVelocity(), msg.isNoteOn() };
            continue;
        }
        if (ac::keysPlaySlices (km) && (msg.isNoteOn() || msg.isNoteOff()) && msg.getNoteNumber() >= ac::keysBaseNote)
        {
            if (numKeys < (int) keyEvents.size())
                keyEvents[(size_t) numKeys++] = { juce::jlimit (0, juce::jmax (0, buffer.getNumSamples() - 1), m.samplePosition), msg.getNoteNumber(),
                                                  msg.getFloatVelocity(), msg.isNoteOn() };
            continue;
        }
        if (msg.isNoteOn())
        {
            if (numHeld < (int) held.size()) held[(size_t) numHeld++] = msg.getNoteNumber();
        }
        else if (msg.isNoteOff())
        {
            for (int i = 0; i < numHeld; ++i)
                if (held[(size_t) i] == msg.getNoteNumber()) { for (int j = i; j < numHeld - 1; ++j) held[(size_t) j] = held[(size_t) j + 1]; --numHeld; break; }
        }
        else if (msg.isAllNotesOff() || msg.isAllSoundOff()) numHeld = 0;
    }
    midi.clear();
    const int numIn = getTotalNumInputChannels();

    {
        const juce::SpinLock::ScopedTryLockType lk (swapLock);
        if (lk.isLocked() && active != current) active = current;
    }

    // Transport
    double bpm = 120.0, ppq = 0.0, barBeats = 4.0;
    std::optional<double> lastBar;
    bool playing = false;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto b = pos->getBpm()) bpm = *b;
            if (auto p = pos->getPpqPosition()) ppq = *p;
            else if (auto t = pos->getTimeInSeconds()) ppq = *t * bpm / 60.0;
            if (auto ts = pos->getTimeSignature(); ts && ts->numerator > 0 && ts->denominator > 0)
                barBeats = juce::jlimit (1.0, 16.0, ts->numerator * 4.0 / ts->denominator);
            if (auto lb = pos->getPpqPositionOfLastBarStart()) lastBar = *lb;
            playing = pos->getIsPlaying();
        }
    if (wrapperType == wrapperType_Standalone)
    {
        // No DAW transport: run a 120 BPM clock so the pattern always plays.
        playing = true; bpm = 120.0; ppq = freePpq; lastBar.reset();
        freePpq += n * bpm / (60.0 * sr);
    }
    bpm = juce::jlimit (20.0, 400.0, bpm);
    uiBpm.store (bpm); uiPpq.store (ppq); uiPlaying.store (playing && unlocked.load());

    if (! ac::gate::audioAllowed (unlocked.load()))
    {
        auditionReq.store (-1);
        if (grabState.load() == grabArmed || grabState.load() == grabRecording) grabState.store (grabCancelled);
        buffer.clear();
        uiEvent.store (-1); uiPeak.store (0.0f);
        return;   // no trial / key: silence
    }
    // RECORD: the side chain goes into the grab buffer (only while armed / recording). It is never heard.
    if (const int gs = grabState.load (std::memory_order_acquire); (gs == grabArmed || gs == grabRecording) && numIn > 0)
        runGrab (buffer, numIn, n, ppq, bpm, playing, barBeats, lastBar);
    buffer.clear();

    auto p = readParams();
    p.transpose = numHeld > 0 && ! gateMode ? juce::jlimit (-24, 24, held[(size_t) numHeld - 1] - (km == ac::keysOff ? 60 : 48)) : 0;
    const bool patternPlays = playing && km != ac::keysOnly;   // KEYS (only): the pattern stops, the keys play
    // 1.8: PLAY off, or PATTERN ON NOTES with no note held: the chops fade out; the pattern runs on underneath, in time.
    const bool playOn = pPlay->load() > 0.5f;
    auto gateNow = [&] { return playOn && (! gateMode || std::any_of (gateNotes.begin(), gateNotes.end(), [] (bool b) { return b; })); };
    p.gateOpen = gateNow();

    const ac::Snapshot* s = active.get();
    // STRETCH: ask the worker for the loop at this tempo (it polls; nothing here waits, locks or allocates).
    if (p.sync == ac::syncStretch && s != nullptr && s->hasAudio() && std::abs (s->stretchedBpm - bpm) >= 0.05)
        stretchRequest.store (bpm);

    if (const int a = auditionReq.exchange (-1); a >= 0) engine.audition (s, p, a & 0xffff, bpm, (a & 0x10000) != 0);

    auto renderRange = [&] (int from, int to)
    {
        if (to <= from) return;
        const double rp = ppq + from * bpm / (60.0 * sr);
        if (buffer.getNumChannels() >= 2)
            engine.process (s, p, buffer.getWritePointer (0, from), buffer.getWritePointer (1, from), to - from, rp, bpm, patternPlays);
        else if (buffer.getNumChannels() == 1)
        {
            // Mono out: render stereo in small pieces into a stack scratch, then fold down.
            float l[256], r[256];
            for (int done = from; done < to;)
            {
                const int m = juce::jmin (256, to - done);
                engine.process (s, p, l, r, m, ppq + done * bpm / (60.0 * sr), bpm, patternPlays);
                for (int i = 0; i < m; ++i) buffer.setSample (0, done + i, 0.5f * (l[i] + r[i]));
                done += m;
            }
        }
    };
    // Keys land on their own sample: render up to each one, play it, carry on.
    int cur = 0;
    for (int k = 0; k < numKeys; ++k)
    {
        const auto& ke = keyEvents[(size_t) k];
        renderRange (cur, ke.at);
        cur = juce::jmax (cur, ke.at);
        if (gateMode)
        {
            if (ke.note < 0) gateNotes.fill (false);
            else gateNotes[(size_t) (ke.note & 127)] = ke.on;
            p.gateOpen = gateNow();
            continue;
        }
        if (ke.on) engine.noteOn (s, p, ke.note - ac::keysBaseNote, ke.velocity, ke.note, bpm);
        else if (p.keyHold) engine.noteOff (ke.note);
    }
    renderRange (cur, n);
    uiGateOpen.store (p.gateOpen);
    uiEvent.store (playing ? engine.playingEvent() : -1);
    uiPeak.store (buffer.getMagnitude (0, n));
}

// ── RECORD: N bars of the side chain from the next bar line ──────────────────
void AutoChopAudioProcessor::runGrab (const juce::AudioBuffer<float>& in, int numIn, int n, double ppq, double bpm, bool playing,
                                      double barBeats, std::optional<double> lastBar)
{
    const double bps = bpm / (60.0 * sr);
    int st = grabState.load (std::memory_order_acquire);
    if (st == grabArmed)
    {
        if (! playing) return;   // waits for the transport
        // Next bar line at or after this block's first sample.
        double bar = lastBar.has_value() ? *lastBar : std::floor (ppq / barBeats + 1.0e-9) * barBeats;
        while (bar < ppq - 1.0e-9) bar += barBeats;
        const auto k = (juce::int64) std::ceil ((bar - ppq) / bps - 1.0e-6);
        if (k >= n) return;
        grabBeats = grabBars * barBeats;
        grabLen = (juce::int64) std::llround (grabBeats * 60.0 / bpm * sr);
        if (grabLen > grabBuf.getNumSamples()) { grabState.store (grabCancelled); return; }
        grabPos = 0; grabBpm = bpm;
        grabNextPpq = ppq + n * bps;
        const int c = (int) juce::jmin ((juce::int64) n - k, grabLen);
        for (int ch = 0; ch < grabBuf.getNumChannels(); ++ch)
            grabBuf.copyFrom (ch, 0, in, juce::jmin (ch, numIn - 1), (int) k, c);
        grabPos = c;
        grabState.store (grabPos >= grabLen ? grabDone : grabRecording, std::memory_order_release);
        grabProgress.store ((float) grabPos / (float) grabLen);
        return;
    }
    if (st != grabRecording) return;
    // Stopped, tempo changed, or the playhead jumped (a loop / locate): cancel cleanly, the input keeps playing.
    if (! playing || std::abs (bpm - grabBpm) > 1.0e-6 || std::abs (ppq - grabNextPpq) > juce::jmax (2.0 * bps, 0.002))
    {
        grabState.store (grabCancelled);
        return;
    }
    grabNextPpq = ppq + n * bps;
    const int c = (int) juce::jmin ((juce::int64) n, grabLen - grabPos);
    for (int ch = 0; ch < grabBuf.getNumChannels(); ++ch)
        grabBuf.copyFrom (ch, (int) grabPos, in, juce::jmin (ch, numIn - 1), 0, c);
    grabPos += c;
    grabProgress.store ((float) grabPos / (float) grabLen);
    if (grabPos >= grabLen) grabState.store (grabDone, std::memory_order_release);
}

bool AutoChopAudioProcessor::armGrab()
{
    const int st = grabState.load();
    if (st == grabArmed || st == grabRecording) { cancelGrab(); return false; }
    if (! unlocked.load()) return false;
    if (! sidechainConnected()) { say ("SET SIDE CHAIN TO YOUR VOCAL TRACK"); return false; }
    if (st == grabDone) serviceGrab();
    grabBars = ac::barsFor ((int) pBars->load());
    grabBarsUi.store (grabBars);
    // Room for the grab even if the host slows down a lot (16 beats a bar max, 30 BPM floor).
    const double floorBpm = juce::jmax (20.0, juce::jmin (uiBpm.load() * 0.5, 60.0));
    const int ch = juce::jlimit (1, 2, juce::jmax (1, getTotalNumInputChannels()));
    const int len = (int) std::ceil (grabBars * 8.0 * 60.0 / floorBpm * juce::jmax (8000.0, sr)) + 16;
    grabBuf.setSize (ch, len, false, true, false);
    grabBuf.clear();
    grabProgress.store (0.0f);
    grabState.store (grabArmed, std::memory_order_release);
    return true;
}

bool AutoChopAudioProcessor::sidechainConnected() const
{
    auto* b = getBus (true, 0);
    return b != nullptr && b->isEnabled() && b->getNumberOfChannels() > 0;
}

void AutoChopAudioProcessor::cancelGrab()
{
    int st = grabState.load();
    while ((st == grabArmed || st == grabRecording) && ! grabState.compare_exchange_weak (st, grabCancelled)) {}
    serviceGrab();
}

void AutoChopAudioProcessor::serviceGrab()
{
    const int st = grabState.load (std::memory_order_acquire);
    if (st == grabCancelled)
    {
        grabState.store (grabIdle);
        say ("GRAB CANCELLED");
        return;
    }
    if (st != grabDone) return;
    juce::AudioBuffer<float> take (grabBuf.getNumChannels(), (int) grabLen);
    for (int c = 0; c < take.getNumChannels(); ++c) take.copyFrom (c, 0, grabBuf, c, 0, (int) grabLen);
    grabState.store (grabIdle);
    const auto name = "GRAB " + juce::String (grabBars) + (grabBars == 1 ? " BAR" : " BARS");
    if (loadAudio (take, sr, name, {}, {}, grabBpm)) say ("CHOPPING");
    else say ("NOTHING TO CHOP: WAS THE SIDE CHAIN TRACK PLAYING?");
}

// ── Snapshots ─────────────────────────────────────────────────────────────────
ac::Snapshot::Ptr AutoChopAudioProcessor::getSnapshot() const
{
    const juce::SpinLock::ScopedLockType lk (swapLock);
    return current;
}

ac::Snapshot::Ptr AutoChopAudioProcessor::copyCurrent() const
{
    auto c = getSnapshot();
    ac::Snapshot::Ptr s (new ac::Snapshot());
    if (c != nullptr) *s = *c;
    return s;
}

// 1.8 MIXED: the words over the syllables, found again whenever the syllables change (on the loaded audio, before
// SPEED, so the words are the same at every speed). Word chops then point at their word's first syllable.
void AutoChopAudioProcessor::rebuildWords (ac::Snapshot& s)
{
    if (s.sliceSize != ac::sizeMixed || ! s.hasAudio())
    {
        s.wordOf.clear(); s.words.clear(); s.wordsFor.clear();
        for (auto& e : s.pattern.events) e.word = false;
        return;
    }
    std::vector<int> edges;
    for (auto& x : s.slices) { edges.push_back (x.start); edges.push_back (x.end); }
    if (edges != s.wordsFor || s.wordOf.size() != s.slices.size())
    {
        const auto& orig = s.original != nullptr ? *s.original : *s.source;
        auto syl = s.slices;
        if (s.original != nullptr && std::abs (s.speed - 1.0f) > 1.0e-4f)
            for (auto& x : syl) { x.start = (int) std::lround (x.start * (double) s.speed); x.end = (int) std::lround (x.end * (double) s.speed); }
        s.wordOf = ac::wordGroups (orig.buf, orig.rate, s.loopBpm, syl);
        s.wordsFor = edges;
    }
    s.words = ac::wordsFromGroups (s.slices, s.wordOf);
    ac::canonWords (s.pattern, s.wordOf);
    ac::annotateRepeats (s.pattern);
}

ac::Pattern AutoChopAudioProcessor::makePattern (const ac::Snapshot& s, int style, int bars, uint32_t seed, const ac::Picks& pk) const
{
    if (s.sliceSize == ac::sizeMixed)
    {
        ac::Snapshot t = s;   // (cheap: audio is shared) the words for these syllables
        rebuildWords (t);
        return ac::generateMixed (t.slices, t.wordOf, t.words, s.source->rate, style, bars, seed, pk);
    }
    return ac::generatePattern (s.slices, s.source->rate, style, bars, seed, s.sliceSize, pk);
}

void AutoChopAudioProcessor::publish (ac::Snapshot::Ptr s)
{
    rebuildWords (*s);
    if (s->hasAudio()) s->fills = ac::makeFills (s->pattern, s->slices, s->source->rate);   // FILLS follow the pattern
    {
        const juce::ScopedLock gl (garbageLock);
        garbage.add (s);
        if (s->source != nullptr) dataGarbage.addIfNotAlreadyThere (s->source);
        if (s->original != nullptr) dataGarbage.addIfNotAlreadyThere (s->original);
        if (s->unshifted != nullptr) dataGarbage.addIfNotAlreadyThere (s->unshifted);
        if (s->stretched != nullptr) dataGarbage.addIfNotAlreadyThere (s->stretched);
        for (auto& v : s->variants) if (v.data != nullptr) dataGarbage.addIfNotAlreadyThere (v.data);
    }
    {
        const juce::SpinLock::ScopedLockType lk (swapLock);
        current = s;
    }
    collectGarbage();
}

void AutoChopAudioProcessor::collectGarbage()
{
    // Anything only the garbage list still holds is safe to free here (never on the audio thread).
    const juce::ScopedLock gl (garbageLock);
    for (int i = garbage.size(); --i >= 0;)
        if (garbage.getObjectPointerUnchecked (i)->getReferenceCount() == 1) garbage.remove (i);
    for (int i = dataGarbage.size(); --i >= 0;)
        if (dataGarbage.getObjectPointerUnchecked (i)->getReferenceCount() == 1) dataGarbage.remove (i);
}

// ── Loading ───────────────────────────────────────────────────────────────────
bool AutoChopAudioProcessor::loadFile (const juce::File& f, juce::String& error)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
    if (r == nullptr) { error = "CAN'T READ THAT FILE (WAV OR AIFF)"; return false; }
    if (r->sampleRate <= 0 || r->lengthInSamples < 1000) { error = "THAT FILE IS EMPTY"; return false; }
    const int ch = (int) juce::jlimit (1u, 2u, r->numChannels);
    const int len = (int) juce::jmin ((juce::int64) (ac::maxSourceSeconds * r->sampleRate), r->lengthInSamples);
    juce::AudioBuffer<float> b (ch, len);
    r->read (&b, 0, len, 0, true, ch > 1);
    if (! loadAudio (b, r->sampleRate, f.getFileName(), f.getFullPathName())) { error = "NO VOCAL FOUND IN THAT FILE"; return false; }
    return true;
}

bool AutoChopAudioProcessor::loadAudio (const juce::AudioBuffer<float>& in, double rate, const juce::String& name,
                                        const juce::String& path, std::optional<uint32_t> seed, double knownBpm)
{
    const int ch = juce::jlimit (1, 2, in.getNumChannels());
    const int len = juce::jmin (in.getNumSamples(), (int) (ac::maxSourceSeconds * rate));
    if (len < 1000 || rate <= 0) return false;

    ac::AudioData::Ptr src (new ac::AudioData());
    src->rate = rate;
    src->buf.setSize (ch, len);
    float peak = 0.0f;
    for (int c = 0; c < ch; ++c)
        for (int i = 0; i < len; ++i)
        {
            // 24-bit so a saved session (which embeds the audio as 24-bit) restores bit-exact.
            const double v = std::round (juce::jlimit (-1.0, 1.0, (double) in.getSample (c, i)) * q24);
            const float x = (float) (v / q24) + 0.0f;   // + 0 turns -0 into 0 (bit-exact restore)
            src->buf.setSample (c, i, x);
            peak = juce::jmax (peak, std::abs (x));
        }
    if (peak < 1.0e-4f) return false;

    double bpm = knownBpm > 0.0 ? knownBpm : ac::bpmFromFilename (name);
    if (bpm <= 0.0) bpm = ac::estimateLoopBpm (src->buf, rate);
    if (bpm <= 0.0) bpm = 120.0;
    const int size = sizeParam();
    // 1.6 SPEED: chop the sped-up (or slowed) vocal; the slicer's beat follows it.
    const float spd = speedParam(); const bool kp = keepPitchParam();
    auto played = makeSpeedSource (src, spd, kp);
    auto slices = speedSlices (*src, *played, bpm, spd, size, -1);
    if (slices.empty()) return false;

    const juce::ScopedLock el (editLock);
    auto before = getSnapshot();
    ac::Snapshot::Ptr s (new ac::Snapshot());
    s->original = src;
    s->source = played;
    s->speed = spd; s->keepPitch = kp;
    s->slices = std::move (slices);
    s->detectedBpm = s->loopBpm = bpm;
    s->loopBeats = ac::loopBeatsFor (played->buf.getNumSamples(), rate, bpm);
    s->norm = juce::jlimit (0.25f, 8.0f, 0.56f / peak);   // loudest peak at -5 dBFS: headroom for SPACE
    s->name = name; s->path = path;
    const uint32_t sd = seed.has_value() ? *seed : (uint32_t) juce::Random::getSystemRandom().nextInt();
    s->sliceSize = size;
    s->pattern = makePattern (*s, (int) pStyle->load(), ac::barsFor ((int) pBars->load()), sd, picks());
    s->picker = pickerForNew.load();
    if (before != nullptr) pushUndo (*before);   // a new file / RECORD: UNDO brings back what was there (or nothing)
    publish (s);
    return true;
}

// 1.6: slices for the sped-up vocal. The syllables / words are found on the ORIGINAL (so detection is the same
// at every SPEED) and mapped onto the faster / slower audio: the same syllables, shorter or longer. At 1x this is
// exactly the old slicer on the loop. count >= 0 = SLICES -/+ (exactly that many).
std::vector<ac::Slice> AutoChopAudioProcessor::speedSlices (const ac::AudioData& original, const ac::AudioData& played, double loopBpm, float speed, int size, int count)
{
    auto sl = count >= 0 ? ac::resliceTo (original.buf, original.rate, loopBpm, count) : ac::sliceAudioSized (original.buf, original.rate, loopBpm, size);
    if (std::abs (speed - 1.0f) < 1.0e-4f || &original == &played) return sl;
    const int n = played.buf.getNumSamples();
    std::vector<ac::Slice> out;
    for (auto x : sl)
    {
        x.start = juce::jlimit (0, n - 1, (int) std::lround (x.start / speed));
        x.end = juce::jlimit (x.start + 1, n, (int) std::lround (x.end / speed));
        if (! out.empty() && x.start < out.back().end) x.start = out.back().end;
        if (x.end - x.start < 32) continue;
        ac::measureSlice (played.buf, x);
        out.push_back (x);
    }
    return out;
}

std::vector<ac::Slice> AutoChopAudioProcessor::speedSlices (const ac::Snapshot& s, int size, int count)
{
    const auto& orig = s.original != nullptr ? *s.original : *s.source;
    return speedSlices (orig, *s.source, s.loopBpm, s.speed, size, count);
}

ac::AudioData::Ptr AutoChopAudioProcessor::makeSpeedSource (const ac::AudioData::Ptr& original, float speed, bool keepPitch)
{
    if (original == nullptr || std::abs (speed - 1.0f) < 1.0e-4f) return original;
    ac::AudioData::Ptr d (new ac::AudioData());
    d->rate = original->rate;
    ac::changeSpeed (original->buf, original->rate, speed, keepPitch, d->buf);
    return d;
}

void AutoChopAudioProcessor::chop() { chopWithSeed ((uint32_t) juce::Random::getSystemRandom().nextInt()); }

void AutoChopAudioProcessor::chopWithSeed (uint32_t seed)
{
    const juce::ScopedLock el (editLock);
    auto s = copyCurrent();
    if (! s->hasAudio()) return;
    pushUndo (*s);
    const auto old = s->pattern;
    // 1.5: a new CHOP steers away from the slices the last one played (the result is saved, so a session stays the same).
    ac::Picks pk = picks();
    for (auto& e : old.events) if (std::find (pk.avoid.begin(), pk.avoid.end(), e.slice) == pk.avoid.end()) pk.avoid.push_back (e.slice);
    s->pattern = makePattern (*s, (int) pStyle->load(), ac::barsFor ((int) pBars->load()), seed, pk);
    s->picker = pk.version;
    ac::keepLocked (s->pattern, old);
    if (std::any_of (old.events.begin(), old.events.end(), [] (const ac::Event& e) { return e.locked; })) s->pattern.edited = true;
    publish (s);
}

bool AutoChopAudioProcessor::swapSlices (std::optional<uint32_t> seed)
{
    const uint32_t sd = seed.has_value() ? *seed : (uint32_t) juce::Random::getSystemRandom().nextInt();
    return applyEdit (true, [&] (ac::Snapshot& s)
    {
        auto np = ac::swapSlices (s.pattern, s.slices, s.source->rate, sd, pickerForNew.load(), s.mixed() ? &s.wordOf : nullptr, s.mixed() ? &s.words : nullptr);
        if (np == s.pattern) return false;
        s.pattern = np;
        s.picker = pickerForNew.load();
        return true;
    });
}

bool AutoChopAudioProcessor::newRhythm (std::optional<uint32_t> seed)
{
    const uint32_t sd = seed.has_value() ? *seed : (uint32_t) juce::Random::getSystemRandom().nextInt();
    return applyEdit (true, [&] (ac::Snapshot& s)
    {
        s.pattern = ac::newRhythm (s.pattern, s.slices, s.source->rate, (int) pStyle->load(), ac::barsFor ((int) pBars->load()), sd, s.sliceSize, pickerForNew.load(),
                                   s.mixed() ? &s.wordOf : nullptr, s.mixed() ? &s.words : nullptr);
        s.picker = pickerForNew.load();
        return true;
    });
}

void AutoChopAudioProcessor::pickStyle (int st)
{
    st = juce::jlimit (0, ac::numStyles - 1, st);
    auto set = [this] (const char* id, float v)
    {
        auto* prm = apvts.getParameter (id);
        prm->beginChangeGesture(); prm->setValueNotifyingHost (prm->convertTo0to1 (v)); prm->endChangeGesture();
    };
    set ("style", (float) st);
    set ("swing", ac::styleSwing (st)); set ("space", ac::styleSpace (st)); set ("move", ac::styleMove (st));
    if (! sizeHeld.load()) set ("size", (float) ac::styleSize (st));   // CHOP SIZE stays if you set it yourself
    regenerateIfNeeded();
}

void AutoChopAudioProcessor::setSizeByHand (int size)
{
    sizeHeld.store (true);
    setChoice ("size", juce::jlimit (0, ac::numSizes - 1, size));
    regenerateIfNeeded();
}

void AutoChopAudioProcessor::followStyleSize()
{
    sizeHeld.store (false);
    setChoice ("size", ac::styleSize ((int) pStyle->load()));
    regenerateIfNeeded();
}

// ── MY RHYTHMS ───────────────────────────────────────────────────────────────
juce::File AutoChopAudioProcessor::rhythmFolder()
{
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("99Hertz").getChildFile ("AutoChop").getChildFile ("Rhythms");
}

juce::Array<juce::File> AutoChopAudioProcessor::rhythmFiles() const
{
    auto files = rhythmFolder().findChildFiles (juce::File::findFiles, false, "*.json");
    files.sort();
    return files;
}

juce::var AutoChopAudioProcessor::rhythmToJson (const juce::String& name) const
{
    auto s = getSnapshot();
    auto* o = new juce::DynamicObject();
    o->setProperty ("autochopRhythm", 1);
    o->setProperty ("name", name);
    o->setProperty ("style", s->pattern.style);
    o->setProperty ("bars", s->pattern.bars);
    o->setProperty ("seed", (juce::int64) s->pattern.seed);
    o->setProperty ("size", s->sliceSize);
    o->setProperty ("words", s->pattern.words);
    o->setProperty ("numSlices", (int) s->slices.size());
    o->setProperty ("hook", ac::hookSlice (s->slices, s->source != nullptr ? s->source->rate : 44100.0));
    auto* prm = new juce::DynamicObject();
    for (auto id : { "swing", "space", "move", "moveShape", "fade", "gate", "pitch", "tone", "mix",
                     "formant", "chipmunk", "fills", "fillType", "fillEvery", "fillLen", "random" })
        prm->setProperty (id, apvts.getRawParameterValue (id)->load());
    o->setProperty ("params", juce::var (prm));
    juce::Array<juce::var> evs;
    for (auto& e : s->pattern.events)
    {
        juce::Array<juce::var> ev { e.tick, e.len, e.slice, e.semis, e.reverse ? 1 : 0, e.level, e.pan, e.roll, e.offset, e.locked ? 1 : 0 };
        if (e.word || e.roll == ac::rollRamp) ev.add (e.word ? 1 : 0);   // 1.8 MIXED: a WORD chop
        if (e.roll == ac::rollRamp) { ev.add (e.rampFrom); ev.add (e.rampTo); ev.add (e.rampDb); }   // 1.8.1 RAMP
        evs.add (juce::var (ev));
    }
    o->setProperty ("events", evs);
    return juce::var (o);
}

bool AutoChopAudioProcessor::saveRhythm (const juce::String& name, juce::String& error)
{
    if (! getSnapshot()->hasAudio()) { error = "LOAD A VOCAL FIRST"; return false; }
    const auto clean = juce::File::createLegalFileName (name.trim().isEmpty() ? juce::String ("My rhythm") : name.trim());
    auto dir = rhythmFolder();
    if (! dir.createDirectory()) { error = "CAN'T WRITE TO MUSIC/99HERTZ"; return false; }
    auto f = dir.getChildFile (clean + ".json");
    if (f.existsAsFile()) f = f.getNonexistentSibling (true);
    if (! f.replaceWithText (juce::JSON::toString (rhythmToJson (f.getFileNameWithoutExtension()), false))) { error = "CAN'T SAVE THE RHYTHM"; return false; }
    return true;
}

bool AutoChopAudioProcessor::applyRhythm (const juce::var& j, juce::String& error)
{
    // Check everything first: a bad or old file changes nothing.
    if (! j.isObject() || (int) j.getProperty ("autochopRhythm", 0) != 1 || ! j.getProperty ("events", {}).isArray())
    { error = "THAT ISN'T AN AUTOCHOP RHYTHM"; return false; }
    if (! getSnapshot()->hasAudio()) { error = "LOAD A VOCAL FIRST"; return false; }
    const int style = (int) j.getProperty ("style", -1), bars = (int) j.getProperty ("bars", 0), size = (int) j.getProperty ("size", -1);
    const int oldN = (int) j.getProperty ("numSlices", 0), oldHook = (int) j.getProperty ("hook", 0);
    if (style < 0 || style >= ac::numStyles || (bars != 1 && bars != 2 && bars != 4 && bars != 8) || size < 0 || size >= ac::numSizes || oldN < 1)
    { error = "THAT RHYTHM FILE IS DAMAGED"; return false; }
    ac::Pattern pat;
    pat.style = style; pat.bars = bars; pat.seed = (uint32_t) (juce::int64) j.getProperty ("seed", 0); pat.words = (bool) j.getProperty ("words", false);
    for (auto& ev : *j.getProperty ("events", {}).getArray())
    {
        if (! ev.isArray() || ev.size() < 9) { error = "THAT RHYTHM FILE IS DAMAGED"; return false; }
        ac::Event e;
        e.tick = ev[0]; e.len = ev[1]; e.slice = ev[2]; e.semis = ev[3]; e.reverse = (int) ev[4] != 0; e.level = ev[5];
        e.pan = ev[6]; e.roll = ev[7]; e.offset = ev[8]; e.locked = ev.size() > 9 && (int) ev[9] != 0;
        e.word = ev.size() > 10 && (int) ev[10] != 0;
        if (ev.size() > 13) { e.rampFrom = ev[11]; e.rampTo = ev[12]; e.rampDb = ev[13]; }   // (tidyPattern clamps them)
        if (e.tick < 0 || e.tick >= pat.lengthTicks() || e.len <= 0 || e.slice < 0 || e.slice >= oldN) { error = "THAT RHYTHM FILE IS DAMAGED"; return false; }
        pat.events.push_back (e);
    }
    if (pat.events.empty()) { error = "THAT RHYTHM IS EMPTY"; return false; }

    pushUndoNow();
    // The rhythm's own settings (an explicit load: it may change CHOP SIZE too).
    setChoice ("style", style);
    for (int i = 0; i < ac::numBarChoices; ++i) if (ac::barsFor (i) == bars) setChoice ("bars", i);
    setChoice ("size", size);
    if (auto* prm = j.getProperty ("params", {}).getDynamicObject())
        for (auto& nv : prm->getProperties())
            if (auto* ap = apvts.getParameter (nv.name.toString()))
            {
                ap->beginChangeGesture(); ap->setValueNotifyingHost (ap->convertTo0to1 ((float) (double) nv.value)); ap->endChangeGesture();
            }
    const juce::ScopedLock el (editLock);
    auto s = copyCurrent();
    if (s->sliceSize != size)
    {
        auto sl = speedSlices (*s, size, -1);
        if (! sl.empty()) { s->slices = std::move (sl); s->sliceSize = size; }
    }
    // Same rhythm on this vocal: the saved hook -> this vocal's hook, every other slice by its place in the vocal.
    const int n = (int) s->slices.size(), hook = ac::hookSlice (s->slices, s->source->rate);
    for (auto& e : pat.events)
        e.slice = e.slice == oldHook ? hook
                                     : (oldN == n ? e.slice : juce::jlimit (0, n - 1, (int) std::lround ((double) e.slice * (n - 1) / juce::jmax (1, oldN - 1))));
    pat.numSlices = n;
    pat.edited = true;
    ac::tidyPattern (pat, n);
    s->pattern = pat;
    s->picker = pickerForNew.load();
    publish (s);
    return true;
}

bool AutoChopAudioProcessor::loadRhythm (const juce::File& f, juce::String& error)
{
    juce::var j;
    if (! f.existsAsFile() || juce::JSON::parse (f.loadFileAsString(), j).failed()) { error = "CAN'T READ THAT RHYTHM"; return false; }
    return applyRhythm (j, error);
}

// 1.8.1 STUTTER FILL: the tech house vocal fill (measured on a Zenhiser "fire" fill at 130 BPM). The first strong word
// re-triggers from its start on a smooth ramp from beat 0: 60 hits, 0.111 -> 0.698 beats apart, level +6 dB, over 699
// ticks (14.5 beats), then plays whole at beat 14.56 and rings out into the echo. That is 4 bars (it can't fit in 2).
// slowing = false: the same ramp the other way (starts slow, speeds up into the word).
bool AutoChopAudioProcessor::stutterFill (bool slowing)
{
    if (! getSnapshot()->hasAudio()) return false;
    pushUndoNow();
    sizeHeld.store (true);
    setChoice ("size", ac::sizeWord);   // whole words: each hit restarts the word
    for (int i = 0; i < ac::numBarChoices; ++i) if (ac::barsFor (i) == 4) setChoice ("bars", i);
    auto set = [this] (const char* id, float v)
    {
        auto* ap = apvts.getParameter (id);
        ap->beginChangeGesture(); ap->setValueNotifyingHost (ap->convertTo0to1 (v)); ap->endChangeGesture();
    };
    set ("swing", 50.0f); set ("gate", 100.0f); set ("move", 0.0f); set ("random", 0.0f); set ("fills", 0.0f);
    set ("space", 45.0f); set ("fade", 60.0f);
    const juce::ScopedLock el (editLock);
    auto s = copyCurrent();
    if (s->sliceSize != ac::sizeWord)
    {
        auto sl = speedSlices (*s, ac::sizeWord, -1);
        if (! sl.empty()) { s->slices = std::move (sl); s->sliceSize = ac::sizeWord; }
    }
    const int n = (int) s->slices.size();
    if (n <= 0) return false;
    const double rate = s->source->rate;
    float loud = 0.0f;
    for (auto& x : s->slices) loud = juce::jmax (loud, x.rms);
    int w = -1;   // the first strong word: at least half as loud as the loudest, and long enough to hear (120 ms)
    for (int i = 0; i < n && w < 0; ++i)
        if (s->slices[(size_t) i].rms >= 0.5f * loud && s->slices[(size_t) i].length() >= 0.12 * rate) w = i;
    if (w < 0) w = ac::hookSlice (s->slices, rate);
    ac::Pattern pat;
    pat.style = juce::jlimit (0, ac::numStyles - 1, (int) pStyle->load());
    pat.bars = 4; pat.seed = s->pattern.seed; pat.edited = true; pat.words = true;
    ac::Event r;
    r.tick = 0; r.len = 699; r.slice = w; r.roll = ac::rollRamp;
    r.rampFrom = slowing ? 111 : 698; r.rampTo = slowing ? 698 : 111; r.rampDb = 6;
    ac::Event full;
    full.tick = 699; full.slice = w;   // beat 14.56 (the reference: 14.55): the whole word, ringing out
    const double secs = s->slices[(size_t) w].length() / rate;
    full.len = juce::jlimit (12, pat.lengthTicks() - full.tick, (int) std::ceil (secs * s->contentBpm() / 60.0 * ac::ticksPerBeat) + 6);
    pat.events = { r, full };
    ac::tidyPattern (pat, n);
    s->pattern = pat;
    s->picker = pickerForNew.load();
    publish (s);
    return true;
}

void AutoChopAudioProcessor::regenerateIfNeeded()
{
    const juce::ScopedLock el (editLock);
    auto c = getSnapshot();
    if (c == nullptr || ! c->hasAudio()) return;
    const int style = juce::jlimit (0, ac::numStyles - 1, (int) pStyle->load());
    const int bars = ac::barsFor ((int) pBars->load());
    const int size = sizeParam();
    // 1.6 SPEED changed: rebuild the sped-up vocal from the original, re-slice it and re-roll (same seed), like a
    // CHOP SIZE change. The engine's catch-up keeps it in time; UNDO (saved by the panel) brings the old one back.
    {
        const float spd = speedParam(); const bool kp = keepPitchParam();
        const bool same = std::abs (c->speed - spd) < 1.0e-4f && (spd == 1.0f || c->keepPitch == kp);
        if (! same && c->original != nullptr)
        {
            auto s = copyCurrent();
            s->speed = spd; s->keepPitch = kp;
            s->source = makeSpeedSource (s->original, spd, kp);
            s->unshifted = nullptr; s->keySemis = 0;   // 1.7: the background thread pitches the new one into the TRACK KEY
            s->stretched = nullptr; s->stretchedBpm = 0.0; s->variants.clear();   // made from the old source
            auto sl = speedSlices (*s, size, -1);
            if (sl.empty()) return;
            s->slices = std::move (sl);
            s->sliceSize = size;
            s->loopBeats = ac::loopBeatsFor (s->source->buf.getNumSamples(), s->source->rate, s->loopBpm);
            s->pattern = makePattern (*s, style, bars, c->pattern.seed, picks());
            s->picker = pickerForNew.load();
            publish (s);
            return;
        }
    }
    if (c->sliceSize != size)
    {
        // CHOP SIZE changed: new slices at that size + a new pattern (UNDO brings the old ones back).
        auto s = copyCurrent();
        auto sl = speedSlices (*s, size, -1);
        if (sl.empty()) return;   // (the panel saved an UNDO step before it changed CHOP SIZE)
        s->slices = std::move (sl);
        s->sliceSize = size;
        s->pattern = makePattern (*s, style, bars, c->pattern.seed, picks());
        s->picker = pickerForNew.load();
        publish (s);
        return;
    }
    if (c->pattern.style == style && c->pattern.bars == bars && c->pattern.numSlices == (int) c->slices.size()) return;
    auto s = copyCurrent();
    if (c->pattern.edited && c->pattern.style == style && c->pattern.numSlices == (int) c->slices.size())
        s->pattern = ac::resizePattern (c->pattern, bars);   // hand-made: keep it, just repeat / trim
    else
    {
        // a new style replaces the pattern: the panel saved an UNDO step before it changed STYLE
        s->pattern = makePattern (*s, style, bars, c->pattern.seed, picks());
        s->picker = pickerForNew.load();
    }
    publish (s);
}

// ── Manual editing ────────────────────────────────────────────────────────────
AutoChopAudioProcessor::UndoEntry AutoChopAudioProcessor::captureNow (const ac::Snapshot& s) const
{
    UndoEntry e;
    e.snap = new ac::Snapshot (s);
    for (auto* prm : getParameters()) e.params.push_back (prm->getValue());
    return e;
}

void AutoChopAudioProcessor::pushUndo (const ac::Snapshot& s)
{
    undoStack.push_back (captureNow (s));
    if (undoStack.size() > 100) undoStack.erase (undoStack.begin());
    redoStack.clear();   // a new change: the REDO history no longer applies
}

void AutoChopAudioProcessor::pushUndoNow()
{
    const juce::ScopedLock el (editLock);
    if (auto c = getSnapshot()) pushUndo (*c);
}

void AutoChopAudioProcessor::restore (const UndoEntry& e)
{
    {
        const juce::ScopedLock el (editLock);
        publish (new ac::Snapshot (*e.snap));
    }
    // Parameters after the snapshot, so STYLE / SIZE / BARS match the restored pattern and nothing re-rolls it.
    const auto& ps = getParameters();
    for (int i = 0; i < ps.size() && i < (int) e.params.size(); ++i)
        if (std::abs (ps[i]->getValue() - e.params[(size_t) i]) > 1.0e-7f)
        {
            ps[i]->beginChangeGesture();
            ps[i]->setValueNotifyingHost (e.params[(size_t) i]);
            ps[i]->endChangeGesture();
        }
}

bool AutoChopAudioProcessor::applyEdit (bool undoable, const std::function<bool (ac::Snapshot&)>& change)
{
    const juce::ScopedLock el (editLock);
    auto c = getSnapshot();
    if (c == nullptr || ! c->hasAudio()) return false;
    auto s = copyCurrent();
    if (! change (*s)) return false;
    if (undoable) pushUndo (*c);
    publish (s);
    return true;
}

void AutoChopAudioProcessor::setChoice (const char* id, int index)
{
    auto* prm = apvts.getParameter (id);
    if (juce::roundToInt (prm->convertFrom0to1 (prm->getValue())) == index) return;
    prm->beginChangeGesture();
    prm->setValueNotifyingHost (prm->convertTo0to1 ((float) index));
    prm->endChangeGesture();
}

bool AutoChopAudioProcessor::moveMarker (int slice, int newStart, bool undoable)
{
    return applyEdit (undoable, [&] (ac::Snapshot& s) { return ac::moveSliceStart (s.slices, s.source->buf, s.source->rate, slice, newStart); });
}

int AutoChopAudioProcessor::addMarker (int sample)
{
    int idx = -1;
    applyEdit (true, [&] (ac::Snapshot& s)
    {
        idx = ac::addSliceMarker (s.slices, s.pattern, s.source->buf, s.source->rate, sample);
        return idx >= 0;
    });
    return idx;
}

bool AutoChopAudioProcessor::removeMarker (int slice)
{
    return applyEdit (true, [&] (ac::Snapshot& s) { return ac::removeSliceMarker (s.slices, s.pattern, s.source->buf, slice); });
}

bool AutoChopAudioProcessor::setSliceCount (int n)
{
    return applyEdit (true, [&] (ac::Snapshot& s)
    {
        auto sl = speedSlices (s, s.sliceSize, n);
        if (sl.empty() || sl.size() == s.slices.size()) return false;
        s.slices = std::move (sl);
        s.pattern = makePattern (s, s.pattern.style, s.pattern.bars, s.pattern.seed, picks());
        s.picker = pickerForNew.load();
        return true;
    });
}

bool AutoChopAudioProcessor::resetSlices()
{
    return applyEdit (true, [&] (ac::Snapshot& s)
    {
        auto sl = speedSlices (s, s.sliceSize, -1);
        if (sl.empty()) return false;
        bool same = sl.size() == s.slices.size();
        for (size_t i = 0; same && i < sl.size(); ++i) same = sl[i].start == s.slices[i].start && sl[i].end == s.slices[i].end;
        if (same) return false;
        s.slices = std::move (sl);
        s.pattern = makePattern (s, s.pattern.style, s.pattern.bars, s.pattern.seed, picks());
        s.picker = pickerForNew.load();
        return true;
    });
}

bool AutoChopAudioProcessor::addChop (int step, int slice)
{
    return applyEdit (true, [&] (ac::Snapshot& s) { return ac::addChopAtStep (s.pattern, step, juce::jlimit (0, (int) s.slices.size() - 1, slice)); });
}

bool AutoChopAudioProcessor::removeChops (int step)
{
    return applyEdit (true, [&] (ac::Snapshot& s) { return ac::removeChopsAtStep (s.pattern, step); });
}

bool AutoChopAudioProcessor::moveChop (int eventIndex, int step, bool undoable)
{
    return applyEdit (undoable, [&] (ac::Snapshot& s) { return ac::moveChopToStep (s.pattern, eventIndex, step); });
}

bool AutoChopAudioProcessor::editChop (int eventIndex, const std::function<void (ac::Event&)>& change, bool undoable)
{
    return editChops ({ eventIndex }, change, undoable);
}

// 1.8 multi-select: the same change on every chop in the list, as ONE undo step.
bool AutoChopAudioProcessor::editChops (const std::vector<int>& eventIndices, const std::function<void (ac::Event&)>& change, bool undoable)
{
    return applyEdit (undoable, [&] (ac::Snapshot& s)
    {
        bool any = false;
        std::vector<int> done;
        for (int i : eventIndices)
        {
            if (i < 0 || i >= (int) s.pattern.events.size() || std::find (done.begin(), done.end(), i) != done.end()) continue;
            done.push_back (i);
            const auto before = s.pattern.events[(size_t) i];
            change (s.pattern.events[(size_t) i]);
            if (! (s.pattern.events[(size_t) i] == before)) any = true;
        }
        if (! any) return false;
        s.pattern.edited = true;
        ac::tidyPattern (s.pattern, (int) s.slices.size());
        return true;
    });
}

bool AutoChopAudioProcessor::setChopsWord (const std::vector<int>& eventIndices, bool word)
{
    return applyEdit (true, [&] (ac::Snapshot& s)
    {
        if (! s.mixed()) return false;
        bool any = false;
        for (int i : eventIndices)
            if (i >= 0 && i < (int) s.pattern.events.size())
                any = ac::setChopWord (s.pattern.events[(size_t) i], word, s.slices, s.wordOf, s.words, s.source->rate, s.contentBpm()) || any;
        if (! any) return false;
        s.pattern.edited = true;
        ac::tidyPattern (s.pattern, (int) s.slices.size());
        return true;
    });
}

bool AutoChopAudioProcessor::removeChopsAt (const std::vector<int>& eventIndices)
{
    return applyEdit (true, [&] (ac::Snapshot& s)
    {
        const auto before = s.pattern.events.size();
        std::vector<int> ticks;
        for (int i : eventIndices) if (i >= 0 && i < (int) s.pattern.events.size()) ticks.push_back (s.pattern.events[(size_t) i].tick);
        s.pattern.events.erase (std::remove_if (s.pattern.events.begin(), s.pattern.events.end(), [&] (const ac::Event& e)
                                { return std::find (ticks.begin(), ticks.end(), e.tick) != ticks.end(); }), s.pattern.events.end());
        if (s.pattern.events.size() == before) return false;
        s.pattern.edited = true;
        ac::annotateRepeats (s.pattern);
        return true;
    });
}

bool AutoChopAudioProcessor::undo()
{
    UndoEntry e, now;
    {
        const juce::ScopedLock el (editLock);
        if (undoStack.empty()) return false;
        e = undoStack.back();
        undoStack.pop_back();
        now = captureNow (*getSnapshot());
    }
    redoStack.push_back (now);
    restore (e);
    return true;
}

bool AutoChopAudioProcessor::redo()
{
    UndoEntry e, now;
    {
        const juce::ScopedLock el (editLock);
        if (redoStack.empty()) return false;
        e = redoStack.back();
        redoStack.pop_back();
        now = captureNow (*getSnapshot());
    }
    undoStack.push_back (now);
    restore (e);
    return true;
}

void AutoChopAudioProcessor::setLoopBpm (double bpm)
{
    const juce::ScopedLock el (editLock);
    auto s = copyCurrent();
    if (! s->hasAudio()) return;
    s->loopBpm = bpm > 0.0 ? juce::jlimit (40.0, 250.0, bpm) : s->detectedBpm;
    s->loopBeats = ac::loopBeatsFor (s->source->buf.getNumSamples(), s->source->rate, s->loopBpm);
    s->stretched = nullptr; s->stretchedBpm = 0.0;
    stretchRequest.store (0.0);
    publish (s);
}

bool AutoChopAudioProcessor::ensureStretched (double hostBpm)
{
    auto c = getSnapshot();
    if (c == nullptr || ! c->hasAudio()) return false;
    if (c->stretched != nullptr && std::abs (c->stretchedBpm - hostBpm) < 0.05) return true;
    ac::AudioData::Ptr st (new ac::AudioData());
    st->rate = c->source->rate;
    ac::stretch (c->source->buf, c->source->rate, c->loopBpm / hostBpm, st->buf);

    const juce::ScopedLock el (editLock);
    auto now = getSnapshot();
    if (now->source != c->source || std::abs (now->loopBpm - c->loopBpm) > 1.0e-9) return false;   // loop changed meanwhile
    auto s = copyCurrent();
    s->stretched = st; s->stretchedBpm = hostBpm;
    publish (s);
    return true;
}

void AutoChopAudioProcessor::runStretch()
{
    ensureKeyShift();   // 1.7: first, so the stretch below is made from the vocal in the right key
    const double bpm = stretchRequest.load();
    if (bpm > 0.0) ensureStretched (bpm);
    ensureVariants();
}

// ── 1.7 TRACK KEY ─────────────────────────────────────────────────────────────
int AutoChopAudioProcessor::vocalKeyNow (const ac::Snapshot& s) const
{
    const int byHand = vocalKeyParam();
    const int k = byHand >= 0 ? juce::jmin (byHand, ac::numKeys - 1) : s.detectedKey;
    if (k < 0) return -1;
    // A tape-style SPEED moves the key too (2x = an octave: same key; 1.5x = a fifth up).
    const int speedSemis = s.keepPitch || std::abs (s.speed - 1.0f) < 1.0e-4f ? 0 : (int) std::lround (12.0 * std::log2 ((double) s.speed));
    return ac::keyTransposed (k, speedSemis);
}

int AutoChopAudioProcessor::wantedKeyShift (const ac::Snapshot& s) const
{
    if (! keyOnParam()) return 0;   // 1.8: OFF = no shift at all (TRACK KEY and the -/+ keys are ignored)
    const int track = trackKeyParam();
    const int match = track >= 0 ? ac::keyShift (vocalKeyNow (s), juce::jmin (track, ac::numKeys - 1)) : 0;
    return juce::jlimit (-12, 12, match + keyNudgeParam());
}

bool AutoChopAudioProcessor::ensureKeyShift()
{
    auto c = getSnapshot();
    if (c == nullptr || ! c->hasAudio()) return false;
    // Find the key once per vocal (on the loaded audio, before SPEED). A key in the file name wins.
    if (c->detectedKey == -2)
    {
        const auto& orig = c->original != nullptr ? c->original : (c->unshifted != nullptr ? c->unshifted : c->source);
        // 1.8: AutoFind's reader + key model (on 400 labelled vocal loops: 60 % exact key, 74 % right notes, against
        // 35 % / 65 % for 1.7's pitch histogram). A 1.7 session that had its key on keeps 1.7's answer (keyMethod 1).
        const bool legacy = c->keyMethod == 1;
        const int fromName = legacy ? ac::keyFromFilenameLegacy (c->name) : ac::keyFromFilename (c->name);
        ac::KeyResult kr;
        if (legacy) kr = ac::detectKey (orig->buf, orig->rate);
        else if (fromName < 0) kr = ac::detectKeyModel (orig->buf, orig->rate);
        else { const auto m = ac::detectKeyModel (orig->buf, orig->rate); kr.chroma = m.chroma; }   // (the note strip still shows what it sings)
        const juce::ScopedLock el (editLock);
        auto now = getSnapshot();
        if (now->original == c->original && now->detectedKey == -2)
        {
            auto s = copyCurrent();
            s->detectedKey = fromName >= 0 ? fromName : kr.key;
            s->keyFromName = fromName >= 0;
            s->keyConfidence = fromName >= 0 ? 1.0f : (legacy ? kr.margin : kr.confidence);   // 1.7: lead over the next key with other notes; 1.8: the model's sureness of the key pair
            s->chroma = kr.chroma;
            publish (s);
        }
        c = getSnapshot();
        if (! c->hasAudio()) return false;
    }
    const int want = wantedKeyShift (*c);
    if (c->keySemis == want) return true;
    const auto base = c->unshifted != nullptr ? c->unshifted : c->source;
    ac::AudioData::Ptr d = base;
    if (want != 0)
    {
        d = new ac::AudioData();
        d->rate = base->rate;
        ac::pitchShiftKeepLength (base->buf, base->rate, want, d->buf);
    }
    // Rebuild the STRETCH copy from the new audio too, so playback never drops to varispeed in between.
    ac::AudioData::Ptr st;
    if (c->stretched != nullptr && c->stretchedBpm > 0.0)
    {
        st = new ac::AudioData();
        st->rate = d->rate;
        ac::stretch (d->buf, d->rate, c->loopBpm / c->stretchedBpm, st->buf);
    }
    const juce::ScopedLock el (editLock);
    auto now = getSnapshot();
    if (now->source != c->source || now->unshifted != c->unshifted || std::abs (now->loopBpm - c->loopBpm) > 1.0e-9) return false;   // changed meanwhile: next poll
    auto s = copyCurrent();
    s->unshifted = want != 0 ? base : nullptr;
    s->source = d;
    s->keySemis = want;
    s->stretched = st; s->stretchedBpm = st != nullptr ? c->stretchedBpm : 0.0;
    s->variants.clear();   // FORMANT copies were made from the old audio
    publish (s);
    return wantedKeyShift (*s) == want;
}

bool AutoChopAudioProcessor::ensureVariants()
{
    auto c = getSnapshot();
    if (c == nullptr || ! c->hasAudio()) return false;
    const auto p = readParams();
    // Which formant shifts does this pattern need (by total pitch)?
    std::vector<double> totals;
    auto need = [&] (int semis)
    {
        const double t = semis + (double) p.pitch;
        if (std::abs (ac::ChopEngine::formantShiftFor (p, t)) <= 0.01f) return;
        for (double x : totals) if (ac::ChopEngine::formantKey (x) == ac::ChopEngine::formantKey (t)) return;
        if (totals.size() < 8) totals.push_back (t);
    };
    for (auto& e : c->pattern.events) need (e.semis);
    for (auto& f : c->fills) for (auto& e : f.events) need (e.semis);
    const bool stretchBase = p.sync == ac::syncStretch && c->stretched != nullptr;
    const double base = stretchBase ? c->stretchedBpm : 0.0;
    const auto& baseData = stretchBase ? c->stretched : c->source;
    std::vector<ac::Snapshot::Variant> want;
    bool missing = false;
    for (double t : totals)
    {
        const float shift = ac::ChopEngine::formantShiftFor (p, t);
        ac::Snapshot::Variant v; v.key = ac::ChopEngine::formantKey (t); v.base = base; v.shift = shift;
        for (auto& have : c->variants) if (have.key == v.key && have.base == base && std::abs (have.shift - shift) < 0.01f) v.data = have.data;
        if (v.data == nullptr) missing = true;
        want.push_back (v);
    }
    if (! missing && want.size() == c->variants.size()) return true;
    for (auto& v : want)
        if (v.data == nullptr)
        {
            ac::AudioData::Ptr d (new ac::AudioData());
            d->rate = baseData->rate;
            ac::formantShift (baseData->buf, baseData->rate, v.shift, d->buf);
            v.data = d;
        }
    const juce::ScopedLock el (editLock);
    auto now = getSnapshot();
    if (now->source != c->source || now->stretched != c->stretched) return false;   // changed meanwhile: next poll
    auto s = copyCurrent();
    s->variants = want;
    publish (s);
    return true;
}

juce::File AutoChopAudioProcessor::exportSlices (juce::String& error, const juce::File& baseFolder)
{
    auto s = getSnapshot();
    if (! unlocked.load()) { error = "START YOUR TRIAL TO EXPORT"; return {}; }
    if (! s->hasAudio()) { error = "LOAD A VOCAL FIRST"; return {}; }
    if (! ensureKeyShift()) ensureKeyShift();   // 1.7: the slices in the TRACK KEY
    s = getSnapshot();
    const auto vocal = juce::File::createLegalFileName (s->name.isNotEmpty() ? juce::File::createFileWithoutCheckingPath ("/" + s->name).getFileNameWithoutExtension() : juce::String ("Vocal"));
    auto root = baseFolder != juce::File() ? baseFolder
                                          : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("99Hertz").getChildFile ("AutoChop").getChildFile ("Slices");
    auto dir = root.getChildFile (vocal);
    if (dir.exists()) dir = dir.getNonexistentSibling (true);
    if (! dir.createDirectory()) { error = "CAN'T WRITE THERE"; return {}; }
    const auto& src = s->source->buf;
    const double rate = s->source->rate;
    const int fadeIn = (int) (0.003 * rate), fadeOut = (int) (0.015 * rate);
    for (size_t i = 0; i < s->slices.size(); ++i)
    {
        const auto& sl = s->slices[i];
        juce::AudioBuffer<float> b (src.getNumChannels(), sl.length());
        for (int c = 0; c < b.getNumChannels(); ++c) b.copyFrom (c, 0, src, c, sl.start, sl.length());
        b.applyGain (s->norm);
        b.applyGainRamp (0, juce::jmin (fadeIn, b.getNumSamples()), 0.0f, 1.0f);
        const int fo = juce::jmin (fadeOut, b.getNumSamples());
        b.applyGainRamp (b.getNumSamples() - fo, fo, 1.0f, 0.0f);
        const auto f = dir.getChildFile (vocal + "_" + juce::String ((int) i + 1).paddedLeft ('0', 2) + ".wav");
        std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
        juce::WavAudioFormat wav;
        auto w = os != nullptr ? wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (b.getNumChannels()).withBitsPerSample (24)) : nullptr;
        if (w == nullptr) { error = "CAN'T WRITE WAV"; return {}; }
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    return dir;
}

// ── Render ────────────────────────────────────────────────────────────────────
double AutoChopAudioProcessor::renderBpm() const  { return uiBpm.load(); }
double AutoChopAudioProcessor::renderRate() const { return getSampleRate() > 0 ? getSampleRate() : 44100.0; }

bool AutoChopAudioProcessor::render (juce::AudioBuffer<float>& out, double rate, double bpm)
{
    if (! ac::gate::audioAllowed (unlocked.load())) return false;
    auto p = readParams();
    if (! ensureKeyShift()) ensureKeyShift();   // 1.7: export in the TRACK KEY (twice: a vocal loaded just now is first analysed)
    if (p.sync == ac::syncStretch) ensureStretched (bpm);
    auto s = getSnapshot();
    if (! s->hasAudio() || s->pattern.events.empty()) return false;

    ac::ChopEngine e;
    e.prepare (rate);
    const double loopBeats = s->pattern.bars * 4.0;
    const double bps = bpm / (60.0 * rate);
    const auto cycle1 = (juce::int64) std::ceil (loopBeats / bps - 1.0e-6);
    const auto len = (int) std::llround (loopBeats / bps);
    const auto total = cycle1 + len;
    juce::AudioBuffer<float> tmp (2, (int) total);
    for (juce::int64 pos = 0; pos < total; pos += 512)
    {
        const int m = (int) juce::jmin ((juce::int64) 512, total - pos);
        e.process (s.get(), p, tmp.getWritePointer (0, (int) pos), tmp.getWritePointer (1, (int) pos), m, (double) pos * bps, bpm, true);
    }
    out.setSize (2, len);
    for (int c = 0; c < 2; ++c) out.copyFrom (c, 0, tmp, c, (int) cycle1, len);
    return true;
}

juce::String AutoChopAudioProcessor::suggestedFileName() const
{
    auto s = getSnapshot();
    const auto base = s->name.isNotEmpty() ? juce::File::createFileWithoutCheckingPath ("/" + s->name).getFileNameWithoutExtension() : juce::String ("Vocal");
    const auto style = juce::String (ac::styleName (s->pattern.style)).toLowerCase();
    return juce::File::createLegalFileName ("AutoChop " + base + " " + style.substring (0, 1).toUpperCase() + style.substring (1)
                                            + " " + juce::String (juce::roundToInt (renderBpm())) + "bpm " + juce::String (s->pattern.seed % 10000) + ".wav");
}

juce::File AutoChopAudioProcessor::renderToFile (const juce::File& target, juce::String& error)
{
    juce::AudioBuffer<float> out;
    const double rate = renderRate();
    if (! render (out, rate, renderBpm())) { error = unlocked.load() ? "LOAD A VOCAL FIRST" : "START YOUR TRIAL TO EXPORT"; return {}; }
    target.getParentDirectory().createDirectory();
    target.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os (target.createOutputStream());
    if (os == nullptr) { error = "CAN'T WRITE THERE"; return {}; }
    auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (24));
    if (w == nullptr) { error = "CAN'T WRITE WAV"; return {}; }
    w->writeFromAudioSampleBuffer (out, 0, out.getNumSamples());
    w.reset();
    return target;
}

// ── State ─────────────────────────────────────────────────────────────────────
static juce::String floatBits (float f) { uint32_t u; std::memcpy (&u, &f, 4); return juce::String::toHexString ((int) u); }
static float bitsFloat (const juce::String& s) { const uint32_t u = (uint32_t) s.getHexValue32(); float f; std::memcpy (&f, &u, 4); return f; }

void AutoChopAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.removeChild (state.getChildWithName ("Chop"), nullptr);
    auto s = getSnapshot();
    juce::ValueTree chopTree ("Chop");
    juce::MemoryBlock audioBlob;
    if (s->hasAudio())
    {
        const auto& b = (s->original != nullptr ? s->original : s->source)->buf;   // 1.6: the original; SPEED rebuilds the rest
        chopTree.setProperty ("name", s->name, nullptr);
        chopTree.setProperty ("path", s->path, nullptr);
        chopTree.setProperty ("rate", s->source->rate, nullptr);
        chopTree.setProperty ("speed", (double) s->speed, nullptr);
        chopTree.setProperty ("keepPitch", s->keepPitch, nullptr);
        chopTree.setProperty ("channels", b.getNumChannels(), nullptr);
        chopTree.setProperty ("frames", b.getNumSamples(), nullptr);
        chopTree.setProperty ("loopBpm", s->loopBpm, nullptr);
        chopTree.setProperty ("detectedBpm", s->detectedBpm, nullptr);
        chopTree.setProperty ("norm", floatBits (s->norm), nullptr);
        juce::String sl;
        for (auto& x : s->slices) sl << x.start << "," << x.end << "," << floatBits (x.rms) << "," << floatBits (x.peak) << ";";
        chopTree.setProperty ("slices", sl, nullptr);
        chopTree.setProperty ("pattern", s->pattern.toString(), nullptr);
        chopTree.setProperty ("sliceSize", s->sliceSize, nullptr);
        chopTree.setProperty ("picker", s->picker, nullptr);   // 1.5 (absent = a 1.4-or-older session)
        chopTree.setProperty ("keyMethod", s->keyMethod, nullptr);   // 1.8 (absent = a 1.7-or-older session)
        if (s->mixed())   // 1.8 MIXED: which word each syllable is in (so a session never regroups)
        {
            juce::String wo;
            for (int g : s->wordOf) wo << g << ",";
            chopTree.setProperty ("wordOf", wo, nullptr);
        }

        juce::MemoryOutputStream mo (audioBlob, false);
        {
            juce::GZIPCompressorOutputStream gz (mo, 6);
            std::vector<uint8_t> row ((size_t) b.getNumChannels() * 3);
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                for (int c = 0; c < b.getNumChannels(); ++c)
                {
                    const int v = (int) std::lround ((double) b.getSample (c, i) * q24);
                    row[(size_t) c * 3] = (uint8_t) (v & 0xff); row[(size_t) c * 3 + 1] = (uint8_t) ((v >> 8) & 0xff); row[(size_t) c * 3 + 2] = (uint8_t) ((v >> 16) & 0xff);
                }
                gz.write (row.data(), row.size());
            }
            gz.flush();
        }
    }
    chopTree.setProperty ("sizeHeld", sizeHeld.load(), nullptr);
    chopTree.setProperty ("uiScale", (double) uiScale.load(), nullptr);
    state.appendChild (chopTree, nullptr);

    juce::MemoryBlock xmlBlock;
    if (auto xml = state.createXml()) copyXmlToBinary (*xml, xmlBlock);
    juce::MemoryOutputStream out (destData, false);
    out.writeInt (stateMagic);
    out.writeInt (1);
    out.writeInt64 ((juce::int64) xmlBlock.getSize());
    out.write (xmlBlock.getData(), xmlBlock.getSize());
    out.writeInt64 ((juce::int64) audioBlob.getSize());
    out.write (audioBlob.getData(), audioBlob.getSize());
}

void AutoChopAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0) return;
    std::unique_ptr<juce::XmlElement> xml;
    juce::MemoryBlock audioBlob;
    juce::MemoryInputStream in (data, (size_t) sizeInBytes, false);
    if (sizeInBytes >= 24 && in.readInt() == stateMagic)
    {
        in.readInt();   // version
        const auto xs = in.readInt64();
        if (xs <= 0 || xs > in.getNumBytesRemaining()) return;
        juce::MemoryBlock xb;
        in.readIntoMemoryBlock (xb, (juce::pointer_sized_int) xs);
        xml = getXmlFromBinary (xb.getData(), (int) xb.getSize());
        const auto as = in.readInt64();
        if (as > 0 && as <= in.getNumBytesRemaining()) in.readIntoMemoryBlock (audioBlob, (juce::pointer_sized_int) as);
    }
    else
        xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType())) return;

    auto tree = juce::ValueTree::fromXml (*xml);
    const auto chopTree = tree.getChildWithName ("Chop");
    tree.removeChild (chopTree, nullptr);

    // 1.8 TRACK KEY on / off: a session from before 1.8 had no switch; its key was "on" if it set a track key or a -/+ shift.
    const bool hadKeyOn = tree.getChildWithProperty ("id", "keyOn").isValid();
    const bool legacyKeyOn = ! hadKeyOn && ((int) std::lround ((double) tree.getChildWithProperty ("id", "trackKey").getProperty ("value", 0.0)) != 0
                                            || (int) std::lround ((double) tree.getChildWithProperty ("id", "keyNudge").getProperty ("value", 0.0)) != 0);

    // Restore the loop, slices and pattern exactly as saved (nothing is re-detected or re-rolled).
    ac::Snapshot::Ptr s (new ac::Snapshot());
    const int ch = (int) chopTree.getProperty ("channels", 0), frames = (int) chopTree.getProperty ("frames", 0);
    const double rate = (double) chopTree.getProperty ("rate", 0.0);
    if (chopTree.isValid() && ch >= 1 && ch <= 2 && frames > 0 && rate > 0 && audioBlob.getSize() > 0)
    {
        juce::MemoryInputStream mi (audioBlob, false);
        juce::GZIPDecompressorInputStream gz (mi);
        juce::MemoryBlock raw;
        gz.readIntoMemoryBlock (raw);
        if ((juce::int64) raw.getSize() == (juce::int64) frames * ch * 3)
        {
            ac::AudioData::Ptr src (new ac::AudioData());
            src->rate = rate;
            src->buf.setSize (ch, frames);
            const auto* p = static_cast<const uint8_t*> (raw.getData());
            for (int i = 0; i < frames; ++i)
                for (int c = 0; c < ch; ++c)
                {
                    const uint8_t* q = p + ((size_t) i * (size_t) ch + (size_t) c) * 3;
                    int v = q[0] | (q[1] << 8) | (q[2] << 16);
                    if (v & 0x800000) v |= ~0xffffff;
                    src->buf.setSample (c, i, (float) (v / q24));
                }
            s->original = src;
            s->speed = juce::jlimit (0.5f, 2.0f, (float) (double) chopTree.getProperty ("speed", 1.0));   // before 1.6: 1x
            s->keepPitch = (bool) chopTree.getProperty ("keepPitch", false);
            s->source = makeSpeedSource (src, s->speed, s->keepPitch);   // deterministic: the same audio the slices were made on
            s->name = chopTree["name"].toString();
            s->path = chopTree["path"].toString();
            s->loopBpm = (double) chopTree.getProperty ("loopBpm", 120.0);
            s->detectedBpm = (double) chopTree.getProperty ("detectedBpm", s->loopBpm);
            s->loopBeats = ac::loopBeatsFor (s->source->buf.getNumSamples(), rate, s->loopBpm);
            s->norm = bitsFloat (chopTree["norm"].toString());
            if (! (s->norm > 0.0f && s->norm < 100.0f)) s->norm = 1.0f;
            for (auto& tok : juce::StringArray::fromTokens (chopTree["slices"].toString(), ";", ""))
            {
                auto f = juce::StringArray::fromTokens (tok, ",", "");
                if (f.size() != 4) continue;
                ac::Slice x; x.start = f[0].getIntValue(); x.end = f[1].getIntValue(); x.rms = bitsFloat (f[2]); x.peak = bitsFloat (f[3]);
                if (x.start >= 0 && x.end <= s->source->buf.getNumSamples() && x.end > x.start) s->slices.push_back (x);
            }
            s->sliceSize = juce::jlimit (0, ac::numSizes - 1, (int) chopTree.getProperty ("sliceSize", ac::sizeSyllable));   // before 1.3: syllables
            if (s->slices.empty()) s->slices = speedSlices (*s, s->sliceSize, -1);
            s->pattern = ac::Pattern::fromString (chopTree["pattern"].toString());
            s->picker = juce::jlimit (ac::pickerLegacy, ac::pickerSpread, (int) chopTree.getProperty ("picker", ac::pickerLegacy));   // older sessions: RANDOM as before
            s->keyMethod = chopTree.hasProperty ("keyMethod") ? juce::jlimit (1, 2, (int) chopTree.getProperty ("keyMethod")) : (legacyKeyOn ? 1 : 2);
            if (s->sliceSize == ac::sizeMixed && chopTree.hasProperty ("wordOf"))
            {
                std::vector<int> wo;
                for (auto& t : juce::StringArray::fromTokens (chopTree["wordOf"].toString(), ",", "")) if (t.isNotEmpty()) wo.push_back (t.getIntValue());
                if (wo.size() == s->slices.size())
                {
                    s->wordOf = wo;
                    for (auto& x : s->slices) { s->wordsFor.push_back (x.start); s->wordsFor.push_back (x.end); }
                }
            }
            bool ok = s->pattern.bars > 0;
            for (auto& e : s->pattern.events) if (e.slice >= (int) s->slices.size()) ok = false;
            if (! ok)
            {
                const auto styleIdx = (int) tree.getChildWithProperty ("id", "style").getProperty ("value", 0);
                s->pattern = makePattern (*s, styleIdx, 2, s->pattern.seed, picks());
                s->picker = pickerForNew.load();
            }
        }
    }
    {
        const juce::ScopedLock el (editLock);
        undoStack.clear(); redoStack.clear();
        publish (s);
    }
    sizeHeld.store ((bool) chopTree.getProperty ("sizeHeld", false));
    uiScale.store (juce::jlimit (0.8f, 1.6f, (float) (double) chopTree.getProperty ("uiScale", 1.0)));
    const bool hadSize = tree.getChildWithProperty ("id", "size").isValid();
    const bool hadSpeed = tree.getChildWithProperty ("id", "speed").isValid();
    apvts.replaceState (tree);
    if (! hadKeyOn)   // 1.8: older sessions get the switch the way they sounded
    {
        auto* ko = apvts.getParameter ("keyOn");
        ko->setValueNotifyingHost (legacyKeyOn ? 1.0f : 0.0f);
    }
    if (! hadSize)   // a session from before 1.3: keep its exact sound (FADE 0 = the old edges)
    {
        auto* f = apvts.getParameter ("fade");
        f->setValueNotifyingHost (f->convertTo0to1 (0.0f));
    }
    {   // 1.5.1: PITCH is whole semitones; an older session's fractional pitch rounds to the nearest one
        auto* pp = apvts.getParameter ("pitch");
        const float v = pp->convertFrom0to1 (pp->getValue());
        if (std::abs (v - std::round (v)) > 1.0e-4f) pp->setValueNotifyingHost (pp->convertTo0to1 (std::round (v)));
    }
    if (! hadSize || s->hasAudio())   // sessions from before 1.3 were syllables; and the size always matches the saved slices
    {
        auto* prm = apvts.getParameter ("size");
        prm->setValueNotifyingHost (prm->convertTo0to1 ((float) (s->hasAudio() ? s->sliceSize : ac::sizeSyllable)));
    }
    if (s->hasAudio() || ! hadSpeed)   // 1.6: SPEED always matches the audio the slices were made on (sessions from before 1.6: 1x, keep pitch off)
    {
        int idx = ac::speedNormalIdx;
        for (int i = 0; i < ac::numSpeeds; ++i) if (std::abs (ac::speedFor (i) - s->speed) < 1.0e-4f) idx = i;
        auto* sp = apvts.getParameter ("speed");
        sp->setValueNotifyingHost (sp->convertTo0to1 ((float) idx));
        auto* kp = apvts.getParameter ("keepPitch");
        kp->setValueNotifyingHost (s->keepPitch ? 1.0f : 0.0f);
    }
}

juce::AudioProcessorEditor* AutoChopAudioProcessor::createEditor() { return new AutoChopAudioProcessorEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AutoChopAudioProcessor(); }
