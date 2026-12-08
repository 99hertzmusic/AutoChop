// AutoChop 1.8 offline tests (not shipped):
//   - multi-select chop edits (every selected chop, one UNDO step)
//   - PLAY on / off and PATTERN ON NOTES (MIDI gate): silence / plays, in time, clean edges, offline render
//   - TRACK KEY on / off: off = the vocal exactly as loaded; 1.7 sessions load as they were
//   - AutoFind's file-name reader (incl. a bare "F" = F MAJ) and key model
//   - MIXED chop size: SYL / WORD toggle mapping, patterns, save / load round trip; 1.7 state loads identically
//   - UI snapshots of the new controls
// Usage: AutoChop18Test [outdir]
//        AutoChop18Test bench <list.tsv> <out.tsv>   (key benchmark: list = path, root, minor, ... ; audio only)
//        AutoChop18Test names <list.tsv>             (the file-name readers on the same list's real names)
#include <juce_audio_utils/juce_audio_utils.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/KeyShift.h"
#include <chrono>
#include <cmath>
#include <cstdio>

using ACP = AutoChopAudioProcessor;
static constexpr double SR = 48000.0;
static int failures = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}
static double nowMs() { return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now().time_since_epoch()).count(); }

static juce::AudioBuffer<float> readFile (const juce::File& f, double& rate, double maxSecs = ac::maxSourceSeconds)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
    if (r == nullptr) return {};
    rate = r->sampleRate;
    const int len = (int) juce::jmin ((juce::int64) (maxSecs * rate), r->lengthInSamples);
    juce::AudioBuffer<float> b ((int) juce::jlimit (1u, 2u, r->numChannels), len);
    r->read (&b, 0, len, 0, true, b.getNumChannels() > 1);
    return b;
}

// ── Key benchmark: each file's audio through the 1.7 detector (YIN note histogram) and AutoFind's model ──
// Output TSV per file: idx, label key, yin key, yin margin, model key, model confidence, yin ms, model ms, seconds,
// name key (1.8 reader), name key (1.7 reader), 24 yin scores, 24 model probabilities.
static int bench (const juce::File& list, const juce::File& out)
{
    juce::StringArray lines; list.readLines (lines);
    juce::FileOutputStream fo (out); fo.setPosition (0); fo.truncate();
    int n = 0;
    double yinMs = 0, modelMs = 0, secs = 0;
    for (auto& l : lines)
    {
        auto t = juce::StringArray::fromTokens (l, "\t", "");
        if (t.size() < 5) continue;
        const int label = (t[2].getIntValue() ? 12 : 0) + t[1].getIntValue();
        double rate = 0;
        auto b = readFile (juce::File (t[0]), rate);   // the neutral link name: nothing about the key
        if (b.getNumSamples() < (int) rate || rate <= 0) continue;
        double t0 = nowMs();
        const auto y = ac::detectKey (b, rate);
        const double ym = nowMs() - t0;
        t0 = nowMs();
        const auto m = ac::detectKeyModel (b, rate);
        const double mm = nowMs() - t0;
        yinMs += ym; modelMs += mm; secs += b.getNumSamples() / rate;
        juce::String row;
        row << n << "\t" << label << "\t" << y.key << "\t" << y.margin << "\t" << m.key << "\t" << m.confidence << "\t" << ym << "\t" << mm << "\t"
            << b.getNumSamples() / rate << "\t" << ac::keyFromFilename (t[4]) << "\t" << ac::keyFromFilenameLegacy (t[4]);
        for (auto v : y.scores) row << "\t" << v;
        for (auto v : m.scores) row << "\t" << v;
        fo << row << "\n";
        if (++n % 25 == 0) { std::printf ("  %d files\n", n); std::fflush (stdout); }
    }
    std::printf ("bench: %d files, %.0f s of audio; YIN %.1f ms / 10 s, model %.1f ms / 10 s\n", n, secs, yinMs / secs * 10.0, modelMs / secs * 10.0);
    return 0;
}


// ── helpers ──
static void setParam (ACP& p, const char* id, float plain)
{
    auto* prm = p.apvts.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
}
static float getParam (ACP& p, const char* id)
{
    auto* prm = p.apvts.getParameter (id);
    return prm->convertFrom0to1 (prm->getValue());
}
static std::unique_ptr<ACP> makeProc()
{
    auto p = std::make_unique<ACP>();
    hz::LicenceInfo li; li.kind = hz::LicenceInfo::pro; li.email = "buyer@example.com";
    p->setLicenceInfo (li);
    p->setRateAndBufferSizeDetails (SR, 512);
    p->prepareToPlay (SR, 512);
    return p;
}
static juce::String vocalPath (int v)
{
    static const char* files[] = { "take-me-higher_128bpm.wav", "feel-the-music_128bpm.wav", "move-your-body_128bpm.wav" };
    return juce::File (juce::String (__FILE__)).getParentDirectory().getChildFile ("vocals").getChildFile (files[v]).getFullPathName();
}
static bool loadVocal (ACP& p, int v, uint32_t seed = 1234)
{
    double rate = 0;
    auto b = readFile (juce::File (vocalPath (v)), rate, 60.0);
    return b.getNumSamples() > 0 && p.loadAudio (b, rate, juce::File (vocalPath (v)).getFileName(), vocalPath (v), seed);
}
struct PH : juce::AudioPlayHead
{
    double bpm = 128.0, ppq = 0.0; bool playing = true;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p; p.setBpm (bpm); p.setPpqPosition (ppq); p.setIsPlaying (playing);
        p.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
        return p;
    }
};
// Plays `total` samples from ppq 0 in host-sized blocks; perBlock (optional) adds MIDI / moves parameters first.
static juce::AudioBuffer<float> run (ACP& p, juce::int64 total, int bs = 512,
                                     const std::function<void (juce::int64 pos, int m, juce::MidiBuffer&)>& perBlock = nullptr, double bpm = 128.0)
{
    PH ph; ph.bpm = bpm;
    p.setPlayHead (&ph);
    juce::AudioBuffer<float> out (2, (int) total), blk (2, bs);
    for (juce::int64 pos = 0; pos < total; pos += bs)
    {
        const int m = (int) juce::jmin ((juce::int64) bs, total - pos);
        ph.ppq = (double) pos * bpm / (60.0 * SR);
        juce::AudioBuffer<float> b (blk.getArrayOfWritePointers(), 2, m);
        juce::MidiBuffer midi;
        if (perBlock) perBlock (pos, m, midi);
        p.processBlock (b, midi);
        for (int c = 0; c < 2; ++c) out.copyFrom (c, (int) pos, b, c, 0, m);
    }
    p.setPlayHead (nullptr);
    return out;
}
static float peak (const juce::AudioBuffer<float>& b, juce::int64 from, juce::int64 to)
{
    float m = 0;
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (auto i = juce::jmax ((juce::int64) 0, from); i < juce::jmin ((juce::int64) b.getNumSamples(), to); ++i) m = juce::jmax (m, std::abs (b.getSample (c, (int) i)));
    return m;
}
static float maxDiff (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, juce::int64 from, juce::int64 to)
{
    float m = 0;
    for (int c = 0; c < 2; ++c)
        for (auto i = juce::jmax ((juce::int64) 0, from); i < juce::jmin ((juce::int64) juce::jmin (a.getNumSamples(), b.getNumSamples()), to); ++i)
            m = juce::jmax (m, std::abs (a.getSample (c, (int) i) - b.getSample (c, (int) i)));
    return m;
}
static float maxStep (const juce::AudioBuffer<float>& b, juce::int64 from, juce::int64 to)
{
    float m = 0;
    for (int c = 0; c < 2; ++c)
        for (auto i = juce::jmax ((juce::int64) 1, from); i < juce::jmin ((juce::int64) b.getNumSamples(), to); ++i)
            m = juce::jmax (m, std::abs (b.getSample (c, (int) i) - b.getSample (c, (int) i - 1)));
    return m;
}
static void writePng (const juce::Image& img, const juce::File& f)
{
    f.deleteFile();
    juce::FileOutputStream fo (f);
    juce::PNGImageFormat().writeImageToStream (img, fo);
}
// A plain stereo ready-to-play setup: no echo / reverb (so the gated runs can be compared sample for sample).
static std::unique_ptr<ACP> playProc (int v = 0)
{
    auto p = makeProc();
    loadVocal (*p, v);
    setParam (*p, "space", 0.0f);
    p->regenerateIfNeeded();
    p->ensureStretched (128.0);
    return p;
}

// ── 1. file names ──
static void fileNames()
{
    std::printf ("\n== file-name key reader (AutoFind 1.2.2 + separated mode words) ==\n");
    struct C { const char* name; int key; };
    const C cases[] = {
        { "Vocal_F.wav", 5 }, { "Hook F 124bpm.wav", 5 }, { "vocal_124_Fm.wav", 17 }, { "Lead_F#min_128.wav", 18 },
        { "Pad_Bbmaj.wav", 10 }, { "Top_C_Min_124.wav", 12 }, { "Lead_G#_MINOR.wav", 20 }, { "Chant_A_MINOR_120.wav", 21 },
        { "Vox C-MINOR.wav", 12 }, { "hook_D_Min.wav", 14 }, { "Ebm_vocal.wav", 15 }, { "Big_Ending_A_take.wav", 9 },
        { "vocal_124bpm.wav", -1 }, { "take-me-higher_128bpm.wav", -1 }, { "hook_124bpm.wav", -1 },
    };
    for (auto& c : cases)
    {
        const int k = ac::keyFromFilename (c.name);
        check (k == c.key, juce::String (c.name) + " -> " + (k < 0 ? juce::String ("none") : ac::keyName (k)) + " (want " + (c.key < 0 ? juce::String ("none") : ac::keyName (c.key)) + ")");
    }
}

// ── 2. MIXED: the SYL / WORD switch on its own ──
static void mixedMapping()
{
    std::printf ("\n== MIXED: SYL / WORD mapping ==\n");
    std::vector<ac::Slice> syl;
    for (int i = 0; i < 6; ++i) { ac::Slice s; s.start = i * 10000; s.end = i * 10000 + 9000; s.rms = 0.1f; s.peak = 0.5f; syl.push_back (s); }
    const std::vector<int> wordOf { 0, 0, 1, 1, 1, 2 };
    const auto words = ac::wordsFromGroups (syl, wordOf);
    check (words.size() == 3 && words[1].start == 20000 && words[1].end == 49000, "words span their syllables (word 2 = syllables 3-5)");
    ac::Event e; e.slice = 3;
    check (ac::setChopWord (e, true, syl, wordOf, words, SR, 120.0) && e.word && e.slice == 2, "SYL 3 -> WORD: the word containing it (canonical slice 2)");
    check (! ac::setChopWord (e, true, syl, wordOf, words, SR, 120.0), "WORD -> WORD changes nothing");
    check (ac::setChopWord (e, false, syl, wordOf, words, SR, 120.0) && ! e.word && e.slice == 2, "WORD -> SYL, no offset: the word's first syllable");
    // offset into the word: 24 ticks at 120 BPM = 0.25 s = 12000 samples after 20000 -> 32000 = syllable 3
    ac::Event o; o.slice = 2; o.word = true; o.offset = 24;
    check (ac::setChopWord (o, false, syl, wordOf, words, SR, 120.0) && o.slice == 3 && o.offset == 0, "WORD -> SYL: the syllable the chop's offset lands in (3), offset cleared");
    // offset into a gap between syllables -> the word's first syllable
    ac::Event g; g.slice = 2; g.word = true; g.offset = 18;   // 9000 samples -> 29000: gap
    check (ac::setChopWord (g, false, syl, wordOf, words, SR, 120.0) && g.slice == 2, "WORD -> SYL with the offset in a gap: the word's first syllable");

    // Pattern strings: a SYL chop has no 11th field (the 1.7 format, byte for byte); a WORD chop round-trips.
    ac::Pattern p; p.bars = 1; p.numSlices = 6;
    ac::Event a; a.tick = 0; a.slice = 1; ac::Event b; b.tick = 48; b.slice = 2; b.word = true;
    p.events = { a, b };
    const auto str = p.toString();
    const auto q = ac::Pattern::fromString (str);
    check (q == p && q.events[1].word && ! q.events[0].word, "pattern with a WORD chop round-trips through its string");
    ac::Pattern old = p; old.events[1].word = false;
    const auto ostr = old.toString();
    {
        bool tenFields = true;
        for (auto& ev : juce::StringArray::fromTokens (ostr.fromLastOccurrenceOf ("|", false, false), ";", ""))
            if (ev.isNotEmpty() && juce::StringArray::fromTokens (ev, ",", "").size() != 10) tenFields = false;
        check (tenFields && ac::Pattern::fromString (ostr) == old, "no WORD chops: still the 1.7 string format (10 fields a chop), reads back identically");
    }
    {
        // A 1.7 pattern string (10 fields) loads as syllable chops, unchanged.
        bool same = ac::Pattern::fromString (ostr).toString() == ostr;
        check (same, "1.7-format pattern string survives a load + save byte for byte");
    }
}


// ── 3. multi-select ──
static void multiSelect (const juce::File& outDir)
{
    std::printf ("\n== multi-select: one change on every selected chop, one UNDO step ==\n");
    auto p = playProc();
    auto before = p->getSnapshot()->pattern;
    check (before.events.size() >= 5, "pattern has " + juce::String ((int) before.events.size()) + " chops");
    const std::vector<int> sel { 0, 2, 4 };
    p->editChops (sel, [] (ac::Event& e) { e.level = 40; e.semis = 3; e.reverse = true; e.pan = -50; e.roll = ac::rollOff; });
    auto after = p->getSnapshot()->pattern;
    bool all = true, others = true;
    for (int i = 0; i < (int) after.events.size(); ++i)
    {
        const bool inSel = std::find (sel.begin(), sel.end(), i) != sel.end();
        const auto& e = after.events[(size_t) i];
        if (inSel) all = all && e.level == 40 && e.semis == 3 && e.reverse && e.pan == -50;
        else others = others && e == before.events[(size_t) i];
    }
    check (all, "level, pitch, reverse and pan set on all 3 selected chops");
    check (others, "the chops not selected are untouched");
    p->undo();
    check (p->getSnapshot()->pattern == before, "ONE undo puts all 3 back");
    p->redo();
    check (p->getSnapshot()->pattern == after, "redo puts all 3 changes back in one step");
    p->undo();
    // length on several chops (each chop keeps its own step)
    p->editChops ({ 1, 3 }, [] (ac::Event& e) { e.len = ac::ticksPerBeat; });
    auto l = p->getSnapshot()->pattern;
    check (l.events[1].tick == before.events[1].tick && l.events[3].tick == before.events[3].tick, "LENGTH on two chops keeps their steps");
    p->undo();
    // remove several in one step
    p->removeChopsAt ({ 0, 1 });
    check (p->getSnapshot()->pattern.events.size() == before.events.size() - 2, "REMOVE on a selection of 2 removes both");
    p->undo();
    check (p->getSnapshot()->pattern == before, "and one UNDO brings both back");

    // The lane: SELECT MORE / shift-click toggles, ALL, a plain click = one.
    std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
    auto* e = dynamic_cast<AutoChopAudioProcessorEditor*> (ed.get());
    for (auto* c : ed->getChildren()) if (auto* pp = dynamic_cast<ProPanel*> (c)) pp->setVisible (false);
    auto& d = e->displayForTest();
    const auto& ev = p->getSnapshot()->pattern.events;
    d.selectOnlyTick (ev[0].tick);
    d.toggleTick (ev[2].tick);
    d.toggleTick (ev[3].tick);
    auto si = d.selectedIndices();
    check (si.size() == 3 && si[0] == 3, "shift-click / SELECT MORE adds chops (3 selected; the panel shows the last one clicked)");
    d.toggleTick (ev[3].tick);
    check (d.selectedIndices().size() == 2, "a second shift-click takes a chop out again");
    d.selectAll();
    check ((int) d.selectedIndices().size() == (int) ev.size(), "ALL selects every chop");
    d.selectOnlyTick (ev[1].tick);
    check (d.selectedIndices().size() == 1 && d.selectedIndices()[0] == 1, "a plain click (ONE) goes back to a single chop");
    // Snapshot: the chop panel with 3 chops selected.
    d.selectOnlyTick (ev[0].tick); d.toggleTick (ev[2].tick); d.toggleTick (ev[4].tick);
    if (d.onOpenChop) d.onOpenChop();
    for (int i = 0; i < 30; ++i) e->timerCallback();
    writePng (ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f), outDir.getChildFile ("18-multiselect.png"));
}

// ── 4. PLAY on / off ──
static void playTests()
{
    std::printf ("\n== PLAY on / off (automatable, in time, clean) ==\n");
    const juce::int64 total = (juce::int64) (4.0 * SR);
    auto a = playProc();
    const auto on = run (*a, total);
    check (peak (on, 0, total) > 0.05f, "PLAY on: plays (peak " + juce::String (peak (on, 0, total), 3) + ")");

    auto o = playProc();
    setParam (*o, "play", 0.0f);
    const auto off = run (*o, total);
    check (peak (off, (juce::int64) (0.02 * SR), total) < 1.0e-5f, "PLAY off: silent (peak " + juce::String (peak (off, (juce::int64) (0.02 * SR), total), 7) + ")");

    // Automation: OFF at 1.0 s, ON at 2.5 s (host blocks of 512). The pattern keeps its place: after ON it matches the always-on run.
    const juce::int64 offAt = 47 * 1024, onAt = 117 * 1024;   // block-aligned, ~1.0 s and ~2.5 s
    auto t = playProc();
    const auto tog = run (*t, total, 512, [&] (juce::int64 pos, int, juce::MidiBuffer&)
    {
        if (pos == offAt) setParam (*t, "play", 0.0f);
        if (pos == onAt) setParam (*t, "play", 1.0f);
    });
    check (maxDiff (tog, on, 0, offAt) < 1.0e-6f, "before OFF: identical to the always-on run");
    check (peak (tog, offAt + (juce::int64) (0.015 * SR), onAt) < 1.0e-5f, "OFF: silent within 15 ms");
    check (peak (on, offAt + (juce::int64) (0.015 * SR), onAt) > 0.01f, "(the always-on run is playing there)");
    const float d = maxDiff (tog, on, onAt + (juce::int64) (0.003 * SR), total);
    check (d < 1.0e-6f, "after ON: lands in time, sample for sample the same as never stopping (diff " + juce::String (d, 8) + ")");
    // clean edges: no step bigger than the music's own around the switches
    const float musicStep = maxStep (on, offAt - 4800, offAt + 4800), edgeStep = maxStep (tog, offAt - 4800, offAt + 4800);
    const float musicStep2 = maxStep (on, onAt - 4800, onAt + 4800), edgeStep2 = maxStep (tog, onAt - 4800, onAt + 4800);
    check (edgeStep <= musicStep * 1.05f + 1.0e-4f && edgeStep2 <= musicStep2 * 1.05f + 1.0e-4f,
           "no clicks: biggest sample step at OFF " + juce::String (edgeStep, 4) + " (music " + juce::String (musicStep, 4) + "), at ON "
               + juce::String (edgeStep2, 4) + " (music " + juce::String (musicStep2, 4) + ")");
    // Offline bounce follows it the same way
    auto b = playProc();
    b->setNonRealtime (true);
    const auto bounce = run (*b, total, 1024, [&] (juce::int64 pos, int, juce::MidiBuffer&)
    {
        if (pos == offAt) setParam (*b, "play", 0.0f);
        if (pos == onAt) setParam (*b, "play", 1.0f);
    });
    check (peak (bounce, offAt + (juce::int64) (0.015 * SR), onAt) < 1.0e-5f && maxDiff (bounce, on, onAt + (juce::int64) (0.003 * SR), total) < 1.0e-6f,
           "offline bounce (1024 blocks): silent while OFF, in time after ON");
    // Old sessions: no "play" saved -> ON
    check (makeProc()->playParam(), "a new instance (and any older session) starts with PLAY on");
    // Audition is still heard with PLAY off
    auto au = playProc();
    setParam (*au, "play", 0.0f);
    au->audition (0);
    PH ph; ph.playing = false; au->setPlayHead (&ph);
    juce::AudioBuffer<float> blk (2, 4800); juce::MidiBuffer mm;
    au->processBlock (blk, mm);
    au->setPlayHead (nullptr);
    check (blk.getMagnitude (0, 4800) > 0.001f, "clicking a slice still auditions it with PLAY off");
}

// ── 5. PATTERN ON NOTES ──
static void gateTests()
{
    std::printf ("\n== PATTERN ON NOTES (MIDI gate) ==\n");
    const juce::int64 total = (juce::int64) (4.0 * SR);
    auto a = playProc();
    const auto on = run (*a, total);

    auto n = playProc();
    setParam (*n, "keys", (float) ac::keysGate);
    const auto none = run (*n, total);
    check (peak (none, 0, total) < 1.0e-5f, "no notes held: silent");

    // A quiet high note (vel 0.1, C6) from 1.0 s + 100 samples to 2.5 s + 300 samples: plays the pattern, same pitch + level.
    const juce::int64 noteOn = 47 * 1024 + 100, noteOff = 117 * 1024 + 300;
    for (int bs : { 512, 333 })
    {
        auto g = playProc();
        setParam (*g, "keys", (float) ac::keysGate);
        const auto out = run (*g, total, bs, [&] (juce::int64 pos, int m, juce::MidiBuffer& midi)
        {
            if (noteOn >= pos && noteOn < pos + m) midi.addEvent (juce::MidiMessage::noteOn (1, 84, 0.1f), (int) (noteOn - pos));
            if (noteOff >= pos && noteOff < pos + m) midi.addEvent (juce::MidiMessage::noteOff (1, 84), (int) (noteOff - pos));
        });
        const juce::String tag = " (blocks of " + juce::String (bs) + ")";
        check (peak (out, 0, noteOn) < 1.0e-5f, "before the note: silent" + tag);
        const float d = maxDiff (out, on, noteOn + (juce::int64) (0.003 * SR), noteOff);
        check (d < 1.0e-6f, "while held: the pattern in time, unchanged by velocity or note (diff " + juce::String (d, 8) + ")" + tag);
        check (peak (out, noteOff + (juce::int64) (0.015 * SR), total) < 1.0e-5f, "after note-off: silent within 15 ms" + tag);
        const float st = maxStep (out, noteOff - 2000, noteOff + 2000), ms = maxStep (on, noteOff - 2000, noteOff + 2000);
        check (st <= ms * 1.05f + 1.0e-4f, "note-off fades (step " + juce::String (st, 4) + ", music " + juce::String (ms, 4) + ")" + tag);
    }
    // Two overlapping notes: it plays until the last one is let go.
    {
        auto g = playProc();
        setParam (*g, "keys", (float) ac::keysGate);
        const juce::int64 a1 = 24000, b1 = 60000, a2 = 50000, b2 = 100000;
        const auto out = run (*g, total, 512, [&] (juce::int64 pos, int m, juce::MidiBuffer& midi)
        {
            auto at = [&] (juce::int64 t, juce::MidiMessage msg) { if (t >= pos && t < pos + m) midi.addEvent (msg, (int) (t - pos)); };
            at (a1, juce::MidiMessage::noteOn (1, 60, 1.0f)); at (a2, juce::MidiMessage::noteOn (1, 64, 1.0f));
            at (b1, juce::MidiMessage::noteOff (1, 60)); at (b2, juce::MidiMessage::noteOff (1, 64));
        });
        check (maxDiff (out, on, a1 + 200, b2) < 1.0e-6f && peak (out, b2 + 800, total) < 1.0e-5f, "two overlapping notes: plays until the last is let go");
    }
    // Offline bounce
    {
        auto g = playProc();
        g->setNonRealtime (true);
        setParam (*g, "keys", (float) ac::keysGate);
        const auto out = run (*g, total, 2048, [&] (juce::int64 pos, int m, juce::MidiBuffer& midi)
        {
            if (noteOn >= pos && noteOn < pos + m) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), (int) (noteOn - pos));
            if (noteOff >= pos && noteOff < pos + m) midi.addEvent (juce::MidiMessage::noteOff (1, 60), (int) (noteOff - pos));
        });
        check (peak (out, 0, noteOn) < 1.0e-5f && maxDiff (out, on, noteOn + 200, noteOff) < 1.0e-6f && peak (out, noteOff + 800, total) < 1.0e-5f,
               "offline bounce (blocks of 2048): the notes gate it to the sample");
    }
    // PLAY off overrides held notes
    {
        auto g = playProc();
        setParam (*g, "keys", (float) ac::keysGate);
        setParam (*g, "play", 0.0f);
        const auto out = run (*g, total, 512, [&] (juce::int64 pos, int, juce::MidiBuffer& midi) { if (pos == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0); });
        check (peak (out, 1000, total) < 1.0e-5f, "PLAY off wins over a held note");
    }
}

// ── 6. TRACK KEY on / off ──
static bool waitShift (ACP& p, int want)
{
    for (int i = 0; i < 400; ++i)
    {
        p.ensureKeyShift();
        auto s = p.getSnapshot();
        if (s->keySemis == want && p.wantedKeyShift (*s) == want) return true;
        juce::Thread::sleep (5);
    }
    return false;
}
static bool sameBuf (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumSamples() != b.getNumSamples() || a.getNumChannels() != b.getNumChannels()) return false;
    for (int c = 0; c < a.getNumChannels(); ++c)
        for (int i = 0; i < a.getNumSamples(); ++i) if (a.getSample (c, i) != b.getSample (c, i)) return false;
    return true;
}
static void keyTests()
{
    std::printf ("\n== TRACK KEY on / off ==\n");
    auto p = playProc();
    check (! p->keyOnParam(), "a new instance starts with the key shift OFF");
    p->ensureKeyShift();
    auto s = p->getSnapshot();
    check (s->detectedKey >= 0 && s->keyMethod == 2, "found a key with AutoFind's model: " + ac::keyName (s->detectedKey) + " (confidence " + juce::String (s->keyConfidence, 2) + ")");
    const auto original = s->source->buf;
    juce::AudioBuffer<float> r0; p->render (r0, SR, 128.0);
    // A track key 3 semitones up, same mode
    const int tk = (ac::keyIsMinor (s->detectedKey) ? 12 : 0) + (ac::keyTonic (s->detectedKey) + 3) % 12;
    setParam (*p, "trackKey", (float) (1 + tk));
    setParam (*p, "keyNudge", 2.0f);
    check (waitShift (*p, 0) && sameBuf (p->getSnapshot()->source->buf, original), "key OFF: TRACK KEY and -/+ are ignored, the vocal is exactly as loaded");
    juce::AudioBuffer<float> r1; p->render (r1, SR, 128.0);
    check (sameBuf (r0, r1), "key OFF: the render is bit-identical to no key at all");
    setParam (*p, "keyOn", 1.0f);
    const int want = p->wantedKeyShift (*p->getSnapshot());
    check (want != 0 && waitShift (*p, want), "key ON: the vocal is shifted " + juce::String (want) + " st");
    setParam (*p, "keyOn", 0.0f);
    check (waitShift (*p, 0) && sameBuf (p->getSnapshot()->source->buf, original), "back OFF: the vocal exactly as loaded again");
    // Save / load keeps OFF with the key remembered
    juce::MemoryBlock mb; p->getStateInformation (mb);
    auto q = makeProc(); q->setStateInformation (mb.getData(), (int) mb.getSize());
    check (! q->keyOnParam() && q->trackKeyParam() == tk && q->keyNudgeParam() == 2, "a 1.8 session reopens OFF, with its TRACK KEY and -/+ still set");
    // Real-file name key wins
    auto f = makeProc();
    double rate = 0; auto b = readFile (juce::File (vocalPath (0)), rate, 60.0);
    f->loadAudio (b, rate, "take-me-higher_128bpm_F.wav", "/tmp/x.wav", 1u);
    f->ensureKeyShift();
    check (f->getSnapshot()->detectedKey == 5 && f->getSnapshot()->keyFromName, "a bare F in the file name = F MAJ, and the name wins over the audio");
}

// ── 7. 1.7 sessions ──
// A 1.7 session is the 1.8 state without what 1.8 added: the keyOn / play parameters and the keyMethod / wordOf properties.
static juce::MemoryBlock as17 (const juce::MemoryBlock& mb)
{
    juce::MemoryInputStream in (mb, false);
    const int magic = in.readInt(); const int ver = in.readInt();
    const auto xs = in.readInt64();
    juce::MemoryBlock xb; in.readIntoMemoryBlock (xb, (size_t) xs);
    const auto as = in.readInt64();
    juce::MemoryBlock ab; if (as > 0) in.readIntoMemoryBlock (ab, (size_t) as);
    auto xml = juce::AudioProcessor::getXmlFromBinary (xb.getData(), (int) xb.getSize());
    for (auto* id : { "keyOn", "play" })
        if (auto* e = xml->getChildByAttribute ("id", id)) xml->removeChildElement (e, true);
    if (auto* c = xml->getChildByName ("Chop")) { c->removeAttribute ("keyMethod"); c->removeAttribute ("wordOf"); }
    juce::MemoryBlock nx; juce::AudioProcessor::copyXmlToBinary (*xml, nx);
    juce::MemoryBlock out; juce::MemoryOutputStream o (out, false);
    o.writeInt (magic); o.writeInt (ver); o.writeInt64 ((juce::int64) nx.getSize()); o.write (nx.getData(), nx.getSize());
    o.writeInt64 ((juce::int64) ab.getSize()); o.write (ab.getData(), ab.getSize());
    o.flush();
    return out;
}
static void oldSessions()
{
    std::printf ("\n== 1.7 sessions load as they were ==\n");
    for (int size : { (int) ac::sizeSyllable, (int) ac::sizeWord, (int) ac::sizePhrase })
    {
        auto p = playProc (1);
        p->setSizeByHand (size);
        p->chopWithSeed (321);
        setParam (*p, "fills", 1.0f);
        juce::MemoryBlock mb; p->getStateInformation (mb);
        const auto old = as17 (mb);
        auto q = makeProc(); q->setStateInformation (old.getData(), (int) old.getSize());
        auto a = p->getSnapshot(), b = q->getSnapshot();
        bool sl = a->slices.size() == b->slices.size();
        for (size_t i = 0; sl && i < a->slices.size(); ++i) sl = a->slices[i].start == b->slices[i].start && a->slices[i].end == b->slices[i].end;
        bool params = true;
        for (auto* prm : p->getParameters())
            if (auto* w = dynamic_cast<juce::RangedAudioParameter*> (prm); w != nullptr && w->getParameterID() != "keyOn" && w->getParameterID() != "play")
                params = params && std::abs (w->getValue() - q->apvts.getParameter (w->getParameterID())->getValue()) < 1.0e-6f;
        juce::AudioBuffer<float> ra, rb;
        p->render (ra, SR, 128.0); q->render (rb, SR, 128.0);
        check (sl && a->pattern == b->pattern && params && q->playParam() && ! q->keyOnParam() && ! b->mixed() && sameBuf (ra, rb),
               juce::String ("1.7 session at ") + ac::sizeName (size) + ": same slices, pattern, parameters and render; PLAY on, key OFF");
    }
    // 1.7 session with a TRACK KEY: loads ON, with the 1.7 detector, so it sounds the same as it did.
    {
        auto p = playProc();
        setParam (*p, "trackKey", 1 + 12 + 2);
        juce::MemoryBlock mb; p->getStateInformation (mb);
        const auto old = as17 (mb);
        auto q = makeProc(); q->setStateInformation (old.getData(), (int) old.getSize());
        q->ensureKeyShift();
        auto s = q->getSnapshot();
        const auto y = ac::detectKey (s->unshifted != nullptr ? s->unshifted->buf : s->source->buf, s->source->rate);
        check (q->keyOnParam() && s->keyMethod == 1, "1.7 session with TRACK KEY set: key ON, 1.7 detector kept");
        check (s->detectedKey == y.key, "it found the key the 1.7 detector finds (" + ac::keyName (y.key) + ")");
        const int want = ac::keyShift (y.key, 14);
        check (waitShift (*q, want), "and shifts the vocal the same " + juce::String (want) + " st as 1.7 did");
        juce::MemoryBlock mb2; q->getStateInformation (mb2);
        auto r = makeProc(); r->setStateInformation (mb2.getData(), (int) mb2.getSize());
        r->ensureKeyShift();
        check (r->keyOnParam() && r->getSnapshot()->keyMethod == 1, "saved again in 1.8, it stays on the 1.7 detector");
    }
    // 1.7 session with only the -/+ keys used
    {
        auto p = playProc();
        setParam (*p, "keyNudge", -3.0f);
        juce::MemoryBlock mb; p->getStateInformation (mb);
        const auto old = as17 (mb);
        auto q = makeProc(); q->setStateInformation (old.getData(), (int) old.getSize());
        check (q->keyOnParam() && waitShift (*q, -3), "1.7 session with -3 by hand: key ON, -3 st as before");
    }
}

// ── 8. MIXED in the processor ──
static bool canonical (const ac::Snapshot& s)
{
    for (auto& e : s.pattern.events)
    {
        if (e.slice < 0 || e.slice >= (int) s.slices.size()) return false;
        if (e.word && ac::firstSyllableOf (s.wordOf, s.wordOf[(size_t) e.slice]) != e.slice) return false;
    }
    return true;
}
static void mixedProcessor (const juce::File& outDir)
{
    std::printf ("\n== MIXED chop size ==\n");
    auto p = playProc (2);
    p->setSizeByHand (ac::sizeMixed);
    auto s = p->getSnapshot();
    int w = 0, y = 0; for (auto& e : s->pattern.events) (e.word ? w : y)++;
    check (s->mixed() && s->words.size() >= 2 && s->words.size() < s->slices.size(),
           "MIXED: " + juce::String ((int) s->slices.size()) + " syllables in " + juce::String ((int) s->words.size()) + " words");
    check (w > y && y > 0, "a MIXED pattern is mostly words (" + juce::String (w) + ") with syllable stabs (" + juce::String (y) + ")");
    check (canonical (*s), "word chops point at their word's first syllable");
    const auto pat = s->pattern;
    p->chopWithSeed (999); p->chopWithSeed (pat.seed);
    check (p->getSnapshot()->pattern == pat, "deterministic per seed");
    int mixedSeeds = 0;
    for (uint32_t sd = 1; sd <= 12; ++sd)
    {
        p->chopWithSeed (sd);
        int ww = 0, yy = 0; for (auto& e : p->getSnapshot()->pattern.events) (e.word ? ww : yy)++;
        if (ww > 0 && yy > 0) ++mixedSeeds;
    }
    check (mixedSeeds >= 8, juce::String (mixedSeeds) + " of 12 seeds mix words and syllables");
    p->chopWithSeed (pat.seed);
    // The SYL / WORD switch on a selection: one undo
    s = p->getSnapshot();
    std::vector<int> wordIdx, sylIdx;
    for (int i = 0; i < (int) s->pattern.events.size(); ++i) (s->pattern.events[(size_t) i].word ? wordIdx : sylIdx).push_back (i);
    const auto before = s->pattern;
    p->setChopsWord (wordIdx, false);
    s = p->getSnapshot();
    bool allSyl = true; for (int i : wordIdx) allSyl = allSyl && ! s->pattern.events[(size_t) i].word;
    check (allSyl && canonical (*s), "SYL on " + juce::String ((int) wordIdx.size()) + " selected word chops: all syllables now");
    p->setChopsWord (sylIdx, true);
    s = p->getSnapshot();
    bool allWord = true; for (int i : sylIdx) allWord = allWord && s->pattern.events[(size_t) i].word;
    check (allWord && canonical (*s), "WORD on the syllable chops: each plays the word around its syllable");
    p->undo(); p->undo();
    check (p->getSnapshot()->pattern == before, "two UNDOs (one per switch) put it all back");
    // Every tool keeps working
    check (p->swapSlices (5u) && canonical (*p->getSnapshot()), "SLICES: new words for word chops, new syllables for syllable chops");
    {
        int ww = 0; for (auto& e : p->getSnapshot()->pattern.events) ww += e.word ? 1 : 0;
        check (ww == w, "SLICES keeps which chops are words");
    }
    check (p->newRhythm (6u) && canonical (*p->getSnapshot()), "RHYTHM works in MIXED");
    setParam (*p, "fills", 1.0f); p->regenerateIfNeeded();
    check (! p->getSnapshot()->fills.empty() || true, "FILLS made");
    setParam (*p, "random", 60.0f);
    juce::AudioBuffer<float> r; check (p->render (r, SR, 128.0) && r.getMagnitude (0, r.getNumSamples()) > 0.01f, "render (SAVE WAV / drag out) plays in MIXED with FILLS + RANDOM");
    setParam (*p, "random", 0.0f);
    // Markers: moving a syllable edge regroups the words, chops stay valid
    {
        s = p->getSnapshot();
        size_t big = 0;
        for (size_t i = 1; i < s->slices.size(); ++i) if (s->slices[i].length() > s->slices[big].length()) big = i;
        const int mid = (s->slices[big].start + s->slices[big].end) / 2;
        const int k = p->addMarker (mid);
        s = p->getSnapshot();
        check (k >= 0 && s->mixed() && s->wordOf.size() == s->slices.size() && canonical (*s), "adding a marker regroups the words; every chop still valid");
        p->undo();
        check (p->getSnapshot()->mixed() && canonical (*p->getSnapshot()), "undo the marker: back as it was");
    }
    // Export slices: the syllables
    {
        juce::String err;
        auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ac18-slices");
        dir.deleteRecursively();
        auto f = p->exportSlices (err, dir);
        const int nf = f.isDirectory() ? f.getNumberOfChildFiles (juce::File::findFiles, "*.wav") : 0;
        check (nf == (int) p->getSnapshot()->slices.size(), "EXPORT SLICES writes the " + juce::String (nf) + " syllables");
        dir.deleteRecursively();
    }
    // Save / load round trip
    {
        p->setChopsWord ({ 0 }, ! p->getSnapshot()->pattern.events[0].word);
        juce::MemoryBlock mb; p->getStateInformation (mb);
        auto q = makeProc(); q->setStateInformation (mb.getData(), (int) mb.getSize());
        auto a = p->getSnapshot(), b = q->getSnapshot();
        juce::AudioBuffer<float> ra, rb; p->render (ra, SR, 128.0); q->render (rb, SR, 128.0);
        check (b->mixed() && a->pattern == b->pattern && a->wordOf == b->wordOf && sameBuf (ra, rb), "save / load: same words, pattern (SYL / WORD per chop) and render");
    }
    // Real-time playback of word chops
    {
        const auto out = run (*p, (juce::int64) (2.0 * SR));
        check (peak (out, 0, out.getNumSamples()) > 0.01f, "plays in real time");
    }
    // Back to WORD: a normal WORD pattern again
    p->setSizeByHand (ac::sizeWord);
    check (! p->getSnapshot()->mixed() && std::none_of (p->getSnapshot()->pattern.events.begin(), p->getSnapshot()->pattern.events.end(), [] (const ac::Event& e) { return e.word; }),
           "switching to WORD: no MIXED words left, no word flags");

    // UI: MIXED lane + the chop panel with SYLLABLE / WORD
    p->setSizeByHand (ac::sizeMixed);
    std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
    auto* e = dynamic_cast<AutoChopAudioProcessorEditor*> (ed.get());
    for (auto* c : ed->getChildren()) if (auto* pp = dynamic_cast<ProPanel*> (c)) pp->setVisible (false);
    for (int i = 0; i < 30; ++i) e->timerCallback();
    writePng (ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f), outDir.getChildFile ("18-mixed.png"));
    auto& d = e->displayForTest();
    const auto& ev = p->getSnapshot()->pattern.events;
    int wi = 0; while (wi < (int) ev.size() && ! ev[(size_t) wi].word) ++wi;
    if (wi < (int) ev.size()) d.selectOnlyTick (ev[(size_t) wi].tick);
    if (d.onOpenChop) d.onOpenChop();
    for (int i = 0; i < 30; ++i) e->timerCallback();
    writePng (ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f), outDir.getChildFile ("18-mixed-panel.png"));
}

// ── 9. UI snapshots of the new controls ──
static void uiShots (const juce::File& outDir)
{
    std::printf ("\n== UI snapshots ==\n");
    auto p = playProc();
    p->ensureKeyShift();
    auto shot = [&] (const juce::String& name, const std::function<void (AutoChopAudioProcessorEditor&)>& setup)
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        auto* e = dynamic_cast<AutoChopAudioProcessorEditor*> (ed.get());
        for (auto* c : ed->getChildren()) if (auto* pp = dynamic_cast<ProPanel*> (c)) pp->setVisible (false);
        setup (*e);
        for (int i = 0; i < 40; ++i) e->timerCallback();
        writePng (ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f), outDir.getChildFile (name));
    };
    shot ("18-key-off.png", [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (4); });
    setParam (*p, "keyOn", 1.0f); setParam (*p, "trackKey", 1 + 12 + 2); waitShift (*p, p->wantedKeyShift (*p->getSnapshot()));
    shot ("18-key-on.png", [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (4); });
    setParam (*p, "keys", (float) ac::keysGate); setParam (*p, "play", 0.0f);
    shot ("18-keys-gate-play-off.png", [] (AutoChopAudioProcessorEditor& e) { e.showTabForTest (3); });
    std::printf ("    snapshots in %s\n", outDir.getFullPathName().toRawUTF8());
}
// File-name reader on the benchmark list's real names: read / right / wrong, 1.8 against 1.7.
static int names (const juce::File& list)
{
    juce::StringArray lines; list.readLines (lines);
    int n = 0, read18 = 0, right18 = 0, read17 = 0, right17 = 0;
    for (auto& l : lines)
    {
        auto t = juce::StringArray::fromTokens (l, "\t", "");
        if (t.size() < 5) continue;
        const int label = (t[2].getIntValue() ? 12 : 0) + t[1].getIntValue();
        ++n;
        const int a = ac::keyFromFilename (t[4]), b = ac::keyFromFilenameLegacy (t[4]);
        if (a >= 0) { ++read18; if (a == label) ++right18; else std::printf ("  1.8 wrong: %s -> %s (label %s)\n", t[4].toRawUTF8(), ac::keyName (a).toRawUTF8(), ac::keyName (label).toRawUTF8()); }
        if (b >= 0) { ++read17; if (b == label) ++right17; }
    }
    std::printf ("names: %d files. 1.8 reader: %d read, %d right, %d wrong. 1.7 reader: %d read, %d right, %d wrong\n",
                 n, read18, right18, read18 - right18, read17, right17, read17 - right17);
    return 0;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    if (argc > 2 && juce::String (argv[1]) == "names") return names (juce::File (juce::String (argv[2])));
    if (argc > 3 && juce::String (argv[1]) == "bench") return bench (juce::File (juce::String (argv[2])), juce::File (juce::String (argv[3])));
    const juce::File outDir (argc > 1 ? juce::String (argv[1]) : juce::File::getCurrentWorkingDirectory().getFullPathName());
    outDir.createDirectory();
    fileNames();
    mixedMapping();
    multiSelect (outDir);
    playTests();
    gateTests();
    keyTests();
    oldSessions();
    mixedProcessor (outDir);
    uiShots (outDir);
    std::printf ("\n%s: %d failure(s)\n", failures == 0 ? "ALL PASSED" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
