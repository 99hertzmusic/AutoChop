#include "KeyShift.h"
#include "ChopCore.h"
#include "AutoFind/Analysis.h"
#include <cmath>
#include <vector>
#include <regex>

namespace ac
{
juce::String noteName (int pc)
{
    static const char* n[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };   // sharps, like Splice key tags
    return n[((pc % 12) + 12) % 12];
}

juce::String keyName (int key)
{
    if (key < 0 || key >= numKeys) return "OFF";
    return noteName (keyTonic (key)) + (keyIsMinor (key) ? " MIN" : " MAJ");
}

int keyShift (int vocalKey, int trackKey)
{
    if (vocalKey < 0 || trackKey < 0 || vocalKey >= numKeys || trackKey >= numKeys) return 0;
    int d = ((keyScaleRoot (trackKey) - keyScaleRoot (vocalKey)) % 12 + 12) % 12;   // 0..11 up
    if (d > 5) d -= 12;                                                                // -6..+5: a tritone goes down
    return d;
}

int keyFromFilenameLegacy (const juce::String& fileName)
{
    const auto base = juce::File::createFileWithoutCheckingPath ("/" + fileName).getFileNameWithoutExtension();
    auto toks = juce::StringArray::fromTokens (base, "_ -.()[]", "");
    toks.removeEmptyStrings();
    auto quality = [] (juce::String q) -> int   // 0 major, 1 minor, -1 not a key word
    {
        q = q.toLowerCase();
        if (q == "maj" || q == "major") return 0;
        if (q == "min" || q == "minor" || q == "m") return 1;
        return -1;
    };
    int found = -1;
    for (int i = 0; i < toks.size(); ++i)
    {
        const auto& t = toks[i];
        if (t.isEmpty()) continue;
        const juce::juce_wchar c0 = t[0];
        if (c0 < 'A' || c0 > 'G') continue;
        static const int natural[] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
        int pc = natural[c0 - 'A'];
        int at = 1;
        if (t.length() > 1 && t[1] == '#') { ++pc; at = 2; }
        else if (t.length() > 1 && t[1] == 'b' && (t.length() == 2 || quality (t.substring (2)) >= 0)) { --pc; at = 2; }
        const auto rest = t.substring (at);
        int q = -1;
        if (rest.isEmpty())
        {
            if (i + 1 < toks.size() && toks[i + 1] != "m") q = quality (toks[i + 1]);   // "E_Min", "C Major"
        }
        else if (rest == "M") q = -1;              // ambiguous, skip
        else q = quality (rest);
        if (q < 0) continue;
        found = (q == 1 ? 12 : 0) + ((pc % 12) + 12) % 12;   // the last key-like token wins (names put the key last)
    }
    return found;
}

// 1.8: AutoFind 1.2.2's reader (Source/AutoFind/Analysis.cpp): "_Fm", "_F#min", "_Bbmaj", "_C_Major", a bare note between
// separators = major ("_F_" -> F MAJ, as AutoFind reads it), octave notes ("C3"), "Fsharp" / "Bflat".
int keyFromFilename (const juce::String& fileName)
{
    const auto base = juce::File::createFileWithoutCheckingPath ("/" + fileName).getFileNameWithoutExtension();
    // One addition to AutoFind's reader: a mode WORD after a separator ("_C_Min", "_G#_MINOR", "_C-MINOR") joins its note.
    // AutoFind reads those as major (5 of 400 labelled vocal loops; the 1.7 reader got them right).
    static const std::regex joinMode (R"(((?:^|[_\-\s\(\[,])[A-Ga-g](?:#|b)?)[_\-\s]+([Mm][Ii][Nn][Oo][Rr]|[Mm][Ii][Nn]|[Mm][Aa][Jj][Oo][Rr]|[Mm][Aa][Jj])(?=$|[_\-\s\)\]\.,]))");
    const auto joined = std::regex_replace (base.toStdString(), joinMode, "$1$2");
    int root = -1; bool minor = false;
    if (! af::keyFromFilename (joined, root, minor) || root < 0) return -1;
    return (minor ? 12 : 0) + root % 12;
}

// 1.8: AutoFind's key model (note salience + bass root per ~0.37 s frame -> 5 small sequence nets) on the vocal.
KeyResult detectKeyModel (const juce::AudioBuffer<float>& audio, double sr)
{
    KeyResult r;
    const int n = audio.getNumSamples(), ch = audio.getNumChannels();
    if (n < 16 || ch < 1 || sr <= 0) return r;
    std::vector<float> mono ((size_t) n, 0.0f);
    for (int c = 0; c < ch; ++c)
    {
        const float* x = audio.getReadPointer (c);
        for (int i = 0; i < n; ++i) mono[(size_t) i] += x[i] / (float) ch;
    }
    double lr = 0.0;
    const auto low = af::downsample (mono.data(), n, sr, lr);
    std::vector<float>().swap (mono);
    const auto k = af::detectKey (low, lr);
    r.tuningCents = k.tuningCents;
    for (int i = 0; i < 12; ++i) r.chroma[(size_t) i] = k.chroma[(size_t) i];
    {
        float sum = 0.0f; for (auto v : r.chroma) sum += v;
        if (sum > 0.0f) for (auto& v : r.chroma) v /= sum;
    }
    for (int i = 0; i < numKeys; ++i) r.scores[(size_t) i] = k.prob[(size_t) i];
    if (! k.valid()) return r;
    r.key = (k.minor ? 12 : 0) + k.root;
    r.confidence = k.confidence;
    // margin: how far ahead of the best key with other notes (the relative shifts the same, so it doesn't count)
    float other = 0.0f;
    for (int i = 0; i < numKeys; ++i) if (keyScaleRoot (i) != keyScaleRoot (r.key)) other = juce::jmax (other, k.prob[(size_t) i]);
    r.margin = k.prob[(size_t) r.key] - other;
    return r;
}

// ── YIN ─────────────────────────────────────────────────────────────────────────
double yinPitch (const float* x, int n, double sr, double minHz, double maxHz, float* clarity)
{
    if (clarity != nullptr) *clarity = 0.0f;
    const int tauMin = juce::jmax (2, (int) std::floor (sr / maxHz));
    const int tauMax = juce::jmin (n / 2, (int) std::ceil (sr / minHz));
    const int W = n - tauMax;
    if (tauMax <= tauMin + 2 || W < 16) return 0.0;
    std::vector<double> d ((size_t) tauMax + 1, 0.0), cm ((size_t) tauMax + 1, 1.0);
    for (int tau = 1; tau <= tauMax; ++tau)
    {
        double s = 0.0;
        for (int i = 0; i < W; ++i) { const double e = (double) x[i] - (double) x[i + tau]; s += e * e; }
        d[(size_t) tau] = s;
    }
    double run = 0.0;
    for (int tau = 1; tau <= tauMax; ++tau)
    {
        run += d[(size_t) tau];
        cm[(size_t) tau] = run > 0.0 ? d[(size_t) tau] * tau / run : 1.0;
    }
    // The first dip that is nearly as deep as the deepest one. (Plain YIN takes the first dip under 0.15, which
    // locks onto the 2nd / 3rd harmonic when a formant boosts it over a weak fundamental: a fifth or octave out.)
    double gmin = 1.0;
    for (int tau = tauMin; tau < tauMax; ++tau) gmin = juce::jmin (gmin, cm[(size_t) tau]);
    const double thresh = juce::jmin (0.15, gmin + 0.05);
    int best = -1;
    for (int tau = tauMin; tau < tauMax; ++tau)
        if (cm[(size_t) tau] < thresh)
        {
            while (tau + 1 < tauMax && cm[(size_t) tau + 1] < cm[(size_t) tau]) ++tau;
            best = tau;
            break;
        }
    if (best < 0)
    {
        best = tauMin;
        for (int tau = tauMin; tau < tauMax; ++tau) if (cm[(size_t) tau] < cm[(size_t) best]) best = tau;
        if (cm[(size_t) best] > 0.35) return 0.0;
    }
    double t = best;
    if (best > 1 && best < tauMax)
    {
        const double a = cm[(size_t) best - 1], b = cm[(size_t) best], c = cm[(size_t) best + 1];
        const double den = a - 2.0 * b + c;
        if (std::abs (den) > 1.0e-12) t += juce::jlimit (-0.5, 0.5, 0.5 * (a - c) / den);
    }
    if (clarity != nullptr) *clarity = (float) juce::jlimit (0.0, 1.0, 1.0 - cm[(size_t) best]);
    return sr / t;
}

// ── Key profiles ────────────────────────────────────────────────────────────────
// Aarden-Essen: how long each scale note lasts in sung melodies (suits a vocal better than probe-tone profiles),
// matched against the square root of the note histogram (so a few long-held notes don't drown the rest).
// Picked on 200 key-labelled sample-pack vocal loops: KK 36 %, Temperley 57 %, Aarden 60 %, Aarden on sqrt 66 %
// right notes (the right shift); checked on 200 other loops.
static float correlate (const std::array<float, 12>& x, const float* prof, int rot)
{
    double mx = 0, mp = 0;
    for (int i = 0; i < 12; ++i) { mx += x[(size_t) i]; mp += prof[i]; }
    mx /= 12.0; mp /= 12.0;
    double sxy = 0, sxx = 0, syy = 0;
    for (int i = 0; i < 12; ++i)
    {
        const double a = x[(size_t) ((i + rot) % 12)] - mx, b = prof[i] - mp;
        sxy += a * b; sxx += a * a; syy += b * b;
    }
    return sxx > 0 && syy > 0 ? (float) (sxy / std::sqrt (sxx * syy)) : 0.0f;
}

static void scoreKeys (const std::array<float, 12>& chroma, std::array<float, numKeys>& out)
{
    static const float aaMaj[] = { 17.77f, 0.15f, 14.93f, 0.16f, 19.80f, 11.36f, 0.29f, 22.06f, 0.15f, 8.15f, 0.23f, 4.95f };
    static const float aaMin[] = { 18.26f, 0.74f, 14.05f, 16.86f, 0.70f, 14.44f, 0.70f, 18.62f, 4.57f, 1.93f, 7.38f, 1.76f };
    std::array<float, 12> x {};
    for (int i = 0; i < 12; ++i) x[(size_t) i] = std::sqrt (juce::jmax (0.0f, chroma[(size_t) i]));
    for (int k = 0; k < 12; ++k)
    {
        out[(size_t) k]      = correlate (x, aaMaj, k);
        out[(size_t) k + 12] = correlate (x, aaMin, k);
    }
}

KeyResult detectKey (const juce::AudioBuffer<float>& audio, double sr)
{
    KeyResult res;
    const int n = audio.getNumSamples(), ch = audio.getNumChannels();
    if (n < 2048 || ch < 1 || sr <= 0.0) return res;

    // Mono, low-passed (zero-phase) and decimated to ~11 kHz: plenty for sung pitch, ~16x less work.
    const int dec = juce::jmax (1, (int) std::lround (sr / 11025.0));
    std::vector<float> mono ((size_t) n, 0.0f);
    for (int c = 0; c < ch; ++c) { const float* x = audio.getReadPointer (c); for (int i = 0; i < n; ++i) mono[(size_t) i] += x[i] / (float) ch; }
    if (dec > 1)
    {
        const double fc = 0.42 * sr / dec;
        for (int pass = 0; pass < 2; ++pass)
        {
            if (pass == 1) std::reverse (mono.begin(), mono.end());
            for (double q : { 0.5412, 1.3066 })
            {
                juce::IIRFilter f; f.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, fc, q));
                f.processSamples (mono.data(), n);
            }
            if (pass == 1) std::reverse (mono.begin(), mono.end());
        }
    }
    const double r2 = sr / dec;
    std::vector<float> y ((size_t) (n / dec));
    for (size_t i = 0; i < y.size(); ++i) y[i] = mono[i * (size_t) dec];
    const int m = (int) y.size();
    const int frame = juce::jmax (256, (int) std::lround (0.046 * r2)), hop = juce::jmax (32, (int) std::lround (0.008 * r2));
    if (m < frame * 2) return res;

    struct F { double midi = 0.0; float w = 0.0f; bool voiced = false; };
    std::vector<F> fr;
    float maxRms = 0.0f;
    std::vector<float> rmsv;
    for (int s = 0; s + frame <= m; s += hop)
    {
        double e = 0.0;
        for (int i = 0; i < frame; ++i) e += (double) y[(size_t) (s + i)] * y[(size_t) (s + i)];
        rmsv.push_back ((float) std::sqrt (e / frame));
        maxRms = juce::jmax (maxRms, rmsv.back());
    }
    if (maxRms <= 1.0e-6f) return res;
    {
        int idx = 0;
        for (int s = 0; s + frame <= m; s += hop, ++idx)
        {
            F f;
            const float rms = rmsv[(size_t) idx];
            if (rms > maxRms * 0.04f)   // within ~28 dB of the loudest moment (skips breaths, reverb tails)
            {
                float clar = 0.0f;
                const double hz = yinPitch (y.data() + s, frame, r2, 70.0, 1100.0, &clar);
                if (hz > 0.0 && clar > 0.8f)
                {
                    f.voiced = true;
                    f.midi = 69.0 + 12.0 * std::log2 (hz / 440.0);
                    f.w = rms * clar;
                }
            }
            fr.push_back (f);
        }
    }
    // Steady frames only (both neighbours within a third of a semitone): drops slides, consonants and octave slips.
    std::vector<int> steady;
    for (size_t i = 1; i + 1 < fr.size(); ++i)
        if (fr[i].voiced && fr[i - 1].voiced && fr[i + 1].voiced
            && std::abs (fr[i].midi - fr[i - 1].midi) < 0.35 && std::abs (fr[i + 1].midi - fr[i].midi) < 0.35)
            steady.push_back ((int) i);
    if (steady.size() < 12) return res;

    // The singer's tuning (circular mean of how far each frame sits from the nearest semitone).
    double cs = 0.0, sn = 0.0;
    for (int i : steady)
    {
        const double a = juce::MathConstants<double>::twoPi * (fr[(size_t) i].midi - std::round (fr[(size_t) i].midi));
        cs += fr[(size_t) i].w * std::cos (a); sn += fr[(size_t) i].w * std::sin (a);
    }
    const double offset = std::atan2 (sn, cs) / juce::MathConstants<double>::twoPi;   // semitones, -0.5..0.5
    res.tuningCents = (float) (offset * 100.0);

    std::array<double, 12> h {};
    double total = 0.0;
    for (int i : steady)
    {
        const double mm = fr[(size_t) i].midi - offset;
        const double nearest = std::round (mm);
        const double w = fr[(size_t) i].w * juce::jmax (0.0, 1.0 - 2.0 * std::abs (mm - nearest));   // in tune counts most
        h[(size_t) (((int) nearest % 12 + 12) % 12)] += w;
        total += w;
    }
    if (total <= 0.0) return res;
    for (int i = 0; i < 12; ++i) res.chroma[(size_t) i] = (float) (h[(size_t) i] / total);
    scoreKeys (res.chroma, res.scores);
    int best = 0;
    for (int k = 1; k < numKeys; ++k) if (res.scores[(size_t) k] > res.scores[(size_t) best]) best = k;
    res.key = best;
    res.confidence = juce::jlimit (0.0f, 1.0f, res.scores[(size_t) best]);
    float other = -1.0f;
    for (int k = 0; k < numKeys; ++k) if (keyScaleRoot (k) != keyScaleRoot (best)) other = juce::jmax (other, res.scores[(size_t) k]);
    res.margin = res.scores[(size_t) best] - other;
    return res;
}

// ── Pitch shift, same length, formants kept ─────────────────────────────────────
void pitchShiftKeepLength (const juce::AudioBuffer<float>& in, double sr, int semitones, juce::AudioBuffer<float>& out)
{
    const int n = in.getNumSamples(), ch = in.getNumChannels();
    if (semitones == 0 || n < 4096) { out.makeCopyOf (in); return; }
    const double r = std::pow (2.0, semitones / 12.0);
    juce::AudioBuffer<float> longer, pitched;
    stretch (in, sr, r, longer);                       // r times as long, same pitch (WSOLA)
    changeSpeed (longer, sr, r, false, pitched);       // played r times as fast: original length, pitch x r (tape)
    juce::AudioBuffer<float> exact (ch, n);
    exact.clear();
    for (int c = 0; c < ch; ++c) exact.copyFrom (c, 0, pitched, c, 0, juce::jmin (n, pitched.getNumSamples()));
    formantShift (exact, sr, -semitones, out);         // the voice's formants back where they were (no chipmunk)
}
} // namespace ac
