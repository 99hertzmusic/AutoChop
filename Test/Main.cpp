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

// Local test vocals (skipped if missing). Folder: ~/99hertz/ads/how-to-make/out/stems
static const char* vocalStems[] = { "90s-piano-house-15", "gta6-03-prospa-rum-coke", "gta6-04-miami-1980s" };
static juce::String vocalPath (int v)
{
    // $HOME, not the user home dir: the licence tests run with CFFIXED_USER_HOME pointing at a scratch folder.
    const char* home = std::getenv ("HOME");
    return (home != nullptr ? juce::File (juce::String (home)) : juce::File::getSpecialLocation (juce::File::userHomeDirectory))
        .getChildFile ("99hertz/ads/how-to-make/out/stems").getChildFile (vocalStems[v]).getChildFile ("vocal.wav").getFullPathName();
}
static const char* vocalNames[] = { "90s-piano-house", "prospa-rum-coke", "miami-1980s" };

struct PH : juce::AudioPlayHead
{
    double bpm = 120.0, ppq = 0.0; bool playing = true;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p; p.setBpm (bpm); p.setPpqPosition (ppq); p.setIsPlaying (playing);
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
    return p;
}

static bool loadVocal (ACP& p, int v, uint32_t seed = 1234)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (juce::File (vocalPath (v))));
    if (! r) return false;
    juce::AudioBuffer<float> b ((int) r->numChannels, (int) r->lengthInSamples);
    r->read (&b, 0, b.getNumSamples(), 0, true, true);
    return p.loadAudio (b, r->sampleRate, "vocal.wav", vocalPath (v), seed);
}

// Realtime run from ppq 0: the host moves the playhead each block.
static juce::AudioBuffer<float> runRealtime (ACP& p, double bpm, juce::int64 total, int bs, juce::MidiBuffer* midiIn = nullptr, int* midiOutEvents = nullptr)
{
    PH ph; ph.bpm = bpm;
    p.setPlayHead (&ph);
    juce::AudioBuffer<float> out (2, (int) total), blk (2, bs);
    for (juce::int64 pos = 0; pos < total; pos += bs)
    {
        const int m = (int) juce::jmin ((juce::int64) bs, total - pos);
        ph.ppq = (double) pos * bpm / (60.0 * p.getSampleRate());
        juce::AudioBuffer<float> b (blk.getArrayOfWritePointers(), 2, m);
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
        if (! loadVocal (*p, v)) { check (false, juce::String ("load ") + vocalNames[v]); continue; }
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
                           { ac::ambient, ac::syncStretch, 125.0, 441, 60 } };
    for (auto& k : cases)
    {
        auto p = makeProc (hz::LicenceInfo::pro, SR, k.bs);
        setParam (*p, "style", (float) k.style); setParam (*p, "bars", 2); setParam (*p, "sync", (float) k.sync);
        setParam (*p, "space", k.space); setParam (*p, "tone", -20); setParam (*p, "swing", 58); setParam (*p, "mix", 85);
        loadVocal (*p, k.style % 3, 321);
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
    for (int kind : { (int) hz::LicenceInfo::none, (int) hz::LicenceInfo::trialExpired, (int) hz::LicenceInfo::invalid })
    {
        auto p = makeProc (kind);
        loadVocal (*p, 0, 11);
        auto out = runRealtime (*p, 124.0, (juce::int64) (4 * SR), 512);
        juce::AudioBuffer<float> r;
        const char* names[] = { "none", "trial", "pro", "trialExpired", "invalid" };
        check (out.getMagnitude (0, out.getNumSamples()) == 0.0f && ! p->render (r, SR, 124.0),
               juce::String ("licence '") + names[kind] + "': silent, and export refused");
    }
    for (int kind : { (int) hz::LicenceInfo::trial, (int) hz::LicenceInfo::pro })
    {
        auto p = makeProc (kind);
        loadVocal (*p, 0, 11);
        auto out = runRealtime (*p, 124.0, (juce::int64) (4 * SR), 512);
        check (out.getMagnitude (0, out.getNumSamples()) > 0.05f, juce::String (kind == hz::LicenceInfo::trial ? "trial" : "pro") + ": plays");
    }
    // MIDI: notes in transpose, nothing comes out.
    auto p = makeProc();
    check (! p->producesMidi() && ! p->isMidiEffect(), "declares: produces no MIDI, not a MIDI effect");
    loadVocal (*p, 1, 12);
    juce::MidiBuffer in;
    in.addEvent (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100), 0);
    in.addEvent (juce::MidiMessage::controllerEvent (1, 1, 64), 10);
    int outEvents = 0;
    auto withNote = runRealtime (*p, 124.0, (juce::int64) (4 * SR), 512, &in, &outEvents);
    auto q = makeProc(); loadVocal (*q, 1, 12);
    int outEvents2 = 0;
    auto noNote = runRealtime (*q, 124.0, (juce::int64) (4 * SR), 512, nullptr, &outEvents2);
    check (outEvents == 0 && outEvents2 == 0, "MIDI buffer is always empty after processBlock (no MIDI out)");
    float d = 0.0f;
    for (int i = 0; i < noNote.getNumSamples(); ++i) d = juce::jmax (d, std::abs (noNote.getSample (0, i) - withNote.getSample (0, i)));
    check (d > 0.01f, "a held MIDI note transposes the chops");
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

// ── 7. Demos ─────────────────────────────────────────────────────────────────
static void demos (const juce::File& dir)
{
    std::printf ("\n== Demo WAVs (every style x every vocal, 4 bars) ==\n");
    const double bpms[] = { 124.0, 126.0, 128.0, 125.0, 130.0 };
    int written = 0;
    for (int v = 0; v < 3; ++v)
        for (int style = 0; style < ac::numStyles; ++style)
        {
            auto p = makeProc (hz::LicenceInfo::pro, 44100.0);
            setParam (*p, "style", (float) style); setParam (*p, "bars", 2);
            setParam (*p, "swing", ac::styleSwing (style)); setParam (*p, "space", ac::styleSpace (style));
            loadVocal (*p, v, 2026 + (uint32_t) (v * 10 + style));
            p->ensureStretched (bpms[style]);
            juce::AudioBuffer<float> r;
            if (! p->render (r, 44100.0, bpms[style])) continue;
            auto name = juce::String (vocalNames[v]) + " - " + juce::String (ac::styleName (style)).toLowerCase().replace (" ", "-")
                        + " - " + juce::String ((int) bpms[style]) + "bpm.wav";
            // Two passes of the 4-bar loop so it's easy to judge the loop point.
            juce::AudioBuffer<float> two (2, r.getNumSamples() * 2);
            for (int c = 0; c < 2; ++c) { two.copyFrom (c, 0, r, c, 0, r.getNumSamples()); two.copyFrom (c, r.getNumSamples(), r, c, 0, r.getNumSamples()); }
            writeWav (dir.getChildFile (name), two, 44100.0);
            ++written;
            std::printf ("    %s  (%d chops, loop %.1f BPM, peak %.2f)\n", name.toRawUTF8(), (int) p->getSnapshot()->pattern.events.size(),
                         p->getSnapshot()->loopBpm, r.getMagnitude (0, r.getNumSamples()));
        }
    check (written == 15, "15 demos written to " + dir.getFullPathName());
}

// ── 8. UI ────────────────────────────────────────────────────────────────────
static void snapshots (const juce::File& outDir)
{
    std::printf ("\n== UI snapshots ==\n");
    auto snap = [&] (const char* name, int licKind, const char* panel, bool vocal, std::function<void (ACP&)> setup)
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
        // Overlap check: no two visible controls intersect, all inside the window.
        int overlaps = 0;
        juce::Array<juce::Component*> kids;
        for (auto* c : ed->getChildren()) if (c->isVisible() && c != pp) kids.add (c);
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
    if (! quick) demos (outDir.getChildFile ("demos"));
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
