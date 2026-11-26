// AutoChop offline test app.
// Usage: AutoChopTest <outdir> [name=key ...]
//  - slicing on Sam's real vocals: sorted, no overlaps, nothing shorter than the minimum
//  - marker clean-up unit test (the old VocalChop overlap bug)
//  - every style lands on the host grid, sample-accurate, at several tempos (and with swing)
//  - no clicks at slice boundaries (sine source: chokes, gates, reverse, pitch moves)
//  - pattern deterministic for a seed; restored identically from saved state
//  - rendered WAV == realtime output
//  - unlicensed / expired = silence; no MIDI ever produced
//  - demo WAVs: every style on every vocal, 4 bars at 124-130 BPM
//  - licence keys, UI snapshots (+ overlap check)
#include <juce_audio_utils/juce_audio_utils.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "LicenceTests.h"
#include <cmath>

using ACP = AutoChopAudioProcessor;
static constexpr double SR = 48000.0;
static int failures = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

// Test vocals: our own, made with VocalMaker (Kokoro TTS, Apache-2.0, sung by WORLD). Never sample-pack vocals.
static const char* vocalFiles[] = { "take-me-higher_128bpm.wav", "feel-the-music_128bpm.wav", "move-your-body_128bpm.wav" };
static const char* vocalNames[] = { "take-me-higher", "feel-the-music", "move-your-body" };
static juce::String vocalPath (int v)
{
    return juce::File (juce::String (__FILE__)).getParentDirectory().getChildFile ("vocals").getChildFile (vocalFiles[v]).getFullPathName();
}
// v1.0 regression only (legacy mode, never rendered for anyone): the stems the 1.0 demos were made from.
static juce::String legacyPath (int v)
{
    static const char* stems[] = { "90s-piano-house-15", "gta6-03-prospa-rum-coke", "gta6-04-miami-1980s" };
    const char* home = std::getenv ("HOME");
    return juce::File (juce::String (home != nullptr ? home : "")).getChildFile ("99hertz/ads/how-to-make/out/stems").getChildFile (stems[v]).getChildFile ("vocal.wav").getFullPathName();
}

struct PH : juce::AudioPlayHead
{
    double bpm = 120.0, ppq = 0.0; bool playing = true;
    int num = 4, den = 4; bool sendBar = false;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p; p.setBpm (bpm); p.setPpqPosition (ppq); p.setIsPlaying (playing);
        p.setTimeSignature (juce::AudioPlayHead::TimeSignature { num, den });
        if (sendBar) { const double bb = num * 4.0 / den; p.setPpqPositionOfLastBarStart (std::floor (ppq / bb + 1e-9) * bb); }
        return p;
    }
};

static void setLic (ACP& p, int kind)
{
    hz::LicenceInfo li; li.kind = (hz::LicenceInfo::Kind) kind; li.email = "buyer@example.com";
    li.expires = kind == hz::LicenceInfo::trial ? juce::Time::currentTimeMillis() / 1000 + 5 * 86400 - 60 : 0;
    p.setLicenceInfo (li);
}

static void setParam (ACP& p, const char* id, float plain)
{
    auto* prm = p.apvts.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
}

static std::unique_ptr<ACP> makeProc (int lic = hz::LicenceInfo::pro, double sr = SR, int bs = 512)
{
    auto p = std::make_unique<ACP>();
    setLic (*p, lic);
    p->setRateAndBufferSizeDetails (sr, bs);
    p->prepareToPlay (sr, bs);
    setParam (*p, "mode", ACP::grab);   // most tests are about the chops; LIVE tests switch back
    return p;
}

static bool loadPath (ACP& p, const juce::String& path, uint32_t seed, bool realName = true)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (juce::File (path)));
    if (! r) return false;
    juce::AudioBuffer<float> b ((int) r->numChannels, (int) r->lengthInSamples);
    r->read (&b, 0, b.getNumSamples(), 0, true, true);
    // Real file name, so the tempo in it is used (as when you drop the file in). v1.0's tests always said "vocal.wav".
    return p.loadAudio (b, r->sampleRate, realName ? juce::File (path).getFileName() : juce::String ("vocal.wav"), path, seed);
}
static bool loadVocal (ACP& p, int v, uint32_t seed = 1234) { return loadPath (p, vocalPath (v), seed); }

// Realtime run from ppq 0: the host moves the playhead each block.
// Input fed to the effect: nothing by default (so only AutoChop's own sound is measured).
static const juce::AudioBuffer<float>* runInput = nullptr;
static double runStartPpq = 0.0;
static juce::AudioBuffer<float> runRealtime (ACP& p, double bpm, juce::int64 total, int bs, juce::MidiBuffer* midiIn = nullptr, int* midiOutEvents = nullptr)
{
    PH ph; ph.bpm = bpm;
    p.setPlayHead (&ph);
    juce::AudioBuffer<float> out (2, (int) total), blk (2, bs);
    for (juce::int64 pos = 0; pos < total; pos += bs)
    {
        const int m = (int) juce::jmin ((juce::int64) bs, total - pos);
        ph.ppq = runStartPpq + (double) pos * bpm / (60.0 * p.getSampleRate());
        juce::AudioBuffer<float> b (blk.getArrayOfWritePointers(), 2, m);
        for (int c = 0; c < 2; ++c)
        {
            if (runInput != nullptr) b.copyFrom (c, 0, *runInput, juce::jmin (c, runInput->getNumChannels() - 1), (int) (pos % juce::jmax (1, runInput->getNumSamples() - m)), m);
            else b.clear (c, 0, m);
        }
        juce::MidiBuffer midi;
        if (midiIn != nullptr && pos == 0) midi = *midiIn;
        p.processBlock (b, midi);
        if (midiOutEvents != nullptr) *midiOutEvents += midi.getNumEvents();
        for (int c = 0; c < 2; ++c) out.copyFrom (c, (int) pos, b, c, 0, m);
    }
    p.setPlayHead (nullptr);
    return out;
}

static void writeWav (const juce::File& f, const juce::AudioBuffer<float>& b, double sr)
{
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
    juce::WavAudioFormat wav;
    auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (b.getNumChannels()).withBitsPerSample (24));
    if (w) w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

// ── 1. Slicing ───────────────────────────────────────────────────────────────
static void markerTests()
{
    std::printf ("\n== Marker clean-up (old overlap bug) ==\n");
    const int minLen = 100;
    auto m = ac::cleanMarkers ({ 500, 100, 100, 130, 950, 9990, 2000, 260, 1960, -5, 20000 }, 10000, minLen);
    bool sorted = true, spaced = true;
    for (size_t i = 1; i < m.size(); ++i) { if (m[i] <= m[i - 1]) sorted = false; if (m[i] - m[i - 1] < minLen) spaced = false; }
    check (sorted, "markers sorted, no duplicates");
    check (spaced, "no two markers closer than the minimum (merged)");
    check (! m.empty() && 10000 - m.back() >= minLen, "too-short last slice folded into the previous one");
    check (m.front() == 0, "negative marker clamped to 0");
    juce::String s; for (int v : m) s << v << " ";
    std::printf ("    -> %s\n", s.toRawUTF8());
}

static void sliceTests()
{
    std::printf ("\n== Slicing Sam's vocals ==\n");
    for (int v = 0; v < 3; ++v)
    {
        auto p = makeProc();
        if (! loadPath (*p, vocalPath (v), 1234, false))   // no tempo in the name: the detector has to find it
             { check (false, juce::String ("load ") + vocalNames[v]); continue; }
        auto s = p->getSnapshot();
        const auto& sl = s->slices;
        const int minLen = (int) std::ceil (ac::minSliceSeconds * s->source->rate);
        bool sorted = true, noOverlap = true, longEnough = true, inside = true;
        int shortest = 1 << 30;
        for (size_t i = 0; i < sl.size(); ++i)
        {
            shortest = juce::jmin (shortest, sl[i].length());
            if (sl[i].length() < minLen) longEnough = false;
            if (sl[i].start < 0 || sl[i].end > s->source->buf.getNumSamples()) inside = false;
            if (i > 0 && sl[i].start <= sl[i - 1].start) sorted = false;
            if (i > 0 && sl[i].start < sl[i - 1].end) noOverlap = false;
        }
        std::printf ("    %-18s %5.2f s  loop %.2f BPM (%d beats)  %d slices, shortest %.0f ms\n", vocalNames[v],
                     s->source->buf.getNumSamples() / s->source->rate, s->loopBpm, s->loopBeats, (int) sl.size(), shortest * 1000.0 / s->source->rate);
        check (sl.size() >= 6 && (int) sl.size() <= ac::maxSlices, juce::String (vocalNames[v]) + ": slice count sensible (" + juce::String ((int) sl.size()) + ")");
        check (sorted && noOverlap, juce::String (vocalNames[v]) + ": sorted, no overlapping slices");
        check (longEnough, juce::String (vocalNames[v]) + ": no slice shorter than " + juce::String (ac::minSliceSeconds * 1000.0, 0) + " ms");
        check (inside, juce::String (vocalNames[v]) + ": all slices inside the file");
        check (s->loopBpm > 80 && s->loopBpm < 180, juce::String (vocalNames[v]) + ": loop tempo detected (" + juce::String (s->loopBpm, 2) + ")");
    }
    // Filename tempo (Splice style).
    check (std::abs (ac::bpmFromFilename ("DS_DH_vocal_loop_124_Am_hook.wav") - 124.0) < 0.01, "BPM from Splice-style file name");
    check (std::abs (ac::bpmFromFilename ("Vocal Chop 128bpm Fmin.aif") - 128.0) < 0.01, "BPM from '128bpm' in the name");
    check (ac::bpmFromFilename ("vocal.wav") == 0.0, "no BPM in a plain name");
}

// ── 2. Grid ──────────────────────────────────────────────────────────────────
static void gridTests()
{
    std::printf ("\n== Patterns land on the host grid (sample-accurate) ==\n");
    const double tempos[] = { 90.0, 124.0, 127.5, 140.0, 174.0 };
    for (int style = 0; style < ac::numStyles; ++style)
    {
        int bad = 0, total = 0, missing = 0;
        for (double bpm : tempos)
            for (float swing : { 50.0f, 62.0f })
            {
                auto p = makeProc();
                setParam (*p, "style", (float) style);
                setParam (*p, "bars", 1);   // 2 bars
                setParam (*p, "swing", swing);
                setParam (*p, "sync", ac::syncOff);
                loadVocal (*p, 1, 77);
                auto s = p->getSnapshot();
                std::vector<ac::ChopEngine::Trigger> log;
                p->engineForTest().log = &log;
                const double loopBeats = s->pattern.bars * 4.0, bps = bpm / (60.0 * SR);
                const auto len = (juce::int64) std::ceil (2.0 * loopBeats / bps);
                runRealtime (*p, bpm, len, 480);
                p->engineForTest().log = nullptr;
                missing += (int) (2 * s->pattern.events.size()) - (int) log.size();
                for (auto& t : log)
                {
                    const int cycle = (int) std::floor (t.ppq / loopBeats + 1e-9);
                    const double e = cycle * loopBeats + ac::tickToBeats (s->pattern.events[(size_t) t.event].tick, swing);
                    const auto want = (juce::int64) std::ceil (e * 60.0 / bpm * SR - 1e-6);
                    if (t.sample != want) ++bad;
                    ++total;
                }
            }
        check (bad == 0 && missing == 0 && total > 0,
               juce::String (ac::styleName (style)) + ": " + juce::String (total) + " chops on the grid at 90-174 BPM, straight + swing (off by >0 samples: "
                   + juce::String (bad) + ", missed: " + juce::String (missing) + ")");
    }

    // Audio actually starts on the grid sample (not only the scheduler).
    {
        auto p = makeProc();
        setParam (*p, "space", 0); setParam (*p, "sync", ac::syncOff);
        loadVocal (*p, 0, 5);
        auto s = p->getSnapshot();
        const double bpm = 127.0;
        const auto& e0 = s->pattern.events.front();
        const auto want = (juce::int64) std::ceil (ac::tickToBeats (e0.tick, p->apvts.getRawParameterValue ("swing")->load()) * 60.0 / bpm * SR - 1e-6);
        auto out = runRealtime (*p, bpm, want + 2000, 256);
        juce::int64 first = -1;
        for (int i = 0; i < out.getNumSamples() && first < 0; ++i) if (std::abs (out.getSample (0, i)) > 1e-9f || std::abs (out.getSample (1, i)) > 1e-9f) first = i;
        check (first >= want && first <= want + 3, "first chop's audio starts on its grid sample (" + juce::String (first) + " vs " + juce::String (want) + ")");
    }
}

// ── 3. Clicks ────────────────────────────────────────────────────────────────
static void clickTests()
{
    std::printf ("\n== No clicks at slice boundaries ==\n");
    // Sine source: any hard cut shows up as a big second-difference spike.
    const double srcRate = 44100.0;
    juce::AudioBuffer<float> sine (1, (int) (srcRate * 8.0));
    for (int i = 0; i < sine.getNumSamples(); ++i)
    {
        const double t = i / srcRate;
        const double am = 0.35 + 0.65 * (0.5 + 0.5 * std::sin (juce::MathConstants<double>::twoPi * 2.0 * t));   // syllable-ish swells
        sine.setSample (0, i, (float) (0.8 * am * std::sin (juce::MathConstants<double>::twoPi * 220.0 * t)));
    }
    for (int style = 0; style < ac::numStyles; ++style)
        for (int sync : { (int) ac::syncStretch, (int) ac::syncOff })
        {
            auto p = makeProc();
            setParam (*p, "style", (float) style); setParam (*p, "bars", 2); setParam (*p, "space", 0); setParam (*p, "gate", 70);
            setParam (*p, "sync", (float) sync);
            p->loadAudio (sine, srcRate, "sine 120bpm.wav", {}, 99);
            const double bpm = 124.0;
            if (sync == ac::syncStretch) p->ensureStretched (bpm);
            auto s = p->getSnapshot();
            auto out = runRealtime (*p, bpm, (juce::int64) (16.0 * 60.0 / bpm * SR), 512);
            // Highest pitch in the pattern sets the natural ceiling for the second difference.
            int maxSemis = 0;
            for (auto& e : s->pattern.events) maxSemis = juce::jmax (maxSemis, e.semis);
            const double f = 220.0 * std::pow (2.0, maxSemis / 12.0) * (sync == ac::syncStretch ? 1.0 : 1.0);
            const double natural = 0.8 * s->norm * std::pow (juce::MathConstants<double>::twoPi * f / SR, 2.0);
            float worst = 0.0f;
            for (int c = 0; c < 2; ++c)
                for (int i = 2; i < out.getNumSamples(); ++i)
                    worst = juce::jmax (worst, std::abs (out.getSample (c, i) - 2.0f * out.getSample (c, i - 1) + out.getSample (c, i - 2)));
            check (worst < natural * 1.6 + 0.004, juce::String (ac::styleName (style)) + " / " + ac::syncName (sync) + ": worst 2nd difference "
                                                     + juce::String (worst, 4) + " (sine alone " + juce::String (natural, 4) + ", a click is > 0.1)");
        }
}

// ── 4. Determinism + state ───────────────────────────────────────────────────
static void determinismTests()
{
    std::printf ("\n== Deterministic patterns + state restore ==\n");
    auto p = makeProc();
    loadVocal (*p, 2, 1);
    auto s = p->getSnapshot();
    int same = 0, differ = 0;
    for (int style = 0; style < ac::numStyles; ++style)
        for (int bars : { 1, 2, 4 })
            for (uint32_t seed : { 1u, 42u, 31337u, 4000000000u })
            {
                const auto a = ac::generatePattern (s->slices, s->source->rate, style, bars, seed);
                const auto b = ac::generatePattern (s->slices, s->source->rate, style, bars, seed);
                const auto c = ac::generatePattern (s->slices, s->source->rate, style, bars, seed + 1);
                if (a == b && ! a.events.empty()) ++same;
                if (! (a == c)) ++differ;
                // round trip through the saved string
                if (! (ac::Pattern::fromString (a.toString()) == a)) same -= 1000;
            }
    check (same == ac::numStyles * 3 * 4, "same seed -> identical pattern (every style, 1/2/4 bars), string round trip exact");
    check (differ >= ac::numStyles * 3 * 4 - 2, "a new seed gives a new pattern (" + juce::String (differ) + " of " + juce::String (ac::numStyles * 12) + ")");

    // Every style + bars: hits exist, inside the pattern, one per tick, valid slices.
    bool sane = true;
    for (int style = 0; style < ac::numStyles; ++style)
        for (int bars : { 1, 2, 4 })
        {
            const auto a = ac::generatePattern (s->slices, s->source->rate, style, bars, 9);
            if (a.events.size() < (size_t) bars * 2) sane = false;
            for (size_t i = 0; i < a.events.size(); ++i)
            {
                const auto& e = a.events[i];
                if (e.tick < 0 || e.tick + e.len > a.lengthTicks() || e.slice < 0 || e.slice >= (int) s->slices.size()) sane = false;
                if (i > 0 && e.tick <= a.events[i - 1].tick) sane = false;
            }
        }
    check (sane, "every style x bars: events inside the loop, one per tick, valid slices");

    // Session restore: same audio (bit-exact), slices, pattern, params, and the same sound.
    auto a = makeProc();
    loadVocal (*a, 1, 555);
    setParam (*a, "style", ac::ukGarage); setParam (*a, "bars", 2); a->regenerateIfNeeded();
    a->chopWithSeed (8080);
    a->setLoopBpm (125.0);
    setParam (*a, "pitch", 3); setParam (*a, "tone", -30); setParam (*a, "swing", 63); setParam (*a, "space", 35); setParam (*a, "gate", 80);
    juce::MemoryBlock st;
    a->getStateInformation (st);
    auto b = makeProc();
    b->setStateInformation (st.getData(), (int) st.getSize());
    b->regenerateIfNeeded();   // must NOT change anything
    auto sa = a->getSnapshot(), sb = b->getSnapshot();
    bool audioSame = sb->hasAudio() && sa->source->buf.getNumSamples() == sb->source->buf.getNumSamples()
                     && sa->source->buf.getNumChannels() == sb->source->buf.getNumChannels();
    for (int c = 0; audioSame && c < sa->source->buf.getNumChannels(); ++c)
        audioSame = std::memcmp (sa->source->buf.getReadPointer (c), sb->source->buf.getReadPointer (c), sizeof (float) * (size_t) sa->source->buf.getNumSamples()) == 0;
    bool slicesSame = sa->slices.size() == sb->slices.size();
    for (size_t i = 0; slicesSame && i < sa->slices.size(); ++i)
        slicesSame = sa->slices[i].start == sb->slices[i].start && sa->slices[i].end == sb->slices[i].end && sa->slices[i].rms == sb->slices[i].rms;
    std::printf ("    saved state: %.2f MB\n", st.getSize() / 1048576.0);
    check (audioSame, "embedded audio restored bit-exact");
    check (slicesSame, "slices restored exactly");
    check (sa->pattern == sb->pattern && sb->pattern.seed == 8080, "pattern restored exactly (seed 8080, no re-roll)");
    check (std::abs (sb->loopBpm - 125.0) < 1e-9, "loop BPM restored");
    bool paramsSame = true;
    for (auto* prm : a->getParameters()) if (std::abs (prm->getValue() - b->getParameters()[prm->getParameterIndex()]->getValue()) > 1e-6f) paramsSame = false;
    check (paramsSame, "all parameters restored");
    juce::AudioBuffer<float> ra, rb;
    a->render (ra, SR, 126.0); b->render (rb, SR, 126.0);
    float diff = ra.getNumSamples() == rb.getNumSamples() ? 0.0f : 1.0f;
    for (int c = 0; c < 2 && diff == 0.0f; ++c) for (int i = 0; i < ra.getNumSamples(); ++i) diff = juce::jmax (diff, std::abs (ra.getSample (c, i) - rb.getSample (c, i)));
    check (diff == 0.0f && ra.getMagnitude (0, ra.getNumSamples()) > 0.01f, "restored session sounds identical (max diff " + juce::String (diff) + ")");

    // Plain / junk state never crashes and keeps things sane.
    auto c = makeProc();
    const char junk[] = "not a state at all";
    c->setStateInformation (junk, (int) sizeof (junk));
    juce::MemoryBlock empty;
    c->getStateInformation (empty);
    check (empty.getSize() > 16, "junk state ignored, state still saves");
}

// ── 5. Render == realtime ────────────────────────────────────────────────────
static void renderTests()
{
    std::printf ("\n== Rendered WAV == realtime output ==\n");
    struct Case { int style; int sync; double bpm; int bs; float space; };
    const Case cases[] = { { ac::deepHouse, ac::syncStretch, 124.0, 512, 30 }, { ac::stutterHouse, ac::syncVari, 128.0, 333, 20 },
                           { ac::ukGarage, ac::syncStretch, 130.0, 64, 0 }, { ac::futurePop, ac::syncOff, 126.0, 1024, 25 },
                           { ac::ambient, ac::syncStretch, 125.0, 441, 60 }, { ac::jerseyClub, ac::syncStretch, 140.0, 300, 15 },
                           { ac::tranceGate, ac::syncVari, 138.0, 128, 30 }, { ac::flutterGate, ac::syncOff, 130.0, 512, 35 },
                           { ac::drumAndBass, ac::syncStretch, 174.0, 256, 20 } };
    for (auto& k : cases)
    {
        auto p = makeProc (hz::LicenceInfo::pro, SR, k.bs);
        setParam (*p, "style", (float) k.style); setParam (*p, "bars", 2); setParam (*p, "sync", (float) k.sync);
        setParam (*p, "space", k.space); setParam (*p, "tone", -20); setParam (*p, "swing", 58); setParam (*p, "mix", 85);
        setParam (*p, "move", ac::styleMove (k.style));
        loadVocal (*p, k.style % 3, 321);
        if (k.style == ac::jerseyClub) p->editChop (1, [] (ac::Event& e) { e.roll = ac::roll32; e.pan = 50; });   // hand edits render too
        p->ensureStretched (k.bpm);
        juce::AudioBuffer<float> r;
        const bool ok = p->render (r, SR, k.bpm);
        auto s = p->getSnapshot();
        const double loopBeats = s->pattern.bars * 4.0, bps = k.bpm / (60.0 * SR);
        const auto cycle1 = (juce::int64) std::ceil (loopBeats / bps - 1e-6);
        auto rt = runRealtime (*p, k.bpm, cycle1 + r.getNumSamples(), k.bs);
        float diff = 0.0f;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < r.getNumSamples(); ++i) diff = juce::jmax (diff, std::abs (r.getSample (c, i) - rt.getSample (c, (int) cycle1 + i)));
        const int wantLen = (int) std::llround (loopBeats * 60.0 / k.bpm * SR);
        check (ok && diff < 1e-6f && r.getNumSamples() == wantLen && r.getMagnitude (0, r.getNumSamples()) > 0.01f,
               juce::String (ac::styleName (k.style)) + " " + ac::syncName (k.sync) + " @" + juce::String (k.bpm, 0) + " block " + juce::String (k.bs)
                   + ": render matches realtime (max diff " + juce::String (diff, 9) + ", " + juce::String (r.getNumSamples()) + " samples = 2 bars)");
    }
    // WAV file on disk == render.
    auto p = makeProc();
    loadVocal (*p, 0, 3);
    PH ph; ph.bpm = 126.0; p->setPlayHead (&ph);
    juce::AudioBuffer<float> blk (2, 512); juce::MidiBuffer mb; p->processBlock (blk, mb);   // host tempo -> uiBpm
    p->setPlayHead (nullptr);
    juce::String err;
    const auto f = p->renderToFile (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("autochop-test.wav"), err);
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    juce::AudioBuffer<float> mem; p->render (mem, SR, 126.0);
    bool same = rd != nullptr && (int) rd->lengthInSamples == mem.getNumSamples() && rd->numChannels == 2 && rd->bitsPerSample == 24;
    if (same)
    {
        juce::AudioBuffer<float> fb (2, mem.getNumSamples()); rd->read (&fb, 0, mem.getNumSamples(), 0, true, true);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < mem.getNumSamples(); ++i) if (std::abs (fb.getSample (c, i) - mem.getSample (c, i)) > 2.0f / 8388607.0f) same = false;
    }
    check (same, "SAVE WAV / DRAG OUT file: 24-bit stereo, same audio as the render (" + p->suggestedFileName() + ")");
    f.deleteFile();
}

// ── 6. Licence gate + MIDI ───────────────────────────────────────────────────
static void gateTests()
{
    std::printf ("\n== Licence gate + no MIDI ==\n");
    juce::AudioBuffer<float> noise (2, (int) (5 * SR));
    { juce::Random rnd (7); for (int c = 0; c < 2; ++c) for (int i = 0; i < noise.getNumSamples(); ++i) noise.setSample (c, i, (rnd.nextFloat() - 0.5f) * 0.9f); }
    for (int kind : { (int) hz::LicenceInfo::none, (int) hz::LicenceInfo::trialExpired, (int) hz::LicenceInfo::invalid })
        for (int mode : { (int) ACP::live, (int) ACP::grab })
        {
            auto p = makeProc (kind);
            setParam (*p, "mode", (float) mode);
            loadVocal (*p, 0, 11);
            runInput = &noise;
            auto out = runRealtime (*p, 124.0, (juce::int64) (4 * SR), 512);
            runInput = nullptr;
            bool same = true;
            for (int c = 0; c < 2; ++c) for (int i = 0; i < out.getNumSamples(); ++i) if (out.getSample (c, i) != noise.getSample (c, (i / 512 * 512) % (noise.getNumSamples() - 512) + i % 512)) same = false;
            juce::AudioBuffer<float> r;
            const char* names[] = { "none", "trial", "pro", "trialExpired", "invalid" };
            check (same && ! p->render (r, SR, 124.0) && ! p->armGrab(),
                   juce::String ("licence '") + names[kind] + "' (" + (mode == ACP::live ? "LIVE" : "GRAB") + "): the track passes through bit for bit, no grab, no export");
        }
    for (int kind : { (int) hz::LicenceInfo::trial, (int) hz::LicenceInfo::pro })
    {
        auto p = makeProc (kind);
        loadVocal (*p, 0, 11);
        auto out = runRealtime (*p, 124.0, (juce::int64) (4 * SR), 512);
        check (out.getMagnitude (0, out.getNumSamples()) > 0.05f, juce::String (kind == hz::LicenceInfo::trial ? "trial" : "pro") + ": plays");
    }
    // An audio effect: stereo in -> stereo out, no MIDI either way.
    auto p = makeProc();
    juce::AudioProcessor::BusesLayout st; st.inputBuses.add (juce::AudioChannelSet::stereo()); st.outputBuses.add (juce::AudioChannelSet::stereo());
    juce::AudioProcessor::BusesLayout mo; mo.inputBuses.add (juce::AudioChannelSet::mono()); mo.outputBuses.add (juce::AudioChannelSet::mono());
    juce::AudioProcessor::BusesLayout noIn; noIn.outputBuses.add (juce::AudioChannelSet::stereo());
    check (! p->producesMidi() && ! p->acceptsMidi() && ! p->isMidiEffect() && p->getLatencySamples() == 0
               && p->checkBusesLayoutSupported (st) && p->checkBusesLayoutSupported (mo) && ! p->checkBusesLayoutSupported (noIn),
           "declares: audio effect, stereo (or mono) in = out, zero latency, no MIDI in or out");
    loadVocal (*p, 1, 12);
    juce::MidiBuffer in;
    in.addEvent (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100), 0);
    int outEvents = 0;
    runRealtime (*p, 124.0, (juce::int64) (4 * SR), 512, &in, &outEvents);
    check (outEvents == 0, "MIDI buffer is always empty after processBlock (no MIDI out)");
    // Standalone/host stopped: silence once the tails die.
    {
        auto s = makeProc(); loadVocal (*s, 2, 3);
        PH ph; ph.playing = false; s->setPlayHead (&ph);
        juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer mb;
        float mx = 0.0f;
        for (int i = 0; i < 50; ++i) { s->processBlock (b, mb); mx = juce::jmax (mx, b.getMagnitude (0, 512)); }
        s->setPlayHead (nullptr);
        check (mx == 0.0f, "transport stopped: silent");
    }
}

// ── 8. v1.1: stutter movement ────────────────────────────────────────────────
static juce::AudioBuffer<float> sineSource (double srcRate)
{
    juce::AudioBuffer<float> sine (1, (int) (srcRate * 8.0));
    for (int i = 0; i < sine.getNumSamples(); ++i)
    {
        const double t = i / srcRate;
        const double am = 0.35 + 0.65 * (0.5 + 0.5 * std::sin (juce::MathConstants<double>::twoPi * 2.0 * t));
        sine.setSample (0, i, (float) (0.8 * am * std::sin (juce::MathConstants<double>::twoPi * 220.0 * t)));
    }
    return sine;
}

// A hand-made pattern: one chop then 3 repeats of it on the next 16ths, then a 1/32 REPEAT chop.
static void setTestPattern (ACP& p)
{
    auto s = p.getSnapshot();
    p.editChop (0, [] (ac::Event&) {});   // no-op (returns false), just exercising the call
    for (int step = 0; step < s->pattern.bars * 16; ++step) p.removeChops (step);
    for (int step : { 0, 1, 2, 3 }) p.addChop (step, 0);
    p.addChop (8, 1);
    auto now = p.getSnapshot();
    for (size_t k = 0; k < now->pattern.events.size(); ++k)
        if (now->pattern.events[k].tick == 8 * ac::ticksPerStep)
            p.editChop ((int) k, [] (ac::Event& e) { e.roll = ac::roll32; e.len = 24; });
}

static void moveTests()
{
    std::printf ("\n== v1.1 Stutter movement (MOVE) ==\n");
    const double bpm = 124.0;
    auto runWith = [&] (float move, int shape)
    {
        auto p = makeProc();
        setParam (*p, "space", 0); setParam (*p, "sync", ac::syncOff); setParam (*p, "gate", 100);
        setParam (*p, "move", move); setParam (*p, "moveShape", (float) shape);
        loadVocal (*p, 0, 7);
        setTestPattern (*p);
        auto out = runRealtime (*p, bpm, (juce::int64) (4.0 * 60.0 / bpm * SR), 512);
        return std::make_pair (std::move (p), out);
    };
    auto stepRms = [&] (const juce::AudioBuffer<float>& b, int ch, int step)
    {
        const int a = (int) (step * 0.25 * 60.0 / bpm * SR) + 200, n = (int) (0.25 * 60.0 / bpm * SR) - 400;
        return b.getRMSLevel (ch, a, n);
    };
    {
        auto [p, off] = runWith (0.0f, ac::moveAuto);
        auto s = p->getSnapshot();
        bool reps = s->pattern.events.size() >= 5 && s->pattern.events[3].rep == 3 && s->pattern.events[3].run == 4;
        check (reps, "repeats detected: 4 hits of the same chop on 16ths = run of 4");
        float lr = 0.0f;
        for (int st = 0; st < 4; ++st) lr = juce::jmax (lr, std::abs (stepRms (off, 0, st) - stepRms (off, 1, st)) / juce::jmax (1e-6f, stepRms (off, 0, st)));
        check (lr < 0.05f, "MOVE 0: repeats stay centred (L/R differ " + juce::String (lr * 100.0f, 1) + " %)");
    }
    {
        auto [p, out] = runWith (100.0f, ac::moveFadeOut);
        const float l1 = stepRms (out, 0, 1), r1 = stepRms (out, 1, 1), l2 = stepRms (out, 0, 2), r2 = stepRms (out, 1, 2);
        check (l1 > r1 * 1.5f && r2 > l2 * 1.5f, "FADE OUT: repeat 1 leans left, repeat 2 right (L/R " + juce::String (l1 / juce::jmax (1e-6f, r1), 2) + ", " + juce::String (r2 / juce::jmax (1e-6f, l2), 2) + ")");
        const float e0 = stepRms (out, 0, 0) + stepRms (out, 1, 0), e3 = stepRms (out, 0, 3) + stepRms (out, 1, 3);
        check (e3 < e0 * 0.6f, "FADE OUT: the last repeat is quieter than the first hit (" + juce::String (juce::Decibels::gainToDecibels (e3 / e0), 1) + " dB)");
    }
    {
        auto [p, out] = runWith (100.0f, ac::moveFadeIn);
        const float e0 = stepRms (out, 0, 0) + stepRms (out, 1, 0), e3 = stepRms (out, 0, 3) + stepRms (out, 1, 3);
        check (e0 < e3 * 0.6f, "FADE IN: the roll swells up (first " + juce::String (juce::Decibels::gainToDecibels (e0 / e3), 1) + " dB under the last)");
    }
    {
        auto [p, out] = runWith (100.0f, ac::moveGater);
        // Inside one held chop the gater makes 1/32 dips: count big level drops in 2 ms windows over the first 16th.
        const int win = (int) (0.002 * SR);
        int dips = 0; float prev = -1.0f;
        for (int a = 0; a + win < (int) (0.25 * 60.0 / bpm * SR); a += win)
        {
            const float r = out.getRMSLevel (0, a, win);
            if (prev > 0.0f && r < prev * 0.3f) ++dips;
            prev = r;
        }
        check (dips >= 1, "GATER: 1/32 volume chops inside a chop (" + juce::String (dips) + " dips in the first 16th)");
    }
    // Manual pan wins over MOVE.
    {
        auto p = makeProc();
        setParam (*p, "space", 0); setParam (*p, "sync", ac::syncOff); setParam (*p, "move", 100.0f);
        loadVocal (*p, 0, 7);
        setTestPattern (*p);
        p->editChop (0, [] (ac::Event& e) { e.pan = 100; });
        auto out = runRealtime (*p, bpm, (juce::int64) (1.0 * 60.0 / bpm * SR), 512);
        check (stepRms (out, 0, 0) < 1e-4f && stepRms (out, 1, 0) > 1e-3f, "a chop's own PAN (hard right) wins: left silent");
    }
    // Per-chop REPEAT (1/32): the scheduler fires the sub-hits on the 1/32 grid.
    {
        auto p = makeProc();
        setParam (*p, "space", 0); setParam (*p, "sync", ac::syncOff);
        loadVocal (*p, 0, 7);
        setTestPattern (*p);
        auto s = p->getSnapshot();
        int idx = -1;
        for (size_t k = 0; k < s->pattern.events.size(); ++k) if (s->pattern.events[k].roll == ac::roll32) idx = (int) k;
        // count voice starts by looking at energy onsets after silence is impossible (choke), so compare with REPEAT off
        auto withRoll = runRealtime (*p, bpm, (juce::int64) (4.0 * 60.0 / bpm * SR), 512);
        p->editChop (idx, [] (ac::Event& e) { e.roll = ac::rollOff; });
        auto noRoll = runRealtime (*p, bpm, (juce::int64) (4.0 * 60.0 / bpm * SR), 512);
        const int a = (int) std::ceil (2.0 * 60.0 / bpm * SR), b = a + (int) (0.5 * 60.0 / bpm * SR);
        float d = 0.0f;
        for (int i = a; i < b; ++i) d = juce::jmax (d, std::abs (withRoll.getSample (0, i) - noRoll.getSample (0, i)));
        float before = 0.0f;
        for (int i = 0; i < a - 10; ++i) before = juce::jmax (before, std::abs (withRoll.getSample (0, i) - noRoll.getSample (0, i)));
        check (idx >= 0 && d > 0.01f && before < 1e-6f, "REPEAT 1/32 re-triggers the chop for its length (and nothing else changes)");
    }
    // No clicks with movement: every shape, MOVE 100, a sine source, every style.
    const double srcRate = 44100.0;
    const auto sine = sineSource (srcRate);
    for (int shape = 0; shape < ac::numMoveShapes; ++shape)
    {
        float worstRatio = 0.0f; juce::String worstStyle;
        for (int style = 0; style < ac::numStyles; ++style)
        {
            auto p = makeProc();
            setParam (*p, "style", (float) style); setParam (*p, "bars", 2); setParam (*p, "space", 0); setParam (*p, "gate", 70);
            setParam (*p, "sync", ac::syncOff); setParam (*p, "move", 100.0f); setParam (*p, "moveShape", (float) shape);
            p->loadAudio (sine, srcRate, "sine 120bpm.wav", {}, 99);
            auto s = p->getSnapshot();
            auto out = runRealtime (*p, 124.0, (juce::int64) (16.0 * 60.0 / 124.0 * SR), 512);
            int maxSemis = 0;
            for (auto& e : s->pattern.events) maxSemis = juce::jmax (maxSemis, e.semis);
            const double f = 220.0 * std::pow (2.0, maxSemis / 12.0);
            const double natural = 0.8 * s->norm * std::pow (juce::MathConstants<double>::twoPi * f / SR, 2.0);
            float worst = 0.0f;
            for (int c = 0; c < 2; ++c)
                for (int i = 2; i < out.getNumSamples(); ++i)
                    worst = juce::jmax (worst, std::abs (out.getSample (c, i) - 2.0f * out.getSample (c, i - 1) + out.getSample (c, i - 2)));
            const float ratio = (float) (worst / (natural * 1.6 + 0.004));
            if (ratio > worstRatio) { worstRatio = ratio; worstStyle = ac::styleName (style); }
        }
        check (worstRatio < 1.0f, juce::String ("no clicks with MOVE 100 / ") + ac::moveShapeName (shape) + " in all " + juce::String (ac::numStyles)
                                   + " styles (worst " + juce::String (worstRatio * 100.0f, 0) + " % of the click limit, " + worstStyle + ")");
    }
}

// ── 9. v1.1: manual editing ──────────────────────────────────────────────────
static bool slicesSane (const ac::Snapshot& s)
{
    const int minLen = (int) std::ceil (ac::minSliceSeconds * s.source->rate);
    for (size_t i = 0; i < s.slices.size(); ++i)
    {
        const auto& x = s.slices[i];
        if (x.start < 0 || x.end > s.source->buf.getNumSamples() || x.length() < minLen) return false;
        if (i > 0 && x.start < s.slices[i - 1].end) return false;
    }
    for (auto& e : s.pattern.events) if (e.slice < 0 || e.slice >= (int) s.slices.size()) return false;
    return s.pattern.numSlices == (int) s.slices.size();
}

static void editTests()
{
    std::printf ("\n== v1.1 Manual editing (slices, chops, undo) ==\n");
    auto p = makeProc();
    loadVocal (*p, 1, 99);
    auto s0 = p->getSnapshot();
    const int n0 = (int) s0->slices.size();

    // Slice count.
    bool countOk = true;
    for (int n : { 1, 2, 4, 8, 16, 24 })
    {
        p->setSliceCount (n);
        auto s = p->getSnapshot();
        if (! slicesSane (*s)) countOk = false;
        if ((int) s->slices.size() != n && n <= 16) countOk = false;
    }
    check (countOk, "SLICES - / +: exactly 1, 2, 4, 8, 16 slices (24 -> " + juce::String ((int) p->getSnapshot()->slices.size()) + "), never overlapping, pattern re-made to match");
    p->resetSlices();
    check ((int) p->getSnapshot()->slices.size() == n0, "back to auto slices (" + juce::String (n0) + ")");

    // Move a marker: clamped, neighbours follow, sorted.
    {
        auto s = p->getSnapshot();
        const int i = juce::jmin (2, (int) s->slices.size() - 1);
        const int before = s->slices[(size_t) i].start;
        p->moveMarker (i, before + 2000);
        auto a = p->getSnapshot();
        p->moveMarker (i, -100000);   // way past the slice before: clamped
        auto b = p->getSnapshot();
        check (a->slices[(size_t) i].start == before + 2000 && slicesSane (*a) && slicesSane (*b) && b->slices[(size_t) i].start > b->slices[(size_t) i - 1].start,
               "drag a slice line: moves, stays after the line before, nothing overlaps");
        p->undo(); p->undo();
        check (p->getSnapshot()->slices[(size_t) i].start == before, "UNDO puts the line back");
    }
    // Add / remove a marker: chops keep pointing at the same audio.
    {
        auto s = p->getSnapshot();
        const auto& big = *std::max_element (s->slices.begin(), s->slices.end(), [] (const ac::Slice& x, const ac::Slice& y) { return x.length() < y.length(); });
        const int bigIdx = (int) (&big - s->slices.data());
        const int mid = big.start + big.length() / 2;
        std::vector<int> startsBefore;
        for (auto& e : s->pattern.events) startsBefore.push_back (s->slices[(size_t) e.slice].start);
        const int idx = p->addMarker (mid);
        auto a = p->getSnapshot();
        bool same = idx == bigIdx + 1 && a->slices.size() == s->slices.size() + 1;
        for (size_t k = 0; same && k < a->pattern.events.size(); ++k) same = a->slices[(size_t) a->pattern.events[k].slice].start == startsBefore[k];
        check (same && slicesSane (*a), "double-click adds a line: the slice splits, every chop still plays the same start");
        p->removeMarker (idx);
        auto b = p->getSnapshot();
        check (b->slices.size() == s->slices.size() && b->slices[(size_t) bigIdx].start == big.start && b->slices[(size_t) bigIdx].end == big.end && slicesSane (*b),
               "remove the line again: back to the same slices");
        while (p->getSnapshot()->slices.size() > 1) p->removeMarker (0);
        check (p->getSnapshot()->slices.size() == 1 && ! p->removeMarker (0) && slicesSane (*p->getSnapshot()), "can remove lines down to one slice, never zero");
        while (p->undo()) {}
        check (p->getSnapshot()->slices.size() == s0->slices.size(), "UNDO all the way back");
    }
    // Chops in the lane.
    {
        p->chopWithSeed (31);
        auto s = p->getSnapshot();
        int empty = -1;
        for (int st = 0; st < s->pattern.bars * 16 && empty < 0; ++st) if (ac::eventAtStep (s->pattern, st) < 0) empty = st;
        const bool added = p->addChop (empty, 2);
        auto a = p->getSnapshot();
        const int ai = ac::eventAtStep (a->pattern, empty);
        check (added && ai >= 0 && a->pattern.events[(size_t) ai].slice == 2 && a->pattern.edited && a->pattern.events.size() == s->pattern.events.size() + 1,
               "click an empty step: a chop is added (slice 3), pattern marked EDITED");
        check (! p->addChop (empty, 0), "clicking a step that has a chop doesn't stack another");
        int target = -1;
        for (int st = a->pattern.bars * 16 - 1; st >= 0 && target < 0; --st) if (ac::eventAtStep (a->pattern, st) < 0) target = st;
        p->moveChop (ai, target);
        auto b = p->getSnapshot();
        check (ac::eventAtStep (b->pattern, target) >= 0 && ac::eventAtStep (b->pattern, empty) < 0, "drag a chop to another step");
        p->removeChops (target);
        check (p->getSnapshot()->pattern.events.size() == s->pattern.events.size(), "right-click removes it");
        // Bars change keeps an edited pattern (repeats it) instead of re-rolling.
        setParam (*p, "bars", 2); p->regenerateIfNeeded();
        auto c = p->getSnapshot();
        bool repeated = c->pattern.bars == 4 && c->pattern.events.size() == 2 * s->pattern.events.size();
        check (repeated, "EDITED pattern + 4 BARS: your 2 bars repeat (no re-roll)");
        // Chop settings round trip through the saved session.
        p->editChop (0, [] (ac::Event& e) { e.semis = 7; e.pan = -60; e.level = 70; e.reverse = true; e.roll = ac::roll16T; e.len = 36; });
        setParam (*p, "move", 80.0f); setParam (*p, "moveShape", (float) ac::movePingPong); setParam (*p, "style", ac::jerseyClub);
        p->regenerateIfNeeded();   // style changed: a new pattern (edits kept on the UNDO list)
        check (! p->getSnapshot()->pattern.edited && p->getSnapshot()->pattern.style == ac::jerseyClub, "new style replaces the edits ...");
        p->undo();
        check (p->getSnapshot()->pattern.edited && p->getSnapshot()->pattern.events[0].semis == 7
                   && (int) p->apvts.getRawParameterValue ("style")->load() == s->pattern.style,
               "... and UNDO brings them back (STYLE key follows)");
        juce::MemoryBlock st;
        p->getStateInformation (st);
        auto q = makeProc();
        q->setStateInformation (st.getData(), (int) st.getSize());
        q->regenerateIfNeeded();
        auto pa = p->getSnapshot(), pb = q->getSnapshot();
        const auto& e = pb->pattern.events[0];
        check (pa->pattern == pb->pattern && e.semis == 7 && e.pan == -60 && e.level == 70 && e.reverse && e.roll == ac::roll16T && e.len == 36,
               "saved session keeps hand edits (pitch, pan, volume, reverse, repeat, length)");
        check ((int) q->apvts.getRawParameterValue ("moveShape")->load() == ac::movePingPong && q->apvts.getRawParameterValue ("move")->load() == 80.0f,
               "saved session keeps MOVE + shape");
        juce::AudioBuffer<float> ra, rb;
        p->render (ra, SR, 126.0); q->render (rb, SR, 126.0);
        float diff = ra.getNumSamples() == rb.getNumSamples() ? 0.0f : 1.0f;
        for (int ch = 0; ch < 2 && diff == 0.0f; ++ch) for (int i = 0; i < ra.getNumSamples(); ++i) diff = juce::jmax (diff, std::abs (ra.getSample (ch, i) - rb.getSample (ch, i)));
        check (diff == 0.0f && ra.getMagnitude (0, ra.getNumSamples()) > 0.01f, "restored edited session sounds identical");
        // Edited slices survive too.
        q->moveMarker (1, q->getSnapshot()->slices[1].start + 1500);
        juce::MemoryBlock st2; q->getStateInformation (st2);
        auto r = makeProc(); r->setStateInformation (st2.getData(), (int) st2.getSize()); r->regenerateIfNeeded();
        check (r->getSnapshot()->slices[1].start == q->getSnapshot()->slices[1].start && r->getSnapshot()->pattern == q->getSnapshot()->pattern,
               "saved session keeps moved slice lines");
    }
    // Old (v1.0) pattern strings still load.
    {
        const auto old = ac::Pattern::fromString ("1|1|2|4242|12|0,10,3,0,0,100;12,10,3,0,0,85;");
        check (old.bars == 2 && old.events.size() == 2 && old.events[1].rep == 1 && old.events[0].pan == 0 && ! old.edited, "v1.0 sessions' pattern format still loads");
    }
    // Audition: a slice plays while the transport is stopped.
    {
        auto a = makeProc(); loadVocal (*a, 0, 3);
        PH ph; ph.playing = false; a->setPlayHead (&ph);
        a->audition (1);
        juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer mb;
        float mx = 0.0f;
        for (int i = 0; i < 40; ++i) { b.clear(); a->processBlock (b, mb); mx = juce::jmax (mx, b.getMagnitude (0, 512)); }
        auto l = makeProc (hz::LicenceInfo::none); loadVocal (*l, 0, 3); l->setPlayHead (&ph); l->audition (1);
        float lm = 0.0f;
        for (int i = 0; i < 40; ++i) { b.clear(); l->processBlock (b, mb); lm = juce::jmax (lm, b.getMagnitude (0, 512)); }
        a->setPlayHead (nullptr); l->setPlayHead (nullptr);
        check (mx > 0.05f && lm == 0.0f, "click a slice: you hear it (transport stopped); locked = still silent");
    }
}

// ── 10. v1.2: an effect. GRAB from the track + LIVE ──────────────────────────
static juce::AudioBuffer<float> readVocal (int v, double rate)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (juce::File (vocalPath (v))));
    juce::AudioBuffer<float> b (2, (int) r->lengthInSamples);
    r->read (&b, 0, b.getNumSamples(), 0, true, true);
    if (std::abs (r->sampleRate - rate) < 1.0) return b;
    // Simple resample (linear) for other test rates: only used as an input signal.
    const double f = r->sampleRate / rate;
    juce::AudioBuffer<float> o (2, (int) (b.getNumSamples() / f));
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < o.getNumSamples(); ++i)
        {
            const double x = i * f; const int k = (int) x; const float t = (float) (x - k);
            o.setSample (c, i, b.getSample (c, k) * (1.0f - t) + b.getSample (c, juce::jmin (k + 1, b.getNumSamples() - 1)) * t);
        }
    return o;
}

// Plays `in` (looped, by absolute sample index) through the processor; returns what came out.
struct Host
{
    ACP& p; PH ph; double sr; juce::int64 pos = 0; int bs;
    Host (ACP& proc, double bpm, double startPpq, int blockSize) : p (proc), sr (proc.getSampleRate()), bs (blockSize)
    { ph.bpm = bpm; ph.ppq = startPpq; p.setPlayHead (&ph); }
    ~Host() { p.setPlayHead (nullptr); }
    void run (const juce::AudioBuffer<float>& in, juce::int64 n, juce::AudioBuffer<float>* out = nullptr, juce::AudioBuffer<float>* inCopy = nullptr)
    {
        juce::AudioBuffer<float> b (2, bs);
        for (juce::int64 done = 0; done < n;)
        {
            const int m = (int) juce::jmin ((juce::int64) bs, n - done);
            juce::AudioBuffer<float> blk (b.getArrayOfWritePointers(), 2, m);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < m; ++i) blk.setSample (c, i, in.getSample (juce::jmin (c, in.getNumChannels() - 1), (int) ((pos + i) % in.getNumSamples())));
            if (inCopy != nullptr) for (int c = 0; c < 2; ++c) inCopy->copyFrom (c, (int) done, blk, c, 0, m);
            juce::MidiBuffer mb;
            p.processBlock (blk, mb);
            if (out != nullptr) for (int c = 0; c < 2; ++c) out->copyFrom (c, (int) done, blk, c, 0, m);
            pos += m; done += m;
            if (ph.playing) ph.ppq += m * ph.bpm / (60.0 * sr);
        }
    }
};

static void grabTests()
{
    std::printf ("\n== v1.2 GRAB from the track ==\n");
    int cases = 0, good = 0, passthroughOk = 0;
    juce::String firstBad;
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto vocal = readVocal (0, rate);
        for (double bpm : { 90.0, 124.0, 127.5, 174.0 })
            for (int barsIdx = 0; barsIdx < 3; ++barsIdx)
            {
                const bool threeFour = cases % 7 == 3, sendBar = cases % 2 == 1;
                auto p = makeProc (hz::LicenceInfo::pro, rate, cases % 3 == 0 ? 512 : 333);
                setParam (*p, "bars", (float) barsIdx);
                const double startPpq = 1.37;
                Host h (*p, bpm, startPpq, cases % 3 == 0 ? 512 : 333);
                if (threeFour) h.ph.num = 3;
                h.ph.sendBar = sendBar;
                const double barBeats = threeFour ? 3.0 : 4.0;
                const bool armed = p->armGrab();
                const int bars = ac::barsFor (barsIdx);
                const juce::int64 want = (juce::int64) std::llround (bars * barBeats * 60.0 / bpm * rate);
                const double bps = bpm / (60.0 * rate);
                const juce::int64 k0 = (juce::int64) std::ceil ((barBeats - startPpq) / bps - 1e-6);   // first bar line after 1.37
                juce::AudioBuffer<float> out (2, (int) (k0 + want + 4096)), inC (2, out.getNumSamples());
                h.run (vocal, k0 + want + 1024, &out, &inC);
                bool pass = true;   // nothing changes the track while armed / recording
                for (int c = 0; c < 2; ++c) for (int i = 0; i < (int) (k0 + want); ++i) if (out.getSample (c, i) != inC.getSample (c, i)) pass = false;
                if (pass) ++passthroughOk;
                const bool done = p->grabState.load() == ACP::grabDone;
                p->serviceGrab();
                auto s = p->getSnapshot();
                bool ok = armed && done && s->hasAudio() && s->source->buf.getNumSamples() == (int) want
                          && std::abs (s->loopBpm - bpm) < 1e-9 && std::abs (s->source->rate - rate) < 1e-9 && p->mode() == ACP::grab;
                for (int c = 0; ok && c < 2; ++c)
                    for (int i = 0; i < (int) want; i += 7)
                        if (std::abs (s->source->buf.getSample (c, i) - vocal.getSample (c, (int) ((k0 + i) % vocal.getNumSamples()))) > 2.0f / 8388607.0f) { ok = false; break; }
                ++cases; if (ok) ++good;
                else if (firstBad.isEmpty()) firstBad = juce::String (rate, 0) + " Hz " + juce::String (bpm, 1) + " BPM " + juce::String (bars) + " bars";
            }
    }
    check (good == cases, "GRAB starts on the next bar line and records exactly N bars, to the sample (" + juce::String (good) + " of " + juce::String (cases)
                              + ": 44.1/48/96 kHz, 90-174 BPM, 1/2/4 bars, 4/4 + 3/4, odd block sizes" + (firstBad.isNotEmpty() ? ", first bad: " + firstBad : juce::String()) + ")");
    check (passthroughOk == cases, "while armed + grabbing, the track passes through bit for bit (" + juce::String (passthroughOk) + " of " + juce::String (cases) + ")");

    const double rate = 48000.0, bpm = 128.0;
    const auto vocal = readVocal (0, rate);
    const auto bar = (juce::int64) std::llround (4.0 * 60.0 / bpm * rate);
    // Empty: passes straight through.
    {
        auto p = makeProc (hz::LicenceInfo::pro, rate);
        Host h (*p, bpm, 0.0, 512);
        juce::AudioBuffer<float> out (2, (int) bar), inC (2, (int) bar);
        h.run (vocal, bar, &out, &inC);
        bool same = true;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < (int) bar; ++i) if (out.getSample (c, i) != inC.getSample (c, i)) same = false;
        check (same, "GRAB with nothing loaded: the track passes through bit for bit");
    }
    // Stop / loop / tempo change while grabbing: cancelled, nothing changes.
    for (int what = 0; what < 3; ++what)
    {
        auto p = makeProc (hz::LicenceInfo::pro, rate);
        setParam (*p, "bars", 1);
        Host h (*p, bpm, 0.5, 512);
        p->armGrab();
        juce::AudioBuffer<float> out (2, (int) (3 * bar)), inC (2, (int) (3 * bar));
        h.run (vocal, bar, &out, &inC);   // into the grab
        if (what == 0) h.ph.playing = false;
        if (what == 1) h.ph.ppq -= 4.0;    // cycle jumps back a bar
        if (what == 2) h.ph.bpm = 130.0;
        juce::AudioBuffer<float> out2 (2, (int) bar), in2 (2, (int) bar);
        h.run (vocal, bar, &out2, &in2);
        const bool cancelled = p->grabState.load() == ACP::grabCancelled;
        p->serviceGrab();
        bool same = true;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < (int) bar; ++i) if (out2.getSample (c, i) != in2.getSample (c, i) || out.getSample (c, i) != inC.getSample (c, i)) same = false;
        const char* names[] = { "transport stops", "the playhead loops back", "the tempo changes" };
        check (cancelled && p->grabState.load() == ACP::grabIdle && ! p->getSnapshot()->hasAudio() && same,
               juce::String (names[what]) + " during a grab: cancelled cleanly, the track keeps playing untouched");
    }
    // GRAB -> chops switch: no click (sine in), and the grab saves with the session; UNDO brings back what was there.
    {
        juce::AudioBuffer<float> sine (2, (int) (rate * 4));
        for (int i = 0; i < sine.getNumSamples(); ++i)
        {
            const double t = i / rate;
            const float v = (float) (0.5 * (0.4 + 0.6 * (0.5 + 0.5 * std::sin (juce::MathConstants<double>::twoPi * 2.0 * t))) * std::sin (juce::MathConstants<double>::twoPi * 220.0 * t));
            sine.setSample (0, i, v); sine.setSample (1, i, v);
        }
        auto p = makeProc (hz::LicenceInfo::pro, rate);
        setParam (*p, "bars", 1); setParam (*p, "space", 0);
        loadVocal (*p, 1, 5);   // something to UNDO back to
        const auto before = p->getSnapshot()->source;
        Host h (*p, bpm, 0.0, 512);
        p->armGrab();
        h.run (sine, 2 * bar);
        p->serviceGrab();
        juce::AudioBuffer<float> out (2, (int) bar);
        h.run (sine, bar, &out);
        const double natural = 0.5 * std::pow (juce::MathConstants<double>::twoPi * 220.0 * 2.0 / rate, 2.0);   // allow +12 st chops
        float worst = 0.0f;
        for (int c = 0; c < 2; ++c) for (int i = 2; i < out.getNumSamples(); ++i)
            worst = juce::jmax (worst, std::abs (out.getSample (c, i) - 2.0f * out.getSample (c, i - 1) + out.getSample (c, i - 2)));
        check (worst < natural * 1.6 + 0.004, "GRAB -> chops: no click at the switch (worst 2nd difference " + juce::String (worst, 4) + ")");
        auto g = p->getSnapshot();
        juce::MemoryBlock st; p->getStateInformation (st);
        auto q = makeProc (hz::LicenceInfo::pro, rate);
        q->setStateInformation (st.getData(), (int) st.getSize());
        q->regenerateIfNeeded();
        auto r = q->getSnapshot();
        bool same = r->hasAudio() && r->source->buf.getNumSamples() == g->source->buf.getNumSamples() && r->pattern == g->pattern && r->name == g->name;
        for (int c = 0; same && c < g->source->buf.getNumChannels(); ++c)
            same = std::memcmp (r->source->buf.getReadPointer (c), g->source->buf.getReadPointer (c), sizeof (float) * (size_t) g->source->buf.getNumSamples()) == 0;
        check (same && g->name == "GRAB 2 BARS", "grabbed audio saves with the session (bit-exact) and comes back with its chops");
        p->undo();
        check (p->getSnapshot()->source == before, "UNDO after a GRAB brings back what was loaded before");
        // Export = playback, for grabbed audio too.
        juce::AudioBuffer<float> ra; q->render (ra, rate, bpm);
        auto rt = runRealtime (*q, bpm, (juce::int64) (2 * ra.getNumSamples()), 512);
        float d = 0.0f;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < ra.getNumSamples(); ++i) d = juce::jmax (d, std::abs (ra.getSample (c, i) - rt.getSample (c, ra.getNumSamples() + i)));
        check (d < 1e-6f && ra.getMagnitude (0, ra.getNumSamples()) > 0.01f, "SAVE WAV / DRAG OUT of a grab = what plays (max diff " + juce::String (d, 9) + ")");
    }
}

static void liveTests()
{
    std::printf ("\n== v1.2 LIVE (the pattern over the track) ==\n");
    const double rate = 48000.0;
    auto liveProc = [&] (int style, double r = 48000.0, int bs = 512)
    {
        auto p = makeProc (hz::LicenceInfo::pro, r, bs);
        setParam (*p, "mode", ACP::live); setParam (*p, "style", (float) style); setParam (*p, "space", 0); setParam (*p, "move", 0);
        p->regenerateIfNeeded();
        return p;
    };
    // Grid: every style, several tempos, straight + swing.
    {
        int bad = 0, total = 0, missing = 0;
        for (int style = 0; style < ac::numStyles; ++style)
            for (double bpm : { 90.0, 127.5, 174.0 })
                for (float swing : { 50.0f, 62.0f })
                {
                    auto p = liveProc (style, rate, 480);
                    setParam (*p, "swing", swing); setParam (*p, "bars", 1);
                    p->regenerateIfNeeded();
                    auto s = p->getSnapshot();
                    std::vector<ac::ChopEngine::Trigger> log;
                    p->engineForTest().log = &log;
                    const double loopBeats = s->livePattern.bars * 4.0, bps = bpm / (60.0 * rate);
                    runRealtime (*p, bpm, (juce::int64) std::ceil (2.0 * loopBeats / bps), 480);
                    p->engineForTest().log = nullptr;
                    missing += (int) (2 * s->livePattern.events.size()) - (int) log.size();
                    for (auto& t : log)
                    {
                        const int cycle = (int) std::floor (t.ppq / loopBeats + 1e-9);
                        const double e = cycle * loopBeats + ac::tickToBeats (s->livePattern.events[(size_t) t.event].tick, swing);
                        if (t.sample != (juce::int64) std::ceil (e * 60.0 / bpm * rate - 1e-6)) ++bad;
                        ++total;
                    }
                }
        check (bad == 0 && missing == 0 && total > 0, "LIVE: all 16 styles step on the host grid to the sample (" + juce::String (total) + " steps, 90-174 BPM, straight + swing)");
    }
    // A hand-made bar: step 1 plays the track (1 beat), step 5 repeats it, steps 9-16 empty.
    juce::AudioBuffer<float> noise (2, (int) (rate * 6));
    { juce::Random rnd (3); for (int c = 0; c < 2; ++c) for (int i = 0; i < noise.getNumSamples(); ++i) noise.setSample (c, i, (rnd.nextFloat() - 0.5f) * 0.8f); }
    const double bpm = 120.0;
    const int step = (int) (0.25 * 60.0 / bpm * rate);   // 6000 samples
    auto handMade = [&] (ACP& p)
    {
        auto s = p.getSnapshot();
        for (int st = 0; st < s->livePattern.bars * 16; ++st) p.removeChops (st);
        p.addChop (0, 0);
        p.addChop (1, 0);
        auto t = p.getSnapshot();
        for (size_t k = 0; k < t->livePattern.events.size(); ++k)
            p.editChop ((int) k, [] (ac::Event& e) { e.len = 12; e.slice = 3; });   // same slice twice in a row = play, then repeat
    };
    {
        auto p = liveProc (ac::deepHouse);
        setParam (*p, "bars", 0); setParam (*p, "swing", 50); p->regenerateIfNeeded();
        handMade (*p);
        auto s = p->getSnapshot();
        const bool shape = s->livePattern.events.size() == 2 && s->livePattern.events[0].rep == 0 && s->livePattern.events[1].rep == 1;
        Host h (*p, bpm, 0.0, 512);
        juce::AudioBuffer<float> out (2, 16 * step), inC (2, 16 * step);
        h.run (noise, 16 * step, &out, &inC);
        bool liveSame = true, gapSilent = true; float repErr = 0.0f;
        for (int c = 0; c < 2; ++c)
        {
            for (int i = 1000; i < step - 200; ++i) if (out.getSample (c, i) != inC.getSample (c, i)) liveSame = false;
            for (int i = 2 * step + 1000; i < 16 * step; ++i) if (out.getSample (c, i) != 0.0f) gapSilent = false;
            for (int i = 600; i < step - 400; ++i) repErr = juce::jmax (repErr, std::abs (out.getSample (c, step + i) - inC.getSample (c, i)));
        }
        check (shape && liveSame, "LIVE: a step that plays the track passes it bit for bit (inside the gate)");
        check (repErr < 1e-5f, "LIVE: a repeat replays the piece captured at the run's first hit, sample-exact (max diff " + juce::String (repErr, 7) + ")");
        check (gapSilent, "LIVE: empty steps are gated off (silence), smooth edges");
        setParam (*p, "mix", 0);
        juce::AudioBuffer<float> o2 (2, 16 * step), i2 (2, 16 * step);
        h.run (noise, 32 * step);   // let MIX settle
        h.run (noise, 16 * step, &o2, &i2);
        bool same = true;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < 16 * step; ++i) if (o2.getSample (c, i) != i2.getSample (c, i)) same = false;
        check (same, "LIVE: MIX 0 = the track untouched, bit for bit");
        // Host bypass + transport stop.
        juce::AudioBuffer<float> b (2, 512); for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, noise, c, 0, 512);
        juce::MidiBuffer mb; p->processBlockBypassed (b, mb);
        bool by = true; for (int c = 0; c < 2; ++c) for (int i = 0; i < 512; ++i) if (b.getSample (c, i) != noise.getSample (c, i)) by = false;
        check (by, "host bypass: the track untouched");
        setParam (*p, "mix", 100);
        h.ph.playing = false;
        juce::AudioBuffer<float> o3 (2, 8 * step), i3 (2, 8 * step);
        h.run (noise, 8 * step, &o3, &i3);
        bool stopSame = true;
        for (int c = 0; c < 2; ++c) for (int i = 2000; i < 8 * step; ++i) if (o3.getSample (c, i) != i3.getSample (c, i)) stopSame = false;
        check (stopSame, "LIVE + transport stopped: the track plays through untouched (after a 2 ms fade)");
    }
    // No clicks at any step switch: sine in, all styles, MOVE shapes.
    {
        juce::AudioBuffer<float> sine (2, (int) (rate * 6));
        for (int i = 0; i < sine.getNumSamples(); ++i)
        {
            const double t = i / rate;
            const float v = (float) (0.5 * (0.4 + 0.6 * (0.5 + 0.5 * std::sin (juce::MathConstants<double>::twoPi * 2.0 * t))) * std::sin (juce::MathConstants<double>::twoPi * 220.0 * t));
            sine.setSample (0, i, v); sine.setSample (1, i, v);
        }
        float worstRatio = 0.0f; juce::String worstAt;
        for (int style = 0; style < ac::numStyles; ++style)
            for (int shape : { (int) ac::moveAuto, (int) ac::movePingPong, (int) ac::moveGater })
            {
                auto p = liveProc (style);
                setParam (*p, "move", 100.0f); setParam (*p, "moveShape", (float) shape); setParam (*p, "gate", 80);
                auto s = p->getSnapshot();
                int maxSemis = 0;
                for (auto& e : s->livePattern.events) maxSemis = juce::jmax (maxSemis, e.semis);
                Host h (*p, 124.0, 0.0, 512);
                juce::AudioBuffer<float> out (2, (int) (rate * 8));
                h.run (sine, out.getNumSamples(), &out);
                const double natural = 0.5 * std::pow (juce::MathConstants<double>::twoPi * 220.0 * std::pow (2.0, maxSemis / 12.0) / rate, 2.0);
                float worst = 0.0f;
                for (int c = 0; c < 2; ++c) for (int i = 2; i < out.getNumSamples(); ++i)
                    worst = juce::jmax (worst, std::abs (out.getSample (c, i) - 2.0f * out.getSample (c, i - 1) + out.getSample (c, i - 2)));
                const float ratio = (float) (worst / (natural * 1.6 + 0.004));
                if (ratio > worstRatio) { worstRatio = ratio; worstAt = juce::String (ac::styleName (style)) + " / " + ac::moveShapeName (shape); }
            }
        check (worstRatio < 1.0f, "LIVE: no clicks at any step switch, 16 styles x AUTO / PING-PONG / GATER at MOVE 100 (worst "
                                      + juce::String (worstRatio * 100.0f, 0) + " % of the click limit, " + worstAt + ")");
    }
    // Saved with the session: LIVE pattern + edits.
    {
        auto p = liveProc (ac::jerseyClub);
        p->editChop (0, [] (ac::Event& e) { e.roll = ac::roll32; e.pan = 30; });
        juce::MemoryBlock st; p->getStateInformation (st);
        auto q = makeProc(); q->setStateInformation (st.getData(), (int) st.getSize()); q->regenerateIfNeeded();
        check (q->mode() == ACP::live && q->getSnapshot()->livePattern == p->getSnapshot()->livePattern, "LIVE pattern + edits save with the session");
    }
}

// LIVE on full phrases + GRAB -> chops, for Sam's ears.
static void liveDemos (const juce::File& dir)
{
    std::printf ("\n== LIVE + GRAB demo renders ==\n");
    const double rate = 44100.0, bpm = 128.0;
    // A full phrase: the three vocals one after another (8 bars at 128 = 15 s), then again.
    juce::AudioBuffer<float> phrase (2, (int) (rate * 4 * 4 * 60.0 / bpm * 2));
    phrase.clear();
    {
        int at = 0;
        for (int v : { 0, 1, 2, 0 })
        {
            auto b = readVocal (v, rate);
            const int n = juce::jmin (b.getNumSamples(), phrase.getNumSamples() - at);
            for (int c = 0; c < 2; ++c) phrase.copyFrom (c, at, b, c, 0, n);
            at += (int) std::llround (3 * 4 * 60.0 / bpm * rate);   // each vocal starts 3 bars after the last
            if (at >= phrase.getNumSamples()) break;
        }
    }
    writeWav (dir.getChildFile ("00 dry phrase - 128bpm.wav"), phrase, rate);
    int n = 0;
    for (int style : { (int) ac::stutterHouse, (int) ac::flutterGate, (int) ac::ukGarage, (int) ac::techHouse, (int) ac::jerseyClub, (int) ac::tranceGate })
    {
        auto p = makeProc (hz::LicenceInfo::pro, rate);
        setParam (*p, "mode", ACP::live); setParam (*p, "style", (float) style); setParam (*p, "bars", 2);
        setParam (*p, "swing", ac::styleSwing (style)); setParam (*p, "space", ac::styleSpace (style)); setParam (*p, "move", ac::styleMove (style));
        p->chopWithSeed (2026 + (uint32_t) style);
        Host h (*p, bpm, 0.0, 512);
        juce::AudioBuffer<float> out (2, phrase.getNumSamples());
        h.run (phrase, phrase.getNumSamples(), &out);
        writeWav (dir.getChildFile ("live " + juce::String (++n) + " - " + juce::String (ac::styleName (style)).toLowerCase().replace (" ", "-") + " - 128bpm.wav"), out, rate);
    }
    // GRAB -> chops: the vocal plays, GRAB 2 bars from bar 2, then the chops take over.
    {
        auto p = makeProc (hz::LicenceInfo::pro, rate);
        setParam (*p, "style", ac::stutterHouse); setParam (*p, "bars", 1);
        setParam (*p, "swing", ac::styleSwing (ac::stutterHouse)); setParam (*p, "space", ac::styleSpace (ac::stutterHouse)); setParam (*p, "move", 70);
        Host h (*p, bpm, 0.0, 512);
        const auto barLen = (juce::int64) std::llround (4 * 60.0 / bpm * rate);
        juce::AudioBuffer<float> out (2, (int) (10 * barLen));
        juce::AudioBuffer<float> part (2, (int) barLen);
        h.run (phrase, barLen / 2, &part);
        for (int c = 0; c < 2; ++c) out.copyFrom (c, 0, part, c, 0, (int) (barLen / 2));
        p->armGrab();   // half-way through bar 1: starts on bar 2
        juce::AudioBuffer<float> rest (2, (int) (10 * barLen - barLen / 2));
        // run in pieces so the "timer" can turn the grab into chops as soon as it's done
        for (juce::int64 done = 0; done < rest.getNumSamples();)
        {
            const int m = (int) juce::jmin ((juce::int64) 2048, (juce::int64) rest.getNumSamples() - done);
            juce::AudioBuffer<float> piece (2, m);
            h.run (phrase, m, &piece);
            for (int c = 0; c < 2; ++c) out.copyFrom (c, (int) (barLen / 2 + done), piece, c, 0, m);
            p->serviceGrab();
            done += m;
        }
        writeWav (dir.getChildFile ("grab 1 - vocal, GRAB 2 bars at bar 2, then the chops (stutter house).wav"), out, rate);
    }
}

// ── v1.0 regression: the first five styles at MOVE 0 must render exactly like 1.0 did ──
static void legacy (const juce::File& dir)
{
    std::printf ("\n== Legacy renders (v1.0 demo settings, MOVE 0) ==\n");
    const double bpms[] = { 124.0, 126.0, 128.0, 125.0, 130.0 };
    for (int v = 0; v < 3; ++v)
        for (int style = 0; style < 5; ++style)
        {
            auto p = makeProc (hz::LicenceInfo::pro, 44100.0);
            setParam (*p, "style", (float) style); setParam (*p, "bars", 2);
            setParam (*p, "swing", ac::styleSwing (style)); setParam (*p, "space", ac::styleSpace (style)); setParam (*p, "move", 0.0f);
            const char* names[] = { "90s-piano-house", "prospa-rum-coke", "miami-1980s" };
            if (! loadPath (*p, legacyPath (v), 2026 + (uint32_t) (v * 10 + style), false)) continue;
            p->ensureStretched (bpms[style]);
            juce::AudioBuffer<float> r;
            if (! p->render (r, 44100.0, bpms[style])) continue;
            juce::AudioBuffer<float> two (2, r.getNumSamples() * 2);
            for (int c = 0; c < 2; ++c) { two.copyFrom (c, 0, r, c, 0, r.getNumSamples()); two.copyFrom (c, r.getNumSamples(), r, c, 0, r.getNumSamples()); }
            writeWav (dir.getChildFile (juce::String (names[v]) + " - " + juce::String (ac::styleName (style)).toLowerCase().replace (" ", "-")
                                        + " - " + juce::String ((int) bpms[style]) + "bpm.wav"), two, 44100.0);
        }
}

// ── 7. Demos ─────────────────────────────────────────────────────────────────
static void demoRender (ACP& p, const juce::File& f, double bpm)
{
    p.ensureStretched (bpm);
    juce::AudioBuffer<float> r;
    if (! p.render (r, 44100.0, bpm)) return;
    // Two passes of the loop so it's easy to judge the loop point.
    juce::AudioBuffer<float> two (2, r.getNumSamples() * 2);
    for (int c = 0; c < 2; ++c) { two.copyFrom (c, 0, r, c, 0, r.getNumSamples()); two.copyFrom (c, r.getNumSamples(), r, c, 0, r.getNumSamples()); }
    writeWav (f, two, 44100.0);
}

static std::unique_ptr<ACP> demoProc (int style, int v, uint32_t seed)
{
    auto p = makeProc (hz::LicenceInfo::pro, 44100.0);
    setParam (*p, "style", (float) style); setParam (*p, "bars", 2);
    setParam (*p, "swing", ac::styleSwing (style)); setParam (*p, "space", ac::styleSpace (style)); setParam (*p, "move", ac::styleMove (style));
    loadVocal (*p, v, seed);
    return p;
}

static void demos (const juce::File& dir)
{
    std::printf ("\n== Demo WAVs (every style x every vocal, 4 bars, style defaults) ==\n");
    int written = 0;
    for (int v = 0; v < 3; ++v)
    {
        // The dry vocal, for comparison.
        dir.getChildFile ("00 dry vocals").createDirectory();
        juce::File (vocalPath (v)).copyFileTo (dir.getChildFile ("00 dry vocals").getChildFile (juce::String (vocalNames[v]) + " - dry.wav"));
        for (int style = 0; style < ac::numStyles; ++style)
        {
            auto p = demoProc (style, v, 2026 + (uint32_t) (v * 10 + style));
            const auto& si = ac::styleInfo (style);
            const auto f = dir.getChildFile (juce::String (style < 5 ? "01 styles (from 1.0)" : "02 new styles"))
                               .getChildFile (juce::String (ac::browseIndexOf (style) + 1).paddedLeft ('0', 2) + " " + juce::String (si.name).toLowerCase().replace (" ", "-").replace ("&", "and")
                                              + " - " + vocalNames[v] + " - " + juce::String ((int) si.bpm) + "bpm.wav");
            demoRender (*p, f, si.bpm);
            if (f.existsAsFile()) ++written;
        }
    }
    check (written == 3 * ac::numStyles, juce::String (written) + " style demos written to " + dir.getFullPathName());

    // Stutter movement: the same Stutter House pattern, MOVE off / style default / every shape at 100 %.
    int mv = 0;
    for (int v = 0; v < 2; ++v)
    {
        struct M { const char* name; float move; int shape; };
        const M ms[] = { { "1 move off", 0.0f, ac::moveAuto }, { "2 move auto 70 (default)", 70.0f, ac::moveAuto }, { "3 move auto 100", 100.0f, ac::moveAuto },
                         { "4 fade out 100", 100.0f, ac::moveFadeOut }, { "5 fade in 100", 100.0f, ac::moveFadeIn },
                         { "6 ping-pong 100", 100.0f, ac::movePingPong }, { "7 gater 70", 70.0f, ac::moveGater } };
        for (auto& m : ms)
        {
            auto p = demoProc (ac::stutterHouse, v, 77);
            setParam (*p, "bars", 2); p->regenerateIfNeeded();
            setParam (*p, "move", m.move); setParam (*p, "moveShape", (float) m.shape);
            const auto f = dir.getChildFile ("03 stutter movement").getChildFile (juce::String ("stutter-house - ") + vocalNames[v] + " - " + m.name + ".wav");
            demoRender (*p, f, 132.0);
            if (f.existsAsFile()) ++mv;
        }
    }
    check (mv == 14, "14 stutter-movement demos written");

    // Hand edits: AUTO pattern vs the same with a few chops changed by hand.
    {
        auto p = demoProc (ac::stutterHouse, 0, 77);
        demoRender (*p, dir.getChildFile ("04 manual edits").getChildFile ("1 auto.wav"), 132.0);
        p->setSliceCount (6);
        demoRender (*p, dir.getChildFile ("04 manual edits").getChildFile ("2 six slices.wav"), 132.0);
        auto s = p->getSnapshot();
        for (int step : { 3, 7, 11, 15 }) p->removeChops (step);
        p->addChop (6, 1); p->addChop (14, 2);
        s = p->getSnapshot();
        for (size_t k = 0; k < s->pattern.events.size(); ++k)
        {
            const int step = s->pattern.events[k].tick / ac::ticksPerStep;
            if (step == 14) p->editChop ((int) k, [] (ac::Event& e) { e.roll = ac::roll32; e.len = 24; e.semis = 12; });
            if (step == 6)  p->editChop ((int) k, [] (ac::Event& e) { e.reverse = true; e.pan = -70; });
        }
        demoRender (*p, dir.getChildFile ("04 manual edits").getChildFile ("3 hand edited (reverse + pan on step 7, 1-32 repeat +12 on step 15).wav"), 132.0);
    }
}

static void snapshots (const juce::File& outDir)
{
    std::printf ("\n== UI snapshots ==\n");
    auto snap = [&] (const char* name, int licKind, const char* panel, bool vocal, std::function<void (ACP&)> setup,
                     std::function<void (AutoChopAudioProcessorEditor&)> ui = nullptr)
    {
        auto p = makeProc (licKind);
        if (vocal) loadVocal (*p, 0, 4242);
        if (setup) setup (*p);
        if (vocal) runRealtime (*p, 126.0, (juce::int64) (SR * 3.3), 512);   // mid-pattern so the playhead + active chop show
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        if (auto* t = dynamic_cast<juce::Timer*> (ed.get())) for (int i = 0; i < 3; ++i) t->timerCallback();
        p->uiPlaying.store (vocal && p->unlocked.load());
        ProPanel* pp = nullptr;
        for (auto* c : ed->getChildren()) if (auto* x = dynamic_cast<ProPanel*> (c)) pp = x;
        if (pp != nullptr) { if (panel != nullptr) pp->show (panel); else pp->setVisible (false); }
        if (ui) if (auto* ae = dynamic_cast<AutoChopAudioProcessorEditor*> (ed.get())) ui (*ae);
        // Overlays (the style browser) may sit over the screen + style row on purpose.
        StyleBrowser* br = nullptr;
        for (auto* c : ed->getChildren()) if (auto* x = dynamic_cast<StyleBrowser*> (c)) br = x;
        // Overlap check: no two visible controls intersect, all inside the window.
        int overlaps = 0;
        juce::Array<juce::Component*> kids;
        for (auto* c : ed->getChildren()) if (c->isVisible() && c != pp && c != br) kids.add (c);
        for (int i = 0; i < kids.size(); ++i)
        {
            if (! ed->getLocalBounds().contains (kids[i]->getBounds())) ++overlaps;
            for (int j = i + 1; j < kids.size(); ++j) if (kids[i]->getBounds().intersects (kids[j]->getBounds())) ++overlaps;
        }
        check (overlaps == 0, juce::String (name) + ": no overlapping controls");
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::FileOutputStream fo (outDir.getChildFile (name));
        fo.setPosition (0); fo.truncate();
        juce::PNGImageFormat().writeImageToStream (img, fo);
        std::printf ("  %s\n", name);
    };
    snap ("ui-1-locked-panel.png", hz::LicenceInfo::none, "", false, nullptr);
    snap ("ui-2-locked-empty.png", hz::LicenceInfo::none, nullptr, false, nullptr);
    snap ("ui-3-locked-vocal.png", hz::LicenceInfo::none, nullptr, true, nullptr);
    snap ("ui-4-trial-vocal.png", hz::LicenceInfo::trial, nullptr, true, [] (ACP& p) { setParam (p, "style", ac::stutterHouse); p.regenerateIfNeeded(); });
    snap ("ui-5-pro-vocal.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p)
          { setParam (p, "style", ac::ukGarage); setParam (p, "bars", 2); p.regenerateIfNeeded();
            setParam (p, "swing", 64); setParam (p, "pitch", 2); setParam (p, "tone", -35); setParam (p, "space", 30); setParam (p, "mix", 80); });
    snap ("ui-6-pro-4bars-future.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "style", ac::futurePop); setParam (p, "bars", 2); p.regenerateIfNeeded(); });
    snap ("ui-7-pro-empty.png", hz::LicenceInfo::pro, nullptr, false, nullptr);
    snap ("ui-8-trial-ended-panel.png", hz::LicenceInfo::trialExpired, "", true, nullptr);
    snap ("ui-9-pro-panel.png", hz::LicenceInfo::pro, "", true, nullptr);
    snap ("ui-10-style-browser.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "style", ac::stutterDark); p.regenerateIfNeeded(); },
          [] (AutoChopAudioProcessorEditor& e) { e.showBrowser (true); });
    snap ("ui-11-chop-controls.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p)
          { setParam (p, "style", ac::stutterHouse); p.regenerateIfNeeded();
            p.editChop (2, [] (ac::Event& e) { e.semis = 7; e.pan = -40; e.roll = ac::roll32; e.len = 24; }); },
          [] (AutoChopAudioProcessorEditor& e) { e.openChopAt (2); });
    snap ("ui-13-live.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "mode", ACP::live); setParam (p, "style", ac::stutterHouse); p.regenerateIfNeeded(); }, nullptr);
    snap ("ui-14-grab-empty.png", hz::LicenceInfo::pro, nullptr, false, nullptr);
    snap ("ui-15-grab-waiting.png", hz::LicenceInfo::pro, nullptr, false, [] (ACP& p) { p.armGrab(); });
    snap ("ui-16-grabbing.png", hz::LicenceInfo::pro, nullptr, false, [] (ACP& p) { p.armGrab(); p.grabState.store (ACP::grabRecording); p.grabProgress.store (0.6f); });
    snap ("ui-12-jersey-club.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "style", ac::jerseyClub); setParam (p, "move", 50); p.regenerateIfNeeded(); }, nullptr);
    // Licence states (Launch prep renders)
    snap ("licence-1-free.png", hz::LicenceInfo::none, nullptr, true, nullptr);
    snap ("licence-2-free-panel.png", hz::LicenceInfo::none, "", true, nullptr);
    snap ("licence-3-trial.png", hz::LicenceInfo::trial, nullptr, true, nullptr);
    snap ("licence-4-trial-panel.png", hz::LicenceInfo::trial, "", true, nullptr);
    snap ("licence-5-trial-ended.png", hz::LicenceInfo::trialExpired, nullptr, true, nullptr);
    snap ("licence-6-trial-ended-panel.png", hz::LicenceInfo::trialExpired, "", true, nullptr);
    snap ("licence-7-licensed.png", hz::LicenceInfo::pro, nullptr, true, nullptr);
    snap ("licence-8-licensed-panel.png", hz::LicenceInfo::pro, "", true, nullptr);
}


static void debugClick()
{
    const double srcRate = 44100.0;
    juce::AudioBuffer<float> sine (1, (int) (srcRate * 8.0));
    for (int i = 0; i < sine.getNumSamples(); ++i)
    {
        const double t = i / srcRate;
        const double am = 0.35 + 0.65 * (0.5 + 0.5 * std::sin (juce::MathConstants<double>::twoPi * 2.0 * t));
        sine.setSample (0, i, (float) (0.8 * am * std::sin (juce::MathConstants<double>::twoPi * 220.0 * t)));
    }
    juce::AudioBuffer<float> st;
    ac::stretch (sine, srcRate, 120.0 / 124.0, st);
    float w = 0; int at = 0;
    for (int i = 2; i < st.getNumSamples() - 2; ++i) { float d = std::abs (st.getSample (0, i) - 2 * st.getSample (0, i - 1) + st.getSample (0, i - 2)); if (d > w) { w = d; at = i; } }
    float w0 = 0; for (int i = 2; i < sine.getNumSamples(); ++i) w0 = juce::jmax (w0, std::abs (sine.getSample (0, i) - 2 * sine.getSample (0, i - 1) + sine.getSample (0, i - 2)));
    std::printf ("stretch: worst 2nd diff %.5f at %d (len %d), source %.5f\n", w, at, st.getNumSamples(), w0);
    auto p = makeProc();
    setParam (*p, "style", 0); setParam (*p, "bars", 2); setParam (*p, "space", 0); setParam (*p, "gate", 70);
    p->loadAudio (sine, srcRate, "sine 120bpm.wav", {}, 99);
    p->ensureStretched (124.0);
    std::vector<ac::ChopEngine::Trigger> log; p->engineForTest().log = &log;
    auto out = runRealtime (*p, 124.0, (juce::int64) (16.0 * 60.0 / 124.0 * SR), 512);
    float worst = 0; int wi = 0;
    for (int i = 2; i < out.getNumSamples(); ++i) { float d = std::abs (out.getSample (0, i) - 2 * out.getSample (0, i - 1) + out.getSample (0, i - 2)); if (d > worst) { worst = d; wi = i; } }
    juce::int64 near = -1; for (auto& t : log) if (std::abs (t.sample - wi) < std::abs (near - wi)) near = t.sample;
    std::printf ("out worst %.5f at %d, nearest trigger %lld\n", worst, wi, (long long) near);
    for (int i = wi - 4; i <= wi + 4; ++i) std::printf ("  %d %.5f\n", i, out.getSample (0, i));
    auto s = p->getSnapshot();
    for (auto& sl : s->slices) std::printf ("slice %d-%d\n", sl.start, sl.end);
}
int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    if (argc > 1 && juce::String (argv[1]) == "debugclick") { debugClick(); return 0; }
    if (argc > 2 && juce::String (argv[1]) == "legacy") { legacy (juce::File (juce::String (argv[2]))); return 0; }
    if (argc > 2 && juce::String (argv[1]) == "demos") { demos (juce::File (juce::String (argv[2]))); return failures == 0 ? 0 : 1; }
    if (argc > 2 && juce::String (argv[1]) == "livedemos") { liveDemos (juce::File (juce::String (argv[2]))); return 0; }
    if (argc > 2 && juce::String (argv[1]) == "standalonestate")
    {
        // Pre-load a sample into the Standalone app's saved session (same file/key JUCE's StandaloneFilterApp uses).
        AutoChopAudioProcessor proc; proc.setPlayConfigDetails (0, 2, 44100.0, 512); proc.prepareToPlay (44100.0, 512);
        juce::String err;
        if (! proc.loadFile (juce::File (juce::String (argv[2])), err)) { std::printf ("load failed: %s\n", err.toRawUTF8()); return 1; }
        juce::Thread::sleep (1500);
        juce::MemoryBlock mb; proc.getStateInformation (mb);
        juce::PropertiesFile::Options o; o.applicationName = "AutoChop"; o.filenameSuffix = ".settings";
        o.osxLibrarySubFolder = "Application Support"; o.folderName = "";
        juce::PropertiesFile pf (o); pf.setValue ("filterState", mb.toBase64Encoding()); pf.saveIfNeeded();
        std::printf ("wrote %s (%d bytes state)\n", pf.getFile().getFullPathName().toRawUTF8(), (int) mb.getSize());
        return 0;
    }
    const juce::File outDir (argc > 1 ? juce::String (argv[1]) : juce::File::getCurrentWorkingDirectory().getFullPathName());
    outDir.createDirectory();
    const bool quick = argc > 2 && juce::String (argv[2]) == "quick";

    markerTests();
    sliceTests();
    gridTests();
    clickTests();
    determinismTests();
    renderTests();
    gateTests();
    moveTests();
    editTests();
    grabTests();
    liveTests();
    if (! quick) { demos (outDir.getChildFile ("demos")); liveDemos (outDir.getChildFile ("demos").getChildFile ("05 live + grab")); }
    snapshots (outDir);

    std::printf ("\n== Licence keys ==\n");
    for (int a = 2; a < argc; ++a)
    {
        const juce::String arg (argv[a]);
        if (! arg.containsChar ('=')) continue;
        const auto name = arg.upToFirstOccurrenceOf ("=", false, false);
        const auto info = hz::Licence::verify (arg.fromFirstOccurrenceOf ("=", false, false), ac::licenceProduct);
        const char* kinds[] = { "none", "trial", "pro", "trialExpired", "invalid", "saveFailed" };
        std::printf ("  key %-14s -> %-12s daysLeft=%d\n", name.toRawUTF8(), kinds[(int) info.kind], info.daysLeft());
        hz::LicenceInfo::Kind want = hz::LicenceInfo::invalid;
        if (name == "pro") want = hz::LicenceInfo::pro;
        else if (name == "trial") want = hz::LicenceInfo::trial;
        else if (name == "expired") want = hz::LicenceInfo::trialExpired;
        else if (name == "all") want = hz::LicenceInfo::pro;
        check (info.kind == want, "key " + name + " -> " + kinds[(int) info.kind]);
    }

    std::printf ("\n%s: %d failure(s)\n", failures == 0 ? "ALL PASS" : "FAILURES", failures);
    hztest::runLicenceTests<ACP> ("autochop", [] (ACP& p) { return p.unlocked.load(); });
    hztest::renderLicenceStates<ACP> ("autochop", outDir);
    const int licFail = hztest::finish();
    return (failures == 0 && licFail == 0) ? 0 : 1;
}
