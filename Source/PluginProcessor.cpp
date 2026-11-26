#include "PluginProcessor.h"
#include "PluginEditor.h"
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
            if (wait (250) && ! threadShouldExit())
                proc.runStretch();
    }
private:
    AutoChopAudioProcessor& proc;
};

AutoChopAudioProcessor::AutoChopAudioProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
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
    pMode = apvts.getRawParameterValue ("mode");
    apvts.addParameterListener ("style", this);
    apvts.addParameterListener ("bars", this);

    current = new ac::Snapshot();
    current->livePattern = ac::generatePattern (ac::liveSlices(), ac::liveRate, (int) pStyle->load(), ac::barsFor ((int) pBars->load()),
                                                (uint32_t) juce::Random::getSystemRandom().nextInt());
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
    auto id3 = [] (const char* s) { return ParameterID { s, 3 }; };   // added in 1.2
    auto pct = AudioParameterFloatAttributes().withLabel ("%");

    // Host-facing names, same order as ac::Style (1.1 appended the last eleven).
    const StringArray styles { "Deep House", "Stutter House", "UK Garage", "Future Pop", "Ambient",
                               "Stutter Dark", "Flutter Gate", "Speed Garage", "Bassline", "Future Garage", "Jersey Club",
                               "Afro House", "Tech House", "Drum and Bass", "Trance Gate", "Trap" };
    jassert (styles.size() == ac::numStyles);
    l.add (std::make_unique<AudioParameterChoice> (id ("style"), "Style", styles, ac::deepHouse));
    l.add (std::make_unique<AudioParameterChoice> (id ("bars"), "Bars", StringArray { "1 Bar", "2 Bars", "4 Bars" }, ac::defaultBarsIdx));
    l.add (std::make_unique<AudioParameterFloat> (id ("pitch"), "Pitch", NormalisableRange<float> (-12.0f, 12.0f, 1.0f), 0.0f,
               AudioParameterFloatAttributes().withLabel ("st")
                   .withStringFromValueFunction ([] (float v, int) { return (v > 0.5f ? "+" : "") + String (roundToInt (v)); })));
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
    // 1.2 (appended): LIVE runs the pattern over the track; GRAB chops recorded / dropped audio.
    l.add (std::make_unique<AudioParameterChoice> (id3 ("mode"), "Mode", StringArray { "Live", "Grab" }, 0));
    return l;
}

bool AutoChopAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return layouts.getMainInputChannelSet() == out;
}

void AutoChopAudioProcessor::prepareToPlay (double sampleRate, int)
{
    sr = sampleRate > 0 ? sampleRate : 44100.0;
    engine.prepare (sr);
    freePpq = 0.0;
    wet = -1.0f;
    wetCoef = (float) (1.0 - std::exp (-1.0 / (0.002 * sr)));   // passthrough <-> AutoChop: two 2 ms stages
    for (auto* v : { &scratchL, &scratchR, &inCopyL, &inCopyR }) v->assign (256, 0.0f);
}

ac::EngineParams AutoChopAudioProcessor::readParams() const
{
    ac::EngineParams p;
    p.pitch = pPitch->load(); p.tone = pTone->load(); p.swing = pSwing->load(); p.gate = pGate->load();
    p.space = pSpace->load(); p.mix = pMix->load(); p.sync = juce::jlimit (0, ac::numSync - 1, (int) pSync->load());
    p.move = pMove->load(); p.moveShape = juce::jlimit (0, ac::numMoveShapes - 1, (int) pMoveShape->load());
    return p;
}

void AutoChopAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    midi.clear();   // never any MIDI out
    for (int c = getTotalNumInputChannels(); c < buffer.getNumChannels(); ++c) buffer.clear (c, 0, n);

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
        // No trial / key: the input passes through untouched.
        auditionReq.store (-1);
        if (grabState.load() == grabArmed || grabState.load() == grabRecording) grabState.store (grabCancelled);
        uiEvent.store (-1); uiPeak.store (buffer.getMagnitude (0, n));
        wet = 0.0f; wetM = 0.0f;
        return;
    }

    const int m = mode();
    if (m != lastMode) { engine.reset(); lastMode = m; }
    auto p = readParams();

    const ac::Snapshot* s = active.get();
    const int gs = grabState.load (std::memory_order_acquire);
    const bool grabbing = m == grab && (gs == grabArmed || gs == grabRecording);
    if (grabbing) runGrab (buffer, n, ppq, bpm, playing, barBeats, lastBar);

    // What plays: LIVE = the pattern over the input (while the transport runs); GRAB = the chops (input muted),
    // or the input untouched while nothing is loaded or a grab is under way.
    const bool hasChops = s != nullptr && s->hasAudio();
    const float target = m == live ? (playing ? 1.0f : 0.0f) : ((hasChops && ! grabbing) ? 1.0f : 0.0f);
    if (wet < 0.0f) { wet = target; wetM = target; }
    if (wet == 0.0f && target == 0.0f && ! (m == grab && hasChops))
    {
        // Pure passthrough (bit-identical). LIVE still feeds its input buffer so repeats have audio at once.
        if (m == live && s != nullptr)
        {
            for (int done = 0; done < n;)
            {
                const int c = juce::jmin (256, n - done);
                const float* il = buffer.getReadPointer (0, done);
                const float* ir = buffer.getReadPointer (juce::jmin (1, buffer.getNumChannels() - 1), done);
                engine.processLive (s->livePattern, s->livePattern.style, p, il, ir, scratchL.data(), scratchR.data(), c,
                                    ppq + done * bpm / (60.0 * sr), bpm, false);
                done += c;
            }
        }
        uiEvent.store (-1); uiPeak.store (buffer.getMagnitude (0, n));
        return;
    }

    if (const int a = auditionReq.exchange (-1); a >= 0 && m == grab) engine.audition (s, p, a, bpm);

    const int nch = buffer.getNumChannels();
    for (int done = 0; done < n;)
    {
        const int c = juce::jmin (256, n - done);
        float* o0 = buffer.getWritePointer (0, done);
        float* o1 = nch > 1 ? buffer.getWritePointer (1, done) : nullptr;
        std::copy (o0, o0 + c, inCopyL.begin());
        std::copy (o1 != nullptr ? o1 : o0, (o1 != nullptr ? o1 : o0) + c, inCopyR.begin());
        const double cp = ppq + done * bpm / (60.0 * sr);
        if (m == live)
            engine.processLive (s->livePattern, s->livePattern.style, p, inCopyL.data(), inCopyR.data(), scratchL.data(), scratchR.data(), c, cp, bpm, playing);
        else
            engine.process (s, p, scratchL.data(), scratchR.data(), c, cp, bpm, playing);
        for (int i = 0; i < c; ++i)
        {
            if (wet != target)
            {
                wetM += (target - wetM) * wetCoef; if (std::abs (target - wetM) < 1.0e-6f) wetM = target;
                wet += (wetM - wet) * wetCoef;     if (std::abs (wetM - wet) < 1.0e-6f && wetM == target) wet = target;
            }
            const float l = scratchL[(size_t) i], r = scratchR[(size_t) i];
            if (o1 != nullptr)
            {
                o0[i] = wet == 1.0f ? l : inCopyL[(size_t) i] * (1.0f - wet) + l * wet;
                o1[i] = wet == 1.0f ? r : inCopyR[(size_t) i] * (1.0f - wet) + r * wet;
            }
            else
            {
                const float mono = 0.5f * (l + r);
                o0[i] = wet == 1.0f ? mono : inCopyL[(size_t) i] * (1.0f - wet) + mono * wet;
            }
        }
        done += c;
    }
    uiEvent.store (playing ? engine.playingEvent() : -1);
    uiPeak.store (buffer.getMagnitude (0, n));
}

// ── GRAB: record N bars of the input from the next bar line ──────────────────
void AutoChopAudioProcessor::runGrab (const juce::AudioBuffer<float>& in, int n, double ppq, double bpm, bool playing,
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
            grabBuf.copyFrom (ch, 0, in, juce::jmin (ch, in.getNumChannels() - 1), (int) k, c);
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
        grabBuf.copyFrom (ch, (int) grabPos, in, juce::jmin (ch, in.getNumChannels() - 1), 0, c);
    grabPos += c;
    grabProgress.store ((float) grabPos / (float) grabLen);
    if (grabPos >= grabLen) grabState.store (grabDone, std::memory_order_release);
}

bool AutoChopAudioProcessor::armGrab()
{
    const int st = grabState.load();
    if (st == grabArmed || st == grabRecording) { cancelGrab(); return false; }
    if (! unlocked.load()) return false;
    if (st == grabDone) serviceGrab();
    grabBars = ac::barsFor ((int) pBars->load());
    grabBarsUi.store (grabBars);
    // Room for the grab even if the host slows down a lot (16 beats a bar max, 30 BPM floor).
    const double floorBpm = juce::jmax (20.0, juce::jmin (uiBpm.load() * 0.5, 60.0));
    const int ch = juce::jlimit (1, 2, getTotalNumInputChannels());
    const int len = (int) std::ceil (grabBars * 8.0 * 60.0 / floorBpm * juce::jmax (8000.0, sr)) + 16;
    grabBuf.setSize (ch, len, false, true, false);
    grabBuf.clear();
    grabProgress.store (0.0f);
    setMode (grab);
    grabState.store (grabArmed, std::memory_order_release);
    return true;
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
    if (loadAudio (take, sr, name, {}, {}, grabBpm)) { setMode (grab); say ("CHOPPING"); }
    else say ("NOTHING TO CHOP: WAS THE TRACK PLAYING?");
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

void AutoChopAudioProcessor::publish (ac::Snapshot::Ptr s)
{
    {
        const juce::ScopedLock gl (garbageLock);
        garbage.add (s);
        if (s->source != nullptr) dataGarbage.addIfNotAlreadyThere (s->source);
        if (s->stretched != nullptr) dataGarbage.addIfNotAlreadyThere (s->stretched);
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
    setMode (grab);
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
    auto slices = ac::sliceAudio (src->buf, rate, bpm);
    if (slices.empty()) return false;

    const juce::ScopedLock el (editLock);
    auto before = getSnapshot();
    ac::Snapshot::Ptr s (new ac::Snapshot());
    if (before != nullptr) s->livePattern = before->livePattern;
    s->source = src;
    s->slices = std::move (slices);
    s->detectedBpm = s->loopBpm = bpm;
    s->loopBeats = ac::loopBeatsFor (len, rate, bpm);
    s->norm = juce::jlimit (0.25f, 8.0f, 0.56f / peak);   // loudest peak at -5 dBFS: headroom for SPACE
    s->name = name; s->path = path;
    const uint32_t sd = seed.has_value() ? *seed : (uint32_t) juce::Random::getSystemRandom().nextInt();
    s->pattern = ac::generatePattern (s->slices, rate, (int) pStyle->load(), ac::barsFor ((int) pBars->load()), sd);
    if (before != nullptr && before->hasAudio()) pushUndo (*before);   // a new grab / file: UNDO brings the old one back
    publish (s);
    return true;
}

void AutoChopAudioProcessor::chop() { chopWithSeed ((uint32_t) juce::Random::getSystemRandom().nextInt()); }

void AutoChopAudioProcessor::chopWithSeed (uint32_t seed)
{
    const juce::ScopedLock el (editLock);
    auto s = copyCurrent();
    pushUndo (*s);
    if (mode() == live)
        s->livePattern = ac::generatePattern (ac::liveSlices(), ac::liveRate, (int) pStyle->load(), ac::barsFor ((int) pBars->load()), seed);
    else
    {
        if (! s->hasAudio()) { undoStack.pop_back(); return; }
        s->pattern = ac::generatePattern (s->slices, s->source->rate, (int) pStyle->load(), ac::barsFor ((int) pBars->load()), seed);
    }
    publish (s);
}

void AutoChopAudioProcessor::regenerateIfNeeded()
{
    const juce::ScopedLock el (editLock);
    auto c = getSnapshot();
    if (c == nullptr) return;
    const int style = juce::jlimit (0, ac::numStyles - 1, (int) pStyle->load());
    const int bars = ac::barsFor ((int) pBars->load());
    const auto liveSl = ac::liveSlices();
    auto stale = [&] (const ac::Pattern& p, int n) { return p.style != style || p.bars != bars || p.numSlices != n; };
    const bool grabStale = c->hasAudio() && stale (c->pattern, (int) c->slices.size());
    const bool liveStale = stale (c->livePattern, (int) liveSl.size());
    if (! grabStale && ! liveStale) return;
    auto s = copyCurrent();
    bool pushed = false;
    auto remake = [&] (const ac::Pattern& old, ac::Pattern& out, const std::vector<ac::Slice>& sl, double rate)
    {
        if (old.edited && old.style == style && old.numSlices == (int) sl.size())
            out = ac::resizePattern (old, bars);                  // hand-made: keep it, just repeat / trim
        else
        {
            if (old.edited && ! pushed) { pushUndo (*c); pushed = true; }   // a new style replaces hand edits: UNDO brings them back
            out = ac::generatePattern (sl, rate, style, bars, old.seed);
        }
    };
    if (grabStale) remake (c->pattern, s->pattern, s->slices, s->source->rate);
    if (liveStale) remake (c->livePattern, s->livePattern, liveSl, ac::liveRate);
    publish (s);
}

// ── Manual editing ────────────────────────────────────────────────────────────
void AutoChopAudioProcessor::pushUndo (const ac::Snapshot& s)
{
    undoStack.push_back (new ac::Snapshot (s));
    if (undoStack.size() > 50) undoStack.erase (undoStack.begin());
}

bool AutoChopAudioProcessor::applyEdit (bool undoable, const std::function<bool (ac::Snapshot&)>& change, bool needsAudio)
{
    const juce::ScopedLock el (editLock);
    auto c = getSnapshot();
    if (c == nullptr || (needsAudio && ! c->hasAudio())) return false;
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
        auto sl = ac::resliceTo (s.source->buf, s.source->rate, s.loopBpm, n);
        if (sl.empty() || sl.size() == s.slices.size()) return false;
        s.slices = std::move (sl);
        s.pattern = ac::generatePattern (s.slices, s.source->rate, s.pattern.style, s.pattern.bars, s.pattern.seed);
        return true;
    });
}

bool AutoChopAudioProcessor::resetSlices()
{
    return applyEdit (true, [&] (ac::Snapshot& s)
    {
        auto sl = ac::sliceAudio (s.source->buf, s.source->rate, s.loopBpm);
        if (sl.empty()) return false;
        bool same = sl.size() == s.slices.size();
        for (size_t i = 0; same && i < sl.size(); ++i) same = sl[i].start == s.slices[i].start && sl[i].end == s.slices[i].end;
        if (same) return false;
        s.slices = std::move (sl);
        s.pattern = ac::generatePattern (s.slices, s.source->rate, s.pattern.style, s.pattern.bars, s.pattern.seed);
        return true;
    });
}

bool AutoChopAudioProcessor::addChop (int step, int slice)
{
    const bool lv = mode() == live;
    return applyEdit (true, [&] (ac::Snapshot& s)
    {
        auto& pat = patternOf (s);
        if (lv)
        {
            // LIVE: a new chop plays the input (not a repeat of the chop before it).
            int prev = -1;
            for (auto& e : pat.events) if (e.tick < step * ac::ticksPerStep) prev = e.slice;
            return ac::addChopAtStep (pat, step, (prev + 1 + 8) % 8);
        }
        return ac::addChopAtStep (pat, step, juce::jlimit (0, (int) s.slices.size() - 1, slice));
    }, ! lv);
}

bool AutoChopAudioProcessor::removeChops (int step)
{
    return applyEdit (true, [&] (ac::Snapshot& s) { return ac::removeChopsAtStep (patternOf (s), step); }, mode() != live);
}

bool AutoChopAudioProcessor::moveChop (int eventIndex, int step, bool undoable)
{
    return applyEdit (undoable, [&] (ac::Snapshot& s) { return ac::moveChopToStep (patternOf (s), eventIndex, step); }, mode() != live);
}

bool AutoChopAudioProcessor::editChop (int eventIndex, const std::function<void (ac::Event&)>& change, bool undoable)
{
    return applyEdit (undoable, [&] (ac::Snapshot& s)
    {
        auto& pat = patternOf (s);
        if (eventIndex < 0 || eventIndex >= (int) pat.events.size()) return false;
        const auto before = pat.events[(size_t) eventIndex];
        change (pat.events[(size_t) eventIndex]);
        if (pat.events[(size_t) eventIndex] == before) return false;
        pat.edited = true;
        ac::tidyPattern (pat, &pat == &s.livePattern ? 8 : (int) s.slices.size());
        return true;
    }, mode() != live);
}

bool AutoChopAudioProcessor::undo()
{
    ac::Pattern restored;
    {
        const juce::ScopedLock el (editLock);
        if (undoStack.empty()) return false;
        auto step = undoStack.back();
        undoStack.pop_back();
        ac::Snapshot::Ptr s (new ac::Snapshot (*step));
        restored = patternOf (*s);
        publish (s);
    }
    // Put STYLE / BARS back to what the restored pattern was made with (so nothing re-rolls it).
    setChoice ("style", restored.style);
    for (int i = 0; i < ac::numBarChoices; ++i) if (ac::barsFor (i) == restored.bars) setChoice ("bars", i);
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
    const double bpm = stretchRequest.load();
    if (bpm > 0.0) ensureStretched (bpm);
}

// ── Render ────────────────────────────────────────────────────────────────────
double AutoChopAudioProcessor::renderBpm() const  { return uiBpm.load(); }
double AutoChopAudioProcessor::renderRate() const { return getSampleRate() > 0 ? getSampleRate() : 44100.0; }

bool AutoChopAudioProcessor::render (juce::AudioBuffer<float>& out, double rate, double bpm)
{
    if (! ac::gate::audioAllowed (unlocked.load())) return false;
    auto p = readParams();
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
        const auto& b = s->source->buf;
        chopTree.setProperty ("name", s->name, nullptr);
        chopTree.setProperty ("path", s->path, nullptr);
        chopTree.setProperty ("rate", s->source->rate, nullptr);
        chopTree.setProperty ("channels", b.getNumChannels(), nullptr);
        chopTree.setProperty ("frames", b.getNumSamples(), nullptr);
        chopTree.setProperty ("loopBpm", s->loopBpm, nullptr);
        chopTree.setProperty ("detectedBpm", s->detectedBpm, nullptr);
        chopTree.setProperty ("norm", floatBits (s->norm), nullptr);
        juce::String sl;
        for (auto& x : s->slices) sl << x.start << "," << x.end << "," << floatBits (x.rms) << "," << floatBits (x.peak) << ";";
        chopTree.setProperty ("slices", sl, nullptr);
        chopTree.setProperty ("pattern", s->pattern.toString(), nullptr);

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
    chopTree.setProperty ("livePattern", s->livePattern.toString(), nullptr);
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
            s->source = src;
            s->name = chopTree["name"].toString();
            s->path = chopTree["path"].toString();
            s->loopBpm = (double) chopTree.getProperty ("loopBpm", 120.0);
            s->detectedBpm = (double) chopTree.getProperty ("detectedBpm", s->loopBpm);
            s->loopBeats = ac::loopBeatsFor (frames, rate, s->loopBpm);
            s->norm = bitsFloat (chopTree["norm"].toString());
            if (! (s->norm > 0.0f && s->norm < 100.0f)) s->norm = 1.0f;
            for (auto& tok : juce::StringArray::fromTokens (chopTree["slices"].toString(), ";", ""))
            {
                auto f = juce::StringArray::fromTokens (tok, ",", "");
                if (f.size() != 4) continue;
                ac::Slice x; x.start = f[0].getIntValue(); x.end = f[1].getIntValue(); x.rms = bitsFloat (f[2]); x.peak = bitsFloat (f[3]);
                if (x.start >= 0 && x.end <= frames && x.end > x.start) s->slices.push_back (x);
            }
            if (s->slices.empty()) s->slices = ac::sliceAudio (src->buf, rate, s->loopBpm);
            s->pattern = ac::Pattern::fromString (chopTree["pattern"].toString());
            bool ok = s->pattern.bars > 0;
            for (auto& e : s->pattern.events) if (e.slice >= (int) s->slices.size()) ok = false;
            if (! ok)
            {
                const auto styleIdx = (int) tree.getChildWithProperty ("id", "style").getProperty ("value", 0);
                s->pattern = ac::generatePattern (s->slices, rate, styleIdx, 2, s->pattern.seed);
            }
        }
    }
    {
        auto lp = ac::Pattern::fromString (chopTree["livePattern"].toString());
        if (lp.bars <= 0 || lp.numSlices != 8)
        {
            const auto styleIdx = (int) tree.getChildWithProperty ("id", "style").getProperty ("value", 0);
            const auto barsIdx = (int) tree.getChildWithProperty ("id", "bars").getProperty ("value", ac::defaultBarsIdx);
            lp = ac::generatePattern (ac::liveSlices(), ac::liveRate, styleIdx, ac::barsFor (barsIdx), (uint32_t) juce::Random::getSystemRandom().nextInt());
        }
        s->livePattern = lp;
    }
    {
        const juce::ScopedLock el (editLock);
        undoStack.clear();
        publish (s);
    }
    apvts.replaceState (tree);
}

juce::AudioProcessorEditor* AutoChopAudioProcessor::createEditor() { return new AutoChopAudioProcessorEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AutoChopAudioProcessor(); }
