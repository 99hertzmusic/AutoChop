#include "ChopCore.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <regex>

namespace ac
{
// ── Rng / Euclid ────────────────────────────────────────────────────────────────
int Rng::pick (const std::vector<double>& w)
{
    double total = 0.0;
    for (auto x : w) total += juce::jmax (0.0, x);
    if (total <= 0.0) return -1;
    double r = uniform() * total;
    for (size_t i = 0; i < w.size(); ++i)
    {
        r -= juce::jmax (0.0, w[i]);
        if (r < 0.0) return (int) i;
    }
    for (size_t i = w.size(); i-- > 0;) if (w[i] > 0.0) return (int) i;
    return -1;
}

std::vector<bool> euclid (int pulses, int steps, int rotation)
{
    if (steps <= 0) return {};
    pulses = juce::jlimit (0, steps, pulses);
    std::vector<bool> pat;
    if (pulses == 0) pat.assign ((size_t) steps, false);
    else if (pulses == steps) pat.assign ((size_t) steps, true);
    else
    {
        std::vector<std::vector<bool>> a ((size_t) pulses, std::vector<bool> { true }),
                                       b ((size_t) (steps - pulses), std::vector<bool> { false });
        while (b.size() > 1)
        {
            const size_t n = std::min (a.size(), b.size());
            std::vector<std::vector<bool>> merged;
            for (size_t i = 0; i < n; ++i) { auto m = a[i]; m.insert (m.end(), b[i].begin(), b[i].end()); merged.push_back (m); }
            std::vector<std::vector<bool>> rem = a.size() > n ? std::vector<std::vector<bool>> (a.begin() + (long) n, a.end())
                                                              : std::vector<std::vector<bool>> (b.begin() + (long) n, b.end());
            a = merged; b = rem;
        }
        for (auto& g : a) pat.insert (pat.end(), g.begin(), g.end());
        for (auto& g : b) pat.insert (pat.end(), g.begin(), g.end());
    }
    if (rotation != 0)
    {
        const int r = ((rotation % steps) + steps) % steps;
        std::rotate (pat.begin(), pat.begin() + r, pat.end());
    }
    return pat;
}

// ── Helpers ─────────────────────────────────────────────────────────────────────
static std::vector<float> monoOf (const juce::AudioBuffer<float>& a)
{
    const int n = a.getNumSamples(), ch = juce::jmax (1, a.getNumChannels());
    std::vector<float> m ((size_t) n, 0.0f);
    for (int c = 0; c < a.getNumChannels(); ++c)
    {
        const float* d = a.getReadPointer (c);
        for (int i = 0; i < n; ++i) m[(size_t) i] += d[i] / (float) ch;
    }
    return m;
}

// RMS envelope, one value per `hop` samples.
static std::vector<float> rmsEnvelope (const float* x, int n, int hop)
{
    std::vector<float> e ((size_t) (n / hop + 1), 0.0f);
    for (size_t k = 0; k < e.size(); ++k)
    {
        const int a = (int) k * hop, b = juce::jmin (n, a + hop);
        double s = 0.0;
        for (int i = a; i < b; ++i) s += (double) x[i] * x[i];
        e[k] = b > a ? (float) std::sqrt (s / (b - a)) : 0.0f;
    }
    return e;
}

static int nearestZeroCrossing (const float* x, int n, int pos, int radius)
{
    pos = juce::jlimit (0, juce::jmax (0, n - 1), pos);
    for (int d = 0; d <= radius; ++d)
    {
        for (int s : { pos - d, pos + d })
            if (s > 0 && s < n && ((x[s - 1] <= 0.0f && x[s] > 0.0f) || (x[s - 1] >= 0.0f && x[s] < 0.0f)))
                return s;
    }
    return pos;
}

// Move a marker back to the quietest point just before it, so the consonant / attack is kept whole.
static int refineOnset (const float* x, int n, double sr, int pos)
{
    const int win = juce::jmax (8, (int) (0.002 * sr));
    const int lo = juce::jmax (0, pos - (int) (0.03 * sr));
    double best = 1e30; int bestPos = pos;
    for (int p = pos; p >= lo; p -= win / 2)
    {
        double s = 0.0;
        for (int i = p; i < juce::jmin (n, p + win); ++i) s += std::abs (x[i]);
        if (s < best * 0.98) { best = s; bestPos = p; }
    }
    return nearestZeroCrossing (x, n, bestPos, (int) (0.0015 * sr));
}

// Spectral flux as a fraction of each frame's energy (loudness invariant), with the SuperFlux
// max-filter across neighbouring bins so vibrato / held notes don't fire onsets.
static std::vector<float> spectralFlux (const float* x, int n, double sr, int& hopOut, std::vector<float>* frameEnergy)
{
    const int order = sr > 70000.0 ? 11 : 10, N = 1 << order, hop = N / 4;
    hopOut = hop;
    if (n < N * 2) return {};
    const int frames = 1 + (n - N) / hop, bins = N / 2 + 1;
    juce::dsp::FFT fft (order);
    std::vector<float> win ((size_t) N), buf ((size_t) N * 2), prevRef ((size_t) bins, 0.0f), mag ((size_t) bins);
    for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) N);
    std::vector<float> flux ((size_t) frames, 0.0f);
    if (frameEnergy) frameEnergy->assign ((size_t) frames, 0.0f);
    for (int f = 0; f < frames; ++f)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        double e = 0.0;
        for (int i = 0; i < N; ++i) { const float v = x[f * hop + i]; buf[(size_t) i] = v * win[(size_t) i]; e += (double) v * v; }
        if (frameEnergy) (*frameEnergy)[(size_t) f] = (float) std::sqrt (e / N);
        fft.performFrequencyOnlyForwardTransform (buf.data(), true);
        for (int k = 0; k < bins; ++k) mag[(size_t) k] = buf[(size_t) k];
        if (f > 0)
        {
            double up = 0.0, tot = 1e-9;
            for (int k = 0; k < bins; ++k) { up += juce::jmax (0.0f, mag[(size_t) k] - prevRef[(size_t) k]); tot += mag[(size_t) k]; }
            flux[(size_t) f] = (float) (up / tot);
        }
        for (int k = 0; k < bins; ++k)
        {
            float m = 0.0f;
            for (int d = -3; d <= 3; ++d) m = juce::jmax (m, mag[(size_t) juce::jlimit (0, bins - 1, k + d)]);
            prevRef[(size_t) k] = m;
        }
    }
    return flux;
}

// ── Markers ─────────────────────────────────────────────────────────────────────
std::vector<int> cleanMarkers (std::vector<int> m, int total, int minLen)
{
    if (total <= 0) return {};
    minLen = juce::jmax (1, minLen);
    for (auto& v : m) v = juce::jlimit (0, total - 1, v);
    std::sort (m.begin(), m.end());
    m.erase (std::unique (m.begin(), m.end()), m.end());
    std::vector<int> out;
    for (int v : m)
        if (out.empty() || v - out.back() >= minLen) out.push_back (v);   // closer than minLen: merged into the slice before
    while (out.size() > 1 && total - out.back() < minLen) out.pop_back();  // too-short last slice: fold into the previous one
    if (out.size() == 1 && total - out[0] < minLen) out.clear();
    return out;
}

std::vector<int> detectOnsets (const float* x, int n, double sr, double sensitivity)
{
    int hop = 256;
    std::vector<float> energy;
    const auto flux = spectralFlux (x, n, sr, hop, &energy);
    std::vector<int> onsets;
    if (flux.empty()) return onsets;
    const int frames = (int) flux.size(), N = hop * 4;
    const float peakE = *std::max_element (energy.begin(), energy.end());
    const float gate = juce::jmax (peakE * 0.0158f, 1.0e-4f);   // -36 dB under the loudest frame

    const int w = juce::jmax (1, (int) std::lround (0.15 * sr / hop));
    const int minSpacing = juce::jmax (1, (int) std::lround (minSliceSeconds * sr / hop));
    int last = -minSpacing * 2;
    for (int i = 1; i < frames - 1; ++i)
    {
        if (energy[(size_t) i] < gate) continue;
        const float f = flux[(size_t) i];
        if (f < 0.01f || f < flux[(size_t) i - 1] || f < flux[(size_t) i + 1]) continue;
        double mean = 0.0, sq = 0.0; int cnt = 0;
        for (int j = juce::jmax (0, i - w); j <= juce::jmin (frames - 1, i + w); ++j) { mean += flux[(size_t) j]; sq += (double) flux[(size_t) j] * flux[(size_t) j]; ++cnt; }
        mean /= cnt;
        const double sd = std::sqrt (juce::jmax (0.0, sq / cnt - mean * mean));
        if (f <= mean + sensitivity * sd) continue;
        if (i - last < minSpacing)
        {
            if (! onsets.empty() && f > flux[(size_t) last]) { onsets.back() = i; last = i; }
            continue;
        }
        onsets.push_back (i); last = i;
    }
    std::vector<int> out;
    for (int fi : onsets) out.push_back (refineOnset (x, n, sr, fi * hop + N / 2));

    // Silence -> sound edges (a phrase starting after a gap is always a slice start).
    const int eh = juce::jmax (16, (int) (0.01 * sr));
    const auto env = rmsEnvelope (x, n, eh);
    int quiet = 3;
    for (size_t k = 0; k < env.size(); ++k)
    {
        if (env[k] < gate) { ++quiet; continue; }
        if (quiet >= 3) out.push_back (refineOnset (x, n, sr, (int) k * eh));
        quiet = 0;
    }
    std::sort (out.begin(), out.end());
    return out;
}

std::vector<Slice> sliceAudio (const juce::AudioBuffer<float>& audio, double sr, double loopBpm)
{
    const int n = audio.getNumSamples();
    const auto mono = monoOf (audio);
    const float* x = mono.data();
    const int minLen = (int) std::ceil (minSliceSeconds * sr);
    if (n < minLen) return {};

    const int eh = juce::jmax (16, (int) (0.01 * sr));
    const auto env = rmsEnvelope (x, n, eh);
    const float peakE = env.empty() ? 0.0f : *std::max_element (env.begin(), env.end());
    if (peakE < 1.0e-5f) return {};
    const float gate = juce::jmax (peakE * 0.0158f, 1.0e-4f);

    auto markers = detectOnsets (x, n, sr);
    if (env[0] >= gate) markers.push_back (0);
    markers = cleanMarkers (markers, n, minLen);
    if (markers.empty()) markers.push_back (0);

    // Split long phrases into ~beat-sized pieces at their quietest nearby point.
    const int maxLen = juce::jmax (minLen * 4, (int) (loopBpm > 0 ? 2.0 * 60.0 / loopBpm * sr : 1.0 * sr));
    std::vector<int> split = markers;
    for (size_t i = 0; i < markers.size(); ++i)
    {
        const int a = markers[i], b = i + 1 < markers.size() ? markers[i + 1] : n;
        if (b - a <= maxLen + maxLen / 4) continue;
        const int parts = (int) std::ceil ((double) (b - a) / maxLen);
        for (int j = 1; j < parts; ++j)
        {
            const int target = a + (int) ((double) (b - a) * j / parts);
            const int r = maxLen / 8;
            int best = target; double bestE = 1e30;
            for (int p = target - r; p <= target + r; p += eh / 2)
            {
                double s = 0.0;
                for (int q = juce::jmax (0, p - eh / 2); q < juce::jmin (n, p + eh / 2); ++q) s += std::abs (x[q]);
                if (s < bestE) { bestE = s; best = p; }
            }
            split.push_back (nearestZeroCrossing (x, n, best, (int) (0.0015 * sr)));
        }
    }
    markers = cleanMarkers (split, n, minLen);

    std::vector<Slice> out;
    const int tail = (int) (0.02 * sr);
    for (size_t i = 0; i < markers.size(); ++i)
    {
        Slice s;
        s.start = markers[i];
        const int next = i + 1 < markers.size() ? markers[i + 1] : n;
        // Trim a silent tail so a chop doesn't carry a gap of nothing.
        int lastLoud = s.start;
        for (int k = s.start / eh; k * eh < next && k < (int) env.size(); ++k)
            if (env[(size_t) k] >= gate) lastLoud = juce::jmin (next, (k + 1) * eh);
        s.end = juce::jlimit (s.start + minLen, next, lastLoud + tail);
        double sum = 0.0; float pk = 0.0f;
        for (int k = s.start; k < s.end; ++k) { sum += (double) x[k] * x[k]; pk = juce::jmax (pk, std::abs (x[k])); }
        s.rms = (float) std::sqrt (sum / juce::jmax (1, s.length()));
        s.peak = pk;
        if (s.rms < gate * 1.5f) continue;   // silent slice: never used
        out.push_back (s);
    }

    // Too many: merge the shortest slice into its shorter neighbour until we're under the cap.
    while ((int) out.size() > maxSlices)
    {
        size_t k = 0;
        for (size_t i = 1; i < out.size(); ++i) if (out[i].length() < out[k].length()) k = i;
        size_t a, b;
        if (k == 0) { a = 0; b = 1; }
        else if (k == out.size() - 1) { a = k - 1; b = k; }
        else if (out[k - 1].length() <= out[k + 1].length()) { a = k - 1; b = k; }
        else { a = k; b = k + 1; }
        Slice m; m.start = out[a].start; m.end = out[b].end;
        double sum = 0.0; float pk = 0.0f;
        for (int q = m.start; q < m.end; ++q) { sum += (double) x[q] * x[q]; pk = juce::jmax (pk, std::abs (x[q])); }
        m.rms = (float) std::sqrt (sum / juce::jmax (1, m.length())); m.peak = pk;
        out[a] = m;
        out.erase (out.begin() + (long) b);
    }
    return out;
}

// ── Tempo ───────────────────────────────────────────────────────────────────────
double bpmFromFilename (const juce::String& fileName)
{
    const auto name = juce::File::createFileWithoutCheckingPath ("/" + fileName).getFileNameWithoutExtension().toLowerCase().toStdString();
    auto ok = [] (int v) { return v >= 50 && v <= 220; };
    const char* pats[] = { R"((\d{2,3})\s*bpm)", R"(bpm[_\-\s:]?(\d{2,3}))", R"(tempo[_\-\s:]?(\d{2,3}))" };
    for (auto* p : pats)
    {
        std::smatch m;
        if (std::regex_search (name, m, std::regex (p)) && ok (std::stoi (m[1].str()))) return std::stoi (m[1].str());
    }
    // A number standing on its own between separators (Splice style: "ds_vocal_124_am_hook").
    std::smatch m;
    std::string rest = name;
    const std::regex sep (R"((?:^|[_\-\s.])(\d{2,3})(?=$|[_\-\s.]))");
    while (std::regex_search (rest, m, sep))
    {
        const int v = std::stoi (m[1].str());
        if (v >= 60 && v <= 200) return v;
        rest = m.suffix().str();
    }
    return 0.0;
}

int loopBeatsFor (int numSamples, double sr, double bpm)
{
    if (sr <= 0 || bpm <= 0) return 4;
    return juce::jmax (1, (int) std::lround (numSamples / sr * bpm / 60.0));
}

double estimateLoopBpm (const juce::AudioBuffer<float>& audio, double sr)
{
    const auto mono = monoOf (audio);
    const int n = (int) mono.size();
    const double dur = n / sr;
    int hop = 256;
    auto flux = spectralFlux (mono.data(), n, sr, hop, nullptr);
    double best = 0.0;
    if (flux.size() > 64)
    {
        const double mean = std::accumulate (flux.begin(), flux.end(), 0.0) / (double) flux.size();
        for (auto& f : flux) f = (float) juce::jmax (0.0, f - mean);
        const double fps = sr / hop;
        auto ac = [&] (double lag)
        {
            const int l0 = (int) lag; const double fr = lag - l0;
            double s0 = 0, s1 = 0;
            for (size_t i = 0; i + (size_t) l0 + 1 < flux.size(); ++i)
            {
                s0 += (double) flux[i] * flux[i + (size_t) l0];
                s1 += (double) flux[i] * flux[i + (size_t) l0 + 1];
            }
            return (s0 * (1.0 - fr) + s1 * fr) / (double) flux.size();
        };
        double bestScore = -1.0;
        for (double bpm = 70.0; bpm <= 180.0; bpm += 0.5)
        {
            const double beat = 60.0 / bpm * fps;
            if (beat * 4 >= flux.size() / 2) continue;
            const double prior = std::exp (-0.5 * std::pow (std::log2 (bpm / 122.0) / 0.35, 2.0));
            const double score = (ac (beat) + 0.5 * ac (beat * 2) + 0.5 * ac (beat * 4)) * prior;
            if (score > bestScore) { bestScore = score; best = bpm; }
        }
    }
    // Loops are cut to whole beats: snap to the tempo that makes the length exact.
    auto snap = [&] (double bpm) -> double
    {
        const double beats = dur * bpm / 60.0;
        const double b4 = std::round (beats / 4.0) * 4.0, b1 = std::round (beats);
        for (double b : { b4, b1 })
            if (b >= 1.0)
            {
                const double t = b * 60.0 / dur;
                if (std::abs (t - bpm) / bpm < 0.03) return std::abs (t - std::round (t)) < 0.02 ? std::round (t) : t;
            }
        return 0.0;
    };
    if (best > 0.0)
    {
        if (auto s = snap (best); s > 0.0) return s;
        return best;
    }
    // No rhythm found: assume whole bars near 122 BPM.
    double pick = 0.0, err = 1e9;
    for (int bars = 1; bars <= 32; ++bars)
    {
        const double t = bars * 4 * 60.0 / dur;
        if (t >= 85.0 && t <= 175.0 && std::abs (t - 122.0) < err) { err = std::abs (t - 122.0); pick = t; }
    }
    return pick;
}

// ── WSOLA time-stretch ──────────────────────────────────────────────────────────
void stretch (const juce::AudioBuffer<float>& in, double sr, double factor, juce::AudioBuffer<float>& out)
{
    const int inLen = in.getNumSamples(), ch = in.getNumChannels();
    factor = juce::jlimit (0.25, 4.0, factor);
    const int outLen = juce::jmax (1, (int) std::lround (inLen * factor));
    out.setSize (ch, outLen, false, true, true);
    out.clear();
    const int N = sr > 70000.0 ? 2048 : 1024, Hs = N / 2, tol = N / 4;
    if (inLen < N * 2 || std::abs (factor - 1.0) < 1e-6)
    {
        for (int c = 0; c < ch; ++c) out.copyFrom (c, 0, in, c, 0, juce::jmin (inLen, outLen));
        return;
    }
    const auto mono = monoOf (in);
    std::vector<float> w ((size_t) N), norm ((size_t) outLen, 0.0f);
    for (int i = 0; i < N; ++i) w[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) N);
    const double Ha = Hs / factor;
    int prev = 0;
    for (int k = 0; (long long) k * Hs < outLen; ++k)
    {
        int pos = 0;
        if (k > 0)
        {
            const int nominal = (int) std::lround (k * Ha);
            const int natural = prev + Hs;   // what would follow the last frame
            const int lo = juce::jlimit (0, juce::jmax (0, inLen - N), nominal - tol);
            const int hi = juce::jlimit (0, juce::jmax (0, inLen - N), nominal + tol);
            double bestC = -1e30; pos = juce::jlimit (lo, hi, nominal);
            if (natural + Hs <= inLen)
                for (int p = lo; p <= hi; ++p)
                {
                    double c = 0.0;
                    for (int i = 0; i < Hs; i += 4) c += (double) mono[(size_t) (p + i)] * mono[(size_t) (natural + i)];
                    if (c > bestC) { bestC = c; pos = p; }
                }
        }
        const int o0 = k * Hs;
        for (int i = 0; i < N && o0 + i < outLen; ++i)
        {
            const int si = pos + i;
            if (si >= inLen) break;
            const float wi = (k == 0 && i < Hs) ? 1.0f : w[(size_t) i];   // first frame: no fade-in at the very start
            for (int c = 0; c < ch; ++c) out.addSample (c, o0 + i, in.getSample (c, si) * wi);
            norm[(size_t) (o0 + i)] += wi;
        }
        prev = pos;
    }
    for (int i = 0; i < outLen; ++i)
    {
        const float nm = norm[(size_t) i];
        const float g = nm > 1.0e-4f ? 1.0f / nm : 0.0f;   // edges: only one frame covers them, so this restores it exactly
        for (int c = 0; c < ch; ++c) out.setSample (c, i, out.getSample (c, i) * g);
    }
}

// ── Swing ───────────────────────────────────────────────────────────────────────
double tickToBeats (double tick, float swingPercent)
{
    const double s = juce::jlimit (0.5, 0.75, (double) swingPercent / 100.0);
    const double pair = std::floor (tick / 24.0);
    const double u = (tick - pair * 24.0) / 24.0;
    const double wu = u < 0.5 ? u / 0.5 * s : s + (u - 0.5) / 0.5 * (1.0 - s);
    return (pair + wu) * 0.5;
}

// ── Pattern (de)serialisation ─────────────────────────────────────────────────
juce::String Pattern::toString() const
{
    juce::String s;
    s << "1|" << style << "|" << bars << "|" << (juce::int64) seed << "|" << numSlices << "|";
    for (auto& e : events)
        s << e.tick << "," << e.len << "," << e.slice << "," << e.semis << "," << (e.reverse ? 1 : 0) << "," << e.level << ";";
    return s;
}

Pattern Pattern::fromString (const juce::String& str)
{
    Pattern p;
    auto parts = juce::StringArray::fromTokens (str, "|", "");
    if (parts.size() < 6 || parts[0] != "1") { p.bars = 0; return p; }
    p.style = juce::jlimit (0, numStyles - 1, parts[1].getIntValue());
    p.bars = juce::jlimit (1, 4, parts[2].getIntValue());
    p.seed = (uint32_t) parts[3].getLargeIntValue();
    p.numSlices = parts[4].getIntValue();
    for (auto& ev : juce::StringArray::fromTokens (parts[5], ";", ""))
    {
        auto f = juce::StringArray::fromTokens (ev, ",", "");
        if (f.size() != 6) continue;
        Event e;
        e.tick = f[0].getIntValue(); e.len = f[1].getIntValue(); e.slice = f[2].getIntValue();
        e.semis = f[3].getIntValue(); e.reverse = f[4].getIntValue() != 0; e.level = f[5].getIntValue();
        if (e.tick < 0 || e.tick >= p.lengthTicks() || e.len <= 0 || e.slice < 0) continue;
        p.events.push_back (e);
    }
    return p;
}

// ── Pattern generation ────────────────────────────────────────────────────────
namespace
{
struct Gen
{
    Gen (const std::vector<Slice>& s, double rate, uint64_t seed) : sl (s), sr (rate), rng (seed)
    {
        float maxRms = 1e-9f;
        for (auto& x : sl) maxRms = juce::jmax (maxRms, x.rms);
        for (auto& x : sl)
        {
            const double dur = x.length() / sr;
            const double d = juce::jmin (dur, 0.6) / 0.6;
            score.push_back ((dur < 0.08 ? 0.3 : 1.0) * (0.25 + d) * (0.3 + std::sqrt (x.rms / maxRms)));
        }
        hook = (int) (std::max_element (score.begin(), score.end()) - score.begin());
    }

    // A few slices to build the pattern from; the hook (strongest slice) always comes first.
    std::vector<int> palette (int k, bool preferLong)
    {
        std::vector<int> pal;
        std::vector<double> w = score;
        if (preferLong)
        {
            for (size_t i = 0; i < sl.size(); ++i) w[i] *= juce::jmin (2.0, sl[i].length() / sr);
            hook = (int) (std::max_element (w.begin(), w.end()) - w.begin());
        }
        pal.push_back (hook);
        w[(size_t) hook] = 0.0;
        while ((int) pal.size() < juce::jmin (k, (int) sl.size()))
        {
            const int j = rng.pick (w);
            if (j < 0) break;
            pal.push_back (j); w[(size_t) j] = 0.0;
        }
        return pal;
    }

    // Weighted pick from the palette: the hook is favoured on accent steps, a slice just used is not.
    int choose (const std::vector<int>& pal, int step, bool accent)
    {
        std::vector<double> w;
        for (int s : pal)
        {
            double x = 1.0;
            if (accent && s == pal[0]) x *= 3.0;
            auto it = lastUsed.find (s);
            if (it != lastUsed.end())
            {
                const int gap = step - it->second;
                if (gap < 3) x *= 0.15 + 0.85 * juce::jmax (0, gap) / 3.0;
            }
            w.push_back (x);
        }
        const int k = juce::jmax (0, rng.pick (w));
        lastUsed[pal[(size_t) k]] = step;
        return pal[(size_t) k];
    }

    const std::vector<Slice>& sl;
    double sr;
    Rng rng;
    std::vector<double> score;
    int hook = 0;
    std::map<int, int> lastUsed;
};

using Bar = std::vector<Event>;   // ticks relative to the bar start

Event ev (int tick, int len, int slice, int semis = 0, bool rev = false, int level = 100)
{
    Event e; e.tick = tick; e.len = len; e.slice = slice; e.semis = semis; e.reverse = rev; e.level = level;
    return e;
}

void eraseRange (Bar& b, int fromTick, int toTick)
{
    b.erase (std::remove_if (b.begin(), b.end(), [&] (const Event& e) { return e.tick >= fromTick && e.tick < toTick; }), b.end());
}

// Length = distance to the next hit (capped), so chops play as a phrase.
void legato (Bar& b, int maxTicks, int minTicks)
{
    std::sort (b.begin(), b.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    for (size_t i = 0; i < b.size(); ++i)
    {
        const int next = i + 1 < b.size() ? b[i + 1].tick : ticksPerBar + (b.empty() ? 0 : b[0].tick);
        b[i].len = juce::jlimit (minTicks, maxTicks, next - b[i].tick);
    }
}

Bar roll32 (int fromStep, int toStep, int slice, const std::vector<int>& semis, int levelFrom, int levelTo)
{
    Bar b;
    const int n = (toStep - fromStep) * 2;
    for (int j = 0; j < n; ++j)
        b.push_back (ev (fromStep * ticksPerStep + j * 6, 5, slice, semis.empty() ? 0 : semis[(size_t) juce::jmin (j, (int) semis.size() - 1)],
                         false, levelFrom + (levelTo - levelFrom) * j / juce::jmax (1, n - 1)));
    return b;
}

Bar withFill (Bar b, const Bar& fill, int fromStep, int toStep)
{
    eraseRange (b, fromStep * ticksPerStep, toStep * ticksPerStep);
    b.insert (b.end(), fill.begin(), fill.end());
    return b;
}

// ── Styles ──
std::vector<Bar> gen_deepHouse (Gen& g, int bars)
{
    auto pal = g.palette (4, false);
    std::vector<int> slotSemis { 0, 0, std::vector<int> { 5, -5, 7, 0 }[(size_t) g.rng.below (4)], std::vector<int> { 7, 12, -2, 0 }[(size_t) g.rng.below (4)] };
    auto semisOf = [&] (int slice) { for (size_t i = 0; i < pal.size(); ++i) if (pal[i] == slice) return slotSemis[i]; return 0; };
    const int pulses = 5 + g.rng.below (2);
    const int rot = std::vector<int> { 0, 2, 3, 5 }[(size_t) g.rng.below (4)];
    const auto sk = euclid (pulses, 16, rot);
    Bar a;
    for (int s = 0; s < 16; ++s)
    {
        if (! sk[(size_t) s]) continue;
        const bool accent = s == 0 || s == 6 || s == 10;
        const int slice = g.choose (pal, s, accent);
        a.push_back (ev (s * ticksPerStep, ticksPerStep, slice, semisOf (slice), s != 0 && g.rng.chance (0.06), accent ? 100 : 82));
    }
    legato (a, 3 * ticksPerStep, ticksPerStep);
    // Call and response: bar 2 keeps the rhythm, answers with different slices at the end.
    Bar b = a;
    for (size_t i = b.size() >= 2 ? b.size() - 2 : 0; i < b.size(); ++i)
    {
        const int slice = g.choose (pal, 16 + b[i].tick / ticksPerStep, false);
        b[i].slice = slice; b[i].semis = semisOf (slice);
    }
    std::vector<Bar> out;
    for (int i = 0; i < bars; ++i) out.push_back (i % 2 == 0 ? a : b);
    if (bars == 4 && g.rng.chance (0.5))
        out[3] = withFill (out[3], roll32 (14, 16, pal[0], { 0 }, 70, 95), 14, 16);
    return out;
}

std::vector<Bar> gen_stutterHouse (Gen& g, int bars)
{
    auto pal = g.palette (3, false);
    std::vector<int> slotSemis { 0, g.rng.chance (0.5) ? 12 : 0, g.rng.chance (0.5) ? 7 : -5 };
    Bar a;
    for (int attempt = 0; attempt < 6; ++attempt)
    {
        a.clear();
        int s = 0, hits = 0;
        while (s < 16)
        {
            const double r = g.rng.uniform();
            if (r < 0.45)   // roll: the same chop re-triggered on 16ths
            {
                const int n = juce::jmin (16 - s, std::vector<int> { 2, 2, 3, 4 }[(size_t) g.rng.below (4)]);
                const size_t slot = (size_t) g.rng.below ((int) pal.size());
                const int shape = g.rng.pick ({ 0.6, 0.25, 0.15 });
                for (int j = 0; j < n; ++j)
                {
                    int semis = slotSemis[slot];
                    if (shape == 1) semis += std::vector<int> { 0, 2, 4, 5 }[(size_t) juce::jmin (j, 3)];
                    if (shape == 2 && j == n - 1) semis += 12;
                    a.push_back (ev ((s + j) * ticksPerStep, 10, pal[slot], semis, false, j == 0 ? 100 : 85));
                }
                s += n; hits += n;
            }
            else if (r < 0.65)
            {
                const size_t slot = (size_t) g.rng.below ((int) pal.size());
                a.push_back (ev (s * ticksPerStep, 11, pal[slot], slotSemis[slot], false, 95));
                ++s; ++hits;
            }
            else if (r < 0.83) ++s;   // rest
            else                      // 1/32 double
            {
                const size_t slot = (size_t) g.rng.below ((int) pal.size());
                a.push_back (ev (s * ticksPerStep, 5, pal[slot], slotSemis[slot], false, 92));
                a.push_back (ev (s * ticksPerStep + 6, 5, pal[slot], slotSemis[slot], false, 80));
                ++s; hits += 2;
            }
        }
        if (hits >= 9) break;
    }
    // Always land on the downbeat.
    if (a.empty() || a.front().tick != 0)
    {
        eraseRange (a, 0, ticksPerStep);
        a.insert (a.begin(), ev (0, 10, pal[0], 0, false, 100));
    }
    // One event per tick.
    std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    a.erase (std::unique (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick == y.tick; }), a.end());
    Bar build = withFill (a, roll32 (12, 16, pal[0], { 0, 0, 2, 2, 4, 4, 7, 7 }, 70, 100), 12, 16);
    Bar endRev = build;
    if (! endRev.empty()) { endRev.back().reverse = true; endRev.back().len = 12; }
    std::vector<Bar> out;
    for (int i = 0; i < bars; ++i)
        out.push_back (bars == 1 ? a : (i == bars - 1 ? (bars == 4 ? endRev : build) : (i == 1 && bars == 4 ? build : a)));
    return out;
}

std::vector<Bar> gen_ukGarage (Gen& g, int bars)
{
    auto pal = g.palette (4, false);
    std::vector<int> slotSemis { 0, 12, g.rng.chance (0.5) ? 7 : 0, g.rng.chance (0.5) ? 5 : 12 };
    static const std::vector<std::vector<int>> shapes { { 0, 3, 6, 10, 13 }, { 0, 3, 7, 10, 14 }, { 2, 5, 8, 11, 14 },
                                                        { 0, 4, 6, 10, 12, 15 }, { 0, 3, 6, 9, 12, 14 } };
    const auto& shape = shapes[(size_t) g.rng.below ((int) shapes.size())];
    Bar a;
    std::vector<bool> used (16, false);
    for (int s : shape) used[(size_t) s] = true;
    for (int s : shape)
    {
        const bool accent = s == 0 || s == 6 || s == 10;
        const int slot = [&] { const int sl = g.choose (pal, s, accent); for (size_t i = 0; i < pal.size(); ++i) if (pal[i] == sl) return (int) i; return 0; }();
        const int semis = g.rng.chance (0.22) ? 12 : slotSemis[(size_t) slot];
        a.push_back (ev (s * ticksPerStep, (1 + g.rng.below (2)) * ticksPerStep - 2, pal[(size_t) slot], semis, false, accent ? 100 : 88));
        // Skippy 2-step pair: a quick repeat on the next 16th.
        if (s + 1 < 16 && ! used[(size_t) s + 1] && g.rng.chance (0.35))
        {
            used[(size_t) s + 1] = true;
            a.push_back (ev ((s + 1) * ticksPerStep, ticksPerStep - 2, pal[(size_t) slot], semis, false, 78));
            a[a.size() - 2].len = ticksPerStep - 2;
        }
    }
    // Reversed pre-hit swelling into beat 3.
    if (g.rng.chance (0.45))
    {
        eraseRange (a, 6 * ticksPerStep, 8 * ticksPerStep);
        a.push_back (ev (6 * ticksPerStep, 2 * ticksPerStep, pal[0], 0, true, 90));
    }
    std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    Bar b = a;
    if (! b.empty())
    {
        auto& last = b.back();
        last.slice = pal[(size_t) g.rng.below ((int) pal.size())];
        last.semis = g.rng.chance (0.5) ? 12 : 0;
    }
    std::vector<Bar> out;
    for (int i = 0; i < bars; ++i) out.push_back (i % 2 == 0 ? a : b);
    return out;
}

std::vector<Bar> gen_futurePop (Gen& g, int bars)
{
    auto pal = g.palette (2, true);
    static const std::vector<std::vector<int>> rhythms { { 0, 3, 6, 8, 10, 12, 14 }, { 0, 2, 3, 6, 8, 11, 14 },
                                                         { 0, 3, 6, 10, 12, 13, 14 }, { 0, 3, 6, 9, 12, 14 } };
    static const int scale[] = { -5, -2, 0, 3, 5, 7, 10 };   // minor pentatonic around the original pitch
    const auto& rh = rhythms[(size_t) g.rng.below ((int) rhythms.size())];
    int idx = 2 + g.rng.below (2);
    Bar a;
    for (int s : rh)
    {
        idx += std::vector<int> { -1, 0, 1, 1, -1, 2, -2 }[(size_t) g.rng.below (7)];
        if (idx < 0) idx = -idx;          // bounce off the ends so it doesn't stick at the top
        if (idx > 6) idx = 12 - idx;
        const int slice = pal.size() > 1 && g.rng.chance (0.2) ? pal[1] : pal[0];
        a.push_back (ev (s * ticksPerStep, ticksPerStep, slice, scale[idx], false, s % 4 == 0 ? 100 : 90));
    }
    legato (a, 4 * ticksPerStep, ticksPerStep);
    Bar b = a;
    for (size_t i = b.size() >= 3 ? b.size() - 3 : 0, k = 1; i < b.size(); ++i, ++k)
        b[i].semis = scale[juce::jlimit (0, 6, idx + (int) k)];
    std::vector<Bar> out;
    for (int i = 0; i < bars; ++i) out.push_back (i % 2 == 0 ? a : b);
    if (bars >= 2)
        out[(size_t) bars - 1] = withFill (out[(size_t) bars - 1], roll32 (12, 16, pal[0], { 0, 0, 3, 3, 5, 5, 7, 7 }, 65, 100), 12, 16);
    return out;
}

std::vector<Bar> gen_ambient (Gen& g, int bars)
{
    auto pal = g.palette (3, true);
    auto makeBar = [&]
    {
        Bar a;
        const int count = 2 + g.rng.below (2);
        std::vector<int> cand { 0, 4, 6, 8, 10, 12 }, pos;
        while ((int) pos.size() < count && ! cand.empty())
        {
            const int k = g.rng.below ((int) cand.size());
            const int s = cand[(size_t) k];
            cand.erase (cand.begin() + k);
            bool ok = true;
            for (int p : pos) if (std::abs (p - s) < 4) ok = false;
            if (ok) pos.push_back (s);
        }
        std::sort (pos.begin(), pos.end());
        for (size_t i = 0; i < pos.size(); ++i)
        {
            const int next = i + 1 < pos.size() ? pos[i + 1] : 16;
            const int slice = g.choose (pal, pos[i], pos[i] == 0);
            const int semis = std::vector<int> { 0, 0, -12, 7, -5, 12 }[(size_t) g.rng.below (6)];
            a.push_back (ev (pos[i] * ticksPerStep, (next - pos[i]) * ticksPerStep, slice, semis, g.rng.chance (0.35), 80));
        }
        return a;
    };
    std::vector<Bar> out;
    const Bar a = makeBar();
    const Bar b = bars > 1 ? makeBar() : a;
    for (int i = 0; i < bars; ++i) out.push_back (i % 2 == 0 ? a : b);
    if (bars == 4 && ! out[3].empty()) out[3].back().reverse = ! out[3].back().reverse;
    return out;
}
} // namespace

Pattern generatePattern (const std::vector<Slice>& slices, double sr, int style, int bars, uint32_t seed)
{
    Pattern p;
    p.style = juce::jlimit (0, numStyles - 1, style);
    p.bars = bars >= 4 ? 4 : (bars >= 2 ? 2 : 1);
    p.seed = seed;
    p.numSlices = (int) slices.size();
    if (slices.empty() || sr <= 0) return p;

    Gen g (slices, sr, ((uint64_t) seed << 8) ^ (uint64_t) (p.style * 7919 + p.bars));
    std::vector<Bar> barList;
    switch (p.style)
    {
        case stutterHouse: barList = gen_stutterHouse (g, p.bars); break;
        case ukGarage:     barList = gen_ukGarage (g, p.bars); break;
        case futurePop:    barList = gen_futurePop (g, p.bars); break;
        case ambient:      barList = gen_ambient (g, p.bars); break;
        default:           barList = gen_deepHouse (g, p.bars); break;
    }
    for (int b = 0; b < (int) barList.size(); ++b)
        for (auto e : barList[(size_t) b])
        {
            if (e.tick < 0 || e.tick >= ticksPerBar) continue;
            e.tick += b * ticksPerBar;
            e.slice = juce::jlimit (0, (int) slices.size() - 1, e.slice);
            e.semis = juce::jlimit (-24, 24, e.semis);
            e.level = juce::jlimit (0, 100, e.level);
            p.events.push_back (e);
        }
    // Sorted, one event per tick (a later one, e.g. a fill, replaces an earlier one), never past the end.
    std::stable_sort (p.events.begin(), p.events.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    std::vector<Event> uniq;
    for (auto& e : p.events)
    {
        if (! uniq.empty() && uniq.back().tick == e.tick) uniq.back() = e;
        else uniq.push_back (e);
    }
    for (auto& e : uniq) e.len = juce::jlimit (3, p.lengthTicks() - e.tick, e.len);
    p.events = uniq;
    return p;
}
} // namespace ac
