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
#include <juce_dsp/juce_dsp.h>
#include <complex>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "BinaryData.h"
#include "LicenceTests.h"
#include <cmath>
#include <atomic>
#include <set>
#include <chrono>
#include <cstdlib>
#include <new>

// ── Allocation tracker: counts heap allocations made on this thread while gTrack is on ──
static thread_local bool gTrack = false;
static std::atomic<long> gAllocs { 0 };
static void* trackedAlloc (std::size_t n, std::size_t align = 0)
{
    if (gTrack) ++gAllocs;
    void* p = nullptr;
    if (align > alignof (std::max_align_t)) { if (posix_memalign (&p, align, n ? n : 1) != 0) p = nullptr; }
    else p = std::malloc (n ? n : 1);
    if (p == nullptr) throw std::bad_alloc();
    return p;
}
void* operator new (std::size_t n) { return trackedAlloc (n); }
void* operator new[] (std::size_t n) { return trackedAlloc (n); }
void* operator new (std::size_t n, std::align_val_t a) { return trackedAlloc (n, (std::size_t) a); }
void* operator new[] (std::size_t n, std::align_val_t a) { return trackedAlloc (n, (std::size_t) a); }
void* operator new (std::size_t n, const std::nothrow_t&) noexcept { try { return trackedAlloc (n); } catch (...) { return nullptr; } }
void* operator new[] (std::size_t n, const std::nothrow_t&) noexcept { try { return trackedAlloc (n); } catch (...) { return nullptr; } }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }
void operator delete (void* p, std::align_val_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::align_val_t) noexcept { std::free (p); }
void operator delete (void* p, std::size_t, std::align_val_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t, std::align_val_t) noexcept { std::free (p); }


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
    // The 1.0 / 1.1 tests: syllables + the old edges. 1.3's WORD / PHRASE and FADE get their own tests.
    p->apvts.getParameter ("size")->setValueNotifyingHost (p->apvts.getParameter ("size")->convertTo0to1 (0.0f));
    p->apvts.getParameter ("fade")->setValueNotifyingHost (0.0f);
    return p;
}

// An instrument with its side chain switched on (as when you pick a track in Logic's Side Chain menu).
static std::unique_ptr<ACP> scProc (double sr = SR, int bs = 512)
{
    auto p = makeProc (hz::LicenceInfo::pro, sr, bs);
    auto layout = p->getBusesLayout();
    layout.inputBuses.getReference (0) = juce::AudioChannelSet::stereo();
    p->setBusesLayout (layout);
    p->setRateAndBufferSizeDetails (sr, bs);
    p->prepareToPlay (sr, bs);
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
        // (the very first step would undo the loading itself, back to an empty AutoChop: stop before that)
        while (p->canUndo() && p->getSnapshot()->slices.size() != s0->slices.size()) p->undo();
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
        setParam (*p, "move", 80.0f); setParam (*p, "moveShape", (float) ac::movePingPong);
        p->pushUndoNow();   // (the panel does this before every style / key / knob change)
        setParam (*p, "style", ac::jerseyClub);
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
        for (int i = 0; i < 40; ++i) { a->processBlock (b, mb); mx = juce::jmax (mx, b.getMagnitude (0, 512)); }
        auto l = makeProc (hz::LicenceInfo::none); loadVocal (*l, 0, 3); l->setPlayHead (&ph); l->audition (1);
        float lm = 0.0f;
        for (int i = 0; i < 40; ++i) { l->processBlock (b, mb); lm = juce::jmax (lm, b.getMagnitude (0, 512)); }
        a->setPlayHead (nullptr); l->setPlayHead (nullptr);
        check (mx > 0.05f && lm == 0.0f, "click a slice: you hear it (transport stopped); locked = still silent");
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
            p->pickerForNew = ac::pickerLegacy;   // 1.5: the 1.0 slice picker (a 1.0 session's pattern is saved, so it loads like this)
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
    setParam (*p, "size", (float) ac::styleSize (style)); setParam (*p, "fade", 60.0f);   // what picking the style sets (1.3)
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

// ── 10. 1.3: RECORD from the side chain ──────────────────────────────────────
static juce::AudioBuffer<float> readVocal (int v, double rate)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (juce::File (vocalPath (v))));
    juce::AudioBuffer<float> b (2, (int) r->lengthInSamples);
    r->read (&b, 0, b.getNumSamples(), 0, true, true);
    if (std::abs (r->sampleRate - rate) < 1.0) return b;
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

// Feeds `in` (looped, by absolute sample index) to the side chain; returns what the instrument played.
struct Host
{
    ACP& p; PH ph; double sr; juce::int64 pos = 0; int bs;
    Host (ACP& proc, double bpm, double startPpq, int blockSize) : p (proc), sr (proc.getSampleRate()), bs (blockSize)
    { ph.bpm = bpm; ph.ppq = startPpq; p.setPlayHead (&ph); }
    ~Host() { p.setPlayHead (nullptr); }
    void run (const juce::AudioBuffer<float>& in, juce::int64 n, juce::AudioBuffer<float>* out = nullptr)
    {
        juce::AudioBuffer<float> b (2, bs);
        for (juce::int64 done = 0; done < n;)
        {
            const int m = (int) juce::jmin ((juce::int64) bs, n - done);
            juce::AudioBuffer<float> blk (b.getArrayOfWritePointers(), 2, m);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < m; ++i) blk.setSample (c, i, in.getSample (juce::jmin (c, in.getNumChannels() - 1), (int) ((pos + i) % in.getNumSamples())));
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
    std::printf ("\n== 1.3 RECORD from the side chain ==\n");
    {
        auto p = makeProc();   // side chain off (the default)
        check (! p->armGrab() && p->grabState.load() == ACP::grabIdle && p->takeMessage().contains ("SIDE CHAIN"),
               "RECORD with no side chain: doesn't arm, says 'set side chain to your vocal track'");
        auto layout = p->getBusesLayout();
        juce::AudioProcessor::BusesLayout st; st.outputBuses.add (juce::AudioChannelSet::stereo()); st.inputBuses.add (juce::AudioChannelSet::stereo());
        juce::AudioProcessor::BusesLayout off; off.outputBuses.add (juce::AudioChannelSet::stereo()); off.inputBuses.add (juce::AudioChannelSet::disabled());
        check (p->checkBusesLayoutSupported (st) && p->checkBusesLayoutSupported (off) && ! p->getBus (true, 0)->isEnabledByDefault(),
               "instrument: stereo out + an optional side-chain input (off by default)");
    }
    int cases = 0, good = 0, silentOk = 0;
    juce::String firstBad;
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto vocal = readVocal (0, rate);
        for (double bpm : { 90.0, 124.0, 127.5, 174.0 })
            for (int barsIdx = 0; barsIdx < 3; ++barsIdx)
            {
                const bool threeFour = cases % 7 == 3, sendBar = cases % 2 == 1;
                const int bs = cases % 3 == 0 ? 512 : 333;
                auto p = scProc (rate, bs);
                setParam (*p, "bars", (float) barsIdx);
                const double startPpq = 1.37;
                Host h (*p, bpm, startPpq, bs);
                if (threeFour) h.ph.num = 3;
                h.ph.sendBar = sendBar;
                const double barBeats = threeFour ? 3.0 : 4.0;
                const bool armed = p->armGrab();
                const int bars = ac::barsFor (barsIdx);
                const juce::int64 want = (juce::int64) std::llround (bars * barBeats * 60.0 / bpm * rate);
                const double bps = bpm / (60.0 * rate);
                const juce::int64 k0 = (juce::int64) std::ceil ((barBeats - startPpq) / bps - 1e-6);
                juce::AudioBuffer<float> out (2, (int) (k0 + want + 1024));
                h.run (vocal, k0 + want + 1024, &out);
                if (out.getMagnitude (0, (int) (k0 + want)) == 0.0f) ++silentOk;   // the side chain is never heard
                const bool done = p->grabState.load() == ACP::grabDone;
                p->serviceGrab();
                auto s = p->getSnapshot();
                bool ok = armed && done && s->hasAudio() && s->source->buf.getNumSamples() == (int) want
                          && std::abs (s->loopBpm - bpm) < 1e-9 && std::abs (s->source->rate - rate) < 1e-9;
                for (int c = 0; ok && c < 2; ++c)
                    for (int i = 0; i < (int) want; i += 7)
                        if (std::abs (s->source->buf.getSample (c, i) - vocal.getSample (c, (int) ((k0 + i) % vocal.getNumSamples()))) > 2.0f / 8388607.0f) { ok = false; break; }
                ++cases; if (ok) ++good;
                else if (firstBad.isEmpty()) firstBad = juce::String (rate, 0) + " Hz " + juce::String (bpm, 1) + " BPM " + juce::String (bars) + " bars";
            }
    }
    check (good == cases, "RECORD starts on the next bar line and records exactly N bars of the side chain, to the sample (" + juce::String (good) + " of " + juce::String (cases)
                              + ": 44.1/48/96 kHz, 90-174 BPM, 1/2/4 bars, 4/4 + 3/4, odd block sizes" + (firstBad.isNotEmpty() ? ", first bad: " + firstBad : juce::String()) + ")");
    check (silentOk == cases, "the side chain is never heard: silent while armed + recording (" + juce::String (silentOk) + " of " + juce::String (cases) + ")");

    const double rate = 48000.0, bpm = 128.0;
    const auto vocal = readVocal (0, rate);
    const auto bar = (juce::int64) std::llround (4.0 * 60.0 / bpm * rate);
    for (int what = 0; what < 3; ++what)
    {
        auto p = scProc (rate);
        setParam (*p, "bars", 1);
        Host h (*p, bpm, 0.5, 512);
        p->armGrab();
        h.run (vocal, bar);
        if (what == 0) h.ph.playing = false;
        if (what == 1) h.ph.ppq -= 4.0;
        if (what == 2) h.ph.bpm = 130.0;
        juce::AudioBuffer<float> out2 (2, (int) bar);
        h.run (vocal, bar, &out2);
        const bool cancelled = p->grabState.load() == ACP::grabCancelled;
        p->serviceGrab();
        const char* names[] = { "transport stops", "the playhead loops back", "the tempo changes" };
        check (cancelled && p->grabState.load() == ACP::grabIdle && ! p->getSnapshot()->hasAudio() && out2.getMagnitude (0, (int) bar) == 0.0f,
               juce::String (names[what]) + " during RECORD: cancelled cleanly, nothing loaded, nothing heard");
    }
    {
        auto p = scProc (rate);
        setParam (*p, "bars", 1); setParam (*p, "space", 0);
        loadVocal (*p, 1, 5);
        const auto before = p->getSnapshot()->source;
        Host h (*p, bpm, 0.0, 512);
        p->armGrab();
        h.run (vocal, 2 * bar);
        p->serviceGrab();
        auto g = p->getSnapshot();
        juce::MemoryBlock st; p->getStateInformation (st);
        auto q = scProc (rate);
        q->setStateInformation (st.getData(), (int) st.getSize());
        q->regenerateIfNeeded();
        auto r = q->getSnapshot();
        bool same = r->hasAudio() && r->source->buf.getNumSamples() == g->source->buf.getNumSamples() && r->pattern == g->pattern && r->name == g->name;
        for (int c = 0; same && c < g->source->buf.getNumChannels(); ++c)
            same = std::memcmp (r->source->buf.getReadPointer (c), g->source->buf.getReadPointer (c), sizeof (float) * (size_t) g->source->buf.getNumSamples()) == 0;
        check (same && g->name == "GRAB 2 BARS", "recorded audio saves with the session (bit-exact) and comes back with its chops");
        p->undo();
        check (p->getSnapshot()->source == before, "UNDO after RECORD brings back what was loaded before");
        juce::AudioBuffer<float> ra; q->render (ra, rate, bpm);
        auto rt = runRealtime (*q, bpm, (juce::int64) (2 * ra.getNumSamples()), 512);
        float d = 0.0f;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < ra.getNumSamples(); ++i) d = juce::jmax (d, std::abs (ra.getSample (c, i) - rt.getSample (c, ra.getNumSamples() + i)));
        check (d < 1e-6f && ra.getMagnitude (0, ra.getNumSamples()) > 0.01f, "SAVE WAV / DRAG OUT of a recording = what plays (max diff " + juce::String (d, 9) + ")");
    }
    {
        auto p = makeProc (hz::LicenceInfo::none);
        auto layout = p->getBusesLayout(); layout.inputBuses.getReference (0) = juce::AudioChannelSet::stereo(); p->setBusesLayout (layout); p->prepareToPlay (SR, 512);
        Host h (*p, 124.0, 0.0, 512);
        juce::AudioBuffer<float> out (2, (int) SR);
        h.run (vocal, (juce::int64) SR, &out);
        check (out.getMagnitude (0, out.getNumSamples()) == 0.0f && ! p->armGrab(), "locked: silent (the side chain isn't heard either), RECORD refused");
    }
}

// ── 11. 1.3: CHOP SIZE (words + phrases) ─────────────────────────────────────
static void sizeTests()
{
    std::printf ("\n== 1.3 CHOP SIZE: syllable / word / phrase ==\n");
    for (int v = 0; v < 3; ++v)
    {
        auto p = makeProc();
        loadVocal (*p, v, 9);
        auto s = p->getSnapshot();
        double med[3] = {}; int cnt[3] = {};
        bool sane = true;
        for (int z = 0; z < ac::numSizes; ++z)
        {
            const auto sl = ac::sliceAudioSized (s->source->buf, s->source->rate, s->loopBpm, z);
            std::vector<double> len;
            for (size_t i = 0; i < sl.size(); ++i)
            {
                len.push_back (sl[i].length() / s->source->rate);
                if (i > 0 && sl[i].start < sl[i - 1].end) sane = false;
                if (sl[i].length() < (int) (ac::minSliceSeconds * s->source->rate)) sane = false;
            }
            std::sort (len.begin(), len.end());
            med[z] = len.empty() ? 0.0 : len[len.size() / 2]; cnt[z] = (int) sl.size();
        }
        check (sane && med[1] > med[0] * 1.4 && med[2] > med[1] * 1.3 && cnt[0] > cnt[1] && cnt[1] >= cnt[2],
               juce::String (vocalNames[v]) + ": SYL " + juce::String (cnt[0]) + " slices (median " + juce::String (med[0] * 1000.0, 0) + " ms) -> WORD "
                   + juce::String (cnt[1]) + " (" + juce::String (med[1] * 1000.0, 0) + " ms) -> PHRASE " + juce::String (cnt[2]) + " (" + juce::String (med[2] * 1000.0, 0) + " ms)");
    }
    // Word patterns: valid, longer steps, words repeated, rolls only as the end accent.
    auto p = makeProc();
    loadVocal (*p, 0, 3);
    auto s = p->getSnapshot();
    const auto words = ac::sliceAudioSized (s->source->buf, s->source->rate, s->loopBpm, ac::sizeWord);
    bool sane = true; int withRepeat = 0, total = 0; double meanLen = 0.0; int nLen = 0, rollsMid = 0;
    for (int style = 0; style < ac::numStyles; ++style)
        for (int bars : { 1, 2, 4 })
            for (uint32_t seed : { 1u, 7u, 99u })
            {
                const auto a = ac::generatePattern (words, s->source->rate, style, bars, seed, ac::sizeWord);
                const auto b = ac::generatePattern (words, s->source->rate, style, bars, seed, ac::sizeWord);
                if (! (a == b) || ! (ac::Pattern::fromString (a.toString()) == a) || ! a.words || a.events.empty()) sane = false;
                bool rep = false;
                for (size_t i = 0; i < a.events.size(); ++i)
                {
                    const auto& e = a.events[i];
                    if (e.tick < 0 || e.tick + e.len > a.lengthTicks() || e.slice < 0 || e.slice >= (int) words.size()) sane = false;
                    if (i > 0 && e.tick <= a.events[i - 1].tick) sane = false;
                    if (e.rep > 0) rep = true;
                    if (e.len >= ac::ticksPerStep) { meanLen += e.len; ++nLen; }
                    if (e.len < 8 && (e.tick % ac::ticksPerBar) < 14 * ac::ticksPerStep && style != ac::stutterHouse && style != ac::jerseyClub) ++rollsMid;
                }
                if (rep) ++withRepeat;
                ++total;
            }
    check (sane, "WORD patterns: every style x 1/2/4 bars valid, deterministic, saved + restored exactly");
    check (withRepeat >= total * 3 / 4, "WORD patterns repeat a word (" + juce::String (withRepeat) + " of " + juce::String (total) + ")");
    check (meanLen / juce::jmax (1, nLen) >= 2.0 * ac::ticksPerStep, "WORD chops are long: average " + juce::String (meanLen / juce::jmax (1, nLen) / ac::ticksPerStep, 1) + " sixteenths");
    check (rollsMid == 0, "WORD patterns: rolls only at the end of a phrase (" + juce::String (rollsMid) + " short hits elsewhere)");
    // SIZE change re-slices (UNDO back); old sessions (no SIZE saved) come back as SYLLABLE + FADE 0.
    {
        auto q = makeProc();
        loadVocal (*q, 0, 3);
        const int nSyl = (int) q->getSnapshot()->slices.size();
        q->pushUndoNow();
        setParam (*q, "size", ac::sizeWord); q->regenerateIfNeeded();
        const int nWord = (int) q->getSnapshot()->slices.size();
        q->undo();
        check (nWord < nSyl && (int) q->getSnapshot()->slices.size() == nSyl && (int) q->apvts.getRawParameterValue ("size")->load() == ac::sizeSyllable,
               "SIZE change re-slices (" + juce::String (nSyl) + " -> " + juce::String (nWord) + "), UNDO goes back");
        q->redo();
        check ((int) q->getSnapshot()->slices.size() == nWord && (int) q->apvts.getRawParameterValue ("size")->load() == ac::sizeWord, "REDO goes forward again");
        // Knobs undo too (FADE), and a new change clears REDO.
        q->pushUndoNow(); setParam (*q, "fade", 90.0f);
        q->undo();
        const bool fadeBack = std::abs (q->apvts.getRawParameterValue ("fade")->load() - 0.0f) < 0.01f;
        q->chop();
        check (fadeBack && q->canUndo() && ! q->canRedo(), "a knob move (FADE) undoes; a new change clears REDO");
        int n = 0; for (int i = 0; i < 120; ++i) q->chop();
        while (q->undo()) ++n;
        check (n >= 50, "UNDO keeps " + juce::String (n) + " steps (50+ needed)");
    }
}

// ── 12. 1.3: FADE (softer chop edges) ────────────────────────────────────────
// Abrupt ends: the level falls from at least half of the loudest to under 1/8 of where it was within 3 ms
// (3 ms RMS windows, 0.5 ms apart, on an 880 Hz tone so every window holds whole cycles). 1.0's edges were 3-4 ms.
static int abruptEnds (const juce::AudioBuffer<float>& b, double rate)
{
    const int w = (int) (0.003 * rate), hop = (int) (0.0005 * rate), ahead = 6;
    std::vector<float> env;
    for (int a = 0; a + w < b.getNumSamples(); a += hop) env.push_back (0.5f * (b.getRMSLevel (0, a, w) + b.getRMSLevel (1, a, w)));
    const float mx = env.empty() ? 0.0f : *std::max_element (env.begin(), env.end());
    int n = 0; size_t last = 0;
    for (size_t i = 0; i + ahead < env.size(); ++i)
        if (env[i] > 0.5f * mx && env[i + ahead] < env[i] * 0.125f && (last == 0 || i > last + 20)) { ++n; last = i; }
    return n;
}

static void fadeTests()
{
    std::printf ("\n== 1.3 FADE: abrupt chop ends (on a smooth sine), FADE 0 (1.0 edges) vs default 60 ==\n");
    int before = 0, after = 0; bool everyBetter = true;
    juce::String table;
    for (int style = 0; style < ac::numStyles; ++style)
    {
        int r[2] = {};
        for (int k = 0; k < 2; ++k)
        {
            auto p = makeProc (hz::LicenceInfo::pro, 48000.0);
            setParam (*p, "style", (float) style); setParam (*p, "bars", 2); setParam (*p, "space", 0); setParam (*p, "fade", k == 0 ? 0.0f : 60.0f);
            setParam (*p, "size", (float) ac::styleSize (style));
            // A smooth sine "vocal": it never drops fast by itself, so every abrupt end found is a chop edge.
            juce::AudioBuffer<float> sine (1, (int) (44100.0 * 8.0));
            for (int i = 0; i < sine.getNumSamples(); ++i)
            {
                const double t = i / 44100.0;
                sine.setSample (0, i, (float) (0.8 * (0.35 + 0.65 * (0.5 + 0.5 * std::sin (juce::MathConstants<double>::twoPi * 2.0 * t))) * std::sin (juce::MathConstants<double>::twoPi * 880.0 * t)));
            }
            p->loadAudio (sine, 44100.0, "sine 120bpm.wav", {}, 4242);
            p->ensureStretched (124.0);
            juce::AudioBuffer<float> out;
            p->render (out, 48000.0, 124.0);
            r[k] = abruptEnds (out, 48000.0);
        }
        before += r[0]; after += r[1];
        if (r[1] > r[0]) everyBetter = false;
        table << "    " << juce::String (ac::styleName (style)).paddedRight (' ', 14) << " abrupt ends: " << juce::String (r[0]).paddedLeft (' ', 3) << " -> " << juce::String (r[1]).paddedLeft (' ', 3) << "\n";
    }
    std::printf ("%s", table.toRawUTF8());
    check (everyBetter && after * 4 <= before, "FADE 60: abrupt chop ends down from " + juce::String (before) + " to " + juce::String (after) + " over all 16 styles (none worse)");
    // FADE 0 is the 1.0 / 1.1 sound: same render as before FADE existed (the legacy check covers the original five).
}

// ── 13. Real-time safety + a Logic-like host ─────────────────────────────────
struct LogicHost
{
    ACP& p; PH ph; juce::Random rnd; double rate; juce::int64 pos = 0;
    double loopFrom = -1.0, loopTo = -1.0, bpmFrom = 120.0, bpmTo = 120.0, bpmOver = 0.0;
    bool notes = false; int blockCount = 0;
    std::vector<float> l, r;
    LogicHost (ACP& proc, int seed) : p (proc), rnd (seed), rate (proc.getSampleRate()) { p.setPlayHead (&ph); l.resize (4096); r.resize (4096); }
    ~LogicHost() { p.setPlayHead (nullptr); }
    int nextBlock() { const int k = rnd.nextInt (10); return k < 2 ? 1 + rnd.nextInt (31) : (k < 8 ? 32 << rnd.nextInt (5) : 1 + rnd.nextInt (2048)); }
    void run (const juce::AudioBuffer<float>& in, juce::int64 n, juce::AudioBuffer<float>* out, bool track, const std::function<void()>& between = nullptr)
    {
        for (juce::int64 done = 0; done < n;)
        {
            const int m = (int) juce::jmin ((juce::int64) nextBlock(), n - done);
            for (int i = 0; i < m; ++i)
            {
                l[(size_t) i] = in.getSample (0, (int) ((pos + i) % in.getNumSamples()));
                r[(size_t) i] = in.getSample (juce::jmin (1, in.getNumChannels() - 1), (int) ((pos + i) % in.getNumSamples()));
            }
            float* ch[2] = { l.data(), r.data() };
            juce::AudioBuffer<float> blk (ch, 2, m);
            juce::MidiBuffer mb;
            if (notes && (++blockCount % 23) == 0)   // KEYS: a note on / off now and then (made before tracking starts)
                mb.addEvent ((blockCount / 23) % 2 ? juce::MidiMessage::noteOn (1, 60 + (blockCount / 46) % 4, (juce::uint8) 100)
                                                   : juce::MidiMessage::noteOff (1, 60 + (blockCount / 46) % 4), juce::jmax (0, m / 2));
            if (bpmOver > 0.0) ph.bpm = bpmFrom + (bpmTo - bpmFrom) * juce::jlimit (0.0, 1.0, (double) pos / (bpmOver * rate));
            gTrack = track;
            p.processBlock (blk, mb);
            gTrack = false;
            if (out != nullptr) { out->copyFrom (0, (int) done, l.data(), m); out->copyFrom (1, (int) done, r.data(), m); }
            pos += m; done += m;
            if (ph.playing) ph.ppq += m * ph.bpm / (60.0 * rate);
            if (loopTo > 0.0 && ph.ppq >= loopTo) ph.ppq = loopFrom + (ph.ppq - loopTo);
            if (between) between();
        }
    }
};

static int countClicks (const juce::AudioBuffer<float>& b, double limit)
{
    int clicks = 0; juce::int64 last = -1000;
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 2; i < b.getNumSamples(); ++i)
            if (std::abs (b.getSample (c, i) - 2.0f * b.getSample (c, i - 1) + b.getSample (c, i - 2)) > limit && i - last > 200) { ++clicks; last = i; }
    return clicks;
}

static void realtimeTests()
{
    std::printf ("\n== Real-time safety + a Logic-like host ==\n");
    {
        auto p = scProc (48000.0, 512);
        setParam (*p, "size", ac::sizeWord); setParam (*p, "fade", 60);
        setParam (*p, "fills", 1); setParam (*p, "random", 50); setParam (*p, "keys", (float) ac::keysPlus); setParam (*p, "chipmunk", 0); setParam (*p, "pitch", 3.0f);
        loadVocal (*p, 0, 5);
        p->ensureVariants();
        const auto vocal = readVocal (1, 48000.0);
        LogicHost h (*p, 11);
        h.loopFrom = 4.0; h.loopTo = 12.0; h.bpmFrom = 118.0; h.bpmTo = 131.0; h.bpmOver = 10.0;
        h.notes = true;
        gAllocs = 0;
        int step = 0;
        juce::MidiBuffer notes; notes.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 0);
        h.run (vocal, (juce::int64) (48000.0 * 20), nullptr, true, [&]
        {
            ++step;   // message-thread work between blocks (not tracked)
            if (step % 97 == 0) p->chop();
            if (step % 211 == 0) { setParam (*p, "style", (float) ((step / 211) % ac::numStyles)); p->regenerateIfNeeded(); }
            if (step % 331 == 0) { setParam (*p, "size", (float) ((step / 331) % ac::numSizes)); p->regenerateIfNeeded(); }
            if (step % 151 == 0) p->editChop (0, [step] (ac::Event& e) { e.roll = step % ac::numRolls; e.semis = step % 5; });
            if (step % 173 == 0) p->audition (1);
            if (step % 400 == 0) p->armGrab();
            if (step % 37 == 0) { p->serviceGrab(); p->collectGarbage(); p->ensureVariants(); }
            if (step % 300 == 0) setParam (*p, "moveShape", (float) (step / 300 % ac::numMoveShapes));
        });
        check (gAllocs.load() == 0, "no heap allocation in processBlock in 20 s of a busy session (" + juce::String ((int) gAllocs.load())
                                       + " allocations; random blocks 1-2048, cycle jumps, tempo automation, RECORD, CHOP / style / size / edits, FILLS, RANDOM, FORMANT, KEYS notes)");
    }
    {
        double worstP999 = 0.0; juce::String worstAt, table;
        for (double rate : { 44100.0, 48000.0, 96000.0 })
            for (int bs : { 32, 64, 128, 256, 1024, 0 })
            {
                auto p = makeProc (hz::LicenceInfo::pro, rate, bs > 0 ? bs : 512);
                setParam (*p, "style", ac::stutterHouse); setParam (*p, "move", 100); setParam (*p, "space", 40); setParam (*p, "fade", 60);
                loadVocal (*p, 0, 5);
                p->ensureStretched (124.0);
                PH ph; ph.bpm = 124.0; p->setPlayHead (&ph);
                juce::Random rnd (5);
                std::vector<double> loads;
                juce::AudioBuffer<float> blk (2, 2048);
                juce::int64 pos = 0;
                while (pos < (juce::int64) (rate * 6))
                {
                    const int m = bs > 0 ? bs : 1 + rnd.nextInt (1024);
                    juce::AudioBuffer<float> b (blk.getArrayOfWritePointers(), 2, m);
                    juce::MidiBuffer mb;
                    const auto t0 = std::chrono::high_resolution_clock::now();
                    p->processBlock (b, mb);
                    const auto t1 = std::chrono::high_resolution_clock::now();
                    if (m >= 32) loads.push_back (std::chrono::duration<double> (t1 - t0).count() / (m / rate));   // (1-31 sample blocks: overhead, not load)
                    pos += m; ph.ppq += m * ph.bpm / (60.0 * rate);
                }
                p->setPlayHead (nullptr);
                std::sort (loads.begin(), loads.end());
                const double p999 = loads[(size_t) (loads.size() * 0.999)], mx = loads.back();
                if (p999 > worstP999) { worstP999 = p999; worstAt = juce::String (rate / 1000.0, 1) + " kHz / " + (bs > 0 ? juce::String (bs) : juce::String ("variable")); }
                table << "    " << juce::String (rate / 1000.0, 1) << " kHz  " << (bs > 0 ? juce::String (bs).paddedLeft (' ', 4) : juce::String (" var"))
                      << "   99.9 %: " << juce::String (p999 * 100.0, 2) << " %   max: " << juce::String (mx * 100.0, 2) << " % of the block\n";
            }
        std::printf ("%s", table.toRawUTF8());
        check (worstP999 < 0.25, "processBlock uses under 25 % of each block's time (99.9th percentile; worst " + juce::String (worstP999 * 100.0, 2) + " %, " + worstAt + ")");
    }
    {
        const double rate = 48000.0;
        juce::AudioBuffer<float> sine (1, (int) (rate * 8.0));
        for (int i = 0; i < sine.getNumSamples(); ++i)
        {
            const double t = i / rate;
            sine.setSample (0, i, (float) (0.8 * (0.35 + 0.65 * (0.5 + 0.5 * std::sin (juce::MathConstants<double>::twoPi * 2.0 * t))) * std::sin (juce::MathConstants<double>::twoPi * 220.0 * t)));
        }
        int total = 0; juce::String where;
        for (float fade : { 0.0f, 60.0f })
            for (int style = 0; style < ac::numStyles; ++style)
            {
                auto p = makeProc (hz::LicenceInfo::pro, rate, 512);
                setParam (*p, "style", (float) style); setParam (*p, "space", 0); setParam (*p, "gate", 80); setParam (*p, "fade", fade);
                setParam (*p, "move", ac::styleMove (style));
                p->loadAudio (sine, rate, "sine 120bpm.wav", {}, 99);
                auto s = p->getSnapshot();
                int maxSemis = 0;
                for (auto& e : s->pattern.events) maxSemis = juce::jmax (maxSemis, e.semis);
                juce::AudioBuffer<float> silentIn (2, 4096); silentIn.clear();
                LogicHost h (*p, 100 + style);
                h.loopFrom = 6.5; h.loopTo = 14.25; h.bpmFrom = 122.0; h.bpmTo = 126.0; h.bpmOver = 12.0;
                juce::AudioBuffer<float> out (2, (int) (rate * 16));
                h.run (silentIn, out.getNumSamples(), &out, false);
                const double natural = 0.8 * s->norm * std::pow (juce::MathConstants<double>::twoPi * 220.0 * std::pow (2.0, juce::jmax (0, maxSemis) / 12.0) / rate, 2.0);
                const int c = countClicks (out, natural * 1.6 + 0.004);
                total += c;
                if (c > 0) where << " " << ac::styleName (style) << " (FADE " << (int) fade << ") x" << c;
            }
        check (total == 0, "Logic-like session (random blocks 1-2048, cycle jumps, tempo automation): no clicks in any style at FADE 0 or 60 (" + juce::String (total) + where + ")");
    }
}

// 1.4 demo renders: PITCH with / without CHIPMUNK, FORMANT, FILLS, RANDOM.
static void v14Demos (const juce::File& dir)
{
    struct D { const char* name; int style; std::function<void (ACP&)> set; int bars; };
    const D ds[] = {
        { "1 pitch +5, chipmunk on (garage)", ac::ukGarage, [] (ACP& p) { setParam (p, "pitch", 5.0f); setParam (p, "chipmunk", 1); }, 4 },
        { "2 pitch +5, chipmunk off (same voice)", ac::ukGarage, [] (ACP& p) { setParam (p, "pitch", 5.0f); setParam (p, "chipmunk", 0); }, 4 },
        { "3 pitch -5, chipmunk off, formant -3 (deeper)", ac::deepHouse, [] (ACP& p) { setParam (p, "pitch", -5.0f); setParam (p, "chipmunk", 0); setParam (p, "formant", -3.0f); }, 4 },
        { "4 fills AUTO every 4 bars (8 bars)", ac::stutterHouse, [] (ACP& p) { setParam (p, "fills", 1); }, 8 },
        { "5 fills TAPE STOP, 1 bar every 4", ac::techHouse, [] (ACP& p) { setParam (p, "fills", 1); setParam (p, "fillType", (float) ac::fillTape); setParam (p, "fillLen", 1); }, 8 },
        { "6 random 40 (8 bars)", ac::stutterHouse, [] (ACP& p) { setParam (p, "random", 40); }, 8 },
    };
    for (auto& d : ds)
    {
        auto p = demoProc (d.style, 0, 2026);
        d.set (*p);
        p->ensureVariants();
        const auto& si = ac::styleInfo (d.style);
        // play it like the song does (fills / random are by bar), d.bars bars
        const double rate = 44100.0, bpm = si.bpm;
        p->ensureStretched (bpm);
        p->ensureVariants();
        PH ph; ph.bpm = bpm; p->setPlayHead (&ph);
        const auto n = (juce::int64) std::llround (d.bars * 4.0 * 60.0 / bpm * rate);
        juce::AudioBuffer<float> out (2, (int) n), blk (2, 512);
        for (juce::int64 pos = 0; pos < n; pos += 512)
        {
            const int m = (int) juce::jmin ((juce::int64) 512, n - pos);
            juce::AudioBuffer<float> b (blk.getArrayOfWritePointers(), 2, m); b.clear();
            juce::MidiBuffer mb; ph.ppq = (double) pos * bpm / (60.0 * rate);
            p->processBlock (b, mb);
            for (int c = 0; c < 2; ++c) out.copyFrom (c, (int) pos, b, c, 0, m);
        }
        p->setPlayHead (nullptr);
        writeWav (dir.getChildFile (juce::String (d.name) + " - " + juce::String (si.name).toLowerCase().replace (" ", "-") + ".wav"), out, rate);
    }
}

// Renders for TO CHECK: SYLLABLE vs WORD vs PHRASE.
static void sizeDemos (const juce::File& dir)
{
    for (int style : { (int) ac::stutterHouse, (int) ac::ukGarage, (int) ac::deepHouse, (int) ac::techHouse })
        for (int v : { 0, 1 })
            for (int z = 0; z < ac::numSizes; ++z)
            {
                auto p = demoProc (style, v, 2026 + (uint32_t) style);
                setParam (*p, "size", (float) z); p->regenerateIfNeeded();
                const auto& si = ac::styleInfo (style);
                const char* zn[] = { "1 syllable", "2 word", "3 phrase" };
                demoRender (*p, dir.getChildFile (juce::String (si.name).toLowerCase().replace (" ", "-") + " - " + vocalNames[v] + " - " + zn[z] + ".wav"), si.bpm);
            }
}

// ── 14. 1.3.1: staying in time (edits while playing, duplicated tracks, tempo changes, 64 bars) ──
// Plays a processor from a host position, block by block, logging per-block transport for grid checks.
struct SyncHost
{
    ACP& p; PH ph; double rate; int bs; juce::Random rnd;
    bool randomBlocks = false;
    struct Blk { juce::int64 start; double ppq, bpm; };
    std::vector<Blk> blocks;
    juce::int64 pos = 0;
    SyncHost (ACP& proc, double bpm, double startPpq, int blockSize, int seed = 1) : p (proc), rate (proc.getSampleRate()), bs (blockSize), rnd (seed)
    { ph.bpm = bpm; ph.ppq = startPpq; p.setPlayHead (&ph); }
    ~SyncHost() { p.setPlayHead (nullptr); }
    // Runs n samples; `out` gets them from `outAt`. `between` runs after each block (message-thread work).
    void run (juce::int64 n, juce::AudioBuffer<float>* out = nullptr, juce::int64 outAt = 0, const std::function<void()>& between = nullptr)
    {
        juce::AudioBuffer<float> b (2, 4096);
        for (juce::int64 done = 0; done < n;)
        {
            const int m = (int) juce::jmin ((juce::int64) (randomBlocks ? 1 + rnd.nextInt (1024) : bs), n - done);
            juce::AudioBuffer<float> blk (b.getArrayOfWritePointers(), 2, m);
            blk.clear();
            juce::MidiBuffer mb;
            blocks.push_back ({ pos, ph.ppq, ph.bpm });
            p.processBlock (blk, mb);
            if (out != nullptr) for (int c = 0; c < 2; ++c) out->copyFrom (c, (int) (outAt + done), blk, c, 0, m);
            pos += m; done += m;
            ph.ppq += m * ph.bpm / (60.0 * rate);
            if (between) between();
        }
    }
    // Where a pattern event at absolute beat e should start, in the host block that played sample `at`
    // (the first sample whose position reaches e). -1 if e isn't inside that block at all.
    juce::int64 expected (double e, juce::int64 at) const
    {
        size_t i = 0;
        while (i + 1 < blocks.size() && blocks[i + 1].start <= at) ++i;
        const double bps = blocks[i].bpm / (60.0 * rate);
        const juce::int64 end = i + 1 < blocks.size() ? blocks[i + 1].start : pos;
        const auto want = blocks[i].start + (juce::int64) std::ceil ((e - blocks[i].ppq) / bps - 1e-6);
        return want >= blocks[i].start && want < end ? want : -1;
    }
};

static float maxDiff (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int from, int to)
{
    float d = 0.0f;
    for (int c = 0; c < 2; ++c) for (int i = from; i < to; ++i) d = juce::jmax (d, std::abs (a.getSample (c, i) - b.getSample (c, i)));
    return d;
}

static void syncTests()
{
    std::printf ("\n== 1.3.1 Staying in time ==\n");
    const double rate = 48000.0, bpm = 124.0;
    const auto barLen = (juce::int64) std::llround (4.0 * 60.0 / bpm * rate);
    auto makeSync = [&] (int sync, float fade)
    {
        auto p = makeProc (hz::LicenceInfo::pro, rate, 512);
        setParam (*p, "style", ac::stutterHouse); setParam (*p, "space", 0); setParam (*p, "sync", (float) sync); setParam (*p, "fade", fade);
        setParam (*p, "size", ac::sizeWord); setParam (*p, "move", 70);
        loadVocal (*p, 0, 77);   // the file says 128 BPM: it has to be stretched to 124
        p->regenerateIfNeeded();
        return p;
    };
    // 1. An edit while playing: the new pattern carries on from where the song is, exactly like an instance
    //    that had it all along (null test after the old chops have rung out).
    {
        juce::Random rnd (7);
        int ok = 0, cases = 0; float worst = 0.0f; juce::String bad;
        const char* names[] = { "CHOP", "style", "CHOP SIZE", "FADE", "chop edit", "slice line", "UNDO", "REDO", "bars", "sync mode", "loop tempo",
                                "SLICES", "RHYTHM", "lock", "MY RHYTHM", "style (panel)" };
        const int only = std::getenv ("AC_KIND") ? juce::String (std::getenv ("AC_KIND")).getIntValue() : -1;
        for (int kind = 0; kind < 16; ++kind)
            for (int rep = 0; rep < 2; ++rep)
                if (only < 0 || kind == only)
            {
                auto a = makeSync (ac::syncStretch, 60);
                a->ensureStretched (bpm);
                const juce::int64 editAt = barLen + rnd.nextInt ((int) (3 * barLen));
                const juce::int64 total = editAt + 4 * barLen;
                juce::AudioBuffer<float> outA (2, (int) total);
                SyncHost h (*a, bpm, 0.0, 333);
                h.run (editAt, &outA, 0);
                switch (kind)
                {
                    case 0: a->chopWithSeed (1000u + (uint32_t) rep); break;
                    case 1: a->pushUndoNow(); setParam (*a, "style", ac::ukGarage); break;
                    case 2: a->pushUndoNow(); setParam (*a, "size", ac::sizeSyllable); break;
                    case 3: a->pushUndoNow(); setParam (*a, "fade", 0); break;
                    case 4: a->editChop (2, [] (ac::Event& e) { e.semis = 5; e.roll = ac::roll16; }); break;
                    case 5: a->moveMarker (1, a->getSnapshot()->slices[1].start + 900); break;
                    case 6: a->chopWithSeed (2000u + (uint32_t) rep); a->undo(); break;
                    case 7: a->chopWithSeed (3000u + (uint32_t) rep); a->undo(); a->redo(); break;
                    case 8: a->pushUndoNow(); setParam (*a, "bars", 2); break;
                    case 9: setParam (*a, "sync", ac::syncVari); break;
                    case 10: a->setLoopBpm (126.0); break;
                    case 11: a->swapSlices (500u + (uint32_t) rep); break;
                    case 12: a->newRhythm (600u + (uint32_t) rep); break;
                    case 13: a->editChop (1, [] (ac::Event& e) { e.locked = true; }); a->chopWithSeed (700u + (uint32_t) rep); break;
                    case 14: { auto j = a->rhythmToJson ("x"); a->chopWithSeed (800u); juce::String er; a->applyRhythm (j, er); break; }
                    case 15: a->pushUndoNow(); a->pickStyle (ac::techHouse); setParam (*a, "space", 0); break;   // (no echo tails in a null test)
                }
                a->regenerateIfNeeded();
                if (kind == 10) a->ensureStretched (bpm);   // (the worker does this in a few ms)
                h.run (total - editAt, &outA, editAt);
                // Reference: a fresh instance with the edited state, playing from the start.
                juce::MemoryBlock st; a->getStateInformation (st);
                auto r = makeProc (hz::LicenceInfo::pro, rate, 512);
                r->setStateInformation (st.getData(), (int) st.getSize());
                r->regenerateIfNeeded();
                r->ensureStretched (bpm);
                juce::AudioBuffer<float> outR (2, (int) total);
                SyncHost hr (*r, bpm, 0.0, 512);
                hr.run (total, &outR, 0);
                // 100 ms after the edit (the old chop's fade is over) they must null: nothing restarted, nothing offset.
                // (FADE, sync mode and loop tempo are dials: they apply from the next chop, so compare a bar later.)
                // (FADE, sync mode, loop tempo and a style's SWING are dials: they apply from the next chop, so compare a bar later.)
                const int from = (int) (editAt + (kind == 3 || kind == 9 || kind == 10 || kind == 15 ? barLen : (juce::int64) (0.1 * rate)));
                const float d = maxDiff (outA, outR, from, (int) total);
                ++cases; worst = juce::jmax (worst, d);
                if (d < 1.0e-5f) ++ok;
                else
                {
                    int firstBadAt = from;
                    for (int i = from; i < (int) total; ++i) if (std::abs (outA.getSample (0, i) - outR.getSample (0, i)) > 1.0e-5f) { firstBadAt = i; break; }
                    bad << names[kind] << " (+" << juce::String ((firstBadAt - editAt) / rate * 1000.0, 0) << " ms) ";
                }
            }
        check (ok == cases, "an edit while playing (CHOP, style, size, FADE, chop / slice edits, UNDO, REDO, bars, sync, loop tempo, SLICES, RHYTHM, locks, MY RHYTHMS) carries on in time: nulls against a fresh instance ("
                                + juce::String (ok) + " of " + juce::String (cases) + ", worst " + juce::String (worst, 7) + (bad.isNotEmpty() ? ", not: " + bad : juce::String()) + ")");
    }
    // 2. Duplicated track / reopened session while playing: same state, started mid-song -> nulls with the original.
    for (int sync : { (int) ac::syncStretch, (int) ac::syncVari, (int) ac::syncOff })
    {
        auto a = makeSync (sync, 60);
        a->ensureStretched (bpm);
        const juce::int64 dupAt = 2 * barLen + 12345, total = dupAt + 6 * barLen;
        juce::AudioBuffer<float> outA (2, (int) total), outB (2, (int) total);
        outB.clear();
        SyncHost ha (*a, bpm, 0.0, 512);
        ha.run (dupAt, &outA, 0);
        juce::MemoryBlock st; a->getStateInformation (st);
        auto b = makeProc (hz::LicenceInfo::pro, rate, 512);
        b->setStateInformation (st.getData(), (int) st.getSize());
        b->regenerateIfNeeded();
        SyncHost hb (*b, bpm, ha.ph.ppq, 512);
        std::vector<ac::ChopEngine::Trigger> log;
        b->engineForTest().log = &log;
        // The duplicate's stretch arrives a bar later (the background worker); until then it must still be in time.
        hb.run (barLen, &outB, dupAt);
        b->ensureStretched (bpm);
        hb.run (total - dupAt - barLen, &outB, dupAt + barLen);
        b->engineForTest().log = nullptr;
        ha.run (total - dupAt, &outA, dupAt);
        int offGrid = 0;
        for (auto& t : log)
        {
            const auto want = hb.expected (t.ppq, t.sample);
            if (t.sample != want) ++offGrid;
        }
        const float d = maxDiff (outA, outB, (int) (dupAt + 2 * barLen + barLen / 4), (int) total);
        check (offGrid == 0 && ! log.empty() && d < 1.0e-5f,
               juce::String ("duplicated track mid-song (") + ac::syncName (sync) + "): every chop on the grid from the first one ("
                   + juce::String ((int) log.size()) + " chops, " + juce::String (offGrid) + " off), then nulls with the original (max diff " + juce::String (d, 7) + ")");
    }
    // 2a. Duplicate whose stretch is ready at once: nulls 100 ms after it starts, even mid-chop.
    {
        auto a = makeSync (ac::syncStretch, 60);
        a->ensureStretched (bpm);
        const juce::int64 dupAt = 2 * barLen + 7777, total = dupAt + 3 * barLen;
        juce::AudioBuffer<float> outA (2, (int) total), outB (2, (int) total);
        outB.clear();
        SyncHost ha (*a, bpm, 0.0, 512);
        ha.run (dupAt, &outA, 0);
        juce::MemoryBlock st; a->getStateInformation (st);
        auto b = makeProc (hz::LicenceInfo::pro, rate, 512);
        b->setStateInformation (st.getData(), (int) st.getSize());
        b->regenerateIfNeeded(); b->ensureStretched (bpm);
        SyncHost hb (*b, bpm, ha.ph.ppq, 512);
        hb.run (total - dupAt, &outB, dupAt);
        ha.run (total - dupAt, &outA, dupAt);
        const float d = maxDiff (outA, outB, (int) (dupAt + 0.1 * rate), (int) total);
        check (d < 1.0e-5f, "duplicate started mid-chop: picks the chop up part-way, nulls with the original 100 ms in (max diff " + juce::String (d, 7) + ")");
    }
    // 2b. Before the duplicate's stretch is ready it plays at the right tempo (vari-speed), not at the file's own tempo.
    {
        auto a = makeSync (ac::syncStretch, 60);
        auto s = a->getSnapshot();
        check (s->stretched == nullptr && std::abs (s->loopBpm - 128.0) < 1e-9, "(setup: a 128 BPM loop, not stretched yet)");
        auto v = makeSync (ac::syncVari, 60);
        juce::AudioBuffer<float> oa (2, (int) (2 * barLen)), ov (2, (int) (2 * barLen));
        SyncHost h1 (*a, bpm, 0.0, 512), h2 (*v, bpm, 0.0, 512);
        h1.run (2 * barLen, &oa, 0); h2.run (2 * barLen, &ov, 0);
        check (maxDiff (oa, ov, 0, (int) (2 * barLen)) < 1.0e-6f, "STRETCH while the stretch is still being made = vari-speed at the song's tempo (identical)");
    }
    // 3. Tempo automation + cycle jumps: every chop on the grid, 64 bars.
    for (int mode = 0; mode < 3; ++mode)
    {
        auto p = makeSync (ac::syncStretch, 60);
        setParam (*p, "bars", 2); p->regenerateIfNeeded();
        p->ensureStretched (bpm);
        SyncHost h (*p, bpm, 0.0, 333, 9);
        h.randomBlocks = mode == 2;
        std::vector<ac::ChopEngine::Trigger> log;
        p->engineForTest().log = &log;
        const juce::int64 n = 64 * barLen;
        int jumps = 0;
        h.run (n, nullptr, 0, [&]
        {
            if (mode == 1) h.ph.bpm = 124.0 + 8.0 * std::sin ((double) h.pos / rate * 0.4);   // tempo automation
            if (mode == 2 && h.ph.ppq >= 16.0 * (jumps + 1) + 3.7 && jumps < 20) { h.ph.ppq -= 8.5; ++jumps; }   // cycle jumps
        });
        p->engineForTest().log = nullptr;
        int off = 0; juce::int64 lastSample = 0;
        for (auto& t : log) { if (t.sample != h.expected (t.ppq, t.sample)) ++off; lastSample = juce::jmax (lastSample, t.sample); }
        const char* names[] = { "64 bars, steady tempo", "64 bars of tempo automation (116-132 BPM)", "random block sizes + 20 cycle jumps" };
        check (off == 0 && (int) log.size() > 200, juce::String (names[mode]) + ": every chop on the grid to the sample, the last one too ("
                                                       + juce::String ((int) log.size()) + " chops, " + juce::String (off) + " off)");
    }
    // 4. The stretched loop is exactly the loop's length at the song's tempo (no drift to build up).
    {
        auto p = makeSync (ac::syncStretch, 60);
        bool exact = true;
        for (double b : { 90.0, 117.3, 124.0, 140.0, 174.0 })
        {
            p->ensureStretched (b);
            auto s = p->getSnapshot();
            const auto want = std::lround (s->source->buf.getNumSamples() * s->loopBpm / b);
            if (std::abs (s->stretched->buf.getNumSamples() - want) > 0) exact = false;
        }
        check (exact, "time-stretch output = the loop's exact length at every tempo (to the sample)");
    }
}

// ── 15. 1.3.1: SLICES / RHYTHM / locks, MY RHYTHMS, held CHOP SIZE ───────────
static bool sameRhythm (const ac::Pattern& a, const ac::Pattern& b)
{
    if (a.events.size() != b.events.size() || a.bars != b.bars) return false;
    for (size_t i = 0; i < a.events.size(); ++i)
    {
        const auto& x = a.events[i]; const auto& y = b.events[i];
        if (x.tick != y.tick || x.len != y.len || x.semis != y.semis || x.reverse != y.reverse || x.level != y.level || x.pan != y.pan
            || x.roll != y.roll || x.offset != y.offset || x.locked != y.locked || x.rep != y.rep || x.run != y.run) return false;
    }
    return true;
}

static void swapTests (const juce::File& outDir)
{
    std::printf ("\n== 1.3.1 SLICES / RHYTHM / locks ==\n");
    int keep = 0, changed = 0, total = 0;
    for (int style = 0; style < ac::numStyles; ++style)
        for (int z : { (int) ac::sizeSyllable, (int) ac::sizeWord })
        {
            auto p = makeProc();
            setParam (*p, "style", (float) style); setParam (*p, "size", (float) z);
            loadVocal (*p, 1, 31 + (uint32_t) style);
            p->regenerateIfNeeded();
            const auto before = p->getSnapshot()->pattern;
            p->swapSlices (77u + (uint32_t) style);
            const auto after = p->getSnapshot()->pattern;
            ++total;
            if (sameRhythm (before, after)) ++keep;
            bool diff = false;
            for (size_t i = 0; i < after.events.size(); ++i) if (after.events[i].slice != before.events[i].slice) diff = true;
            if (diff) ++changed;
        }
    check (keep == total, "SLICES keeps every step, length, repeat, pitch, pan, volume, reverse, roll exactly (" + juce::String (keep) + " of " + juce::String (total) + ", all styles x SYL/WORD)");
    check (changed >= total - 2, "SLICES picks different slices (" + juce::String (changed) + " of " + juce::String (total) + ")");
    {
        auto p = makeProc();
        setParam (*p, "style", ac::stutterHouse);
        loadVocal (*p, 1, 5);
        p->regenerateIfNeeded();
        p->editChop (1, [] (ac::Event& e) { e.locked = true; });
        const auto lockedEv = p->getSnapshot()->pattern.events[1];
        const auto usedBefore = [&] { std::set<int> u; for (auto& e : p->getSnapshot()->pattern.events) u.insert (e.slice); return u; }();
        p->swapSlices (9u);
        auto findLocked = [&] { for (auto& e : p->getSnapshot()->pattern.events) if (e.locked) return e; return ac::Event(); };
        const bool a = findLocked() == lockedEv;
        p->newRhythm (11u);
        std::set<int> usedAfter; for (auto& e : p->getSnapshot()->pattern.events) usedAfter.insert (e.slice);
        bool subset = true; for (int x : usedAfter) if (! usedBefore.count (x) && x != lockedEv.slice) subset = false;
        // (after SLICES the used set changed; RHYTHM keeps the slices in use right before it)
        const bool b = findLocked() == lockedEv;
        p->chopWithSeed (12u);
        const bool c = findLocked() == lockedEv;
        p->undo();
        check (a && b && c, "a locked chop survives SLICES, RHYTHM and CHOP untouched");
        juce::ignoreUnused (subset);
    }
    {
        auto p = makeProc();
        loadVocal (*p, 1, 5);
        std::set<int> before; for (auto& e : p->getSnapshot()->pattern.events) before.insert (e.slice);
        const auto old = p->getSnapshot()->pattern;
        p->newRhythm (6u);
        std::set<int> after; for (auto& e : p->getSnapshot()->pattern.events) after.insert (e.slice);
        bool subset = true; for (int x : after) if (! before.count (x)) subset = false;
        juce::String bs, as; for (int x : before) bs << x << " "; for (int x : after) as << x << " ";
        check (subset && ! sameRhythm (old, p->getSnapshot()->pattern), "RHYTHM: a new rhythm that only uses the slices that were playing (" + bs + "-> " + as + ")");
        p->undo();
        check (p->getSnapshot()->pattern == old, "UNDO after RHYTHM");
    }
    // Held CHOP SIZE: set SYL by hand, step through all 16 styles: it stays; the other settings follow each style.
    {
        auto p = makeProc();
        loadVocal (*p, 0, 5);
        p->setSizeByHand (ac::sizeSyllable);
        bool stays = true, follows = true;
        for (int i = 0; i < ac::numStyles; ++i)
        {
            const int st = ac::styleAtBrowseIndex (i);
            p->pickStyle (st);
            if ((int) p->apvts.getRawParameterValue ("size")->load() != ac::sizeSyllable || p->getSnapshot()->sliceSize != ac::sizeSyllable) stays = false;
            if (std::abs (p->apvts.getRawParameterValue ("swing")->load() - ac::styleSwing (st)) > 0.01f
                || std::abs (p->apvts.getRawParameterValue ("move")->load() - ac::styleMove (st)) > 0.01f) follows = false;
        }
        check (stays && follows, "CHOP SIZE set by hand (SYL) stays through all 16 styles; SWING / SPACE / MOVE still follow each style");
        juce::MemoryBlock st; p->getStateInformation (st);
        auto q = makeProc(); q->setStateInformation (st.getData(), (int) st.getSize());
        check (q->sizeHeld.load(), "the 'held' CHOP SIZE saves with the session");
        p->followStyleSize();
        p->pickStyle (ac::deepHouse);
        check (! p->sizeHeld.load() && (int) p->apvts.getRawParameterValue ("size")->load() == ac::styleSize (ac::deepHouse), "USE STYLE'S: styles set CHOP SIZE again");
    }
    // MY RHYTHMS (written to a scratch Music folder: the tests run with CFFIXED_USER_HOME, else skipped).
    {
        const auto folder = ACP::rhythmFolder();
        const bool scratch = folder.getFullPathName().contains ("scratchpad") || ! folder.getFullPathName().startsWith ("/Users/sam/Music");
        auto a = makeProc();
        setParam (*a, "style", ac::ukGarage); setParam (*a, "size", ac::sizeWord); setParam (*a, "fade", 45); setParam (*a, "swing", 61);
        loadVocal (*a, 0, 4);
        a->regenerateIfNeeded();
        a->editChop (2, [] (ac::Event& e) { e.semis = 7; e.pan = -30; e.roll = ac::roll32; e.len = 24; });
        const auto j = a->rhythmToJson ("Test rhythm");
        juce::String err;
        // Round trip through JSON text (what the file holds).
        juce::var parsed; juce::JSON::parse (juce::JSON::toString (j), parsed);
        auto b = makeProc();
        loadVocal (*b, 0, 99);   // same vocal, other pattern
        const bool okSame = b->applyRhythm (parsed, err);
        bool paramsSame = true;
        for (auto id : { "swing", "space", "move", "moveShape", "fade", "gate" })
            if (std::abs (a->apvts.getRawParameterValue (id)->load() - b->apvts.getRawParameterValue (id)->load()) > 1e-4f) paramsSame = false;
        check (okSame && b->getSnapshot()->pattern.events == a->getSnapshot()->pattern.events && paramsSame
                   && (int) b->apvts.getRawParameterValue ("style")->load() == ac::ukGarage && b->getSnapshot()->sliceSize == ac::sizeWord,
               "MY RHYTHMS: save -> load on the same vocal gives the same pattern + settings exactly");
        auto c = makeProc();
        loadVocal (*c, 2, 7);   // another vocal
        const bool okOther = c->applyRhythm (parsed, err);
        const auto& pc = c->getSnapshot()->pattern;
        bool valid = true; for (auto& e : pc.events) if (e.slice < 0 || e.slice >= (int) c->getSnapshot()->slices.size()) valid = false;
        check (okOther && sameRhythm (pc, a->getSnapshot()->pattern) && valid, "MY RHYTHMS on another vocal: rhythm identical, slices mapped onto the new vocal");
        c->undo();
        check (! (c->getSnapshot()->pattern == pc), "UNDO after loading a rhythm");
        const auto before = c->getSnapshot()->pattern;
        juce::var junk1, junk2; juce::JSON::parse ("{\"autochopRhythm\": 1, \"style\": 99, \"bars\": 2, \"events\": []}", junk1);
        juce::JSON::parse ("[1,2,3]", junk2);
        const bool r1 = c->applyRhythm (junk1, err), r2 = c->applyRhythm (junk2, err), r3 = c->applyRhythm (juce::var(), err);
        check (! r1 && ! r2 && ! r3 && c->getSnapshot()->pattern == before, "a damaged / old / non-rhythm file is refused and changes nothing (" + err + ")");
        if (scratch)
        {
            juce::String e2;
            const bool saved = a->saveRhythm ("Unit test", e2);
            const auto files = a->rhythmFiles();
            auto d = makeProc(); loadVocal (*d, 0, 5);
            const bool loaded = ! files.isEmpty() && d->loadRhythm (files.getLast(), e2);
            check (saved && loaded && d->getSnapshot()->pattern.events == a->getSnapshot()->pattern.events, "rhythm file saved to Music/99Hertz/AutoChop/Rhythms and loaded back");
            for (auto& f : files) f.deleteFile();
        }
        juce::ignoreUnused (outDir);
    }
}

// ── 16. 1.4: FILLS, RANDOM, FORMANT, KEYS, EXPORT SLICES ─────────────────────
static juce::AudioBuffer<float> playFrom (ACP& p, double bpm, double startPpq, juce::int64 n, std::vector<ac::ChopEngine::Trigger>* log = nullptr)
{
    juce::AudioBuffer<float> out (2, (int) n);
    SyncHost h (p, bpm, startPpq, 512);
    p.engineForTest().log = log;
    h.run (n, &out, 0);
    p.engineForTest().log = nullptr;
    return out;
}

// Spectral-envelope peak (Hz) between lo and hi, from a cepstrally smoothed spectrum of the loudest 4096 samples.
static double envelopePeak (const juce::AudioBuffer<float>& b, double rate, double lo, double hi)
{
    constexpr int order = 12, N = 1 << order;
    int bestAt = 0; float bestE = 0.0f;
    for (int a = 0; a + N < b.getNumSamples(); a += N / 2) { const float e = b.getRMSLevel (0, a, N); if (e > bestE) { bestE = e; bestAt = a; } }
    juce::dsp::FFT fft (order);
    std::vector<std::complex<float>> x ((size_t) N), X ((size_t) N), c ((size_t) N);
    for (int i = 0; i < N; ++i) x[(size_t) i] = { b.getSample (0, bestAt + i) * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * i / N)), 0.0f };
    fft.perform (x.data(), X.data(), false);
    for (int i = 0; i < N; ++i) x[(size_t) i] = { std::log (std::abs (X[(size_t) i]) + 1e-9f), 0.0f };
    fft.perform (x.data(), c.data(), true);
    const int L = (int) (rate * 0.0012);
    for (int i = 0; i < N; ++i) if (i > L && i < N - L) c[(size_t) i] = 0.0f;
    fft.perform (c.data(), x.data(), false);
    double best = 0.0; float bv = -1e9f;
    for (int i = (int) (lo / rate * N); i <= (int) (hi / rate * N); ++i) if (x[(size_t) i].real() > bv) { bv = x[(size_t) i].real(); best = i * rate / N; }
    return best;
}

static void v14Tests (const juce::File& outDir)
{
    std::printf ("\n== 1.4 FILLS / RANDOM / FORMANT / KEYS / EXPORT SLICES ==\n");
    const double rate = 48000.0, bpm = 124.0;
    const auto bar = (juce::int64) std::llround (4.0 * 60.0 / bpm * rate);
    auto make = [&] ()
    {
        auto p = makeProc (hz::LicenceInfo::pro, rate, 512);
        setParam (*p, "style", ac::stutterHouse); setParam (*p, "space", 0); setParam (*p, "size", ac::sizeWord); setParam (*p, "fade", 60);
        loadVocal (*p, 0, 77);
        p->regenerateIfNeeded();
        p->ensureStretched (bpm);
        return p;
    };
    // FILLS: off by default; on = only the fill regions change, every fill type, locked to host bars.
    {
        auto a = make();
        check (a->apvts.getRawParameterValue ("fills")->load() < 0.5f && a->apvts.getRawParameterValue ("random")->load() == 0.0f, "FILLS and RANDOM are off by default");
        const auto ref = playFrom (*a, bpm, 0.0, 16 * bar);
        bool outsideSame = true, everyTypeDiffers = true, noMainInFill = true;
        for (int type = 1; type < ac::numFillTypes; ++type)
        {
            auto b = make();
            setParam (*b, "fills", 1); setParam (*b, "fillType", (float) type); setParam (*b, "fillEvery", 0); setParam (*b, "fillLen", 0);
            std::vector<ac::ChopEngine::Trigger> log;
            const auto out = playFrom (*b, bpm, 0.0, 16 * bar, &log);
            for (auto& t : log) { const double inBar = std::fmod (t.ppq, 16.0); juce::ignoreUnused (inBar); if (std::fmod (std::floor (t.ppq / 4.0) + 1.0, 4.0) == 0.0 && std::fmod (t.ppq, 4.0) >= 2.0 - 1e-9) noMainInFill = false; }
            // Outside bars 4, 8, 12, 16's second halves (plus 60 ms of tails / the old chop's fade) nothing changes.
            float dOut = 0.0f, dIn = 0.0f;
            for (int i = 0; i < out.getNumSamples(); ++i)
            {
                const double beat = (double) i / (60.0 / bpm * rate);
                const double inBarBeat = std::fmod (beat, 4.0); const int barIdx = (int) (beat / 4.0);
                const bool fillBar = (barIdx + 1) % 4 == 0;
                const bool inFill = fillBar && inBarBeat >= 2.0;
                const bool margin = (fillBar && inBarBeat >= 1.9) || (! fillBar && (barIdx % 4) == 0 && inBarBeat < 0.25);   // (tails ring past the fill: ~1/4 beat)
                const float d = std::abs (out.getSample (0, i) - ref.getSample (0, i));
                if (inFill) dIn = juce::jmax (dIn, d); else if (! margin) dOut = juce::jmax (dOut, d);
            }
            if (dOut > 1e-5f) outsideSame = false;
            if (dIn < 1e-3f) everyTypeDiffers = false;
        }
        check (outsideSame && everyTypeDiffers && noMainInFill, "FILLS: each type (ROLL, REVERSE, TAPE STOP, DROP, RISE) changes only the last half-bar of every 4th bar; the rest is untouched");
        auto c = make();
        setParam (*c, "fills", 1); setParam (*c, "fillType", (float) ac::fillDrop); setParam (*c, "fillLen", 1); setParam (*c, "fillEvery", 1);
        const auto drop = playFrom (*c, bpm, 0.0, 8 * bar);
        const float inDrop = drop.getMagnitude (0, (int) (7 * bar + bar / 4), (int) (bar - bar / 4));
        check (inDrop < 1e-4f, "FILLS DROP, 1 bar, every 8: bar 8 is silent (after the last chop's fade)");
        // Same bar, any start point: a duplicate started at bar 6 plays bar 8's fill the same.
        auto d = make(); auto e = make();
        for (auto* q : { d.get(), e.get() }) { setParam (*q, "fills", 1); setParam (*q, "fillType", (float) ac::fillAuto); }
        const auto full = playFrom (*d, bpm, 0.0, 8 * bar);
        const auto late = playFrom (*e, bpm, (double) (5 * bar) * bpm / (60.0 * rate), 3 * bar);   // (the host's position on that sample)
        float dd = 0.0f;
        for (int i = (int) (0.1 * rate); i < late.getNumSamples(); ++i) dd = juce::jmax (dd, std::abs (late.getSample (0, i) - full.getSample (0, (int) (5 * bar) + i)));
        int fdd = -1; for (int i = (int) (0.1 * rate); i < late.getNumSamples() && fdd < 0; ++i) if (std::abs (late.getSample (0, i) - full.getSample (0, (int) (5 * bar) + i)) > 1e-5f) fdd = i;
        juce::ignoreUnused (fdd);
        check (dd < 1e-5f, "FILLS AUTO picks by bar: starting at bar 6 plays bar 8 exactly the same (max diff " + juce::String (dd, 7) + ")");
    }
    // RANDOM: repeatable per bar, respects locks.
    {
        auto a = make(); auto b = make();
        for (auto* q : { a.get(), b.get() }) setParam (*q, "random", 60);
        const auto r1 = playFrom (*a, bpm, 0.0, 8 * bar);
        const auto r2 = playFrom (*b, bpm, 0.0, 8 * bar);
        float d = 0.0f; for (int i = 0; i < r1.getNumSamples(); ++i) d = juce::jmax (d, std::abs (r1.getSample (0, i) - r2.getSample (0, i)));
        auto c = make(); setParam (*c, "random", 60);
        const auto late = playFrom (*c, bpm, (double) (3 * bar) * bpm / (60.0 * rate), 4 * bar);
        float dl = 0.0f; for (int i = (int) (0.1 * rate); i < late.getNumSamples(); ++i) dl = juce::jmax (dl, std::abs (late.getSample (0, i) - r1.getSample (0, (int) (3 * bar) + i)));
        auto z = make();
        const auto r0 = playFrom (*z, bpm, 0.0, 8 * bar);
        float dz = 0.0f; for (int i = 0; i < r0.getNumSamples(); ++i) dz = juce::jmax (dz, std::abs (r0.getSample (0, i) - r1.getSample (0, i)));
        check (d == 0.0f && dl < 1e-5f && dz > 1e-3f, "RANDOM 60: changes the pattern, plays the same way every time and from any bar (repeat diff " + juce::String (d) + ", start at bar 4: " + juce::String (dl, 7) + ")");
        auto pat = a->getSnapshot()->pattern;
        for (auto& e : pat.events) e.locked = true;
        bool untouched = true;
        for (juce::int64 barIdx = 0; barIdx < 64; ++barIdx)
            for (int k = 0; k < (int) pat.events.size(); ++k)
            { const auto v = ac::varyChop (pat, k, barIdx, 100.0f); if (v.skip || v.slice >= 0 || v.semis != 0 || v.pan != 0 || v.rollSubs != 0) untouched = false; }
        check (untouched, "RANDOM leaves locked chops alone");
    }
    // FORMANT: a breathy "vowel" (noise through one formant at 1000 Hz, so the formant is easy to measure).
    {
        const double sr = 48000.0;
        juce::AudioBuffer<float> vowel (1, (int) (sr * 4.0));
        {
            juce::Random rr (1); float a1 = 0, a2 = 0;
            const double rq = std::exp (-juce::MathConstants<double>::pi * 120.0 / sr), th = juce::MathConstants<double>::twoPi * 1000.0 / sr;
            for (int i = 0; i < vowel.getNumSamples(); ++i)
            {
                const float x = rr.nextFloat() - 0.5f;
                const float y = x + (float) (2 * rq * std::cos (th)) * a1 - (float) (rq * rq) * a2; a2 = a1; a1 = y;
                vowel.setSample (0, i, y);
            }
            vowel.applyGain (0.5f / vowel.getMagnitude (0, vowel.getNumSamples()));
        }
        const double f0 = envelopePeak (vowel, sr, 300.0, 4000.0);
        juce::AudioBuffer<float> up, down;
        ac::formantShift (vowel, sr, 5.0, up);
        ac::formantShift (vowel, sr, -5.0, down);
        const double fu = envelopePeak (up, sr, 300.0, 4000.0), fd = envelopePeak (down, sr, 300.0, 4000.0);
        const double want = std::pow (2.0, 5.0 / 12.0);
        check (std::abs (fu / f0 - want) < 0.08 * want && std::abs (f0 / fd - want) < 0.08 * want,
               "formant shift moves the vowel's formant by the right amount (" + juce::String (f0, 0) + " Hz -> +5 st " + juce::String (fu, 0) + " Hz, -5 st " + juce::String (fd, 0) + " Hz)");
        // Pitch +5 with CHIPMUNK off keeps the formant; CHIPMUNK on moves it with the pitch.
        auto run = [&] (bool chip)
        {
            auto p = makeProc (hz::LicenceInfo::pro, sr, 512);
            setParam (*p, "space", 0); setParam (*p, "sync", ac::syncOff); setParam (*p, "pitch", 5.0f); setParam (*p, "chipmunk", chip ? 1.0f : 0.0f);
            setParam (*p, "fade", 0); setParam (*p, "gate", 100);
            p->loadAudio (vowel, sr, "vowel 120bpm.wav", {}, 3);
            for (int k = 0; k < (int) p->getSnapshot()->pattern.events.size(); ++k) p->editChop (k, [] (ac::Event& e) { e.semis = 0; }, false);   // only PITCH moves it
            p->ensureVariants();
            juce::AudioBuffer<float> out; p->render (out, sr, 120.0);
            return out;
        };
        const auto natural = run (false), chip = run (true);
        const double fn = envelopePeak (natural, sr, 300.0, 4000.0), fc = envelopePeak (chip, sr, 300.0, 4000.0);
        check (std::abs (fn / f0 - 1.0) < 0.10 && std::abs (fc / f0 - want) < 0.10 * want,
               "PITCH +5: CHIPMUNK off keeps the formant (" + juce::String (fn, 0) + " Hz), on moves it up with the pitch (" + juce::String (fc, 0) + " Hz)");
    }
    // KEYS: C3 = slice 1, on its exact sample, velocity = volume, HOLD lets go on key up, KEYS stops the pattern.
    {
        auto p = make();
        setParam (*p, "keys", (float) ac::keysOnly); setParam (*p, "fade", 0);
        auto s = p->getSnapshot();
        std::vector<ac::ChopEngine::Trigger> log;
        p->engineForTest().log = &log;
        PH ph; ph.bpm = bpm; p->setPlayHead (&ph);
        juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer mb;
        mb.addEvent (juce::MidiMessage::noteOn (1, 60 + 1, (juce::uint8) 127), 100);   // slice 2
        b.clear(); p->processBlock (b, mb);
        int first = -1; for (int i = 0; i < 512 && first < 0; ++i) if (b.getSample (0, i) != 0.0f) first = i;
        float loud = 0.0f; juce::MidiBuffer none;
        for (int k = 0; k < 20; ++k) { loud = juce::jmax (loud, b.getMagnitude (0, 512)); b.clear(); p->processBlock (b, none); ph.ppq += 512 * bpm / 60.0 / rate; }
        p->engineForTest().log = nullptr;
        check (first == 100 && loud > 0.05f && log.empty(), "KEYS: C#3 plays slice 2 from its exact sample (" + juce::String (first) + "); in KEYS mode the pattern is stopped");
        // velocity
        auto level = [&] (int vel)
        {
            auto q = make(); setParam (*q, "keys", (float) ac::keysOnly); setParam (*q, "fade", 0);
            PH h2; h2.bpm = bpm; h2.playing = false; q->setPlayHead (&h2);
            juce::AudioBuffer<float> bb (2, 512); juce::MidiBuffer m2; m2.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) vel), 0);
            float mx = 0.0f; juce::MidiBuffer e2;
            bb.clear(); q->processBlock (bb, m2); mx = bb.getMagnitude (0, 512);
            for (int k = 0; k < 10; ++k) { bb.clear(); q->processBlock (bb, e2); mx = juce::jmax (mx, bb.getMagnitude (0, 512)); }
            q->setPlayHead (nullptr);
            return mx;
        };
        const float full = level (127), half = level (64);
        check (half > 0.35f * full && half < 0.65f * full, "KEYS: velocity sets the volume (64 = " + juce::String (half / full, 2) + " of 127)");
        // HOLD: key up releases
        auto hq = make(); setParam (*hq, "keys", (float) ac::keysOnly); setParam (*hq, "keyPlay", 1); setParam (*hq, "fade", 0);
        PH h3; h3.bpm = bpm; h3.playing = false; hq->setPlayHead (&h3);
        juce::AudioBuffer<float> hb (2, 512); juce::MidiBuffer on, off, empty;
        on.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 127), 0); off.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        hb.clear(); hq->processBlock (hb, on);
        hb.clear(); hq->processBlock (hb, empty); const float holding = hb.getMagnitude (0, 512);
        hb.clear(); hq->processBlock (hb, off);
        float after = 0.0f; for (int k = 0; k < 4; ++k) { hb.clear(); hq->processBlock (hb, empty); after = hb.getMagnitude (0, 512); }
        hq->setPlayHead (nullptr);
        check (holding > 0.01f && after < holding * 0.002f, "KEYS HOLD: plays while the key is down, stops (with its fade) on key up");
        // KEYS off: a note transposes as before (no slice plays)
        auto t = make();
        PH h4; h4.bpm = bpm; t->setPlayHead (&h4);
        juce::AudioBuffer<float> tb (2, 512); juce::MidiBuffer tm; tm.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 0);
        tb.clear(); t->processBlock (tb, tm);
        t->setPlayHead (nullptr);
        check (t->keysMode() == ac::keysOff, "KEYS off by default: held notes transpose the pattern, as in 1.0");
    }
    // EXPORT SLICES: one WAV per slice, named <vocal>_01.wav ...
    {
        auto p = make();
        juce::String err;
        const auto base = outDir.getChildFile ("export-slices-test");
        base.deleteRecursively();
        const auto dir = p->exportSlices (err, base);
        auto files = dir.findChildFiles (juce::File::findFiles, false, "*.wav");
        files.sort();
        const auto s = p->getSnapshot();
        bool named = files.size() == (int) s->slices.size();
        for (int i = 0; named && i < files.size(); ++i)
            named = files[i].getFileName() == "take-me-higher_128bpm_" + juce::String (i + 1).paddedLeft ('0', 2) + ".wav";
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        bool lengths = named;
        for (int i = 0; lengths && i < files.size(); ++i)
        {
            std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (files[i]));
            lengths = r != nullptr && (int) r->lengthInSamples == s->slices[(size_t) i].length() && r->bitsPerSample == 24;
        }
        check (named && lengths, "EXPORT SLICES: " + juce::String (files.size()) + " WAVs (one per slice), named take-me-higher_128bpm_01.wav ..., 24-bit, each slice's exact length");
        base.deleteRecursively();
    }
    // 8 bars, UNDO of the new switches, settings saved with the session.
    {
        auto p = make();
        setParam (*p, "bars", 3); p->regenerateIfNeeded();
        auto s = p->getSnapshot();
        check (s->pattern.bars == 8 && ! s->pattern.events.empty() && s->pattern.events.back().tick < 8 * ac::ticksPerBar, "BARS 8: an 8-bar pattern");
        p->pushUndoNow(); setParam (*p, "fills", 1); setParam (*p, "random", 40); setParam (*p, "formant", 3.5f);
        p->undo();
        check (p->apvts.getRawParameterValue ("fills")->load() < 0.5f && p->apvts.getRawParameterValue ("random")->load() == 0.0f,
               "UNDO covers the new switches and dials");
    }
}

// pluginval's "Editor Automation": every parameter jumps around while the panel is open (with + without a vocal).
static void editorFuzz()
{
    std::printf ("\n== Panel open while every parameter is automated ==\n");
    for (int withVocal = 0; withVocal < 2; ++withVocal)
    {
        auto p = makeProc();
        if (withVocal) loadVocal (*p, 0, 3);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        juce::Random r (1);
        for (int it = 0; it < 300; ++it)
        {
            for (auto* prm : p->getParameters()) prm->setValueNotifyingHost (r.nextFloat());
            if (auto* t = dynamic_cast<juce::Timer*> (ed.get())) t->timerCallback();
            p->regenerateIfNeeded();
            juce::AudioBuffer<float> b (2, 256); juce::MidiBuffer mb; p->processBlock (b, mb);
            if (it % 30 == 0) { auto img = ed->createComponentSnapshot (ed->getLocalBounds()); juce::ignoreUnused (img); }
        }
    }
    check (true, "300 rounds of every parameter changing at random with the panel open (with and without a vocal): no crash");
}

static void snapshots (const juce::File& outDir)
{
    std::printf ("\n== UI snapshots ==\n");
    float snapScale = 1.0f;   // 1.5: the window scales; also checked at the smallest size
    auto snap = [&] (const char* name, int licKind, const char* panel, bool vocal, std::function<void (ACP&)> setup,
                     std::function<void (AutoChopAudioProcessorEditor&)> ui = nullptr)
    {
        auto p = makeProc (licKind);
        if (vocal) loadVocal (*p, 0, 4242);
        if (setup) setup (*p);
        if (vocal) runRealtime (*p, 126.0, (juce::int64) (SR * 3.3), 512);   // mid-pattern so the playhead + active chop show
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        if (snapScale != 1.0f) ed->setSize (juce::roundToInt (1120 * snapScale), juce::roundToInt (700 * snapScale));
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
        for (auto* c : ed->getChildren()) if (c->isVisible() && c != pp && c != br && dynamic_cast<juce::ResizableCornerComponent*> (c) == nullptr) kids.add (c);
        const auto designArea = juce::Rectangle<int> (0, 0, 1120, 700);   // children keep design-unit bounds (scaled by a transform)
        for (int i = 0; i < kids.size(); ++i)
        {
            auto nm = [] (juce::Component* c) { auto* b = dynamic_cast<juce::Button*> (c); return b ? b->getButtonText() : juce::String (typeid (*c).name()) + " " + c->getBounds().toString(); };
            if (! designArea.contains (kids[i]->getBounds())) { ++overlaps; std::printf ("    outside: %s\n", nm (kids[i]).toRawUTF8()); }
            for (int j = i + 1; j < kids.size(); ++j)
                if (kids[i]->getBounds().intersects (kids[j]->getBounds())) { ++overlaps; std::printf ("    overlap: %s / %s\n", nm (kids[i]).toRawUTF8(), nm (kids[j]).toRawUTF8()); }
        }
        check (overlaps == 0, juce::String (name) + ": no overlapping controls");
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, snapScale < 1.0f ? 1.0f : 2.0f);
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
    snap ("ui-13-record-waiting.png", hz::LicenceInfo::pro, nullptr, false, [] (ACP& p)
          { auto l = p.getBusesLayout(); l.inputBuses.getReference (0) = juce::AudioChannelSet::stereo(); p.setBusesLayout (l); p.armGrab(); });
    snap ("ui-14-recording.png", hz::LicenceInfo::pro, nullptr, false, [] (ACP& p)
          { auto l = p.getBusesLayout(); l.inputBuses.getReference (0) = juce::AudioChannelSet::stereo(); p.setBusesLayout (l); p.armGrab();
            p.grabState.store (ACP::grabRecording); p.grabProgress.store (0.6f); });
    snap ("ui-15-word-chops.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p)
          { setParam (p, "style", ac::stutterHouse); setParam (p, "size", ac::sizeWord); setParam (p, "fade", 60); p.regenerateIfNeeded(); }, nullptr);
    snap ("ui-16-my-rhythms.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "size", ac::sizeWord); p.regenerateIfNeeded(); juce::String e; p.saveRhythm ("Garage bounce", e); p.saveRhythm ("Stutter hook", e); },
          [] (AutoChopAudioProcessorEditor& e) { e.showBrowser (true); });
    snap ("ui-17-locked-chop.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p)
          { setParam (p, "style", ac::stutterHouse); setParam (p, "size", ac::sizeWord); p.regenerateIfNeeded(); p.editChop (1, [] (ac::Event& e) { e.locked = true; }); p.setSizeByHand (ac::sizeWord); }, nullptr);
    snap ("ui-18-pitch-tab.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "pitch", 3.0f); setParam (p, "chipmunk", 0); setParam (p, "formant", -2.0f); },
          [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (1); });
    snap ("ui-19-vary-tab.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "fills", 1); setParam (p, "random", 30); },
          [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (2); });
    snap ("ui-20-keys-tab.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "keys", 2); },
          [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (3); });
    snap ("ui-12-jersey-club.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "style", ac::jerseyClub); setParam (p, "move", 50); p.regenerateIfNeeded(); }, nullptr);
    snap ("ui-23-speed-2x.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "speed", 3.0f); setParam (p, "keepPitch", 0.0f); p.regenerateIfNeeded(); },
          [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (1); });
    snap ("ui-24-speed-keep-pitch.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "speed", 2.0f); setParam (p, "keepPitch", 1.0f); p.regenerateIfNeeded(); },
          [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (1); });
    snap ("ui-25-drop-highlight.png", hz::LicenceInfo::pro, nullptr, false, nullptr, [] (AutoChopAudioProcessorEditor& e) { e.setDropHover (true); });
    snap ("ui-21-keys-slice-names.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "size", ac::sizeSyllable); p.setSliceCount (14); setParam (p, "keys", 1); }, nullptr);
    snap ("ui-22-browser-hover-hint.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "style", ac::drumAndBass); setParam (p, "bars", 3); p.regenerateIfNeeded(); }, nullptr);
    // 1.5: every tab at the smallest window size (80 %)
    snapScale = 0.8f;
    snap ("small-1-sound.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "style", ac::stutterHouse); p.regenerateIfNeeded(); }, nullptr);
    snap ("small-2-pitch.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "pitch", 3.0f); setParam (p, "chipmunk", 0); setParam (p, "formant", -2.0f); },
          [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (1); });
    snap ("small-3-vary.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "fills", 1); setParam (p, "random", 30); },
          [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (2); });
    snap ("small-4-keys.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p) { setParam (p, "keys", 2); },
          [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (3); });
    snap ("small-5-chop-controls.png", hz::LicenceInfo::pro, nullptr, true, [] (ACP& p)
          { setParam (p, "style", ac::stutterHouse); p.regenerateIfNeeded(); p.editChop (2, [] (ac::Event& e) { e.semis = 7; e.roll = ac::roll32; }); },
          [] (AutoChopAudioProcessorEditor& e) { e.openChopAt (2); });
    snap ("small-6-style-browser.png", hz::LicenceInfo::pro, nullptr, true, nullptr, [] (AutoChopAudioProcessorEditor& e) { e.showBrowser (true); });
    snap ("small-7-licence-panel.png", hz::LicenceInfo::none, "", true, nullptr);
    snapScale = 1.6f;
    snap ("large-1-sound.png", hz::LicenceInfo::pro, nullptr, true, nullptr, nullptr);
    snapScale = 1.0f;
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
// ── 1.5: the slice picker spreads over the whole vocal; old sessions keep their sound ──
static void v15Tests()
{
    std::printf ("\n== 1.5 Slice variety ==\n");
    auto distinct = [] (const ac::Pattern& p) { std::set<int> u; for (auto& e : p.events) u.insert (e.slice); return u; };
    // Use the longest test vocal at SYLLABLE so there are plenty of slices.
    auto p = makeProc();
    setParam (*p, "bars", 3); setParam (*p, "style", ac::stutterHouse);
    loadVocal (*p, 1, 77); p->regenerateIfNeeded();
    const int n = (int) p->getSnapshot()->slices.size();
    // "Loud enough" slices (-12 dB or louder than the loudest): 1.5 skips quiet breaths and tails on purpose.
    std::set<int> loud;
    { float mx = 0; for (auto& x : p->getSnapshot()->slices) mx = juce::jmax (mx, x.rms);
      for (int i = 0; i < n; ++i) if (p->getSnapshot()->slices[(size_t) i].rms >= 0.25f * mx) loud.insert (i); }
    auto loudUsed = [&] (const std::set<int>& u) { int c = 0; for (int x : u) if (loud.count (x)) ++c; return c; };
    {
        int total = 0, legacyTotal = 0, cases = 0;
        for (int style = 0; style < ac::numStyles; ++style)
            for (uint32_t seed = 1; seed <= 6; ++seed)
            {
                auto s = p->getSnapshot();
                ac::Picks old; old.version = ac::pickerLegacy;
                const auto a = ac::generatePattern (s->slices, s->source->rate, style, 8, seed);
                const auto b = ac::generatePattern (s->slices, s->source->rate, style, 8, seed, ac::sizeSyllable, old);
                total += (int) distinct (a).size(); legacyTotal += (int) distinct (b).size(); ++cases;
            }
        check (total > legacyTotal * 3 / 2, "8 bars use more of the vocal: " + juce::String (total / (double) cases, 1) + " slices a pattern vs 1.4's "
                                              + juce::String (legacyTotal / (double) cases, 1) + " (of " + juce::String (n) + ")");
    }
    {
        // CHOP pressed again: a new main slice, and over a few presses most of the vocal gets used (1.4: the same few).
        auto top = [] (const ac::Pattern& pt) { std::map<int, int> c; for (auto& e : pt.events) ++c[e.slice]; int t = -1, b = 0; for (auto& [k, x] : c) if (x > b) { b = x; t = k; } return t; };
        auto pressChop = [&] (ACP& q, int& newTop, std::set<int>& uni)
        {
            newTop = 0;
            for (int r = 0; r < 8; ++r)
            {
                const int before = top (q.getSnapshot()->pattern);
                q.chopWithSeed (300u + (uint32_t) r);
                const auto& pt = q.getSnapshot()->pattern;
                if (top (pt) != before) ++newTop;
                for (auto& e : pt.events) uni.insert (e.slice);
            }
        };
        auto old = makeProc(); old->pickerForNew = ac::pickerLegacy;
        setParam (*old, "bars", 3); setParam (*old, "style", ac::stutterHouse); loadVocal (*old, 1, 77); old->regenerateIfNeeded();
        int nt = 0, ntOld = 0; std::set<int> uni, uniOld;
        pressChop (*p, nt, uni); pressChop (*old, ntOld, uniOld);
        // (quiet breaths and tails are skipped on purpose, so not every slice is expected)
        check (nt >= 6 && nt > ntOld && loudUsed (uni) * 10 >= (int) loud.size() * 7 && loudUsed (uni) >= loudUsed (uniOld),
               "8 CHOP presses: new main slice " + juce::String (nt) + " times (1.4: " + juce::String (ntOld) + "), " + juce::String (loudUsed (uni)) + " of the "
               + juce::String ((int) loud.size()) + " loud slices used (1.4: " + juce::String (loudUsed (uniOld)) + "; " + juce::String (n - (int) loud.size()) + " quiet ones skipped)");
        // Same seed from the same place = the same pattern (repeatable).
        auto q1 = makeProc(), q2 = makeProc();
        for (auto* q : { q1.get(), q2.get() }) { setParam (*q, "bars", 3); setParam (*q, "style", ac::ukGarage); loadVocal (*q, 1, 77); q->regenerateIfNeeded(); q->chopWithSeed (5); q->chopWithSeed (6); }
        check (q1->getSnapshot()->pattern == q2->getSnapshot()->pattern, "CHOP is repeatable: the same presses give the same pattern");
    }
    {
        // SLICES key: the most-played slice changes, and over a few presses most of the vocal gets used.
        int changedTop = 0; std::set<int> su;
        for (int r = 0; r < 8; ++r)
        {
            auto top = [] (const ac::Pattern& pt) { std::map<int, int> c; for (auto& e : pt.events) ++c[e.slice]; int t = -1, b = 0; for (auto& [k, x] : c) if (x > b) { b = x; t = k; } return t; };
            const auto pat0 = p->getSnapshot()->pattern;
            p->swapSlices (900u + (uint32_t) r);
            const auto pat1 = p->getSnapshot()->pattern;
            if (top (pat0) != top (pat1)) ++changedTop;
            for (auto& e : pat1.events) su.insert (e.slice);
        }
        check (changedTop >= 6 && loudUsed (su) * 10 >= (int) loud.size() * 7, "SLICES: new main slice on " + juce::String (changedTop) + " of 8 presses, " + juce::String (loudUsed (su)) + " of the " + juce::String ((int) loud.size()) + " loud slices used");
    }
    {
        // RANDOM (1.5 patterns) can reach slices the pattern doesn't play; a 1.4 session keeps 1.4's RANDOM.
        auto s = p->getSnapshot();
        const auto used = distinct (s->pattern);
        std::set<int> reached, legacyReached; bool inRange = true;
        for (juce::int64 bar = 0; bar < 64; ++bar)
            for (int k = 0; k < (int) s->pattern.events.size(); ++k)
            {
                const auto v = ac::varyChop (s->pattern, k, bar, 60.0f, ac::pickerSpread);
                if (v.slice >= 0) { inRange = inRange && v.slice < n && v.slice != s->pattern.events[(size_t) k].slice; reached.insert (v.slice); }
                const auto w = ac::varyChop (s->pattern, k, bar, 60.0f, ac::pickerLegacy);
                if (w.slice >= 0) legacyReached.insert (w.slice);
            }
        int outside = 0; for (int x : reached) if (! used.count (x)) ++outside;
        int legacyOutside = 0; for (int x : legacyReached) if (! used.count (x)) ++legacyOutside;
        check (inRange && outside >= 3 && legacyOutside == 0, "RANDOM reaches " + juce::String (outside) + " slices the pattern doesn't play (1.4 sessions: " + juce::String (legacyOutside) + ", as before)");
    }
    {
        // Sessions: a 1.5 session saves its picker; a session without one (1.4 and older) loads as picker 1 and sounds the same.
        auto a = makeProc();
        setParam (*a, "style", ac::stutterHouse); setParam (*a, "random", 50.0f);
        loadVocal (*a, 0, 4242); a->regenerateIfNeeded();
        juce::MemoryBlock st; a->getStateInformation (st);
        auto b = makeProc(); b->setStateInformation (st.getData(), (int) st.getSize());
        check (b->getSnapshot()->picker == ac::pickerSpread, "a 1.5 session keeps the 1.5 picker");
        // Strip the picker property, as a 1.4 session would have it.
        auto old = makeProc();
        old->pickerForNew = ac::pickerLegacy;
        setParam (*old, "style", ac::stutterHouse); setParam (*old, "random", 50.0f);
        loadVocal (*old, 0, 4242); old->regenerateIfNeeded();
        juce::MemoryBlock st2; old->getStateInformation (st2);
        juce::MemoryInputStream in (st2, false);
        in.readInt(); in.readInt(); const auto xs = in.readInt64();
        juce::MemoryBlock xb; in.readIntoMemoryBlock (xb, (size_t) xs);
        const auto as = in.readInt64(); juce::MemoryBlock ab; in.readIntoMemoryBlock (ab, (size_t) as);
        auto xml = juce::AudioProcessor::getXmlFromBinary (xb.getData(), (int) xb.getSize());
        if (auto* chop = xml->getChildByName ("Chop")) chop->removeAttribute ("picker");
        juce::MemoryBlock xb2; juce::AudioProcessor::copyXmlToBinary (*xml, xb2);
        juce::MemoryBlock rebuilt;
        {
            juce::MemoryInputStream hdr (st2, false); const int magic = hdr.readInt(); const int ver = hdr.readInt();
            juce::MemoryOutputStream o (rebuilt, false);
            o.writeInt (magic); o.writeInt (ver); o.writeInt64 ((juce::int64) xb2.getSize()); o.write (xb2.getData(), xb2.getSize());
            o.writeInt64 ((juce::int64) ab.getSize()); o.write (ab.getData(), ab.getSize());
        }
        auto c = makeProc(); c->setStateInformation (rebuilt.getData(), (int) rebuilt.getSize());
        check (c->getSnapshot()->picker == ac::pickerLegacy && c->getSnapshot()->pattern == old->getSnapshot()->pattern,
               "a 1.4 session loads with its own pattern and 1.4's RANDOM");
        juce::AudioBuffer<float> ra, rc;
        old->render (ra, SR, 126.0); c->render (rc, SR, 126.0);
        float d = ra.getNumSamples() == rc.getNumSamples() ? 0.0f : 1.0f;
        for (int ch = 0; ch < 2 && d == 0.0f; ++ch) for (int i = 0; i < ra.getNumSamples(); ++i) d = juce::jmax (d, std::abs (ra.getSample (ch, i) - rc.getSample (ch, i)));
        check (d == 0.0f, "a 1.4 session with RANDOM 50 sounds exactly as it did (max diff " + juce::String (d) + ")");
        c->chopWithSeed (12);
        check (c->getSnapshot()->picker == ac::pickerSpread, "a new CHOP in an old session uses the 1.5 picker");
    }
    {
        // 1.5.1: PITCH is whole semitones (parameter, host text, and old sessions round on load).
        auto a = makeProc();
        setParam (*a, "pitch", 2.7f);
        auto* pp = a->apvts.getParameter ("pitch");
        const float v = pp->convertFrom0to1 (pp->getValue());
        check (v == 3.0f && pp->getCurrentValueAsText() == "+3", "PITCH snaps to whole semitones (2.7 -> " + juce::String (v) + ", host shows " + pp->getCurrentValueAsText() + ")");
        juce::MemoryBlock st; a->getStateInformation (st);
        juce::MemoryInputStream in (st, false); const int magic = in.readInt(), ver = in.readInt(); const auto xs = in.readInt64();
        juce::MemoryBlock xb; in.readIntoMemoryBlock (xb, (size_t) xs); const auto as = in.readInt64(); juce::MemoryBlock ab; if (as > 0) in.readIntoMemoryBlock (ab, (size_t) as);
        auto xml = juce::AudioProcessor::getXmlFromBinary (xb.getData(), (int) xb.getSize());
        for (auto* e : xml->getChildIterator()) if (e->getStringAttribute ("id") == "pitch") e->setAttribute ("value", 2.6);   // a 1.4 session at +2.6
        juce::MemoryBlock xb2; juce::AudioProcessor::copyXmlToBinary (*xml, xb2);
        juce::MemoryBlock rebuilt; { juce::MemoryOutputStream o (rebuilt, false); o.writeInt (magic); o.writeInt (ver); o.writeInt64 ((juce::int64) xb2.getSize()); o.write (xb2.getData(), xb2.getSize()); o.writeInt64 ((juce::int64) ab.getSize()); if (ab.getSize()) o.write (ab.getData(), ab.getSize()); }
        auto b = makeProc(); b->setStateInformation (rebuilt.getData(), (int) rebuilt.getSize());
        auto* bp = b->apvts.getParameter ("pitch");
        check (bp->convertFrom0to1 (bp->getValue()) == 3.0f, "an old session at +2.6 opens at +3 (" + juce::String (bp->convertFrom0to1 (bp->getValue())) + ")");
    }
}

// ── 1.6 SPEED + drops ──
static double zeroCrossHz (const juce::AudioBuffer<float>& b, double sr, int from, int to)
{
    int zc = 0; for (int i = from + 1; i < to; ++i) if ((b.getSample (0, i - 1) < 0.0f) != (b.getSample (0, i) < 0.0f)) ++zc;
    return zc / 2.0 / ((to - from) / sr);
}

static void v16Tests()
{
    std::printf ("\n== 1.6 SPEED ==\n");
    {
        const double sr = 48000.0;
        juce::AudioBuffer<float> sine (1, (int) (sr * 4.0));
        for (int i = 0; i < sine.getNumSamples(); ++i) sine.setSample (0, i, (float) (0.5 * std::sin (juce::MathConstants<double>::twoPi * 220.0 * i / sr)));
        juce::AudioBuffer<float> up, upKeep, down;
        ac::changeSpeed (sine, sr, 2.0, false, up);
        ac::changeSpeed (sine, sr, 2.0, true, upKeep);
        ac::changeSpeed (sine, sr, 0.5, false, down);
        const int n = sine.getNumSamples();
        const double fUp = zeroCrossHz (up, sr, 2000, up.getNumSamples() - 2000), fKeep = zeroCrossHz (upKeep, sr, 2000, upKeep.getNumSamples() - 2000),
                     fDown = zeroCrossHz (down, sr, 2000, down.getNumSamples() - 2000);
        check (std::abs (up.getNumSamples() - n / 2) <= 1 && std::abs (fUp - 440.0) < 3.0, "2X tape-style: half the length, an octave up (" + juce::String (fUp, 1) + " Hz)");
        check (std::abs (upKeep.getNumSamples() - n / 2) <= 2 && std::abs (fKeep - 220.0) < 3.0, "2X KEEP PITCH: half the length, same pitch (" + juce::String (fKeep, 1) + " Hz)");
        check (std::abs (down.getNumSamples() - n * 2) <= 1 && std::abs (fDown - 110.0) < 2.0, "1/2X tape-style: twice the length, an octave down (" + juce::String (fDown, 1) + " Hz)");
        // the latency is compensated: a click at 1 s lands at 0.5 s at 2x
        juce::AudioBuffer<float> imp (1, (int) sr * 2); imp.clear(); imp.setSample (0, (int) sr, 1.0f);
        juce::AudioBuffer<float> o; ac::changeSpeed (imp, sr, 2.0, false, o);
        int pk = 0; for (int i = 0; i < o.getNumSamples(); ++i) if (std::abs (o.getSample (0, i)) > std::abs (o.getSample (0, pk))) pk = i;
        check (std::abs (pk - (int) (sr / 2)) <= 2, "2X keeps the timing: a hit at 1 s lands at 0.5 s (" + juce::String (pk - (int) (sr / 2)) + " samples off)");
        juce::AudioBuffer<float> o2; ac::changeSpeed (sine, sr, 2.0, false, o2);
        bool same = o2.getNumSamples() == up.getNumSamples();
        for (int i = 0; same && i < up.getNumSamples(); ++i) same = o2.getSample (0, i) == up.getSample (0, i);
        check (same, "SPEED is deterministic (a saved session rebuilds the same audio)");
    }
    // Slices follow the faster vocal: shorter syllables, at least as many.
    {
        auto mk = [] (int speedIdx, bool keep)
        {
            auto p = makeProc(); setParam (*p, "speed", (float) speedIdx); setParam (*p, "keepPitch", keep ? 1.0f : 0.0f); loadVocal (*p, 1, 77); return p;
        };
        auto a = mk (1, false), b = mk (3, false), c = mk (3, true), d = mk (0, false);
        auto avg = [] (ACP& p) { auto s = p.getSnapshot(); double t = 0; for (auto& x : s->slices) t += x.length(); return t / std::max<size_t> ((size_t) 1, s->slices.size()) / s->source->rate; };
        const int na = (int) a->getSnapshot()->slices.size(), nb = (int) b->getSnapshot()->slices.size(), nc = (int) c->getSnapshot()->slices.size();
        check (b->getSnapshot()->speed == 2.0f && avg (*b) < avg (*a) * 0.7 && avg (*c) < avg (*a) * 0.7 && nb >= na - 2 && nc >= na - 2,
               "2X: slices follow the faster vocal (avg " + juce::String (avg (*a) * 1000.0, 0) + " ms -> " + juce::String (avg (*b) * 1000.0, 0) + " ms tape / "
               + juce::String (avg (*c) * 1000.0, 0) + " ms keep pitch; " + juce::String (na) + " -> " + juce::String (nb) + " / " + juce::String (nc) + " slices)");
        check (avg (*d) > avg (*a) * 1.4, "1/2X: longer slices (" + juce::String (avg (*d) * 1000.0, 0) + " ms)");
        check (std::abs (b->getSnapshot()->source->buf.getNumSamples() * 2 - a->getSnapshot()->source->buf.getNumSamples()) <= 2
               && b->getSnapshot()->original->buf.getNumSamples() == a->getSnapshot()->original->buf.getNumSamples(), "2X: the chopped vocal is half as long; the original is kept");
    }
    // In time with the host at 2x and 1/2x (tape + keep pitch), straight + swing.
    {
        int bad = 0, total = 0, missing = 0;
        for (int sp : { 0, 3 })
            for (bool keep : { false, true })
                for (int style : { (int) ac::stutterHouse, (int) ac::ukGarage, (int) ac::techHouse })
                    for (double bpm : { 90.0, 127.5, 174.0 })
                        for (int sync : { (int) ac::syncOff, (int) ac::syncStretch })
                        {
                            auto p = makeProc();
                            setParam (*p, "speed", (float) sp); setParam (*p, "keepPitch", keep ? 1.0f : 0.0f);
                            setParam (*p, "style", (float) style); setParam (*p, "bars", 1); setParam (*p, "swing", 58.0f); setParam (*p, "sync", (float) sync);
                            loadVocal (*p, 1, 77);
                            if (sync == ac::syncStretch) p->ensureStretched (bpm);
                            auto s = p->getSnapshot();
                            std::vector<ac::ChopEngine::Trigger> log; p->engineForTest().log = &log;
                            const double loopBeats = s->pattern.bars * 4.0, bps = bpm / (60.0 * SR);
                            runRealtime (*p, bpm, (juce::int64) std::ceil (2.0 * loopBeats / bps), 480);
                            p->engineForTest().log = nullptr;
                            missing += (int) (2 * s->pattern.events.size()) - (int) log.size();
                            for (auto& t : log)
                            {
                                const int cycle = (int) std::floor (t.ppq / loopBeats + 1e-9);
                                const double e = cycle * loopBeats + ac::tickToBeats (s->pattern.events[(size_t) t.event].tick, 58.0f);
                                if (t.sample != (juce::int64) std::ceil (e * 60.0 / bpm * SR - 1e-6)) ++bad;
                                ++total;
                            }
                        }
        check (bad == 0 && missing == 0 && total > 0, "1/2X and 2X (tape + keep pitch, STRETCH + OFF): " + juce::String (total) + " chops on the grid at 90-174 BPM (off: "
                                                       + juce::String (bad) + ", missed: " + juce::String (missing) + ")");
    }
    // Changing SPEED while playing: re-slices, and the chops carry on on the grid.
    {
        const double bpm = 126.0;
        auto p = makeProc(); setParam (*p, "style", ac::stutterHouse); setParam (*p, "bars", 1); setParam (*p, "sync", ac::syncOff); loadVocal (*p, 1, 77);
        PH ph; ph.bpm = bpm; p->setPlayHead (&ph);
        std::vector<ac::ChopEngine::Trigger> log; p->engineForTest().log = &log;
        juce::AudioBuffer<float> blk (2, 512);
        const auto bar = (juce::int64) std::llround (4.0 * 60.0 / bpm * SR);
        juce::int64 pos = 0; bool changed = false; size_t logAtChange = 0; float after = 0.0f;
        while (pos < 6 * bar)
        {
            if (! changed && pos >= bar + 1000) { setParam (*p, "speed", 3.0f); p->regenerateIfNeeded(); changed = true; logAtChange = log.size(); }
            juce::AudioBuffer<float> b (blk.getArrayOfWritePointers(), 2, 512); juce::MidiBuffer mb;
            ph.ppq = (double) pos * bpm / (60.0 * SR);
            p->processBlock (b, mb);
            if (changed) after = juce::jmax (after, b.getMagnitude (0, 512));
            pos += 512;
        }
        p->setPlayHead (nullptr); p->engineForTest().log = nullptr;
        auto s = p->getSnapshot();
        int bad = 0;
        for (size_t k = logAtChange; k < log.size(); ++k)
        {
            const auto& t = log[k];
            const double loopBeats = s->pattern.bars * 4.0;
            const int cycle = (int) std::floor (t.ppq / loopBeats + 1e-9);
            const double e = cycle * loopBeats + ac::tickToBeats (s->pattern.events[(size_t) t.event].tick, p->apvts.getRawParameterValue ("swing")->load());
            if (t.sample != (juce::int64) std::ceil (e * 60.0 / bpm * SR - 1e-6)) ++bad;
        }
        check (s->speed == 2.0f && log.size() > logAtChange + 8 && bad == 0 && after > 0.01f,
               "SPEED changed while playing: new slices, keeps playing on the grid (" + juce::String ((int) (log.size() - logAtChange)) + " chops after, off: " + juce::String (bad) + ")");
        check (p->undo() && p->getSnapshot()->speed == 1.0f, "UNDO brings 1X back") ;
    }
    // Render = realtime at 2x tape; sessions keep SPEED; pre-1.6 sessions open at 1x.
    {
        const double bpm = 124.0;
        auto a = makeProc(); setParam (*a, "speed", 3.0f); setParam (*a, "keepPitch", 0.0f); setParam (*a, "style", ac::ukGarage); setParam (*a, "space", 0.0f);
        loadVocal (*a, 0, 4242);
        a->ensureStretched (bpm);
        juce::AudioBuffer<float> r; a->render (r, SR, bpm);   // (render = the second pass, so tails wrap)
        auto sa0 = a->getSnapshot();
        const auto cycle1 = (juce::int64) std::ceil (sa0->pattern.bars * 4.0 / (bpm / (60.0 * SR)) - 1e-6);
        const auto rt = runRealtime (*a, bpm, cycle1 + r.getNumSamples(), 512);
        float d2 = 0.0f;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < r.getNumSamples(); ++i) d2 = juce::jmax (d2, std::abs (r.getSample (c, i) - rt.getSample (c, (int) cycle1 + i)));
        check (d2 < 1.0e-6f && r.getMagnitude (0, r.getNumSamples()) > 0.01f, "2X: rendered WAV = what plays (max diff " + juce::String (d2) + ")");
        const float d = 0.0f;
        juce::ignoreUnused (d);
        juce::MemoryBlock st; a->getStateInformation (st);
        auto b = makeProc(); b->setStateInformation (st.getData(), (int) st.getSize());
        auto sa = a->getSnapshot(), sb = b->getSnapshot();
        bool slicesSame = sa->slices.size() == sb->slices.size();
        for (size_t i = 0; slicesSame && i < sa->slices.size(); ++i) slicesSame = sa->slices[i].start == sb->slices[i].start && sa->slices[i].end == sb->slices[i].end;
        juce::AudioBuffer<float> ra, rb; a->render (ra, SR, bpm); b->ensureStretched (bpm); b->render (rb, SR, bpm);
        float dd = ra.getNumSamples() == rb.getNumSamples() ? 0.0f : 1.0f;
        for (int c = 0; c < 2 && dd == 0.0f; ++c) for (int i = 0; i < ra.getNumSamples(); ++i) dd = juce::jmax (dd, std::abs (ra.getSample (c, i) - rb.getSample (c, i)));
        check (sb->speed == 2.0f && slicesSame && sa->pattern == sb->pattern && dd == 0.0f && (int) b->apvts.getRawParameterValue ("speed")->load() == 3,
               "a 2X session reopens identically (slices, pattern, sound; max diff " + juce::String (dd) + ")");
        // A pre-1.6 session: no speed params, no speed property.
        auto o = makeProc(); setParam (*o, "speed", 1.0f); loadVocal (*o, 0, 4242);
        juce::MemoryBlock st2; o->getStateInformation (st2);
        juce::MemoryInputStream in (st2, false); const int magic = in.readInt(), ver = in.readInt(); const auto xs = in.readInt64();
        juce::MemoryBlock xb; in.readIntoMemoryBlock (xb, (size_t) xs); const auto as = in.readInt64(); juce::MemoryBlock ab; in.readIntoMemoryBlock (ab, (size_t) as);
        auto xml = juce::AudioProcessor::getXmlFromBinary (xb.getData(), (int) xb.getSize());
        for (int i = xml->getNumChildElements(); --i >= 0;)
        {
            auto* e = xml->getChildElement (i);
            if (e->getStringAttribute ("id") == "speed" || e->getStringAttribute ("id") == "keepPitch") xml->removeChildElement (e, true);
        }
        if (auto* chop = xml->getChildByName ("Chop")) { chop->removeAttribute ("speed"); chop->removeAttribute ("keepPitch"); }
        juce::MemoryBlock xb2; juce::AudioProcessor::copyXmlToBinary (*xml, xb2);
        juce::MemoryBlock old; { juce::MemoryOutputStream w (old, false); w.writeInt (magic); w.writeInt (ver); w.writeInt64 ((juce::int64) xb2.getSize()); w.write (xb2.getData(), xb2.getSize()); w.writeInt64 ((juce::int64) ab.getSize()); w.write (ab.getData(), ab.getSize()); }
        auto c = makeProc(); setParam (*c, "speed", 3.0f); setParam (*c, "keepPitch", 1.0f);   // even into an instance set to 2X
        c->setStateInformation (old.getData(), (int) old.getSize());
        c->regenerateIfNeeded();
        check (c->getSnapshot()->speed == 1.0f && (int) c->apvts.getRawParameterValue ("speed")->load() == ac::speedNormalIdx
               && c->apvts.getRawParameterValue ("keepPitch")->load() < 0.5f && c->getSnapshot()->pattern == o->getSnapshot()->pattern
               && c->getSnapshot()->source == c->getSnapshot()->original, "a session from before 1.6 opens at 1X with its own pattern");
    }
    // RECORD (side chain) at 2x: the grab is kept as the original, the chops use it at 2x.
    {
        const double rate = 48000.0, bpm = 128.0;
        const auto vocal = readVocal (0, rate);
        auto p = scProc (rate, 512);
        setParam (*p, "bars", 1.0f); setParam (*p, "speed", 3.0f);
        Host h (*p, bpm, 0.5, 512);
        p->armGrab();
        const auto want = (juce::int64) std::llround (2 * 4.0 * 60.0 / bpm * rate);
        juce::AudioBuffer<float> out (2, (int) (want + 3 * rate));   // (starts on the next bar line)
        h.run (vocal, want + (juce::int64) (3 * rate), &out);
        p->serviceGrab();
        auto s = p->getSnapshot();
        check (s->hasAudio() && s->speed == 2.0f && s->original->buf.getNumSamples() == (int) want && std::abs (s->source->buf.getNumSamples() * 2 - (int) want) <= 2,
               "RECORD at 2X: records 2 bars, chops them at 2X");
    }
    std::printf ("\n== 1.6 Drop anywhere ==\n");
    {
        auto p = makeProc();
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        ed->setVisible (true);
        auto* ae = dynamic_cast<AutoChopAudioProcessorEditor*> (ed.get());
        juce::StringArray files { vocalPath (2) };
        bool anyInterest = true;
        for (auto ext : { "wav", "aif", "aiff", "caf", "m4a", "mp3", "flac" }) anyInterest = anyInterest && ae->isInterestedInFileDrag ({ "/x/vocal." + juce::String (ext) });
        check (anyInterest && ! ae->isInterestedInFileDrag ({ "/x/notes.txt" }), "drops: WAV, AIFF, CAF (Logic), M4A, MP3, FLAC");
        ae->fileDragEnter (files, 900, 650);   // over the EXPORT corner, not the screen
        const bool lit = ae->dropHoverForTest();
        ae->filesDropped (files, 900, 650);
        check (lit && ! ae->dropHoverForTest() && p->getSnapshot()->hasAudio() && p->getSnapshot()->name.startsWith ("move-your-body"),
               "a vocal dropped anywhere on the window loads, with the whole window lit while dragging");
        juce::Component* under = ed->getComponentAt (ed->getWidth() - 60, ed->getHeight() - 60);
        auto* tgt = under; while (tgt != nullptr && dynamic_cast<juce::FileDragAndDropTarget*> (tgt) == nullptr) tgt = tgt->getParentComponent();
        check (tgt == ed.get(), "every control passes drops on to the window");
    }
}

#include "Variety.h"

// ── Sales-page video (Sam, 2 Dec 2026): 1920x1080, the 1.6 UI full frame + one caption line ─────────────
// A vocal given on the command line (default our own VocalMaker take-me-higher) at 132 BPM. Every step is a real click on the real editor
// (offscreen); the audio is the processor's own output for the same frames, split at each event so a change lands on
// the sample it happens at. DRAG OUT's file drag is an OS drag (can't run offscreen): drawn as the file leaving the
// tile, and the WAV it would hand over is rendered next to the video. Writes <dir>/frames.mp4, audio.wav, timeline.txt.
namespace pagevid
{
    struct Ev
    {
        double t;
        std::function<void()> act;
        std::function<juce::Point<int>()> at;   // where the cursor clicks (editor coords), or null
        juce::Button* press = nullptr;
        juce::String caption;
    };
    static juce::Path arrow()
    {
        juce::Path p;
        p.startNewSubPath (0, 0); p.lineTo (0, 21); p.lineTo (5, 16); p.lineTo (9, 25); p.lineTo (12.5f, 23.5f);
        p.lineTo (8.5f, 15); p.lineTo (15, 15); p.closeSubPath();
        return p;
    }
    static void drawCursor (juce::Graphics& g, juce::Point<float> pos, float pressAmt, juce::Colour accent, float ring)
    {
        if (ring >= 0.0f && ring < 1.0f)
        {
            const float r = 10.0f + 26.0f * ring;
            g.setColour (accent.withAlpha (0.75f * (1.0f - ring)));
            g.drawEllipse (pos.x - r, pos.y - r, r * 2, r * 2, 3.0f);
        }
        auto p = arrow();
        p.applyTransform (juce::AffineTransform::scale (1.45f * (1.0f - 0.12f * pressAmt)).translated (pos));
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillPath (p, juce::AffineTransform::translation (2, 3));
        g.setColour (juce::Colours::white);
        g.fillPath (p);
        g.setColour (juce::Colours::black);
        g.strokePath (p, juce::PathStrokeType (1.6f));
    }
    // a file being dragged (Finder style): a small page + its name
    static void drawFileChip (juce::Graphics& g, juce::Point<float> pos, const juce::String& name, juce::Font f, float alpha)
    {
        if (alpha <= 0.0f) return;
        const float w = 34 + juce::GlyphArrangement::getStringWidth (f, name) + 18, h = 40;
        juce::Rectangle<float> r (pos.x + 16, pos.y + 18, w, h);
        g.setColour (juce::Colours::black.withAlpha (0.4f * alpha)); g.fillRoundedRectangle (r.translated (2, 4), 7);
        g.setColour (juce::Colour (0xff2a2b30).withAlpha (0.94f * alpha)); g.fillRoundedRectangle (r, 7);
        g.setColour (juce::Colours::white.withAlpha (0.18f * alpha)); g.drawRoundedRectangle (r.reduced (0.5f), 7, 1);
        juce::Path page;   // a page with a folded corner
        const float px = r.getX() + 11, py = r.getY() + 8;
        page.startNewSubPath (px, py); page.lineTo (px + 12, py); page.lineTo (px + 18, py + 6); page.lineTo (px + 18, py + 24); page.lineTo (px, py + 24); page.closeSubPath();
        g.setColour (juce::Colours::white.withAlpha (0.9f * alpha)); g.fillPath (page);
        g.setColour (juce::Colour (0xff2a2b30).withAlpha (alpha));
        for (int i = 0; i < 4; ++i) g.fillRect (px + 3.0f, py + 10.0f + i * 3.5f, i % 2 ? 9.0f : 12.0f, 1.4f);
        g.setFont (f);
        g.setColour (juce::Colours::white.withAlpha (alpha));
        g.drawText (name, r.withTrimmedLeft (36), juce::Justification::centredLeft);
    }
    static float ease (float x) { x = juce::jlimit (0.0f, 1.0f, x); return x * x * (3.0f - 2.0f * x); }

    static void findAll (juce::Component& root, const juce::String& text, juce::Array<juce::TextButton*>& out)
    {
        for (auto* c : root.getChildren())
        {
            if (auto* b = dynamic_cast<juce::TextButton*> (c)) if (b->getButtonText() == text) out.add (b);
            findAll (*c, text, out);
        }
    }
}

// p3d (5 Dec 2026): the same take for the Blender 3D promo, as AutoDrumsTest promo3d does it: clean faceplate frames at 3x
// (cursor, click rings and the file chips painted on, no caption), two more bars after DRAG OUT for the end card, and
// layout.json (raised parts, clicks, captions, when the style list covers the faceplate) for the 3D buttons and knobs.
static void pageVideo (const juce::File& outDir, const juce::File& vocal, const juce::String& shownName, double vocalBpm, bool p3d = false)
{
    using namespace pagevid;
    std::printf (p3d ? "\n== promo3d take ==\n" : "\n== page video (1920x1080) ==\n");
    auto dir = outDir.getChildFile (p3d ? "promo3d" : "page video");
    dir.createDirectory();
    // For a clean MY RHYTHMS column run with CFFIXED_USER_HOME=<an empty folder> (macOS reads ~/Music/99Hertz/AutoChop/Rhythms
    // from there; HOME alone doesn't move it), e.g.  CFFIXED_USER_HOME=/tmp/empty AutoChopTest page <outdir>
    int VW = 1920, VH = 1080;
    constexpr int fps = 30;
    const double sr = SR, bpm = 132.0;   // speed garage / UKG tempo; the vocal is stretched to it (STRETCH)
    const int spf = (int) (sr / fps);
    const juce::Colour accent (0xffff5fa2), silk (0xffe4e5e7);
    const auto med = juce::Typeface::createSystemTypefaceFor (BinaryData::BarlowCondensedMedium_ttf, (size_t) BinaryData::BarlowCondensedMedium_ttfSize);
    auto font = [med] (float size) { return juce::Font (juce::FontOptions (med).withHeight (size)).withExtraKerningFactor (0.04f); };

    auto p = makeProc (hz::LicenceInfo::pro, sr, spf);
    { hz::LicenceInfo li; li.kind = hz::LicenceInfo::pro; p->setLicenceInfo (li); }   // full version, no email on screen
    setParam (*p, "size", 0.0f);   // back to the defaults makeProc changed for the old tests
    { auto* f = p->apvts.getParameter ("fade"); f->setValueNotifyingHost (f->getDefaultValue()); }
    PH ph; ph.bpm = bpm; ph.ppq = 0.0;
    p->setPlayHead (&ph);
    std::unique_ptr<juce::AudioProcessorEditor> edp (p->createEditor());
    auto* ed = dynamic_cast<AutoChopAudioProcessorEditor*> (edp.get());
    ed->setSize (1120, 700);
    ProPanel* pro = nullptr; StyleBrowser* browser = nullptr; DragOutTile* tile = nullptr; StyleScreen* screen = nullptr;
    for (auto* c : ed->getChildren())
    {
        if (auto* x = dynamic_cast<ProPanel*> (c)) pro = x;
        if (auto* x = dynamic_cast<StyleBrowser*> (c)) browser = x;
        if (auto* x = dynamic_cast<DragOutTile*> (c)) tile = x;
        if (auto* x = dynamic_cast<StyleScreen*> (c)) screen = x;
    }
    if (pro != nullptr) pro->setVisible (false);
    auto btn = [ed] (const juce::String& t, int which = 0) -> juce::TextButton*
    {
        juce::Array<juce::TextButton*> a; findAll (*ed, t, a);
        return which < a.size() ? a[which] : nullptr;
    };
    auto* chopB = btn ("CHOP"); auto* sylB = btn ("SYL"); auto* wordB = btn ("WORD"); auto* x2 = btn ("2X"); auto* x1 = btn ("1X");
    auto* keep = btn ("KEEP PITCH"); auto* fillsB = btn ("FILLS"); auto* pitchTab = btn ("PITCH+SPEED"); auto* varyTab = btn ("VARY");
    check (browser && tile && screen && chopB && sylB && wordB && x2 && x1 && keep && fillsB && pitchTab && varyTab, "page video: found every control");

    auto click = [&] (juce::Button* b) { if (b != nullptr && b->onClick) b->onClick(); };
    auto centreOf = [ed] (juce::Component* c) { return ed->getLocalArea (c, c->getLocalBounds()).getCentre(); };
    auto styleRect = [&] (int style)   // StyleBrowser::itemRect
    {
        const float pad = 16.0f, gap = 12.0f, top = 40.0f, rowH = 34.0f;
        const float colW = ((float) browser->getWidth() - 2 * pad - gap * ac::numCategories) / (ac::numCategories + 1);
        const int c = ac::categoryOf (style);
        int row = 0;
        for (int s = 0; s < style; ++s) if (ac::categoryOf (s) == c) ++row;
        return juce::Rectangle<float> (pad + c * (colW + gap), top + 20.0f + row * (rowH + 4.0f), colW, rowH);
    };
    auto pickVia = [&] (int style, bool down)
    {
        const auto pt = styleRect (style).getCentre();
        juce::MouseEvent me (juce::Desktop::getInstance().getMainMouseSource(), pt, {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                             browser, browser, juce::Time::getCurrentTime(), pt, juce::Time::getCurrentTime(), 1, false);
        if (down) browser->mouseDown (me); else browser->mouseMove (me);
    };
    auto styleAt = [&] (int style) { return ed->getLocalArea (browser, styleRect (style).toNearestInt()).getCentre(); };
    auto stretch = [&] { p->ensureStretched (bpm); };

    const double bar = 4.0 * 60.0 / bpm;
    auto B = [bar] (double b) { return b * bar; };
    const int totalBars = p3d ? 24 : 22;   // p3d: the drag out lands, then about two bars under the end card
    const double seconds = totalBars * bar;
    std::vector<Ev> ev;
    juce::Point<int> dropPt;
    juce::String outName;   // the file DRAG OUT hands over
    bool fileOver = false; double dragOutAt = B (20.0);
    juce::String styleLog;
    auto u8 = [] (const char* s) { return juce::String::fromUTF8 (s); };

    // Sam's storyboard (2 Dec): the drop, CHOP, three garage styles, CHOP SIZE, SPEED + KEEP PITCH, FILLS, then the payoff
    // (Deep House by WORD, 4 bars), then DRAG OUT. Every section is heard at real speed; only the cursor is quick.
    auto loadVocal = [&]
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (vocal));
        if (r == nullptr) return;
        juce::AudioBuffer<float> b ((int) juce::jlimit (1u, 2u, r->numChannels), (int) r->lengthInSamples);
        r->read (&b, 0, b.getNumSamples(), 0, true, b.getNumChannels() > 1);
        p->loadAudio (b, r->sampleRate, shownName, {}, 4242u, vocalBpm);   // the name on screen, never the path
    };
    auto style = [&] (double at, int st, const juce::String& cap)
    {
        ev.push_back ({ B (at) - 0.42, [&] { ed->showBrowser (true); }, [&] { return centreOf (screen); }, nullptr, cap });
        ev.push_back ({ B (at) - 0.2, [&, st] { pickVia (st, false); }, [&, st] { return styleAt (st); }, nullptr, {} });
        ev.push_back ({ B (at) - 0.02, [&, st] { pickVia (st, true); stretch(); styleLog << ac::styleName (st) << " / "; }, [&, st] { return styleAt (st); }, nullptr, {} });
    };
    // 1. drop a vocal (UK Garage is picked before, so the first thing heard is a garage chop)
    p->pickStyle (ac::ukGarage);
    ev.push_back ({ 0.0, nullptr, nullptr, nullptr, "Drop a vocal on it." });
    ev.push_back ({ 0.75, [&] { fileOver = true; ed->setDropHover (true); }, nullptr, nullptr, {} });
    ev.push_back ({ B (1.0) - 0.02, [&] { fileOver = false; ed->setDropHover (false); loadVocal(); stretch(); p->uiPlaying.store (true); }, [&] { return dropPt; }, nullptr, {} });
    // 2. CHOP
    ev.push_back ({ B (3.0) - 0.02, [&] { click (chopB); stretch(); }, [&] { return centreOf (chopB); }, chopB, "CHOP: a new pattern." });
    // 3. styles
    style (5.0, ac::speedGarage, "Pick a style.");
    style (7.0, ac::stutterHouse, {});
    // 4. CHOP SIZE (whichever isn't lit first, ending on WORD)
    juce::Button* sizeFirst = nullptr; juce::Button* sizeSecond = nullptr;
    ev.push_back ({ B (9.0) - 0.02, [&] { click (sizeFirst); stretch(); }, [&] { return centreOf (sizeFirst != nullptr ? sizeFirst : (wordB->getToggleState() ? sylB : wordB)); }, nullptr, "CHOP SIZE: syllables or words." });
    ev.push_back ({ B (10.0) - 0.02, [&] { click (sizeSecond); stretch(); }, [&] { return centreOf (sizeSecond != nullptr ? sizeSecond : wordB); }, nullptr, {} });
    // 5. SPEED + KEEP PITCH
    ev.push_back ({ B (10.75), [&] { click (pitchTab); }, [&] { return centreOf (pitchTab); }, nullptr, "SPEED 2X." });
    ev.push_back ({ B (11.0) - 0.02, [&] { click (x2); stretch(); }, [&] { return centreOf (x2); }, nullptr, {} });
    ev.push_back ({ B (12.0) - 0.02, [&] { click (keep); stretch(); }, [&] { return centreOf (keep); }, keep, "KEEP PITCH on: fast, same pitch." });
    ev.push_back ({ B (13.0) - 0.02, [&] { click (keep); stretch(); }, [&] { return centreOf (keep); }, keep, "KEEP PITCH off: the sped-up sound." });
    ev.push_back ({ B (14.0) - 0.02, [&] { click (x1); stretch(); }, [&] { return centreOf (x1); }, nullptr, {} });
    // 6. FILLS on the VARY tab (every 4 bars: bar 16 has one)
    ev.push_back ({ B (14.3), [&] { click (varyTab); }, [&] { return centreOf (varyTab); }, nullptr, "FILLS: a fill every 4 bars." });
    ev.push_back ({ B (14.6), [&] { click (fillsB); stretch(); }, [&] { return centreOf (fillsB); }, fillsB, {} });
    // the payoff: Deep House, chopped by word, 4 bars
    style (16.0, ac::deepHouse, "Deep House, by word.");
    ev.push_back ({ B (16.0) - 0.01, [&] { if (! wordB->getToggleState()) { click (wordB); stretch(); } }, nullptr, nullptr, {} });   // (WORD is held from step 4)
    // 7. DRAG OUT
    ev.push_back ({ dragOutAt, [&] { tile->repaint(); outName = p->suggestedFileName(); }, [&] { return centreOf (tile); }, nullptr, "Drag it out as a WAV." });
    std::sort (ev.begin(), ev.end(), [] (const Ev& a, const Ev& b) { return a.t < b.t; });

    auto mp4 = dir.getChildFile ("frames.mp4");
    mp4.deleteFile();
    if (p3d) { VW = ed->getWidth() * 3; VH = ed->getHeight() * 3; }
    const juce::String cmd = "/opt/homebrew/bin/ffmpeg -loglevel error -y -f rawvideo -pix_fmt bgra -s " + juce::String (VW) + "x" + juce::String (VH)
                             + " -r 30 -i - -c:v libx264 -crf " + (p3d ? "10" : "12") + " -preset medium -pix_fmt yuv420p \"" + mp4.getFullPathName() + "\"";
    FILE* pipe = popen (cmd.toRawUTF8(), "w");
    const int frames = (int) std::ceil (seconds * fps);
    juce::AudioBuffer<float> all (2, frames * spf);
    all.clear();
    const float sc = p3d ? 3.0f : 1.375f;   // 1120x700 -> 1540x963 (p3d: 3360x2100)
    const int ew = juce::roundToInt (ed->getWidth() * sc), eh = juce::roundToInt (ed->getHeight() * sc);
    const int ex = p3d ? 0 : (VW - ew) / 2, ey = p3d ? 0 : 22;
    juce::Array<juce::var> covered;   // p3d: when the style list is open over the faceplate
    double coverFrom = -1.0;
    struct PartSeen { juce::String kind, name; juce::Rectangle<int> rect; double from = -1.0; juce::Array<juce::var> spans; };
    std::map<juce::String, PartSeen> partSeen;   // p3d: every raised part (button, knob) and when it's on screen
    auto sampleParts = [&] (double t)
    {
        std::set<juce::String> now;
        std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
        {
            for (auto* ch : c.getChildren())
            {
                if (! ch->isVisible() || ch == browser) continue;
                const auto r = ed->getLocalArea (ch->getParentComponent(), ch->getBounds());
                juce::String kind, name;
                if (auto* b = dynamic_cast<juce::Button*> (ch); b != nullptr && r.getWidth() >= 16 && r.getHeight() >= 16)
                { kind = b->getProperties().contains ("pill") ? "pill" : "button"; name = b->getButtonText(); }
                else if (auto* sl = dynamic_cast<juce::Slider*> (ch); sl != nullptr && sl->isRotary()) { kind = "knob"; name = sl->getName(); }
                else { walk (*ch); continue; }
                const auto key = kind + "|" + name + "|" + r.toString();
                now.insert (key);
                auto& pv = partSeen[key];
                if (pv.kind.isEmpty()) { pv.kind = kind; pv.name = name; pv.rect = r; }
                if (pv.from < 0.0) pv.from = t;
            }
        };
        walk (*ed);
        for (auto& [key, pv] : partSeen)
            if (pv.from >= 0.0 && now.count (key) == 0) { pv.spans.add (juce::var (juce::Array<juce::var> { pv.from, t })); pv.from = -1.0; }
    };
    auto toFrame = [&] (juce::Point<int> e) { return juce::Point<float> (ex + e.x * sc, ey + e.y * sc); };
    dropPt = ed->getLocalArea (nullptr, ed->getLocalBounds()).getCentre().translated (0, -60);
    juce::Image frame (juce::Image::ARGB, VW, VH, true);
    size_t next = 0;
    juce::String caption, prevCaption, timeline;
    double captionAt = -10.0;
    const juce::Point<float> fileStart = p3d ? juce::Point<float> ((float) VW - 300.0f, (float) VH - 360.0f) : juce::Point<float> ((float) VW - 220.0f, (float) VH - 260.0f);
    juce::Point<float> outEnd;   // set once the vocal is in (the chip has to fit in the frame)
    auto cursorAt = [&] (double t, float& pressAmt, float& ring)
    {
        pressAmt = 0.0f; ring = -1.0f;
        juce::Point<float> from = fileStart; double fromT = -1.0;
        // DRAG OUT: press on the tile, then carry the file out of the window
        if (t > dragOutAt && outEnd.isOrigin())
        {
            const float w = 34 + juce::GlyphArrangement::getStringWidth (font (22.0f), p->suggestedFileName()) + 18;
            const float k3 = p3d ? 1.6f : 1.0f;   // the chip is drawn bigger on the 3x faceplate
            outEnd = { (float) VW - 60.0f * k3 - 16.0f * k3 - w * 1.15f * k3, (float) ey + eh - 70.0f * k3 };   // the whole name stays in frame
        }
        if (t > dragOutAt) { pressAmt = t < dragOutAt + 2.4 ? 1.0f : 0.0f; const float k = ease ((float) ((t - dragOutAt - 0.25) / 1.6)); return toFrame (centreOf (tile)) + (outEnd - toFrame (centreOf (tile))) * k; }
        for (auto& e : ev)
        {
            if (! e.at) continue;
            const auto pt = toFrame (e.at());
            if (e.t <= t)
            {
                from = pt; fromT = e.t;
                if (t - e.t < 0.45) ring = (float) ((t - e.t) / 0.45);
                if (t - e.t < 0.12) pressAmt = 1.0f;
                continue;
            }
            const double start = fromT < 0 ? 0.2 : juce::jmax (fromT + 0.08, e.t - 0.28);   // a quick cursor
            const double dur = fromT < 0 ? 1.2 : 0.0;   // the dropped file glides in slowly
            if (t < start) return from;
            if (e.t - t < 0.06) pressAmt = 1.0f;
            juce::ignoreUnused (dur);
            return from + (pt - from) * ease ((float) ((t - start) / (e.t - 0.06 - start)));
        }
        return from;
    };
    for (int f = 0; f < frames; ++f)
    {
        const double t0 = (double) f / fps, t1 = (double) (f + 1) / fps;
        int done = 0;
        while (done < spf)
        {
            const double tNow = t0 + done / sr;
            if (next < ev.size() && ev[next].t <= tNow + 1e-9)
            {
                auto& e = ev[next++];
                if (sizeFirst == nullptr && e.caption.startsWith ("CHOP SIZE"))
                {
                    const bool sylOn = sylB->getToggleState();
                    sizeFirst = sylOn ? wordB : sylB; sizeSecond = sylOn ? sylB : wordB;
                }
                if (e.act) e.act();
                if (e.caption.isNotEmpty()) { prevCaption = caption; caption = e.caption; captionAt = e.t; }
                timeline << juce::String (e.t, 2) << " s  " << (e.caption.isNotEmpty() ? e.caption : juce::String ("  (click)")) << "\n";
                continue;
            }
            int n = spf - done;
            if (next < ev.size() && ev[next].t < t1) n = juce::jlimit (1, spf - done, (int) std::ceil ((ev[next].t - tNow) * sr));
            juce::AudioBuffer<float> b (2, n); b.clear();
            juce::MidiBuffer m;
            p->processBlock (b, m);
            ph.ppq += n / sr * bpm / 60.0;
            for (int c = 0; c < 2; ++c) all.copyFrom (c, f * spf + done, b, c, 0, n);
            done += n;
        }
        for (auto& e : ev) if (e.press != nullptr)
        {
            if (t0 > e.t - 0.07 && t0 < e.t + 0.12) e.press->setState (juce::Button::buttonDown);
            else if (t0 >= e.t + 0.12 && t0 < e.t + 0.2) e.press->setState (juce::Button::buttonNormal);
        }
        ed->timerCallback();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        if (p3d)
        {
            sampleParts (t0);
            const bool open = browser->isVisible();
            if (open && coverFrom < 0.0) coverFrom = t0;
            if (! open && coverFrom >= 0.0)
            {
                const auto r = ed->getLocalArea (browser, browser->getLocalBounds());
                covered.add (juce::var (juce::Array<juce::var> { coverFrom, t0, r.getX(), r.getY(), r.getWidth(), r.getHeight() }));
                coverFrom = -1.0;
            }
        }
        {
            juce::Graphics g (frame);
            g.fillAll (juce::Colour (0xff0e0f11));
            g.drawImageAt (ed->createComponentSnapshot (ed->getLocalBounds(), true, sc), ex, ey);
            if (! p3d)
            {
                const juce::Rectangle<int> capArea (0, ey + eh + 8, VW, VH - (ey + eh + 8) - 6);
                const float k = juce::jlimit (0.0f, 1.0f, (float) ((t0 - captionAt) / 0.25));
                g.setFont (font (36.0f));
                if (k < 1.0f && prevCaption.isNotEmpty()) { g.setColour (silk.withAlpha (1.0f - k)); g.drawText (prevCaption, capArea, juce::Justification::centred); }
                g.setColour (silk.withAlpha (k));
                g.drawText (caption, capArea, juce::Justification::centred);
            }
            float pressAmt, ring;
            const auto cp = cursorAt (t0, pressAmt, ring);
            if (p3d) g.addTransform (juce::AffineTransform::scale (1.6f, 1.6f, cp.x, cp.y));   // cursor + chips sized for the 3x faceplate
            if (t0 < B (1.0)) drawFileChip (g, cp, shownName, font (22.0f), 1.0f);
            if (t0 > dragOutAt + 0.2 && t0 < dragOutAt + 2.4) drawFileChip (g, cp, outName, font (22.0f), juce::jmin (1.0f, (float) (t0 - dragOutAt - 0.2) / 0.2f));
            drawCursor (g, cp, pressAmt, accent, ring);
        }
        juce::Image::BitmapData bd (frame, juce::Image::BitmapData::readOnly);
        for (int y = 0; y < VH; ++y) fwrite (bd.getLinePointer (y), 4, (size_t) VW, pipe);
    }
    pclose (pipe);
    if (p3d)
    {   // layout.json for Blender: editor px (1x), times in seconds from the take's start
        auto rectVar = [] (juce::Rectangle<int> r) { juce::Array<juce::var> a { r.getX(), r.getY(), r.getWidth(), r.getHeight() }; return juce::var (a); };
        juce::Array<juce::var> parts;
        for (auto& [key, pv] : partSeen)
        {
            if (pv.from >= 0.0) pv.spans.add (juce::var (juce::Array<juce::var> { pv.from, seconds }));
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty ("kind", pv.kind); o->setProperty ("name", pv.name); o->setProperty ("rect", rectVar (pv.rect));
            o->setProperty ("vis", pv.spans);   // [t0, t1] spans it's on screen (tabs swap the controls)
            parts.add (juce::var (o.get()));
        }
        juce::Array<juce::var> clicks, caps;
        for (auto& e : ev)
        {
            if (e.at) { juce::DynamicObject::Ptr o = new juce::DynamicObject(); auto pt = e.at(); o->setProperty ("t", e.t); o->setProperty ("x", pt.x); o->setProperty ("y", pt.y); clicks.add (juce::var (o.get())); }
            if (e.caption.isNotEmpty()) { juce::DynamicObject::Ptr o = new juce::DynamicObject(); o->setProperty ("t", e.t); o->setProperty ("text", e.caption); caps.add (juce::var (o.get())); }
        }
        juce::DynamicObject::Ptr L = new juce::DynamicObject();
        L->setProperty ("editor", juce::Array<juce::var> { ed->getWidth(), ed->getHeight() });
        L->setProperty ("scale", sc); L->setProperty ("fps", fps); L->setProperty ("seconds", seconds); L->setProperty ("bpm", bpm);
        L->setProperty ("bar", bar); L->setProperty ("stopAt", dragOutAt + 2.4);
        L->setProperty ("covered", covered);   // [t0, t1, x, y, w, h]: the style list open over the faceplate
        L->setProperty ("parts", parts); L->setProperty ("clicks", clicks); L->setProperty ("captions", caps);
        dir.getChildFile ("layout.json").replaceWithText (juce::JSON::toString (juce::var (L.get())));
    }
    {
        auto wav = dir.getChildFile ("audio.wav");
        wav.deleteFile();
        std::unique_ptr<juce::OutputStream> os (wav.createOutputStream());
        juce::WavAudioFormat fmt;   // 32-bit float: the finish script sets the level
        auto w = fmt.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sr).withNumChannels (2).withBitsPerSample (32));
        if (w) w->writeFromAudioSampleBuffer (all, 0, all.getNumSamples());
    }
    {   // the WAV DRAG OUT hands over at that moment
        juce::String err;
        p->renderToFile (dir.getChildFile ("drag out - " + p->suggestedFileName()), err);
    }
    timeline << "styles: UK Garage (picked before the drop) / " << styleLog << "\n";
    dir.getChildFile ("timeline.txt").replaceWithText (timeline);
    std::printf ("%s", timeline.toRawUTF8());
    float peak = all.getMagnitude (0, all.getNumSamples());
    check (mp4.getSize() > 100000 && peak > 0.05f, "page video: frames + audio written (peak " + juce::String (peak, 2) + ", " + juce::String (seconds, 1) + " s)");
    edp = nullptr;
    p->setPlayHead (nullptr);
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    if (argc > 2 && juce::String (argv[1]) == "clickscan") { variety::clickScan (juce::String (argv[2]).getIntValue(), argc > 3 ? juce::String (argv[3]).getFloatValue() : 0.0f); return 0; }
    if (argc > 1 && juce::String (argv[1]) == "slicesdbg")
    {
        for (int v = 0; v < 3; ++v)
            for (int size = 0; size < 3; ++size)
            {
                auto p = makeProc(); setParam (*p, "size", (float) size); loadVocal (*p, v, 1);
                auto s = p->getSnapshot(); const double r = s->source->rate;
                std::printf ("%s size %d (%.2fs, %.1f bpm): ", vocalNames[v], size, s->source->buf.getNumSamples() / r, s->loopBpm);
                for (auto& x : s->slices) std::printf ("[%.2f-%.2f] ", x.start / r, x.end / r);
                std::printf ("\n");
            }
        return 0;
    }
    if (argc > 1 && juce::String (argv[1]) == "variety")
    {
        const juce::File d (argc > 2 ? juce::String (argv[2]) : juce::File::getCurrentWorkingDirectory().getFullPathName());
        variety::run (d, false); variety::run (d, true); variety::wavs (d, false); variety::wavs (d, true); return 0;
    }
    if (argc > 1 && juce::String (argv[1]) == "debugclick") { debugClick(); return 0; }
    // the 1920x1080 sales-page video:  AutoChopTest page <outdir> [vocal file] [name shown on screen] [vocal BPM]
    // (default: our own take-me-higher; Sam's page take reads a Splice vocal from its own folder, never copied here)
    if (argc > 2 && juce::String (argv[1]) == "page")
    {
        pageVideo (juce::File (juce::String (argv[2])), argc > 3 ? juce::File (juce::String (argv[3])) : juce::File (vocalPath (0)),
                   argc > 4 ? juce::String (argv[4]) : juce::String (vocalFiles[0]), argc > 5 ? juce::String (argv[5]).getDoubleValue() : 128.0);
        return failures == 0 ? 0 : 1;
    }
    // the same take as faceplate frames for the 3D promo (Blender):  AutoChopTest promo3d <outdir> [vocal file] [name] [vocal BPM]
    if (argc > 2 && juce::String (argv[1]) == "promo3d")
    {
        pageVideo (juce::File (juce::String (argv[2])), argc > 3 ? juce::File (juce::String (argv[3])) : juce::File (vocalPath (0)),
                   argc > 4 ? juce::String (argv[4]) : juce::String (vocalFiles[0]), argc > 5 ? juce::String (argv[5]).getDoubleValue() : 128.0, true);
        return failures == 0 ? 0 : 1;
    }
    if (argc > 1 && juce::String (argv[1]) == "sync") { syncTests(); return failures == 0 ? 0 : 1; }
    if (argc > 1 && juce::String (argv[1]) == "grid") { gridTests(); return failures == 0 ? 0 : 1; }
    if (argc > 2 && juce::String (argv[1]) == "speedwavs") { variety::speedWavs (juce::File (juce::String (argv[2]))); return 0; }
    if (argc > 1 && juce::String (argv[1]) == "v16") { v16Tests(); return failures == 0 ? 0 : 1; }
    if (argc > 1 && juce::String (argv[1]) == "v15") { v15Tests(); return failures == 0 ? 0 : 1; }
    if (argc > 1 && juce::String (argv[1]) == "v14") { v14Tests (juce::File::getSpecialLocation (juce::File::tempDirectory)); return failures == 0 ? 0 : 1; }
    if (argc > 1 && juce::String (argv[1]) == "latedbg")
    {
        const double rate = 48000.0, bpm = 124.0;
        const auto bar = (juce::int64) std::llround (4.0 * 60.0 / bpm * rate);
        for (int cfg = 0; cfg < 4; ++cfg)
        {
            auto mk = [&]
            {
                auto p = makeProc (hz::LicenceInfo::pro, rate, 512);
                setParam (*p, "style", ac::stutterHouse); setParam (*p, "space", 0); setParam (*p, "size", ac::sizeWord); setParam (*p, "fade", cfg & 1 ? 60.0f : 0.0f);
                setParam (*p, "sync", cfg & 2 ? ac::syncOff : ac::syncStretch);
                loadVocal (*p, 0, 77); p->regenerateIfNeeded(); p->ensureStretched (bpm);
                return p;
            };
            auto d = mk(), e = mk();
            const auto full = playFrom (*d, bpm, 0.0, 8 * bar);
            for (double st : { 20.0, 21.3 })
            {
                auto e2 = mk();
                const auto late = playFrom (*e2, bpm, st, 2 * bar);
                const int off = (int) std::llround (st * 60.0 / bpm * rate);
                int fdd = -1; float mx = 0;
                for (int i = (int) (0.1 * rate); i < late.getNumSamples(); ++i) { const float dd = std::abs (late.getSample (0, i) - full.getSample (0, off + i)); mx = juce::jmax (mx, dd); if (dd > 1e-5f && fdd < 0) fdd = i; }
                std::printf ("fade %d sync %s start %.1f: max %.6f first at beat %.3f\n", cfg & 1 ? 60 : 0, cfg & 2 ? "OFF" : "STRETCH", st, mx, st + fdd / (60.0 / bpm * rate));
            }
        }
        return 0;
    }
    if (argc > 1 && juce::String (argv[1]) == "formantdbg")
    {
        const double sr = 48000.0;
        juce::AudioBuffer<float> nz (1, (int) sr * 3); juce::Random rr (1);
        float a1 = 0, a2 = 0;
        const double rr_ = std::exp (-juce::MathConstants<double>::pi * 120.0 / sr), th = juce::MathConstants<double>::twoPi * 1000.0 / sr;
        for (int i = 0; i < nz.getNumSamples(); ++i) { const float x = rr.nextFloat() - 0.5f; const float y = x + (float) (2 * rr_ * std::cos (th)) * a1 - (float) (rr_ * rr_) * a2; a2 = a1; a1 = y; nz.setSample (0, i, y * 0.05f); }
        for (double st : { 0.0, 12.0, -12.0, 5.0 })
        {
            juce::AudioBuffer<float> o; ac::formantShift (nz, sr, st, o);
            std::printf ("shift %+.0f: peak %.0f Hz  rms in %.4f out %.4f\n", st, envelopePeak (o, sr, 300.0, 4000.0), nz.getRMSLevel (0, 0, nz.getNumSamples()), o.getRMSLevel (0, 0, o.getNumSamples()));
        }
        return 0;
    }
    if (argc > 2 && juce::String (argv[1]) == "legacy") { legacy (juce::File (juce::String (argv[2]))); return 0; }
    if (argc > 2 && juce::String (argv[1]) == "demos") { demos (juce::File (juce::String (argv[2]))); sizeDemos (juce::File (juce::String (argv[2])).getChildFile ("05 chop size")); return failures == 0 ? 0 : 1; }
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
    sizeTests();
    fadeTests();
    realtimeTests();
    syncTests();
    swapTests (outDir);
    v14Tests (outDir);
    v15Tests();
    v16Tests();
    editorFuzz();
    if (! quick) { demos (outDir.getChildFile ("demos")); sizeDemos (outDir.getChildFile ("demos").getChildFile ("05 chop size")); v14Demos (outDir.getChildFile ("demos").getChildFile ("06 new in 1.4")); }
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
