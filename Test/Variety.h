// Slice variety measurement (1.5): how many of the vocal's slices the chopper actually uses.
// Included from Main.cpp after its helpers; run with `AutoChopTest variety [outDir]`.
// Compiles against 1.4 too (AC_PICKER_V2 is only defined from 1.5), so before / after use the same code.
#pragma once

namespace variety
{
struct Stat { double sum = 0; int n = 0; void add (double x) { sum += x; ++n; } double mean() const { return n ? sum / n : 0.0; } };

static std::set<int> usedOf (const ac::Pattern& p) { std::set<int> u; for (auto& e : p.events) u.insert (e.slice); return u; }

// Slices that actually sound over the pattern's bars with RANDOM at `amount` (pattern slice or RANDOM's swap).
static std::set<int> usedWithRandom (const ac::Snapshot& s, float amount, int fromBar = 0)
{
    std::set<int> u;
    const auto& p = s.pattern;
    for (int k = 0; k < (int) p.events.size(); ++k)
    {
        const auto& e = p.events[(size_t) k];
        const juce::int64 bar = fromBar + e.tick / ac::ticksPerBar;
#ifdef AC_PICKER_V2
        const auto v = ac::varyChop (p, k, bar, amount, s.picker, &s.slices);
#else
        const auto v = ac::varyChop (p, k, bar, amount);
#endif
        if (v.skip) continue;
        u.insert (v.slice >= 0 ? v.slice : e.slice);
    }
    return u;
}

static int quarters (const std::set<int>& u, int n)
{
    std::set<int> q;
    for (int x : u) q.insert (juce::jlimit (0, 3, x * 4 / juce::jmax (1, n)));
    return (int) q.size();
}

static double overlap (const std::set<int>& a, const std::set<int>& b)   // share of b already in a
{
    if (b.empty()) return 0.0;
    int k = 0; for (int x : b) if (a.count (x)) ++k;
    return (double) k / (double) b.size();
}

static juce::String list (const std::set<int>& u, const ac::Pattern* p = nullptr)
{
    juce::String s;
    for (int x : u)
    {
        int c = 0; if (p) for (auto& e : p->events) if (e.slice == x) ++c;
        s << (x + 1) << (p ? "x" + juce::String (c) : juce::String()) << " ";
    }
    return s.trim();
}

static void run (const juce::File& outDir, bool longer)
{
    std::printf ("\n== Slice variety (8 bars, %s) ==\n", longer ? "longer real vocals (measurement only)" : "our test vocals");
    const int styles[] = { ac::stutterHouse, ac::ukGarage, ac::deepHouse, ac::techHouse, ac::speedGarage, ac::jerseyClub };
    const int sizes[] = { ac::sizeSyllable, ac::sizeWord };
    juce::String csv = "vocal,size,style,slices,chop_used,chop_quarters,reroll_union5,reroll_overlap,slices_key_union5,slices_key_overlap,random50_used,hook_share\n";
    Stat tHookChange, tUsed, tN, tUnion, tOverlap, tSwapUnion, tSwapOverlap, tRand, tHook, tQuart, tSizeUsed;
    for (int v = 0; v < 3; ++v)
        for (int size : sizes)
            for (int style : styles)
            {
                auto p = makeProc();
                setParam (*p, "size", (float) size);
                setParam (*p, "bars", 3);   // 8 bars
                setParam (*p, "style", (float) style);
                if (longer) loadPath (*p, legacyPath (v), 7000u + (uint32_t) style, false); else loadVocal (*p, v, 7000u + (uint32_t) style);
                p->regenerateIfNeeded();
                const int n = (int) p->getSnapshot()->slices.size();
                Stat used, quart, hook, rand, hch; std::set<int> uni, prev; Stat ov; int prevHook = -1;
                for (int r = 0; r < 5; ++r)
                {
                    p->chopWithSeed (9000u + (uint32_t) (r * 7919 + style * 31 + v * 3 + size));
                    auto s = p->getSnapshot();
                    const auto u = usedOf (s->pattern);
                    used.add ((double) u.size()); quart.add (quarters (u, n));
                    std::map<int, int> c; for (auto& e : s->pattern.events) ++c[e.slice];
                    int top = 0, topSlice = -1; for (auto& [k, x] : c) if (x > top) { top = x; topSlice = k; }
                    if (r > 0) hch.add (topSlice != prevHook ? 1.0 : 0.0);
                    prevHook = topSlice;
                    hook.add ((double) top / std::max<size_t> ((size_t) 1, s->pattern.events.size()));
                    rand.add ((double) usedWithRandom (*s, 50.0f).size());
                    if (r > 0) ov.add (overlap (prev, u));
                    uni.insert (u.begin(), u.end()); prev = u;
                    if (r == 0 && v == 0)
                        std::printf ("  %-14s %-4s %2d slices  chop: %s\n", ac::styleName (style), size == ac::sizeWord ? "WORD" : "SYL", n, list (u, &s->pattern).toRawUTF8());
                }
                // SLICES key, 5 presses
                std::set<int> suni = usedOf (p->getSnapshot()->pattern), sprev = suni; Stat sov;
                for (int r = 0; r < 5; ++r)
                {
                    p->swapSlices (500u + (uint32_t) r * 13u);
                    const auto u = usedOf (p->getSnapshot()->pattern);
                    sov.add (overlap (sprev, u)); suni.insert (u.begin(), u.end()); sprev = u;
                }
                csv << vocalNames[v] << "," << (size == ac::sizeWord ? "WORD" : "SYL") << "," << ac::styleName (style) << "," << n << ","
                    << used.mean() << "," << quart.mean() << "," << (int) uni.size() << "," << ov.mean() << "," << (int) suni.size() << "," << sov.mean() << ","
                    << rand.mean() << "," << hook.mean() << "\n";
                tN.add (n); tUsed.add (used.mean()); tUnion.add ((double) uni.size()); tOverlap.add (ov.mean());
                tSwapUnion.add ((double) suni.size()); tSwapOverlap.add (sov.mean()); tRand.add (rand.mean()); tHook.add (hook.mean()); tHookChange.add (hch.mean()); tQuart.add (quart.mean());
            }
    // SLICES -/+ and CHOP SIZE re-chops: slices used straight after.
    for (int v = 0; v < 3; ++v)
    {
        auto p = makeProc();
        setParam (*p, "bars", 3); setParam (*p, "style", (float) ac::stutterHouse);
        if (longer) loadPath (*p, legacyPath (v), 31u, false); else loadVocal (*p, v, 31u);
        p->regenerateIfNeeded();
        const int n0 = (int) p->getSnapshot()->slices.size();
        p->setSliceCount (n0 + 4);
        auto s = p->getSnapshot();
        tSizeUsed.add ((double) usedOf (s->pattern).size() / std::max<size_t> ((size_t) 1, s->slices.size()));
        setParam (*p, "size", (float) ac::sizeWord); p->regenerateIfNeeded();
        s = p->getSnapshot();
        tSizeUsed.add ((double) usedOf (s->pattern).size() / std::max<size_t> ((size_t) 1, s->slices.size()));
    }
    std::printf ("\n  Averages over 3 vocals x SYL/WORD x 6 styles, 8 bars:\n");
    if (longer) { outDir.createDirectory(); outDir.getChildFile ("variety-longer.csv").replaceWithText (csv); }
    std::printf ("    slices in the vocal            %.1f\n", tN.mean());
    std::printf ("    one CHOP uses                  %.1f slices  (%.0f%%), across %.1f of 4 quarters of the vocal\n", tUsed.mean(), 100.0 * tUsed.mean() / tN.mean(), tQuart.mean());
    std::printf ("    5 CHOPs in a row, together     %.1f slices  (%.0f%%)\n", tUnion.mean(), 100.0 * tUnion.mean() / tN.mean());
    std::printf ("    next CHOP repeats              %.0f%% of the last one's slices\n", 100.0 * tOverlap.mean());
    std::printf ("    5 SLICES presses, together     %.1f slices  (%.0f%%), each press repeats %.0f%%\n", tSwapUnion.mean(), 100.0 * tSwapUnion.mean() / tN.mean(), 100.0 * tSwapOverlap.mean());
    std::printf ("    RANDOM 50, 8 bars              %.1f slices  (%.0f%%)\n", tRand.mean(), 100.0 * tRand.mean() / tN.mean());
    std::printf ("    most-used slice                %.0f%% of hits\n", 100.0 * tHook.mean());
    std::printf ("    next CHOP has a new main slice %.0f%% of the time\n", 100.0 * tHookChange.mean());
    std::printf ("    after SLICES -/+ or CHOP SIZE  %.0f%% of slices used\n", 100.0 * tSizeUsed.mean());
    if (! longer) { outDir.createDirectory(); outDir.getChildFile ("variety.csv").replaceWithText (csv); }
}

// Short WAVs for Sam: the same vocal + style, three CHOP presses back to back (8 bars each would be too long:
// 4 bars of each at 128 BPM = 7.5 s x ... so: 2 bars per press x 3 presses = 11.25 s at 128).
static void wavs (const juce::File& dir, bool includeRandom)
{
    struct C { int v, style, size; const char* name; };
    const C cases[] = { { 0, ac::stutterHouse, ac::sizeWord, "stutter-house_take-me-higher" },
                        { 1, ac::ukGarage, ac::sizeSyllable, "uk-garage_feel-the-music" },
                        { 2, ac::techHouse, ac::sizeWord, "tech-house_move-your-body" } };
    const double bpm = 128.0;
    for (auto& c : cases)
    {
        juce::AudioBuffer<float> all (2, 0);
        for (int r = 0; r < 3; ++r)
        {
            auto p = makeProc (hz::LicenceInfo::pro, 44100.0);
            setParam (*p, "size", (float) c.size); setParam (*p, "bars", 1); setParam (*p, "style", (float) c.style);
            setParam (*p, "swing", ac::styleSwing (c.style)); setParam (*p, "space", ac::styleSpace (c.style)); setParam (*p, "move", ac::styleMove (c.style));
            setParam (*p, "fade", 60.0f);
            loadVocal (*p, c.v, 4242u);
            p->regenerateIfNeeded();
            for (int k = 0; k <= r; ++k) p->chopWithSeed (100u + (uint32_t) k * 977u);   // CHOP pressed r+1 times
            if (includeRandom) setParam (*p, "random", 50.0f);
            p->ensureStretched (bpm);
            juce::AudioBuffer<float> one;
            if (! p->render (one, 44100.0, bpm)) continue;
            const int start = all.getNumSamples();
            juce::AudioBuffer<float> grown (2, start + one.getNumSamples());
            for (int ch = 0; ch < 2; ++ch) { if (start > 0) grown.copyFrom (ch, 0, all, ch, 0, start); grown.copyFrom (ch, start, one, ch, 0, one.getNumSamples()); }
            all = grown;
        }
        writeWav (dir.getChildFile (juce::String (c.name) + (includeRandom ? "_random50" : "") + ".wav"), all, 44100.0);
        std::printf ("  wrote %s (%.1f s)\n", c.name, all.getNumSamples() / 44100.0);
    }
}
} // namespace variety

namespace variety
{
// Debug: FADE 0 clicks per style over several seeds (sine source, Logic-like host), to tell picker changes from engine bugs.
static void clickScan (int style, float fade)
{
    const double rate = 48000.0;
    juce::AudioBuffer<float> sine (1, (int) (rate * 8.0));
    for (int i = 0; i < sine.getNumSamples(); ++i)
    {
        const double t = i / rate;
        sine.setSample (0, i, (float) (0.8 * (0.35 + 0.65 * (0.5 + 0.5 * std::sin (juce::MathConstants<double>::twoPi * 2.0 * t))) * std::sin (juce::MathConstants<double>::twoPi * 220.0 * t)));
    }
    int bad = 0;
    for (uint32_t seed = 90; seed < 130; ++seed)
    {
        auto p = makeProc (hz::LicenceInfo::pro, rate, 512);
        setParam (*p, "style", (float) style); setParam (*p, "space", 0); setParam (*p, "gate", 80); setParam (*p, "fade", fade);
        setParam (*p, "move", ac::styleMove (style));
        p->loadAudio (sine, rate, "sine 120bpm.wav", {}, seed);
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
        if (c > 0)
        {
            ++bad; std::printf ("  seed %u: %d clicks at", seed, c);
            const double lim = natural * 1.6 + 0.004; juce::int64 last = -1000;
            for (int i = 2; i < out.getNumSamples(); ++i)
                if (std::abs (out.getSample (0, i) - 2.0f * out.getSample (0, i - 1) + out.getSample (0, i - 2)) > lim && i - last > 200)
                { last = i; std::printf (" %.3fs", i / rate); }
            std::printf ("\n");
        }
    }
    std::printf ("%s FADE %.0f: %d of 40 seeds click\n", ac::styleName (style), fade, bad);
}
}

namespace variety
{
// 1.6: the same vocal + style + seed at 1x, 2x (tape) and 2x KEEP PITCH (and 1/2x): 2 bars, played twice.
static void speedWavs (const juce::File& dir)
{
    struct C { int v, style, size; const char* name; };
    const C cases[] = { { 0, ac::stutterHouse, ac::sizeSyllable, "stutter-house_take-me-higher" },
                        { 1, ac::ukGarage, ac::sizeWord, "uk-garage_feel-the-music" } };
    struct S { int idx; bool keep; const char* tag; };
    const S speeds[] = { { 1, false, "1 - 1x (as before)" }, { 3, false, "2 - 2x KEEP PITCH off (sped up, +12)" },
                         { 3, true, "3 - 2x KEEP PITCH on (same pitch)" }, { 0, false, "4 - half speed KEEP PITCH off" } };
    const double bpm = 128.0;
    for (auto& c : cases)
        for (auto& sp : speeds)
        {
            auto p = makeProc (hz::LicenceInfo::pro, 44100.0);
            setParam (*p, "size", (float) c.size); setParam (*p, "bars", 1); setParam (*p, "style", (float) c.style);
            setParam (*p, "swing", ac::styleSwing (c.style)); setParam (*p, "space", ac::styleSpace (c.style)); setParam (*p, "move", ac::styleMove (c.style));
            setParam (*p, "fade", 60.0f);
            setParam (*p, "speed", (float) sp.idx); setParam (*p, "keepPitch", sp.keep ? 1.0f : 0.0f);
            loadVocal (*p, c.v, 4242u);
            p->regenerateIfNeeded();
            p->ensureStretched (bpm);
            juce::AudioBuffer<float> r;
            if (! p->render (r, 44100.0, bpm)) continue;
            juce::AudioBuffer<float> two (2, r.getNumSamples() * 2);
            for (int ch = 0; ch < 2; ++ch) { two.copyFrom (ch, 0, r, ch, 0, r.getNumSamples()); two.copyFrom (ch, r.getNumSamples(), r, ch, 0, r.getNumSamples()); }
            writeWav (dir.getChildFile (juce::String (c.name) + " " + sp.tag + ".wav"), two, 44100.0);
            std::printf ("  %s %s: %d slices, %.1f s\n", c.name, sp.tag, (int) p->getSnapshot()->slices.size(), two.getNumSamples() / 44100.0);
        }
}
}
