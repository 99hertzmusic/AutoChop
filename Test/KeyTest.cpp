// AutoChop 1.7 TRACK KEY offline tests (not shipped):
//   - the shift maths for all 24 x 24 key pairs (smallest move, -6..+5, relative keys = 0)
//   - key names in file names
//   - key detection on synthetic sung melodies in every key (random tuning, vibrato), the repo's own test vocals,
//     and (optional) a folder of key-labelled vocal loops (the key in the name is the answer; audio only is scored)
//   - pitch accuracy of the shift (YIN, +-10 cents), length unchanged, timing kept, formants kept (no chipmunk)
//   - the processor: detect -> TRACK KEY -> shifted source, -/+ by hand, render, save / load, undo; CPU
//   - a snapshot of the TRACK KEY tab and of the menu style
// Usage: AutoChopKeyTest <outdir> [labelled-vocal-dir] [max-files]
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/KeyShift.h"
#include <cmath>
#include <chrono>
#include <cstdio>
#include <random>

using ACP = AutoChopAudioProcessor;
static constexpr double SR = 48000.0;
static int failures = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}
static double nowMs() { return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now().time_since_epoch()).count(); }

static void setParam (ACP& p, const char* id, float plain)
{
    auto* prm = p.apvts.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
}

// ── Synthetic singer: harmonics through three vowel formants, vibrato, soft note edges ──
struct Voice { double f1 = 700, f2 = 1220, f3 = 2600; };
static float formantGain (double f, const Voice& v)
{
    auto bump = [] (double f, double c, double w) { const double d = (f - c) / w; return std::exp (-0.5 * d * d); };
    return (float) (0.08 + bump (f, v.f1, 130) + 0.6 * bump (f, v.f2, 160) + 0.3 * bump (f, v.f3, 250));
}
// notes: {midi, seconds}; midi <= 0 = rest
static juce::AudioBuffer<float> sing (const std::vector<std::pair<double, double>>& notes, double sr, double tuneCents = 0.0,
                                      double vibCents = 25.0, Voice v = {}, int channels = 2)
{
    double total = 0; for (auto& n : notes) total += n.second;
    juce::AudioBuffer<float> b (channels, (int) (total * sr) + 1);
    b.clear();
    double t0 = 0.0, phase = 0.0;
    for (auto& n : notes)
    {
        const int s0 = (int) (t0 * sr), len = (int) (n.second * sr);
        if (n.first > 0)
        {
            for (int i = 0; i < len && s0 + i < b.getNumSamples(); ++i)
            {
                const double t = i / sr;
                const double vib = t > 0.15 ? vibCents * std::sin (2.0 * juce::MathConstants<double>::pi * 5.3 * t) : 0.0;
                const double f0 = 440.0 * std::pow (2.0, (n.first - 69.0 + (tuneCents + vib) / 100.0) / 12.0);
                phase += f0 / sr;
                double x = 0.0;
                for (int k = 1; k * f0 < 0.45 * sr && k <= 24; ++k)
                    x += formantGain (k * f0, v) / k * std::sin (2.0 * juce::MathConstants<double>::pi * k * phase);
                const double env = juce::jmin (1.0, t / 0.02) * juce::jmin (1.0, (n.second - t) / 0.04);
                for (int c = 0; c < channels; ++c) b.setSample (c, s0 + i, (float) (0.3 * x * env));
            }
        }
        t0 += n.second;
    }
    return b;
}

static std::vector<std::pair<double, double>> melody (int key, uint32_t seed, int count = 28)
{
    static const int maj[] = { 0, 2, 4, 5, 7, 9, 11 }, mnr[] = { 0, 2, 3, 5, 7, 8, 10 };
    const int* sc = ac::keyIsMinor (key) ? mnr : maj;
    std::mt19937 rng (seed);
    std::uniform_real_distribution<double> u (0, 1);
    const double w[] = { 4.0, 1.2, 3.0, 1.2, 3.0, 1.2, 0.8 };   // tonic triad heavy, like a sung hook
    int base = 60 + ac::keyTonic (key);                     // the tonic, between G3 and F#4
    if (base > 66) base -= 12;
    std::vector<std::pair<double, double>> out;
    const double beat = 60.0 / 124.0;
    for (int i = 0; i < count; ++i)
    {
        int deg = 0;
        if (i != 0 && i != count - 1)
        {
            double tot = 0; for (double x : w) tot += x;
            double r = u (rng) * tot;
            for (deg = 0; deg < 6 && r > w[deg]; ++deg) r -= w[deg];
        }
        const int oct = u (rng) < 0.2 ? 12 : 0;
        const double len = beat * (u (rng) < 0.3 ? 1.0 : (u (rng) < 0.5 ? 0.5 : 0.75));
        out.push_back ({ (double) (base + sc[deg] + oct), len });
        if (u (rng) < 0.25) out.push_back ({ 0.0, beat * 0.25 });
    }
    return out;
}

static double medianPitch (const juce::AudioBuffer<float>& b, double sr, int from, int to)
{
    std::vector<double> ps;
    const int fl = 2048;
    std::vector<float> mono ((size_t) fl);
    for (int s = from; s + fl <= to; s += 1024)
    {
        for (int i = 0; i < fl; ++i) { float x = 0; for (int c = 0; c < b.getNumChannels(); ++c) x += b.getSample (c, s + i); mono[(size_t) i] = x; }
        float cl = 0;
        const double hz = ac::yinPitch (mono.data(), fl, sr, 60.0, 1200.0, &cl);
        if (hz > 0 && cl > 0.8f) ps.push_back (hz);
    }
    if (ps.empty()) return 0.0;
    std::nth_element (ps.begin(), ps.begin() + (long) ps.size() / 2, ps.end());
    return ps[ps.size() / 2];
}

static double centroid (const juce::AudioBuffer<float>& b, double sr)
{
    juce::dsp::FFT fft (12);
    const int N = 4096;
    std::vector<float> buf ((size_t) N * 2), mag ((size_t) N / 2, 0.0f);
    for (int s = 0; s + N <= b.getNumSamples(); s += N / 2)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        for (int i = 0; i < N; ++i) buf[(size_t) i] = b.getSample (0, s + i) * (0.5f - 0.5f * std::cos (6.2831853f * i / N));
        fft.performFrequencyOnlyForwardTransform (buf.data());
        for (int i = 0; i < N / 2; ++i) mag[(size_t) i] += buf[(size_t) i];
    }
    double num = 0, den = 0;
    for (int i = 1; i < N / 2; ++i) { const double f = i * sr / N; if (f > 4000) break; num += f * mag[(size_t) i]; den += mag[(size_t) i]; }
    return den > 0 ? num / den : 0.0;
}

// ── 1. shift maths ──
static void shiftMath()
{
    std::printf ("\n== shift maths (24 x 24) ==\n");
    int bad = 0, pairs = 0, histo[13] = {};
    for (int v = 0; v < 24; ++v)
        for (int t = 0; t < 24; ++t)
        {
            ++pairs;
            const int d = ac::keyShift (v, t);
            ++histo[d + 6];
            const bool lands = ((ac::keyScaleRoot (v) + d) % 12 + 12) % 12 == ac::keyScaleRoot (t);
            bool smallest = true;
            for (int e = -6; e <= 5; ++e)
                if (((ac::keyScaleRoot (v) + e) % 12 + 12) % 12 == ac::keyScaleRoot (t) && std::abs (e) < std::abs (d)) smallest = false;
            // the shifted vocal key is the track key or its relative
            const int moved = ac::keyTransposed (v, d);
            const bool sameNotes = ac::keyScaleRoot (moved) == ac::keyScaleRoot (t);
            if (! (d >= -6 && d <= 5 && lands && smallest && sameNotes)) ++bad;
        }
    check (bad == 0, juce::String (pairs) + " key pairs: every shift is the smallest one (-6..+5) that puts the vocal's notes in the track key");
    juce::String h; for (int i = 0; i < 12; ++i) h << (i - 6) << ":" << histo[i] << " ";
    std::printf ("  shifts used: %s\n", h.toRawUTF8());
    check (ac::keyShift (21, 0) == 0, "A MIN vocal, C MAJ track: 0 (relative keys)");
    check (ac::keyShift (9, 21) == 3, "A MAJ vocal, A MIN track: +3 (A MAJ's notes onto C MAJ's = A MIN's)");
    check (ac::keyShift (0, 6) == -6, "C MAJ -> F# MAJ (a tritone): -6, down not up");
    check (ac::keyShift (0, 5) == 5, "C MAJ -> F MAJ: +5");
    check (ac::keyShift (0, 7) == -5, "C MAJ -> G MAJ: -5 (smaller than +7)");
    check (ac::keyShift (21, 16) == -5, "A MIN -> E MIN: -5 (smaller than +7)");
    check (ac::keyShift (-1, 3) == 0 && ac::keyShift (3, -1) == 0, "unknown key or OFF: no shift");
}

// ── 2. file names ──
static void fileNames()
{
    std::printf ("\n== key in the file name ==\n");
    struct C { const char* name; int key; };
    const C cases[] = {
        { "RKU_FNG_135_vocal_chop_loop_brave_background_wet_G#min.wav", 12 + 8 },
        { "OS_98_C#m_Better_Off_Alone_Vocal.wav", 12 + 1 },
        { "SM_BRNB_100_vocal_likeu_Gbmin.wav", 12 + 6 },
        { "DBK_SCIII_170_vocals_bridge_loop_daydreaming_F#maj.wav", 6 },
        { "VOX_LITENING_83_vocal_hook_harmony_choir_i_am_woman_Dbm.wav", 12 + 1 },
        { "Kit_06_Carmesi_172_E_Min.wav", 12 + 4 },
        { "aivocal_take-me-higher_128bpm_Am_90967.wav", 12 + 9 },
        { "MO_DT_80_vocal_loop_knowu_pop_A#maj.wav", 10 },
        { "Bbmaj_vocal.wav", 10 },
        { "take-me-higher_128bpm.wav", -1 },
        { "Deep Abstract Vocal 124.wav", -1 },
        { "Big_Ending_A_take.wav", 9 },   // 1.8: AutoFind's reader takes a lone note letter as a major key (Sam: "F" = F major)
        { "Em_hook.wav", 12 + 4 },
    };
    int ok = 0;
    for (auto& c : cases)
    {
        const int k = ac::keyFromFilename (c.name);
        if (k == c.key) ++ok; else std::printf ("    %s -> %s (want %s)\n", c.name, ac::keyName (k).toRawUTF8(), ac::keyName (c.key).toRawUTF8());
    }
    check (ok == (int) (sizeof (cases) / sizeof (cases[0])), juce::String (ok) + "/" + juce::String ((int) (sizeof (cases) / sizeof (cases[0]))) + " names read right (no key = none)");
}

struct Tally { int n = 0, exact = 0, sameNotes = 0, fifth = 0, none = 0; };
static const char* verdict (int got, int want)
{
    if (got < 0) return "NONE";
    if (got == want) return "exact";
    if (ac::keyScaleRoot (got) == ac::keyScaleRoot (want)) return "relative";
    const int d = ((ac::keyScaleRoot (got) - ac::keyScaleRoot (want)) % 12 + 12) % 12;
    if (d == 5 || d == 7) return "fifth";
    return "WRONG";
}
static void add (Tally& t, int got, int want)
{
    ++t.n;
    if (got < 0) { ++t.none; return; }
    if (got == want) ++t.exact;
    if (ac::keyScaleRoot (got) == ac::keyScaleRoot (want)) ++t.sameNotes;
    else { const int d = ((ac::keyScaleRoot (got) - ac::keyScaleRoot (want)) % 12 + 12) % 12; if (d == 5 || d == 7) ++t.fifth; }
}
static void printTally (const char* what, const Tally& t)
{
    std::printf ("  %s: %d vocals | exact key %d (%.0f%%) | right notes (key or its relative, = right shift) %d (%.0f%%) | a fifth off %d | none %d\n",
                 what, t.n, t.exact, 100.0 * t.exact / juce::jmax (1, t.n), t.sameNotes, 100.0 * t.sameNotes / juce::jmax (1, t.n), t.fifth, t.none);
}

// ── 3. detection ──
static void detectSynthetic()
{
    std::printf ("\n== key detection: synthetic sung melodies (24 keys x 4 takes, tuning -35..+35 cents) ==\n");
    Tally t;
    std::mt19937 rng (77);
    std::uniform_real_distribution<double> tune (-35.0, 35.0);
    double ms = 0.0; double secs = 0.0;
    for (int key = 0; key < 24; ++key)
        for (int take = 0; take < 4; ++take)
        {
            const double tc = tune (rng);
            Voice v; v.f1 = 550 + 60 * take; v.f2 = 1000 + 150 * take;
            auto b = sing (melody (key, (uint32_t) (key * 31 + take * 7 + 1)), SR, tc, 20.0 + 5 * take, v);
            const double t0 = nowMs();
            const auto r = ac::detectKey (b, SR);
            ms += nowMs() - t0; secs += b.getNumSamples() / SR;
            add (t, r.key, key);
            if (r.key != key) std::printf ("    %s take %d (tuning %+.0f c): got %s (%s)\n", ac::keyName (key).toRawUTF8(), take, tc, ac::keyName (r.key).toRawUTF8(), verdict (r.key, key));
        }
    printTally ("synthetic", t);
    std::printf ("  speed: %.1f ms per 10 s of vocal\n", ms / secs * 10.0);
    check (t.sameNotes >= t.n * 90 / 100, "synthetic melodies: >= 90% get the right notes (so the right shift)");
    check (ms / secs * 10.0 < 300.0, "detection under 300 ms per 10 s of vocal (background thread, once per vocal)");
}

static juce::AudioBuffer<float> readFile (const juce::File& f, double& rate, double maxSecs = 30.0)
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

static void detectFolder (const juce::File& dir, int maxFiles)
{
    std::printf ("\n== key detection: labelled vocal loops in %s (audio only; the key in the name is the answer) ==\n", dir.getFullPathName().toRawUTF8());
    auto files = dir.findChildFiles (juce::File::findFiles, true, "*.wav;*.aif;*.aiff");
    juce::Array<juce::File> picked;
    for (auto& f : files)
    {
        const auto n = f.getFileName();
        const auto low = n.toLowerCase();
        if (! low.contains ("vocal") && ! low.contains ("vox") && ! low.startsWith ("aivocal")) continue;
        if (low.contains ("one_shot") || low.contains ("oneshot") || low.contains ("_fx") || low.contains ("riser") || low.contains ("st_")) continue;
        if (f.getFullPathName().toLowerCase().contains ("one_shot")) continue;
        if (ac::keyFromFilename (n) < 0) continue;
        picked.add (f);
    }
    // a spread over the whole library (deterministic), not the first pack
    std::sort (picked.begin(), picked.end(), [] (const juce::File& a, const juce::File& b) { return a.getFileName().hashCode64() < b.getFileName().hashCode64(); });
    Tally t;
    int shown = 0;
    for (auto& f : picked)
    {
        if (t.n >= maxFiles) break;
        double rate = 0;
        auto b = readFile (f, rate);
        if (b.getNumSamples() < (int) rate || rate <= 0) continue;
        const int want = ac::keyFromFilename (f.getFileName());
        const auto r = ac::detectKey (b, rate);
        add (t, r.key, want);
        if (shown++ < 400)
        {
            juce::String chr; for (auto v : r.chroma) chr << juce::String (v, 4) << ",";
            std::printf ("    %-8s %-6s conf %.2f margin %.3f  %s  CHROMA %s WANT %d\n", ac::keyName (r.key).toRawUTF8(), verdict (r.key, want), r.confidence, r.margin, f.getFileName().toRawUTF8(), chr.toRawUTF8(), want);
        }
    }
    printTally ("labelled loops", t);
}

static void detectRepoVocals()
{
    std::printf ("\n== key detection: the repo's test vocals (VocalMaker, no key in the name) ==\n");
    const auto d = juce::File (juce::String (__FILE__)).getParentDirectory().getChildFile ("vocals");
    for (auto& f : d.findChildFiles (juce::File::findFiles, false, "*.wav"))
    {
        double rate = 0;
        auto b = readFile (f, rate);
        const auto r = ac::detectKey (b, rate);
        std::printf ("    %-24s -> %s (confidence %.2f, singer %+.0f cents from A440)\n", f.getFileName().toRawUTF8(), ac::keyName (r.key).toRawUTF8(), r.confidence, r.tuningCents);
    }
}

// ── 4. the shift itself ──
static void shiftQuality()
{
    std::printf ("\n== pitch shift: accuracy, length, timing, formants ==\n");
    // A steady sung A3 (220 Hz), no vibrato, 4 s.
    auto tone = sing ({ { 57.0, 4.0 } }, SR, 0.0, 0.0);
    const double base = medianPitch (tone, SR, (int) (0.3 * SR), tone.getNumSamples() - (int) (0.3 * SR));
    double worst = 0.0; bool lenOk = true;
    for (int st = -12; st <= 12; ++st)
    {
        if (st == 0) continue;
        juce::AudioBuffer<float> out;
        ac::pitchShiftKeepLength (tone, SR, st, out);
        lenOk = lenOk && out.getNumSamples() == tone.getNumSamples() && out.getNumChannels() == tone.getNumChannels();
        const double hz = medianPitch (out, SR, (int) (0.3 * SR), out.getNumSamples() - (int) (0.3 * SR));
        const double cents = hz > 0 ? 1200.0 * std::log2 (hz / base) - 100.0 * st : 9999.0;
        worst = juce::jmax (worst, std::abs (cents));
        std::printf ("    %+3d st: %.2f Hz (want %.2f), error %+.1f cents\n", st, hz, base * std::pow (2.0, st / 12.0), cents);
    }
    check (worst <= 10.0, "every shift -12..+12 lands within +-10 cents (worst " + juce::String (worst, 1) + ")");
    check (lenOk, "length and channels unchanged for every shift");

    // A sung melody: per-note pitch after +3 and -5
    {
        std::vector<std::pair<double, double>> mel { { 60, 0.6 }, { 0, 0.1 }, { 64, 0.6 }, { 0, 0.1 }, { 67, 0.6 }, { 0, 0.1 }, { 72, 0.6 } };
        auto b = sing (mel, SR, 0.0, 0.0);
        double worstMel = 0;
        for (int st : { 3, -5 })
        {
            juce::AudioBuffer<float> out;
            ac::pitchShiftKeepLength (b, SR, st, out);
            double t = 0;
            for (auto& n : mel)
            {
                if (n.first > 0)
                {
                    const int a = (int) ((t + 0.12) * SR), z = (int) ((t + n.second - 0.08) * SR);
                    const double want = 440.0 * std::pow (2.0, (n.first + st - 69.0) / 12.0);
                    const double hz = medianPitch (out, SR, a, z);
                    worstMel = juce::jmax (worstMel, hz > 0 ? std::abs (1200.0 * std::log2 (hz / want)) : 9999.0);
                }
                t += n.second;
            }
        }
        check (worstMel <= 10.0, "a sung melody shifted +3 / -5: every note within +-10 cents (worst " + juce::String (worstMel, 1) + ")");
    }

    // Timing: tone bursts every 0.5 s keep their onsets
    {
        std::vector<std::pair<double, double>> bursts;
        for (int i = 0; i < 8; ++i) { bursts.push_back ({ 62.0, 0.2 }); bursts.push_back ({ 0.0, 0.3 }); }
        auto b = sing (bursts, SR, 0.0, 0.0);
        auto onsets = [] (const juce::AudioBuffer<float>& x)
        {
            std::vector<double> on; bool in = false;
            const int hop = 48;
            for (int s = 0; s + hop < x.getNumSamples(); s += hop)
            {
                const float r = x.getRMSLevel (0, s, hop);
                if (! in && r > 0.03f) { on.push_back (s / SR); in = true; }
                if (in && r < 0.005f) in = false;
            }
            return on;
        };
        const auto a = onsets (b);
        double worstMs = 0; bool same = true;
        for (int st : { 5, -5 })
        {
            juce::AudioBuffer<float> out;
            ac::pitchShiftKeepLength (b, SR, st, out);
            const auto o = onsets (out);
            same = same && o.size() == a.size();
            for (size_t i = 0; i < juce::jmin (o.size(), a.size()); ++i) worstMs = juce::jmax (worstMs, std::abs (o[i] - a[i]) * 1000.0);
        }
        check (same && worstMs <= 12.0, "timing kept: 8 note starts at +5 / -5 move at most " + juce::String (worstMs, 1) + " ms");
    }

    // Formants: the vowel stays where it was (spectral centroid), unlike tape-style pitching
    {
        auto vowel = sing ({ { 55.0, 3.0 } }, SR, 0.0, 15.0, Voice {}, 1);
        const double c0 = centroid (vowel, SR);
        for (int st : { 5, -5 })
        {
            juce::AudioBuffer<float> ours, tape;
            ac::pitchShiftKeepLength (vowel, SR, st, ours);
            ac::changeSpeed (vowel, SR, std::pow (2.0, st / 12.0), false, tape);
            const double cO = centroid (ours, SR), cT = centroid (tape, SR);
            std::printf ("    %+d st: vowel centre %.0f Hz -> ours %.0f Hz (%+.0f%%), tape-style %.0f Hz (%+.0f%%)\n",
                         st, c0, cO, 100.0 * (cO / c0 - 1.0), cT, 100.0 * (cT / c0 - 1.0));
            check (std::abs (cO / c0 - 1.0) < 0.10 && std::abs (cT / c0 - 1.0) > 0.2,
                   juce::String ("formants kept at ") + (st > 0 ? "+" : "") + juce::String (st) + " st (voice centre moves under 10%, tape-style moves over 20%)");
        }
    }

    // CPU: one render per change, never per sample
    {
        auto long16 = sing (melody (21, 5, 60), SR, 0.0, 20.0);
        long16.setSize (2, (int) (16 * SR), true, true);
        juce::AudioBuffer<float> out;
        const double t0 = nowMs();
        ac::pitchShiftKeepLength (long16, SR, 5, out);
        const double ms = nowMs() - t0;
        std::printf ("    16 s stereo 48 kHz vocal, +5 st: %.0f ms (once per TRACK KEY / -/+ change, background thread)\n", ms);
        check (ms < 5000.0, "a 16 s vocal shifts in under 5 s on a background-priority thread");
    }
}

// ── 5. processor ──
static std::unique_ptr<ACP> makeProc()
{
    auto p = std::make_unique<ACP>();
    hz::LicenceInfo li; li.kind = hz::LicenceInfo::pro; li.email = "buyer@example.com";
    p->setLicenceInfo (li);
    p->setRateAndBufferSizeDetails (SR, 512);
    p->prepareToPlay (SR, 512);
    return p;
}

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

static void processorTests (const juce::File& outDir)
{
    std::printf ("\n== processor: detect, TRACK KEY, -/+, render, save / load, undo ==\n");
    auto p = makeProc();
    // An A minor hook at 124 BPM, 8 s, no key in the name.
    auto vocal = sing (melody (21, 99, 34), SR, 12.0, 22.0);
    check (p->loadAudio (vocal, SR, "hook_124bpm.wav", "/tmp/hook_124bpm.wav", 4242u), "loads a sung A MIN hook");
    p->ensureKeyShift();
    auto s = p->getSnapshot();
    check (s->detectedKey == 21 && ! s->keyFromName, "found A MIN from the audio (got " + ac::keyName (s->detectedKey) + ")");
    const auto slicesBefore = s->slices;
    const int len = s->source->buf.getNumSamples();
    juce::AudioBuffer<float> r0;
    check (p->render (r0, SR, 124.0), "renders before any shift");

    setParam (*p, "keyOn", 1.0f);       // 1.8: the key shift has its own ON / OFF (new instances start OFF)
    setParam (*p, "trackKey", 1 + 0);   // C MAJ
    check (waitShift (*p, 0), "TRACK KEY C MAJ on an A MIN vocal: 0 st (relative keys)");
    setParam (*p, "trackKey", 1 + 12 + 2);   // D MIN -> +5
    check (waitShift (*p, 5), "TRACK KEY D MIN: +5 st");
    s = p->getSnapshot();
    check (s->source->buf.getNumSamples() == len && s->unshifted != nullptr && s->unshifted->buf.getNumSamples() == len, "shifted vocal is exactly as long as before");
    bool sameSlices = s->slices.size() == slicesBefore.size();
    for (size_t i = 0; sameSlices && i < s->slices.size(); ++i) sameSlices = s->slices[i].start == slicesBefore[i].start && s->slices[i].end == slicesBefore[i].end;
    check (sameSlices, "slices (the chop grid) unchanged");
    {
        // frame by frame: the pitch ratio between the shifted and the unshifted vocal at the same moment
        std::vector<double> rs;
        std::vector<float> ma (2048), mb (2048);
        for (int st = 0; st + 2048 <= len; st += 1024)
        {
            for (int i = 0; i < 2048; ++i) { ma[(size_t) i] = s->unshifted->buf.getSample (0, st + i); mb[(size_t) i] = s->source->buf.getSample (0, st + i); }
            float ca = 0, cb = 0;
            const double fa = ac::yinPitch (ma.data(), 2048, SR, 60, 1200, &ca), fb = ac::yinPitch (mb.data(), 2048, SR, 60, 1500, &cb);
            if (fa > 0 && fb > 0 && ca > 0.9f && cb > 0.9f) rs.push_back (1200.0 * std::log2 (fb / fa));
        }
        std::sort (rs.begin(), rs.end());
        const double c = rs.empty() ? 0.0 : rs[rs.size() / 2];
        check (std::abs (c - 500.0) <= 10.0, "the source plays " + juce::String (c, 1) + " cents higher (want +500)");
    }
    const auto keyNow = ac::detectKey (s->source->buf, SR).key;
    check (ac::keyScaleRoot (keyNow) == ac::keyScaleRoot (12 + 2), "the shifted vocal now reads as D MIN / F MAJ (got " + ac::keyName (keyNow) + ")");
    setParam (*p, "keyNudge", -1);
    check (waitShift (*p, 4), "-1 by hand: +4 st");
    juce::AudioBuffer<float> r1;
    check (p->render (r1, SR, 124.0) && r1.getNumSamples() == r0.getNumSamples(), "renders in the new key, same length");

    // The vocal key set by hand: say it's C MIN -> D MIN = +2, -1 by hand = +1
    setParam (*p, "vocalKey", 1 + 12 + 0);
    check (waitShift (*p, 1), "vocal key set to C MIN by hand: D MIN is +2, -1 by hand = +1");
    setParam (*p, "vocalKey", 0);
    check (waitShift (*p, 4), "back to AUTO: +4 again");

    // Save / load
    juce::MemoryBlock mb;
    p->getStateInformation (mb);
    auto q = makeProc();
    q->setStateInformation (mb.getData(), (int) mb.getSize());
    check (q->trackKeyParam() == 12 + 2 && q->keyNudgeParam() == -1 && q->vocalKeyParam() == -1, "session recalls TRACK KEY D MIN, -1 by hand, AUTO vocal key");
    check (waitShift (*q, 4), "reopened session plays the vocal +4 st again");
    {
        auto a = p->getSnapshot(), b = q->getSnapshot();
        bool same = a->source->buf.getNumSamples() == b->source->buf.getNumSamples();
        for (int c = 0; same && c < a->source->buf.getNumChannels(); ++c)
            for (int i = 0; i < a->source->buf.getNumSamples(); i += 97) if (std::abs (a->source->buf.getSample (c, i) - b->source->buf.getSample (c, i)) > 1.0e-6f) { same = false; break; }
        check (same, "reopened session's shifted vocal matches the saved one (deterministic)");
    }

    // Undo
    p->pushUndoNow();
    setParam (*p, "trackKey", 0);
    check (waitShift (*p, -1), "TRACK KEY OFF leaves only the -1 by hand");
    p->undo();
    check (waitShift (*p, 4) && p->trackKeyParam() == 14, "UNDO puts TRACK KEY D MIN back (+4)");

    // File-name key wins over the audio
    auto f = makeProc();
    f->loadAudio (vocal, SR, "hook_124bpm_F#min.wav", "/tmp/x.wav", 1u);
    f->ensureKeyShift();
    check (f->getSnapshot()->detectedKey == 12 + 6 && f->getSnapshot()->keyFromName, "a key in the file name (F#min) is used as the vocal key");

    // Tape-style SPEED 1.5x moves the vocal a fifth: A MIN -> E MIN, so TRACK KEY E MIN = 0
    auto t = makeProc();
    setParam (*t, "keyOn", 1.0f);
    t->loadAudio (vocal, SR, "hook_124bpm.wav", "/tmp/y.wav", 1u);
    t->ensureKeyShift();
    setParam (*t, "speed", 2.0f);   // 1.5x
    setParam (*t, "keepPitch", 0.0f);
    t->regenerateIfNeeded();
    setParam (*t, "trackKey", 1 + 12 + 4);
    check (waitShift (*t, 0), "SPEED 1.5x tape (A MIN plays as E MIN): TRACK KEY E MIN = 0 st");

    // Real-time: the audio thread only reads the shifted buffer (no extra work per sample)
    {
        juce::AudioBuffer<float> blk (2, 512);
        juce::MidiBuffer midi;
        const double t0 = nowMs();
        const int blocks = (int) (10.0 * SR / 512);
        for (int i = 0; i < blocks; ++i) p->processBlock (blk, midi);
        const double ms = nowMs() - t0;
        std::printf ("    10 s of playback with a +4 st vocal: %.1f ms of CPU (%.2f%% of real time)\n", ms, ms / 100.0);
        check (ms < 500.0, "playback stays light with the key shift on");
    }

    // UI: the TRACK KEY tab, rendered offline
    {
        setParam (*p, "keyNudge", 0);
        waitShift (*p, 5);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        auto* e = dynamic_cast<AutoChopAudioProcessorEditor*> (ed.get());
        for (auto* c : ed->getChildren()) if (auto* pp = dynamic_cast<ProPanel*> (c)) pp->setVisible (false);
        e->showTabForTest (4);
        for (int i = 0; i < 40; ++i) e->timerCallback();
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
        juce::FileOutputStream fo (outDir.getChildFile ("key-tab.png")); fo.setPosition (0); fo.truncate();
        juce::PNGImageFormat().writeImageToStream (img, fo);
        // mid-slide (the strip moving after a change)
        setParam (*p, "trackKey", 1 + 12 + 9);   // A MIN: 0
        waitShift (*p, 0);
        for (int i = 0; i < 3; ++i) e->timerCallback();
        auto img2 = ed->createComponentSnapshot (ed->getLocalBounds().withTrimmedTop (ed->getHeight() * 37 / 70), true, 1.0f);
        juce::FileOutputStream f2 (outDir.getChildFile ("key-tab-sliding.png")); f2.setPosition (0); f2.truncate();
        juce::PNGImageFormat().writeImageToStream (img2, f2);
        // The menu style (drawn with the editor's LookAndFeel, as the real menu is)
        auto& lf = ed->getLookAndFeel();
        juce::Image m (juce::Image::ARGB, 420, 28 * 8 + 12, true);
        juce::Graphics g (m);
        lf.drawPopupMenuBackground (g, m.getWidth(), m.getHeight());
        lf.drawPopupMenuSectionHeader (g, { 0, 6, 210, 28 }, "MAJOR");
        lf.drawPopupMenuSectionHeader (g, { 210, 6, 210, 28 }, "MINOR");
        for (int i = 0; i < 6; ++i)
        {
            lf.drawPopupMenuItem (g, { 6, 34 + 28 * i, 200, 28 }, false, true, i == 2, i == 0, false, ac::keyName (i), juce::String (ac::keyShift (21, i)) + " ST", nullptr, nullptr);
            lf.drawPopupMenuItem (g, { 216, 34 + 28 * i, 200, 28 }, false, true, false, false, false, ac::keyName (12 + i), juce::String (ac::keyShift (21, 12 + i)) + " ST", nullptr, nullptr);
        }
        juce::FileOutputStream f3 (outDir.getChildFile ("key-menu-style.png")); f3.setPosition (0); f3.truncate();
        juce::PNGImageFormat().writeImageToStream (m, f3);
        std::printf ("    snapshots: %s\n", outDir.getFullPathName().toRawUTF8());
    }
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::File outDir (argc > 1 ? juce::String (argv[1]) : juce::File::getCurrentWorkingDirectory().getFullPathName());
    outDir.createDirectory();
    if (argc > 2 && juce::String (argv[2]) == "uionly") { processorTests (outDir); return failures == 0 ? 0 : 1; }
    if (argc > 4 && juce::String (argv[4]) == "folderonly") { detectFolder (juce::File (juce::String (argv[2])), juce::String (argv[3]).getIntValue()); return 0; }
    shiftMath();
    fileNames();
    detectSynthetic();
    detectRepoVocals();
    if (argc > 2) detectFolder (juce::File (juce::String (argv[2])), argc > 3 ? juce::String (argv[3]).getIntValue() : 60);
    shiftQuality();
    processorTests (outDir);
    std::printf ("\n%s: %d failure(s)\n", failures == 0 ? "ALL PASSED" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
