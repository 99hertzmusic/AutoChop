#include "ChopCore.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <complex>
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
void changeSpeed (const juce::AudioBuffer<float>& in, double sr, double speed, bool keepPitch, juce::AudioBuffer<float>& out)
{
    const int n = in.getNumSamples(), ch = in.getNumChannels();
    if (std::abs (speed - 1.0) < 1.0e-6 || n < 2) { out.makeCopyOf (in); return; }
    if (keepPitch) { stretch (in, sr, 1.0 / speed, out); return; }
    juce::AudioBuffer<float> src;
    src.makeCopyOf (in);
    if (speed > 1.0)   // anti-alias: zero-phase 4th-order low-pass (forward + backward) below the new Nyquist
    {
        const double fc = juce::jmin (0.45 * sr / speed, 0.45 * sr);
        for (int c = 0; c < ch; ++c)
            for (int pass = 0; pass < 2; ++pass)
            {
                float* x = src.getWritePointer (c);
                if (pass == 1) std::reverse (x, x + n);
                for (double q : { 0.5412, 1.3066 })
                {
                    juce::IIRFilter f; f.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, fc, q));
                    f.processSamples (x, n);
                }
                if (pass == 1) std::reverse (x, x + n);
            }
    }
    const int outN = juce::jmax (1, (int) std::lround (n / speed));
    out.setSize (ch, outN, false, true, false);
    for (int c = 0; c < ch; ++c)
    {
        // The interpolator delays by getBaseLatency() input samples: make that many extra outputs and drop them.
        const double lat = (double) juce::WindowedSincInterpolator::getBaseLatency();
        const int skip = (int) std::lround (lat / speed), total = outN + skip;
        std::vector<float> padded ((size_t) n + 512, 0.0f), tmp ((size_t) total, 0.0f);   // room for the look-ahead
        std::copy (src.getReadPointer (c), src.getReadPointer (c) + n, padded.begin());
        juce::WindowedSincInterpolator interp;
        interp.process (speed, padded.data(), tmp.data(), total, (int) padded.size(), 0);
        std::copy (tmp.begin() + skip, tmp.begin() + skip + outN, out.getWritePointer (c));
    }
}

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
    s << "2|" << style << "|" << bars << "|" << (juce::int64) seed << "|" << numSlices << "|" << ((edited ? 1 : 0) | (words ? 2 : 0)) << "|";
    for (auto& e : events)
    {
        s << e.tick << "," << e.len << "," << e.slice << "," << e.semis << "," << (e.reverse ? 1 : 0) << "," << e.level
          << "," << e.pan << "," << e.roll << "," << e.offset << "," << (e.locked ? 1 : 0);
        // 1.8: ",1" = a WORD chop (MIXED). 1.8.1: a RAMP chop adds word, from, to, dB (other chops are written as before).
        if (e.roll == rollRamp) s << "," << (e.word ? 1 : 0) << "," << e.rampFrom << "," << e.rampTo << "," << e.rampDb;
        else if (e.word) s << ",1";
        s << ";";
    }
    return s;
}

Pattern Pattern::fromString (const juce::String& str)
{
    // "1|style|bars|seed|n|events" (v1.0: 6 fields per event) or "2|style|bars|seed|n|edited|events" (9 fields).
    Pattern p;
    auto parts = juce::StringArray::fromTokens (str, "|", "");
    const bool v2 = parts.size() >= 7 && parts[0] == "2";
    if (! v2 && (parts.size() < 6 || parts[0] != "1")) { p.bars = 0; return p; }
    p.style = juce::jlimit (0, numStyles - 1, parts[1].getIntValue());
    p.bars = juce::jlimit (1, 8, parts[2].getIntValue());
    p.seed = (uint32_t) parts[3].getLargeIntValue();
    p.numSlices = parts[4].getIntValue();
    p.edited = v2 && (parts[5].getIntValue() & 1) != 0;
    p.words = v2 && (parts[5].getIntValue() & 2) != 0;
    for (auto& ev : juce::StringArray::fromTokens (parts[v2 ? 6 : 5], ";", ""))
    {
        auto f = juce::StringArray::fromTokens (ev, ",", "");
        if (v2 ? (f.size() < 9 || f.size() > 14) : f.size() != 6) continue;   // (1.3.1 added "locked", 1.8 "word", 1.8.1 RAMP)
        Event e;
        e.tick = f[0].getIntValue(); e.len = f[1].getIntValue(); e.slice = f[2].getIntValue();
        e.semis = f[3].getIntValue(); e.reverse = f[4].getIntValue() != 0; e.level = f[5].getIntValue();
        if (v2)
        {
            e.pan = juce::jlimit (-100, 100, f[6].getIntValue());
            e.roll = juce::jlimit (0, numRolls - 1, f[7].getIntValue());
            e.offset = juce::jmax (0, f[8].getIntValue());
            e.locked = f.size() > 9 && f[9].getIntValue() != 0;
            e.word = f.size() > 10 && f[10].getIntValue() != 0;
            if (f.size() >= 14)
            {
                e.rampFrom = juce::jlimit (rampGapMin, rampGapMax, f[11].getIntValue());
                e.rampTo = juce::jlimit (rampGapMin, rampGapMax, f[12].getIntValue());
                e.rampDb = juce::jlimit (-rampDbMax, rampDbMax, f[13].getIntValue());
            }
        }
        if (e.tick < 0 || e.tick >= p.lengthTicks() || e.len <= 0 || e.slice < 0) continue;
        p.events.push_back (e);
    }
    annotateRepeats (p);
    return p;
}

// ── 1.8.1 RAMP ───────────────────────────────────────────────────────────────
namespace
{
    struct RampShape { double L, r0, lnq; };
    RampShape rampShape (const Event& e)
    {
        RampShape r;
        r.L = juce::jmax (1, e.len);
        const double g0 = juce::jlimit (rampGapMin, rampGapMax, e.rampFrom) * ticksPerBeat / 1000.0;
        const double g1 = juce::jlimit (rampGapMin, rampGapMax, e.rampTo) * ticksPerBeat / 1000.0;
        r.r0 = 1.0 / g0;
        r.lnq = std::log (g0 / g1);   // ln (end rate / start rate)
        return r;
    }
}

int rampCount (const Event& e)
{
    const auto r = rampShape (e);
    const double phi = std::abs (r.lnq) < 1.0e-9 ? r.r0 * r.L : r.r0 * r.L * (std::exp (r.lnq) - 1.0) / r.lnq;
    return juce::jlimit (1, rampMaxRepeats, (int) std::floor (phi + 1.0e-9));
}

double rampAt (const Event& e, int k)
{
    if (k <= 0) return 0.0;
    const auto r = rampShape (e);
    if (std::abs (r.lnq) < 1.0e-9) return k / r.r0;
    return r.L / r.lnq * std::log (1.0 + k * r.lnq / (r.r0 * r.L));
}

double rampLength (const Event& e, int k, int n)
{
    const double a = rampAt (e, k);
    return k + 1 >= n ? juce::jmax (1.0, (double) e.len - a) : rampAt (e, k + 1) - a;
}

float rampGainDb (const Event& e, int k, int n)
{
    if (n <= 1) return 0.0f;
    const double last = rampAt (e, n - 1);
    return last > 0.0 ? (float) (-(double) e.rampDb * (1.0 - rampAt (e, k) / last)) : 0.0f;
}

int repeatCount (const Event& e)
{
    if (e.roll == rollRamp) return rampCount (e);
    const int rt = rollTicks (e.roll);
    return rt > 0 ? juce::jmax (1, e.len / rt) : 1;
}

double repeatAt (const Event& e, int k)
{
    return e.roll == rollRamp ? rampAt (e, k) : (double) (k * rollTicks (e.roll));
}

void annotateRepeats (Pattern& p)
{
    auto& ev = p.events;
    for (size_t i = 0; i < ev.size(); ++i)
    {
        const int maxGap = p.words || ev[i].word ? ticksPerBeat : ticksPerStep;   // a word said again within a beat is a repeat
        const bool cont = i > 0 && ev[i].slice == ev[i - 1].slice && ev[i].reverse == ev[i - 1].reverse && ev[i].word == ev[i - 1].word
                          && ev[i].tick - ev[i - 1].tick <= maxGap && ev[i - 1].roll == rollOff && ev[i].roll == rollOff;
        ev[i].rep = cont ? ev[i - 1].rep + 1 : 0;
    }
    for (size_t i = ev.size(); i-- > 0;)
        ev[i].run = (i + 1 < ev.size() && ev[i + 1].rep > 0) ? ev[i + 1].run : ev[i].rep + 1;
}

void tidyPattern (Pattern& p, int numSlices)
{
    p.numSlices = numSlices;
    std::vector<Event> keep;
    for (auto e : p.events)
    {
        if (e.tick < 0 || e.tick >= p.lengthTicks() || numSlices <= 0) continue;
        e.slice = juce::jlimit (0, numSlices - 1, e.slice);
        e.semis = juce::jlimit (-24, 24, e.semis);
        e.level = juce::jlimit (0, 100, e.level);
        e.pan = juce::jlimit (-100, 100, e.pan);
        e.roll = juce::jlimit (0, numRolls - 1, e.roll);
        e.rampFrom = juce::jlimit (rampGapMin, rampGapMax, e.rampFrom); e.rampTo = juce::jlimit (rampGapMin, rampGapMax, e.rampTo);
        e.rampDb = juce::jlimit (-rampDbMax, rampDbMax, e.rampDb);
        e.offset = juce::jmax (0, e.offset);
        keep.push_back (e);
    }
    std::stable_sort (keep.begin(), keep.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    std::vector<Event> uniq;
    for (auto& e : keep)
    {
        if (! uniq.empty() && uniq.back().tick == e.tick) uniq.back() = e;
        else uniq.push_back (e);
    }
    for (auto& e : uniq) e.len = juce::jlimit (3, p.lengthTicks() - e.tick, e.len);
    p.events = uniq;
    annotateRepeats (p);
}

Pattern resizePattern (const Pattern& p, int bars)
{
    Pattern r = p;
    r.bars = bars >= 8 ? 8 : (bars >= 4 ? 4 : (bars >= 2 ? 2 : 1));
    r.events.clear();
    const int oldLen = p.lengthTicks(), newLen = r.lengthTicks();
    for (int base = 0; base < newLen; base += oldLen)
        for (auto e : p.events)
            if (e.tick + base < newLen) { e.tick += base; r.events.push_back (e); }
    tidyPattern (r, p.numSlices);
    return r;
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

    // 1.5 (picker 2): steer away from `avoid` (the slices the last pattern played).
    void useSpread (const std::vector<int>& avoid)
    {
        spread = true;
        away.assign (sl.size(), 1.0);
        int n = 0; for (int a : avoid) if (a >= 0 && a < (int) sl.size() && away[(size_t) a] == 1.0) { away[(size_t) a] = 0.2; ++n; }
        if (n >= (int) sl.size()) away.assign (sl.size(), 1.0);   // everything was used: nothing to steer from
    }

    // 1.5: the hook is any strong slice (not always the strongest), the others one from each part of the vocal.
    std::vector<int> spreadPalette (int k, bool preferLong)
    {
        const int n = (int) sl.size();
        std::vector<double> w = score;
        if (preferLong) for (int i = 0; i < n; ++i) w[(size_t) i] *= juce::jmin (2.0, sl[(size_t) i].length() / sr);
        const double mx = *std::max_element (w.begin(), w.end());
        // Only "decent" slices (not a quiet breath or tail): -12 dB or louder than the loudest.
        float maxRms = 1e-9f; for (auto& x : sl) maxRms = juce::jmax (maxRms, x.rms);
        auto decent = [&] (int i) { return sl[(size_t) i].rms >= 0.25f * maxRms && w[(size_t) i] >= 0.25 * mx; };
        std::vector<double> hw ((size_t) n, 0.0);
        for (int i = 0; i < n; ++i) if (w[(size_t) i] >= 0.45 * mx && decent (i)) hw[(size_t) i] = w[(size_t) i] * away[(size_t) i];
        int h = rng.pick (hw);
        if (h < 0) h = (int) (std::max_element (w.begin(), w.end()) - w.begin());
        hook = h;
        std::vector<int> pal { h }, others;
        k = juce::jmin (k, n);
        std::vector<bool> taken ((size_t) n, false); taken[(size_t) h] = true;
        // (a zone with no decent slice is skipped; the rest of the vocal fills in)
        auto pickIn = [&] (int lo, int hi)
        {
            std::vector<double> z ((size_t) n, 0.0);
            for (int i = lo; i < hi; ++i) if (! taken[(size_t) i] && decent (i)) z[(size_t) i] = std::sqrt (w[(size_t) i]) * away[(size_t) i];
            int j = rng.pick (z);
            if (j < 0 && lo == 0 && hi == n)   // nothing decent left anywhere: take the best of the rest
                for (int i = 0; i < n; ++i) if (! taken[(size_t) i] && (j < 0 || w[(size_t) i] > w[(size_t) j])) j = i;
            return j;
        };
        for (int zn = 0; zn < k && (int) (pal.size() + others.size()) < k; ++zn)   // one per zone of the vocal (the hook's zone is done)
        {
            const int lo = zn * n / k, hi = (zn + 1) * n / k;
            if (h >= lo && h < hi) continue;
            const int j = pickIn (lo, hi);
            if (j >= 0) { others.push_back (j); taken[(size_t) j] = true; }
        }
        while ((int) (pal.size() + others.size()) < k)
        {
            const int j = pickIn (0, n);
            if (j < 0) break;
            others.push_back (j); taken[(size_t) j] = true;
        }
        for (int i = (int) others.size() - 1; i > 0; --i) std::swap (others[(size_t) i], others[(size_t) rng.below (i + 1)]);   // any part can answer
        pal.insert (pal.end(), others.begin(), others.end());
        return pal;
    }

    // A few slices to build the pattern from; the hook (strongest slice) always comes first.
    std::vector<int> palette (int k, bool preferLong)
    {
        if (spread && ! sl.empty()) return spreadPalette (k, preferLong);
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
    bool spread = false;
    std::vector<double> away;   // 1 = free, 0.2 = played last time (spread only)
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

// ── v1.1 styles (research: reports/Stutter house vocal chops.md) ──
// A run of the same chop every `stepT` ticks from `fromTick` to `toTick`, levels ramping l0 -> l1.
Bar rollRun (int fromTick, int toTick, int stepT, int slice, const std::vector<int>& semis, int l0, int l1, int len = 0)
{
    Bar b;
    const int n = juce::jmax (1, (toTick - fromTick) / stepT);
    for (int j = 0; j < n; ++j)
        b.push_back (ev (fromTick + j * stepT, len > 0 ? len : juce::jmax (3, stepT - 1), slice,
                         semis.empty() ? 0 : semis[(size_t) juce::jmin (j, (int) semis.size() - 1)], false, l0 + (l1 - l0) * j / juce::jmax (1, n - 1)));
    return b;
}

Bar withTickFill (Bar b, const Bar& fill, int fromTick, int toTick)
{
    eraseRange (b, fromTick, toTick);
    b.insert (b.end(), fill.begin(), fill.end());
    std::sort (b.begin(), b.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    return b;
}

void ensureDownbeat (Bar& a, int slice, int len)
{
    std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    if (a.empty() || a.front().tick != 0)
    {
        eraseRange (a, 0, ticksPerStep);
        a.insert (a.begin(), ev (0, len, slice, 0, false, 100));
    }
}

// 2 / 4 bars: A B A END (END = B with the style's fill), 1 bar: A.
std::vector<Bar> arrange (const Bar& a, const Bar& b, const Bar& end, int bars)
{
    std::vector<Bar> out;
    for (int i = 0; i < bars; ++i) out.push_back (i % 2 == 0 ? a : b);
    if (bars >= 2) out[(size_t) bars - 1] = end;
    return out;
}

// Overmono / Interplanetary Criminal: driving 8ths, stutters flipping between the chop and an octave down.
std::vector<Bar> gen_stutterDark (Gen& g, int bars)
{
    auto pal = g.palette (3, false);
    std::vector<int> slotSemis { 0, -12, g.rng.chance (0.5) ? -5 : -7 };
    Bar a;
    int s = 0;
    while (s < 16)
    {
        const double r = g.rng.uniform();
        if (s % 2 == 0 && r < 0.4)
        {
            const int n = juce::jmin (16 - s, std::vector<int> { 2, 3, 4 }[(size_t) g.rng.below (3)]);
            const size_t slot = (size_t) (g.rng.chance (0.7) ? 0 : 2);
            for (int j = 0; j < n; ++j)
                a.push_back (ev ((s + j) * ticksPerStep, 10, pal[slot], slotSemis[slot] + (j % 2 == 1 ? -12 : 0), false, j == 0 ? 100 : 88));
            s += n;
        }
        else if (r < 0.78)
        {
            const size_t slot = (size_t) g.rng.below ((int) pal.size());
            a.push_back (ev (s * ticksPerStep, 2 * ticksPerStep - 3, pal[slot], slotSemis[slot], false, s % 4 == 0 ? 100 : 90));
            s += 2;
        }
        else s += 2 - s % 2;
    }
    ensureDownbeat (a, pal[0], 2 * ticksPerStep - 3);
    Bar b = a;
    if (! b.empty()) { b.back().slice = pal[1]; b.back().semis = -12; }
    std::vector<int> flip;
    for (int j = 0; j < 8; ++j) flip.push_back (j % 2 == 0 ? 0 : -12);
    const Bar end = withTickFill (b, rollRun (14 * ticksPerStep, 16 * ticksPerStep, 6, pal[0], flip, 75, 100), 14 * ticksPerStep, 16 * ticksPerStep);
    return arrange (a, b, end, bars);
}

// "Tremor / flutter house": a few long held chops; MOVE's gater + ping-pong do the flutter.
std::vector<Bar> gen_flutterGate (Gen& g, int bars)
{
    auto pal = g.palette (2, true);
    static const std::vector<std::vector<int>> rhythms { { 0, 6, 10 }, { 0, 4, 8, 12 }, { 0, 3, 8, 11 }, { 0, 6, 8, 14 } };
    auto make = [&] (const std::vector<int>& rh, bool lift)
    {
        Bar a;
        for (size_t i = 0; i < rh.size(); ++i)
        {
            const int slice = i == 0 || pal.size() < 2 || ! g.rng.chance (0.35) ? pal[0] : pal[1];
            const int semis = lift && i + 1 == rh.size() ? 12 : 0;
            a.push_back (ev (rh[i] * ticksPerStep, ticksPerStep, slice, semis, false, i == 0 ? 100 : 92));
        }
        legato (a, 6 * ticksPerStep, 2 * ticksPerStep);
        return a;
    };
    const Bar a = make (rhythms[(size_t) g.rng.below ((int) rhythms.size())], false);
    const Bar b = make (rhythms[(size_t) g.rng.below ((int) rhythms.size())], g.rng.chance (0.5));
    const Bar end = withTickFill (b, rollRun (12 * ticksPerStep, 16 * ticksPerStep, 6, pal[0], { 0 }, 60, 100), 12 * ticksPerStep, 16 * ticksPerStep);
    return arrange (a, b, end, bars);
}

// Speed garage: the hook on the one, short stabs on the off-beat 8ths, octave-down answers.
std::vector<Bar> gen_speedGarage (Gen& g, int bars)
{
    auto pal = g.palette (3, false);
    auto make = [&] (bool answer)
    {
        Bar a;
        a.push_back (ev (0, 2 * ticksPerStep, pal[0], 0, false, 100));
        for (int st : { 2, 6, 10, 14 })
            if (st == 2 || st == 10 || g.rng.chance (0.65))
            {
                const int slice = pal.size() > 1 ? pal[(size_t) (1 + g.rng.below ((int) pal.size() - 1))] : pal[0];
                const int semis = (answer && st == 14) ? -12 : (g.rng.chance (0.25) ? -12 : (g.rng.chance (0.2) ? -5 : 0));
                a.push_back (ev (st * ticksPerStep, 8, slice, semis, false, 95));
            }
        if (g.rng.chance (0.45)) a.push_back (ev (7 * ticksPerStep, 8, pal[0], 0, false, 80));
        if (g.rng.chance (0.35)) a.push_back (ev (15 * ticksPerStep, 8, pal[0], 0, false, 80));
        std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
        return a;
    };
    const Bar a = make (false), b = make (true);
    const Bar end = withTickFill (b, rollRun (12 * ticksPerStep, 16 * ticksPerStep, ticksPerStep, pal[0], { 0 }, 100, 100, 10), 12 * ticksPerStep, 16 * ticksPerStep);
    return arrange (a, b, end, bars);
}

// Bassline: bouncy 16ths, lots of quick pairs, pitched up an octave a lot.
std::vector<Bar> gen_bassline (Gen& g, int bars)
{
    auto pal = g.palette (3, false);
    std::vector<int> slotSemis { 0, 12, g.rng.chance (0.5) ? 7 : 5 };
    static const std::vector<std::vector<int>> shapes { { 0, 3, 6, 8, 11, 14 }, { 0, 2, 6, 10, 11, 14 }, { 0, 3, 6, 10, 12, 14 } };
    auto make = [&] (const std::vector<int>& shape)
    {
        Bar a;
        std::vector<bool> used (16, false);
        for (int s : shape) used[(size_t) s] = true;
        for (int s : shape)
        {
            const int slot = s == 0 ? 0 : g.rng.below ((int) pal.size());
            const int semis = g.rng.chance (0.3) ? 12 : slotSemis[(size_t) slot];
            a.push_back (ev (s * ticksPerStep, 10, pal[(size_t) slot], semis, false, s % 4 == 0 ? 100 : 90));
            if (s + 1 < 16 && ! used[(size_t) s + 1] && g.rng.chance (0.5))
            {
                used[(size_t) s + 1] = true;
                a.push_back (ev ((s + 1) * ticksPerStep, 10, pal[(size_t) slot], semis, false, 82));
            }
        }
        std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
        return a;
    };
    const Bar a = make (shapes[(size_t) g.rng.below ((int) shapes.size())]);
    const Bar b = make (shapes[(size_t) g.rng.below ((int) shapes.size())]);
    const Bar end = g.rng.chance (0.6) ? withTickFill (b, rollRun (12 * ticksPerStep, 16 * ticksPerStep, ticksPerStep, pal[0], { 0, 5, 7, 12 }, 85, 100, 10), 12 * ticksPerStep, 16 * ticksPerStep)
                                       : b;
    return arrange (a, b, end, bars);
}

// Future garage: sparse, long, pitched-down chops on a heavy shuffle, reversed swells.
std::vector<Bar> gen_futureGarage (Gen& g, int bars)
{
    auto pal = g.palette (3, true);
    auto make = [&]
    {
        Bar a;
        std::vector<int> cand { 0, 3, 7, 10, 11, 14 }, pos { 0 };
        const int count = 3 + g.rng.below (2);
        while ((int) pos.size() < count && ! cand.empty())
        {
            const int k = g.rng.below ((int) cand.size());
            const int s = cand[(size_t) k];
            cand.erase (cand.begin() + k);
            bool ok = true;
            for (int q : pos) if (std::abs (q - s) < 2) ok = false;
            if (ok) pos.push_back (s);
        }
        std::sort (pos.begin(), pos.end());
        for (int s : pos)
        {
            const int semis = std::vector<int> { 0, -5, -12, 7, 0 }[(size_t) g.rng.below (5)];
            a.push_back (ev (s * ticksPerStep, ticksPerStep, g.choose (pal, s, s == 0), semis, false, s == 0 ? 95 : 82));
        }
        legato (a, 4 * ticksPerStep, 2 * ticksPerStep);
        if (g.rng.chance (0.5))
        {
            eraseRange (a, 6 * ticksPerStep, 8 * ticksPerStep);
            a.push_back (ev (6 * ticksPerStep, 2 * ticksPerStep, pal[0], -5, true, 85));
        }
        std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
        return a;
    };
    const Bar a = make(), b = make();
    Bar end = b;
    if (! end.empty()) { end.back().reverse = ! end.back().reverse; }
    return arrange (a, b, end, bars);
}

// Jersey club: chops ride the kick, triplet "bed squeak" runs on the last beat.
std::vector<Bar> gen_jerseyClub (Gen& g, int bars)
{
    auto pal = g.palette (2, false);
    const int other = pal.size() > 1 ? pal[1] : pal[0];
    static const std::vector<std::vector<int>> kicks { { 0, 3, 6, 8 }, { 0, 3, 6, 10 }, { 0, 2, 6, 8 } };
    auto make = [&] (int fillKind)
    {
        Bar a;
        for (int s : kicks[(size_t) g.rng.below ((int) kicks.size())])
            a.push_back (ev (s * ticksPerStep, 10, s == 0 || g.rng.chance (0.6) ? pal[0] : other, 0, false, s == 0 ? 100 : 90));
        if (fillKind == 0)        // 1/8 triplets on beat 4
            for (int j = 0; j < 3; ++j) a.push_back (ev (144 + j * 16, 14, other, 0, false, j == 0 ? 100 : 88));
        else                      // 1/16 triplet run across beat 4
            for (int j = 0; j < 6; ++j) a.push_back (ev (144 + j * 8, 7, pal[0], j == 5 ? 12 : 0, false, 80 + j * 4));
        std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
        return a;
    };
    const Bar a = make (0), b = make (g.rng.chance (0.6) ? 1 : 0), end = make (1);
    return arrange (a, b, end, bars);
}

// Afro house: laid-back call (first half) and answer (second half), half the density.
std::vector<Bar> gen_afroHouse (Gen& g, int bars)
{
    auto pal = g.palette (4, false);
    auto make = [&] (bool answer)
    {
        Bar a;
        const std::vector<int> pos = answer ? std::vector<int> { 2, 6, 10, 13 } : std::vector<int> { 0, 3, 6, 10 };
        for (int s : pos)
        {
            if (s != pos[0] && g.rng.chance (0.25)) continue;
            const int slice = g.choose (pal, s + (answer ? 16 : 0), s == 0);
            a.push_back (ev (s * ticksPerStep, ticksPerStep, slice, answer && s == 13 && g.rng.chance (0.5) ? -12 : 0, false, s == 0 ? 100 : 88));
        }
        legato (a, 3 * ticksPerStep, ticksPerStep);
        return a;
    };
    const Bar a = make (false), b = make (true);
    return arrange (a, b, b, bars);
}

// Tech house: one short word on the off-beats, 16th pickups, a repeat run into the next bar.
std::vector<Bar> gen_techHouse (Gen& g, int bars)
{
    auto pal = g.palette (2, false);
    const int word = pal[0];
    Bar a;
    for (int s : { 2, 6, 10, 14 }) a.push_back (ev (s * ticksPerStep, 8, word, 0, false, 100));
    for (int s : { 7, 15 }) if (g.rng.chance (0.55)) a.push_back (ev (s * ticksPerStep, 8, word, 0, false, 78));
    if (g.rng.chance (0.4) && pal.size() > 1) a.push_back (ev (0, 10, pal[1], 0, false, 90));
    std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    Bar b = a;
    if (g.rng.chance (0.5)) { eraseRange (b, 11 * ticksPerStep, 12 * ticksPerStep); b.push_back (ev (11 * ticksPerStep, 8, word, 0, false, 80)); }
    std::sort (b.begin(), b.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    const Bar end = withTickFill (b, rollRun (12 * ticksPerStep, 16 * ticksPerStep, ticksPerStep, word, { 0 }, 75, 100, 8), 12 * ticksPerStep, 16 * ticksPerStep);
    return arrange (a, b, end, bars);
}

// Drum & bass / jungle: chops on the snares (beats 2 + 4), pickups, 1/32 rolls rising a semitone a hit.
std::vector<Bar> gen_drumAndBass (Gen& g, int bars)
{
    auto pal = g.palette (3, false);
    auto make = [&]
    {
        Bar a;
        a.push_back (ev (4 * ticksPerStep, 2 * ticksPerStep, pal[0], 0, false, 100));
        a.push_back (ev (12 * ticksPerStep, 2 * ticksPerStep, pal[0], 0, false, 100));
        for (int s : { 0, 7, 10, 14, 15 })
            if (g.rng.chance (s == 0 ? 0.6 : 0.35))
                a.push_back (ev (s * ticksPerStep, s == 0 ? 2 * ticksPerStep : 9, pal[(size_t) g.rng.below ((int) pal.size())], 0, false, 84));
        std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
        return a;
    };
    const Bar a = make(), b = make();
    const Bar end = withTickFill (b, rollRun (12 * ticksPerStep, 16 * ticksPerStep, 6, pal[0], { 0, 1, 2, 3, 4, 5, 6, 7 }, 65, 100), 12 * ticksPerStep, 16 * ticksPerStep);
    return arrange (a, b, end, bars);
}

// Trance gate: one held vowel cut by a 16-step gate. Each step carries on through the vowel (offset).
std::vector<Bar> gen_tranceGate (Gen& g, int bars)
{
    auto pal = g.palette (1, true);
    static const char* gates[] = { "x.xx.xx.x.xx.x.x", "xx.x.xx.xx.x.xx.", "x.x.xx.xx.x.x.xx", "xxx.x.xxx.x.x.x." };
    auto make = [&] (int semis)
    {
        const char* gp = gates[g.rng.below (4)];
        Bar a;
        for (int s = 0; s < 16; ++s)
            if (gp[s] == 'x')
            {
                auto e = ev (s * ticksPerStep, 8, pal[0], semis, false, s % 4 == 0 ? 100 : 86);
                e.offset = (s % 8) * ticksPerStep;
                a.push_back (e);
            }
        return a;
    };
    const Bar a = make (0), b = make (0), end = make (12);
    return arrange (a, b, end, bars);
}

// Trap: half-time, sparse hits, a hi-hat style roll (1/32 then 1/16 triplets) with octave jumps.
std::vector<Bar> gen_trap (Gen& g, int bars)
{
    auto pal = g.palette (3, false);
    auto make = [&] (bool roll)
    {
        Bar a;
        a.push_back (ev (0, 3 * ticksPerStep, pal[0], 0, false, 100));
        a.push_back (ev (8 * ticksPerStep, 2 * ticksPerStep, pal[0], 0, false, 96));
        for (int s : { 3, 6, 11, 14 })
            if (g.rng.chance (0.45)) a.push_back (ev (s * ticksPerStep, 10, pal[(size_t) g.rng.below ((int) pal.size())], 0, false, 86));
        if (roll)
        {
            eraseRange (a, 144, 192);
            const int sl = pal.size() > 1 ? pal[1] : pal[0];
            for (int j = 0; j < 4; ++j) a.push_back (ev (144 + j * 6, 5, sl, 0, false, 80 + j * 4));
            for (int j = 0; j < 3; ++j) a.push_back (ev (168 + j * 8, 7, sl, j == 0 ? -12 : 7, false, 92));
        }
        std::sort (a.begin(), a.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
        return a;
    };
    const Bar a = make (false), b = make (g.rng.chance (0.6)), end = make (true);
    return arrange (a, b, end, bars);
}

// ── WORD / PHRASE patterns (1.3): whole words on longer steps, repeated 2-4 times, call + response,
// each chop rings for its own length; rolls only as an accent at the end of a phrase.
struct WordHit { int step, len, word, semis; };
using WordBar = std::vector<WordHit>;

Bar wordBar (const WordBar& t, const std::vector<int>& words, bool phrase)
{
    Bar b;
    for (auto& h : t)
    {
        const int st = phrase ? h.step : h.step, ln = phrase ? h.len : h.len;
        b.push_back (ev (st * ticksPerStep, ln * ticksPerStep, words[(size_t) juce::jlimit (0, (int) words.size() - 1, h.word)], h.semis, false,
                         st % 4 == 0 ? 100 : 90));
    }
    std::sort (b.begin(), b.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
    for (size_t i = 0; i < b.size(); ++i)   // ring until the next word (the slice's own end fades it sooner)
    {
        const int next = i + 1 < b.size() ? b[i + 1].tick : ticksPerBar;
        b[i].len = juce::jlimit (6, ticksPerBar, juce::jmin (b[i].len, next - b[i].tick));
    }
    return b;
}

std::vector<Bar> gen_words (Gen& g, int bars, int style, bool phrase)
{
    auto pal = g.palette (3, true);   // the strongest LONG slices: the hook words
    const int A = pal[0], B = pal.size() > 1 ? pal[1] : pal[0], C = pal.size() > 2 ? pal[2] : B;
    const std::vector<int> words { A, B, C };
    enum Fam { house, stutter, garage, club, melodic };
    Fam fam = house;
    switch (style)
    {
        case stutterHouse: case stutterDark: case flutterGate: fam = stutter; break;
        case ukGarage: case speedGarage: case bassline: case futureGarage: fam = garage; break;
        case jerseyClub: case drumAndBass: case trap: fam = club; break;
        case futurePop: case ambient: case tranceGate: fam = melodic; break;
        default: fam = house; break;
    }
    // call (bar A) / response (bar B) templates: { step, length in 16ths, word 0 = A / 1 = B / 2 = C, semitones }
    std::vector<std::pair<WordBar, WordBar>> t;
    if (phrase)
        t = { { { { 0, 8, 0, 0 }, { 8, 8, 0, 0 } },              { { 0, 8, 1, 0 }, { 8, 8, 0, 0 } } },
              { { { 0, 6, 0, 0 }, { 6, 2, 0, 0 }, { 8, 8, 0, 0 } }, { { 0, 8, 1, 0 }, { 8, 6, 1, 0 }, { 14, 2, 0, 0 } } },
              { { { 0, 12, 0, 0 }, { 12, 4, 1, 0 } },             { { 0, 8, 0, 0 }, { 8, 8, 2, 0 } } } };
    else switch (fam)
    {
        case stutter:
            t = { { { { 0, 2, 0, 0 }, { 2, 2, 0, 0 }, { 4, 4, 0, 0 }, { 8, 4, 1, 0 }, { 12, 2, 0, 0 }, { 14, 2, 0, 0 } },
                    { { 0, 4, 1, 0 }, { 4, 4, 1, 0 }, { 8, 2, 0, 0 }, { 10, 2, 0, 0 }, { 12, 4, 0, 0 } } },
                  { { { 0, 4, 0, 0 }, { 4, 1, 0, 0 }, { 5, 1, 0, 0 }, { 6, 2, 0, 0 }, { 8, 8, 1, 0 } },
                    { { 0, 4, 1, 0 }, { 4, 2, 1, 0 }, { 6, 2, 1, 0 }, { 8, 4, 0, 0 }, { 12, 4, 0, 0 } } } };
            break;
        case garage:
            t = { { { { 0, 3, 0, 0 }, { 3, 3, 0, 0 }, { 6, 4, 1, 0 }, { 10, 2, 0, 0 }, { 12, 2, 0, 0 }, { 14, 2, 1, 0 } },
                    { { 0, 3, 1, 0 }, { 3, 3, 1, 0 }, { 6, 4, 0, 0 }, { 10, 6, 0, 0 } } },
                  { { { 0, 2, 0, 0 }, { 3, 3, 0, 0 }, { 7, 3, 1, 0 }, { 10, 4, 0, 0 }, { 14, 2, 0, 0 } },
                    { { 0, 3, 1, 0 }, { 3, 4, 2, 0 }, { 8, 2, 0, 0 }, { 10, 6, 0, 0 } } } };
            break;
        case club:
            if (style == drumAndBass)
                t = { { { { 4, 4, 0, 0 }, { 10, 2, 1, 0 }, { 12, 4, 0, 0 } }, { { 0, 2, 1, 0 }, { 4, 4, 1, 0 }, { 12, 2, 0, 0 }, { 14, 2, 0, 0 } } } };
            else if (style == trap)
                t = { { { { 0, 6, 0, 0 }, { 6, 2, 0, 0 }, { 8, 4, 1, 0 }, { 12, 4, 0, 0 } }, { { 0, 6, 1, 0 }, { 8, 4, 0, 0 }, { 12, 2, 0, 0 }, { 14, 2, 0, 0 } } } };
            else
                t = { { { { 0, 3, 0, 0 }, { 3, 3, 0, 0 }, { 6, 2, 0, 0 }, { 8, 4, 1, 0 }, { 12, 4, 0, 0 } },
                        { { 0, 3, 1, 0 }, { 3, 3, 1, 0 }, { 6, 2, 1, 0 }, { 8, 8, 0, 0 } } } };
            break;
        case melodic:
            if (style == ambient)
                t = { { { { 0, 8, 0, 0 }, { 8, 8, 1, 0 } }, { { 0, 8, 2, 0 }, { 8, 8, 0, 0 } } } };
            else
                t = { { { { 0, 4, 0, 0 }, { 4, 4, 1, 0 }, { 8, 4, 0, 0 }, { 12, 4, 2, 0 } }, { { 0, 4, 0, 0 }, { 4, 4, 0, 0 }, { 8, 4, 0, 0 }, { 12, 4, 1, 0 } } } };
            break;
        default:   // house
            t = { { { { 0, 4, 0, 0 }, { 6, 2, 0, 0 }, { 8, 4, 0, 0 }, { 12, 4, 1, 0 } },
                    { { 0, 4, 1, 0 }, { 4, 2, 1, 0 }, { 8, 6, 0, 0 }, { 14, 2, 0, 0 } } },
                  { { { 0, 3, 0, 0 }, { 3, 3, 0, 0 }, { 6, 2, 0, 0 }, { 8, 8, 1, 0 } },
                    { { 0, 6, 1, 0 }, { 8, 4, 0, 0 }, { 12, 2, 0, 0 }, { 14, 2, 0, 0 } } } };
            break;
    }
    auto pick = t[(size_t) g.rng.below ((int) t.size())];
    WordBar call = pick.first, resp = pick.second;
    if (g.rng.chance (0.35)) std::swap (call, resp);   // sometimes B leads
    // Style pitch habits on the words.
    auto pitch = [&] (WordBar& w, bool isResp)
    {
        int seen = 0;
        for (auto& h : w)
        {
            if (style == speedGarage && h.word == 1) h.semis = -12;
            if (style == futureGarage && h.word == 1) h.semis = -5;
            if (style == trap && h.word == 1) h.semis = -12;
            if (style == bassline && h.word == 0 && seen++ % 2 == 1) h.semis = 12;
            if (style == stutterDark && h.word == 0 && seen++ % 2 == 1) h.semis = -12;
            if (style == ukGarage && isResp && &h == &w.back() && g.rng.chance (0.6)) h.semis = 12;
        }
    };
    pitch (call, false); pitch (resp, true);
    const Bar a = wordBar (call, words, phrase), b = wordBar (resp, words, phrase);
    // The accent: a roll of the hook word at the end of the last bar (if the style wants one).
    double rollChance = 0.3; int rollStep = 6; std::vector<int> rollSemis { 0 };
    switch (style)
    {
        case stutterHouse: rollChance = 0.8; break;
        case stutterDark:  rollChance = 0.7; rollSemis = { 0, -12, 0, -12, 0, -12, 0, -12 }; break;
        case flutterGate:  rollChance = 0.5; break;
        case ukGarage: case speedGarage: rollChance = 0.35; rollStep = 12; break;
        case bassline:     rollChance = 0.5; rollStep = 12; rollSemis = { 0, 5, 7, 12 }; break;
        case jerseyClub:   rollChance = 0.7; rollStep = 8; break;
        case drumAndBass:  rollChance = 0.7; rollSemis = { 0, 1, 2, 3, 4, 5, 6, 7 }; break;
        case trap:         rollChance = 0.7; break;
        case techHouse:    rollChance = 0.4; rollStep = 12; break;
        case ambient:      rollChance = 0.0; break;
        default: break;
    }
    if (phrase) rollChance *= 0.5;
    Bar end = b;
    if (bars >= 2 && g.rng.chance (rollChance))
        end = withTickFill (b, rollRun (14 * ticksPerStep, 16 * ticksPerStep, rollStep, A, rollSemis, 70, 100), 14 * ticksPerStep, 16 * ticksPerStep);
    return arrange (a, b, end, bars);
}
} // namespace

// 1.5: longer patterns answer with new slices. 2-bar blocks: A | A' (4 bars), A | A' | A | A'' (8 bars). Every slice the
// block plays except the hook moves to a slice the pattern doesn't use yet (the hook too if it's the only one).
static void spreadBlocks (Pattern& p, const std::vector<Slice>& slices, double sr, uint32_t seed, const std::vector<int>& avoid)
{
    const int n = (int) slices.size();
    if (p.bars < 4 || n < 2) return;
    Gen g (slices, sr, ((uint64_t) seed << 8) ^ 0xB10C5ull ^ (uint64_t) p.style * 104729u);
    g.useSpread (avoid);
    std::map<int, int> count;
    for (auto& e : p.events) ++count[e.slice];
    int hook = p.events.empty() ? 0 : p.events.front().slice, best = -1;
    for (auto& [k, c] : count) if (c > best) { best = c; hook = k; }
    std::vector<bool> taken ((size_t) n, false);
    for (auto& [k, c] : count) taken[(size_t) k] = true;
    for (int blk = 1; blk < p.bars / 2; blk += 2)
    {
        std::map<int, int> map;
        const int from = blk * 2 * ticksPerBar, to = from + 2 * ticksPerBar;
        std::vector<int> used;
        for (auto& e : p.events) if (e.tick >= from && e.tick < to && std::find (used.begin(), used.end(), e.slice) == used.end()) used.push_back (e.slice);
        const bool onlyHook = std::all_of (used.begin(), used.end(), [&] (int u) { return u == hook; });
        for (int u : used)
        {
            if (u == hook && ! onlyHook) continue;
            std::vector<double> w ((size_t) n, 0.0);
            const double mxs = *std::max_element (g.score.begin(), g.score.end());
            float mxr = 1e-9f; for (auto& x : slices) mxr = juce::jmax (mxr, x.rms);
            auto ok = [&] (int i) { return g.score[(size_t) i] >= 0.25 * mxs && slices[(size_t) i].rms >= 0.25f * mxr; };
            for (int i = 0; i < n; ++i) if (! taken[(size_t) i] && ok (i)) w[(size_t) i] = std::sqrt (g.score[(size_t) i]) * g.away[(size_t) i];
            int j = g.rng.pick (w);
            if (j < 0) { for (int i = 0; i < n; ++i) w[(size_t) i] = i == u || ! ok (i) ? 0.0 : std::sqrt (g.score[(size_t) i]); j = g.rng.pick (w); }   // all used: any other decent one
            if (j < 0) continue;
            map[u] = j; taken[(size_t) j] = true;
        }
        for (auto& e : p.events) if (e.tick >= from && e.tick < to) { auto it = map.find (e.slice); if (it != map.end()) e.slice = it->second; }
    }
}

Pattern generatePattern (const std::vector<Slice>& slices, double sr, int style, int bars, uint32_t seed, int size, const Picks& picks)
{
    const bool spread = picks.version >= pickerSpread;
    Pattern p;
    p.style = juce::jlimit (0, numStyles - 1, style);
    p.bars = bars >= 8 ? 8 : (bars >= 4 ? 4 : (bars >= 2 ? 2 : 1));
    p.seed = seed;
    p.numSlices = (int) slices.size();
    if (slices.empty() || sr <= 0) return p;

    Gen g (slices, sr, ((uint64_t) seed << 8) ^ (uint64_t) (p.style * 7919 + p.bars));
    if (spread) g.useSpread (picks.avoid);
    std::vector<Bar> barList;
    p.words = size == sizeWord || size == sizePhrase;
    if (p.words)
    {
        Gen gw (slices, sr, ((uint64_t) seed << 8) ^ (uint64_t) (p.style * 7919 + p.bars) ^ (size == sizePhrase ? 0x5A5A5A5ull : 0xA5A5A5Aull));
        if (spread) gw.useSpread (picks.avoid);
        barList = gen_words (gw, p.bars, p.style, size == sizePhrase);
    }
    else switch (p.style)
    {
        case stutterHouse: barList = gen_stutterHouse (g, p.bars); break;
        case ukGarage:     barList = gen_ukGarage (g, p.bars); break;
        case futurePop:    barList = gen_futurePop (g, p.bars); break;
        case ambient:      barList = gen_ambient (g, p.bars); break;
        case stutterDark:  barList = gen_stutterDark (g, p.bars); break;
        case flutterGate:  barList = gen_flutterGate (g, p.bars); break;
        case speedGarage:  barList = gen_speedGarage (g, p.bars); break;
        case bassline:     barList = gen_bassline (g, p.bars); break;
        case futureGarage: barList = gen_futureGarage (g, p.bars); break;
        case jerseyClub:   barList = gen_jerseyClub (g, p.bars); break;
        case afroHouse:    barList = gen_afroHouse (g, p.bars); break;
        case techHouse:    barList = gen_techHouse (g, p.bars); break;
        case drumAndBass:  barList = gen_drumAndBass (g, p.bars); break;
        case tranceGate:   barList = gen_tranceGate (g, p.bars); break;
        case trap:         barList = gen_trap (g, p.bars); break;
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
    if (spread) spreadBlocks (p, slices, sr, seed, picks.avoid);
    annotateRepeats (p);
    return p;
}


// ── Manual editing ────────────────────────────────────────────────────────────
void measureSlice (const juce::AudioBuffer<float>& audio, Slice& s)
{
    const int ch = juce::jmax (1, audio.getNumChannels());
    double sum = 0.0; float pk = 0.0f;
    for (int k = juce::jmax (0, s.start); k < juce::jmin (audio.getNumSamples(), s.end); ++k)
    {
        float v = 0.0f;
        for (int c = 0; c < audio.getNumChannels(); ++c) v += audio.getSample (c, k);
        v /= (float) ch;
        sum += (double) v * v; pk = juce::jmax (pk, std::abs (v));
    }
    s.rms = (float) std::sqrt (sum / juce::jmax (1, s.length()));
    s.peak = pk;
}

static int quietestNear (const juce::AudioBuffer<float>& audio, int target, int radius, int lo, int hi)
{
    const auto mono = monoOf (audio);
    const int win = juce::jmax (8, radius / 16);
    int best = target; double bestE = 1e30;
    for (int p = juce::jmax (lo, target - radius); p <= juce::jmin (hi, target + radius); p += juce::jmax (1, win / 2))
    {
        double e = 0.0;
        for (int q = juce::jmax (0, p - win); q < juce::jmin ((int) mono.size(), p + win); ++q) e += std::abs (mono[(size_t) q]);
        if (e < bestE) { bestE = e; best = p; }
    }
    return nearestZeroCrossing (mono.data(), (int) mono.size(), best, juce::jmax (1, win / 4));
}

std::vector<Slice> resliceTo (const juce::AudioBuffer<float>& audio, double sr, double loopBpm, int n)
{
    auto out = sliceAudio (audio, sr, loopBpm);
    if (out.empty()) return out;
    const int minLen = (int) std::ceil (minSliceSeconds * sr);
    n = juce::jlimit (1, maxSlices, n);
    while ((int) out.size() > n)
    {
        size_t k = 0;
        for (size_t i = 1; i < out.size(); ++i) if (out[i].length() < out[k].length()) k = i;
        const size_t a = k == 0 ? 0 : (k == out.size() - 1 || out[k - 1].length() <= out[k + 1].length() ? k - 1 : k);
        Slice m; m.start = out[a].start; m.end = out[a + 1].end;
        measureSlice (audio, m);
        out[a] = m;
        out.erase (out.begin() + (long) a + 1);
    }
    while ((int) out.size() < n)
    {
        size_t k = 0;
        for (size_t i = 1; i < out.size(); ++i) if (out[i].length() > out[k].length()) k = i;
        auto& s = out[k];
        if (s.length() < 2 * minLen) break;   // nothing long enough left to split
        const int cut = juce::jlimit (s.start + minLen, s.end - minLen,
                                      quietestNear (audio, s.start + s.length() / 2, s.length() / 4, s.start + minLen, s.end - minLen));
        Slice b; b.start = cut; b.end = s.end;
        s.end = cut;
        measureSlice (audio, s); measureSlice (audio, b);
        out.insert (out.begin() + (long) k + 1, b);
    }
    return out;
}

bool moveSliceStart (std::vector<Slice>& slices, const juce::AudioBuffer<float>& audio, double sr, int i, int newStart)
{
    if (i < 0 || i >= (int) slices.size()) return false;
    const int minLen = (int) std::ceil (minSliceSeconds * sr);
    auto& s = slices[(size_t) i];
    const int lo = i > 0 ? slices[(size_t) i - 1].start + minLen : 0;
    const int hi = s.end - minLen;
    if (hi < lo) return false;
    const int ns = juce::jlimit (lo, hi, newStart);
    if (ns == s.start) return false;
    if (i > 0)
    {
        auto& prev = slices[(size_t) i - 1];
        if (prev.end >= s.start || prev.end > ns) { prev.end = ns; measureSlice (audio, prev); }   // touching: it follows
    }
    s.start = ns;
    measureSlice (audio, s);
    return true;
}

int addSliceMarker (std::vector<Slice>& slices, Pattern& p, const juce::AudioBuffer<float>& audio, double sr, int sample)
{
    const int minLen = (int) std::ceil (minSliceSeconds * sr);
    const int total = audio.getNumSamples();
    if ((int) slices.size() >= maxSlices || sample < 0 || sample >= total) return -1;
    int idx = -1;
    for (size_t k = 0; k < slices.size(); ++k)
    {
        auto& s = slices[k];
        if (sample >= s.start && sample < s.end)
        {
            if (sample - s.start < minLen || s.end - sample < minLen) return -1;
            Slice b; b.start = sample; b.end = s.end;
            s.end = sample;
            measureSlice (audio, s); measureSlice (audio, b);
            slices.insert (slices.begin() + (long) k + 1, b);
            idx = (int) k + 1;
            break;
        }
    }
    if (idx < 0)   // in a gap: a new slice up to the next one (max 2 s)
    {
        size_t k = 0;
        while (k < slices.size() && slices[k].start < sample) ++k;
        const int next = k < slices.size() ? slices[k].start : total;
        Slice b; b.start = sample; b.end = juce::jmin (next, sample + (int) (2.0 * sr));
        if (b.length() < minLen) return -1;
        measureSlice (audio, b);
        slices.insert (slices.begin() + (long) k, b);
        idx = (int) k;
    }
    for (auto& e : p.events) if (e.slice >= idx) ++e.slice;
    // The chops that played the split slice keep its first half (same index as before the split).
    p.numSlices = (int) slices.size();
    annotateRepeats (p);
    return idx;
}

bool removeSliceMarker (std::vector<Slice>& slices, Pattern& p, const juce::AudioBuffer<float>& audio, int i)
{
    if (slices.size() <= 1 || i < 0 || i >= (int) slices.size()) return false;
    const int into = i == 0 ? 0 : i - 1;           // index of the merged slice afterwards
    if (i == 0) { slices[1].start = slices[0].start; measureSlice (audio, slices[1]); }
    else        { slices[(size_t) i - 1].end = juce::jmax (slices[(size_t) i - 1].end, slices[(size_t) i].end); measureSlice (audio, slices[(size_t) i - 1]); }
    slices.erase (slices.begin() + i);
    for (auto& e : p.events)
        if (e.slice == i) e.slice = into;
        else if (e.slice > i) --e.slice;
    p.numSlices = (int) slices.size();
    annotateRepeats (p);
    return true;
}

int eventAtStep (const Pattern& p, int step)
{
    for (size_t k = 0; k < p.events.size(); ++k)
        if (p.events[k].tick >= step * ticksPerStep && p.events[k].tick < (step + 1) * ticksPerStep) return (int) k;
    return -1;
}

bool addChopAtStep (Pattern& p, int step, int slice)
{
    if (step < 0 || step * ticksPerStep >= p.lengthTicks() || eventAtStep (p, step) >= 0) return false;
    Event e;
    e.tick = step * ticksPerStep;
    e.slice = juce::jmax (0, slice);
    int next = p.lengthTicks();
    for (auto& x : p.events) if (x.tick > e.tick) { next = x.tick; break; }
    e.len = juce::jlimit (ticksPerStep - 2, ticksPerBeat, next - e.tick);
    e.level = 100;
    p.events.push_back (e);
    p.edited = true;
    tidyPattern (p, p.numSlices);
    return true;
}

bool removeChopsAtStep (Pattern& p, int step)
{
    const auto before = p.events.size();
    p.events.erase (std::remove_if (p.events.begin(), p.events.end(), [&] (const Event& e)
                    { return e.tick >= step * ticksPerStep && e.tick < (step + 1) * ticksPerStep; }), p.events.end());
    if (p.events.size() == before) return false;
    p.edited = true;
    annotateRepeats (p);
    return true;
}

bool moveChopToStep (Pattern& p, int eventIndex, int step)
{
    if (eventIndex < 0 || eventIndex >= (int) p.events.size() || step < 0 || step * ticksPerStep >= p.lengthTicks()) return false;
    auto e = p.events[(size_t) eventIndex];
    const int within = e.tick % ticksPerStep;   // keep a 1/32 or triplet position inside the step
    const int t = step * ticksPerStep + within;
    if (t == e.tick) return false;
    for (size_t k = 0; k < p.events.size(); ++k)
        if ((int) k != eventIndex && p.events[k].tick == t) return false;   // occupied
    p.events[(size_t) eventIndex].tick = t;
    p.edited = true;
    tidyPattern (p, p.numSlices);
    return true;
}

// ── CHOP SIZE: words + phrases ─────────────────────────────────────────────────
std::vector<Slice> groupSlices (const juce::AudioBuffer<float>& audio, double sr, double loopBpm, const std::vector<Slice>& syl, int size,
                                std::vector<int>* groupOf)
{
    if (groupOf != nullptr) { groupOf->resize (syl.size()); for (size_t i = 0; i < syl.size(); ++i) (*groupOf)[i] = (int) i; }
    if (size == sizeSyllable || size == sizeMixed || syl.size() < 2 || sr <= 0) return syl;
    const bool phrase = size == sizePhrase;
    const double beat = 60.0 / juce::jlimit (40.0, 250.0, loopBpm > 0 ? loopBpm : 120.0);
    const double minLen = phrase ? juce::jmax (0.6, 1.5 * beat) : juce::jmax (0.22, 0.5 * beat);
    const double maxLen = phrase ? juce::jmax (1.6, 4.0 * beat) : juce::jmax (0.7, 1.5 * beat);
    const double gapBreak = phrase ? 0.16 : 0.035;
    const auto mono = monoOf (audio);
    const int hop = juce::jmax (16, (int) (0.005 * sr));
    const auto env = rmsEnvelope (mono.data(), (int) mono.size(), hop);
    auto dipAt = [&] (int sample)   // quietest 5 ms within 15 ms of a boundary
    {
        float m = 1e9f;
        for (int k = (sample - (int) (0.015 * sr)) / hop; k <= (sample + (int) (0.015 * sr)) / hop; ++k)
            if (k >= 0 && k < (int) env.size()) m = juce::jmin (m, env[(size_t) k]);
        return m;
    };
    std::vector<Slice> out;
    Slice cur = syl[0];
    auto group = [groupOf] (size_t i, int g) { if (groupOf != nullptr) (*groupOf)[i] = g; };
    group (0, 0);
    for (size_t i = 1; i < syl.size(); ++i)
    {
        const auto& nx = syl[i];
        const double gap = (nx.start - cur.end) / sr;
        const float dip = dipAt (nx.start) / juce::jmax (1.0e-9f, juce::jmin (syl[i - 1].rms, nx.rms));
        const bool brk = gap >= gapBreak || (phrase ? (dip < 0.08f && gap > 0.05) : dip < 0.3f);
        const double curLen = (cur.end - cur.start) / sr, merged = (nx.end - cur.start) / sr;
        if ((curLen < minLen && merged <= maxLen * 1.25) || (! brk && merged <= maxLen)) cur.end = nx.end;
        else { measureSlice (audio, cur); out.push_back (cur); cur = nx; }
        group (i, (int) out.size());
    }
    if (! out.empty() && (cur.end - cur.start) / sr < minLen * 0.5 && (cur.end - out.back().start) / sr <= maxLen * 1.3)
    {
        out.back().end = cur.end;
        measureSlice (audio, out.back());
        if (groupOf != nullptr) for (auto& g : *groupOf) if (g == (int) out.size()) g = (int) out.size() - 1;
    }
    else { measureSlice (audio, cur); out.push_back (cur); }
    return out;
}

std::vector<int> wordGroups (const juce::AudioBuffer<float>& audio, double sr, double loopBpm, const std::vector<Slice>& syl)
{
    std::vector<int> g;
    groupSlices (audio, sr, loopBpm, syl, sizeWord, &g);
    return g;
}

std::vector<Slice> wordsFromGroups (const std::vector<Slice>& syl, const std::vector<int>& wordOf)
{
    std::vector<Slice> w;
    if (wordOf.size() != syl.size()) return w;
    std::vector<double> e2, len;
    for (size_t i = 0; i < syl.size(); ++i)
    {
        const int g = wordOf[i];
        if (g < 0) continue;
        while ((int) w.size() <= g) { Slice x; x.start = syl[i].start; x.end = syl[i].end; w.push_back (x); e2.push_back (0.0); len.push_back (0.0); }
        auto& x = w[(size_t) g];
        x.start = juce::jmin (x.start, syl[i].start); x.end = juce::jmax (x.end, syl[i].end);
        x.peak = juce::jmax (x.peak, syl[i].peak);
        e2[(size_t) g] += (double) syl[i].rms * syl[i].rms * syl[i].length(); len[(size_t) g] += syl[i].length();
    }
    for (size_t g = 0; g < w.size(); ++g) w[g].rms = len[g] > 0 ? (float) std::sqrt (e2[g] / len[g]) : 0.0f;
    return w;
}

int firstSyllableOf (const std::vector<int>& wordOf, int word)
{
    for (size_t i = 0; i < wordOf.size(); ++i) if (wordOf[i] == word) return (int) i;
    return -1;
}

void canonWords (Pattern& p, const std::vector<int>& wordOf)
{
    for (auto& e : p.events)
    {
        if (! e.word) continue;
        if (e.slice < 0 || e.slice >= (int) wordOf.size()) { e.word = false; continue; }
        e.slice = juce::jmax (0, firstSyllableOf (wordOf, wordOf[(size_t) e.slice]));
    }
}

bool setChopWord (Event& e, bool word, const std::vector<Slice>& syl, const std::vector<int>& wordOf, const std::vector<Slice>& words,
                  double sr, double contentBpm)
{
    if (wordOf.size() != syl.size() || syl.empty() || e.word == word || e.slice < 0 || e.slice >= (int) syl.size()) return false;
    const int w = wordOf[(size_t) e.slice];
    if (word)
    {
        e.word = true;
        e.slice = juce::jmax (0, firstSyllableOf (wordOf, w));
        return true;
    }
    int target = juce::jmax (0, firstSyllableOf (wordOf, w));
    if (e.offset > 0 && w >= 0 && w < (int) words.size() && sr > 0 && contentBpm > 0)
    {
        const double pos = words[(size_t) w].start + e.offset / (double) ticksPerBeat * 60.0 / contentBpm * sr;
        for (size_t i = 0; i < syl.size(); ++i)
            if (wordOf[i] == w && pos >= syl[i].start && pos < syl[i].end) { target = (int) i; e.offset = 0; break; }
    }
    e.word = false;
    e.slice = target;
    return true;
}

Pattern generateMixed (const std::vector<Slice>& syl, const std::vector<int>& wordOf, const std::vector<Slice>& words, double sr,
                       int style, int bars, uint32_t seed, const Picks& picks)
{
    auto S = generatePattern (syl, sr, style, bars, seed ^ 0x5171AB1Eu, sizeSyllable, picks);
    if (words.empty() || wordOf.size() != syl.size()) return S;
    Picks pw = picks;   // the slices to steer away from, as words
    pw.avoid.clear();
    for (int a : picks.avoid) if (a >= 0 && a < (int) wordOf.size() && std::find (pw.avoid.begin(), pw.avoid.end(), wordOf[(size_t) a]) == pw.avoid.end()) pw.avoid.push_back (wordOf[(size_t) a]);
    auto W = generatePattern (words, sr, style, bars, seed, sizeWord, pw);
    Pattern p;
    p.style = S.style; p.bars = S.bars; p.seed = seed; p.numSlices = (int) syl.size(); p.words = false;
    const int stab = 3 * ticksPerBeat;   // the last beat of each bar
    for (int b = 0; b < p.bars; ++b)
    {
        const int from = b * ticksPerBar + stab, to = (b + 1) * ticksPerBar;
        bool sylHere = false;
        for (auto& e : S.events) if (e.tick >= from && e.tick < to) sylHere = true;
        for (auto e : W.events)
        {
            if (e.tick < b * ticksPerBar || e.tick >= to) continue;
            if (sylHere && e.tick >= from) continue;
            if (sylHere) e.len = juce::jmin (e.len, from - e.tick);
            e.word = true;
            e.slice = juce::jmax (0, firstSyllableOf (wordOf, juce::jlimit (0, (int) words.size() - 1, e.slice)));
            p.events.push_back (e);
        }
        if (sylHere)
            for (auto e : S.events) if (e.tick >= from && e.tick < to) { e.word = false; p.events.push_back (e); }
    }
    tidyPattern (p, (int) syl.size());
    return p;
}

std::vector<Slice> sliceAudioSized (const juce::AudioBuffer<float>& audio, double sr, double loopBpm, int size)
{
    return groupSlices (audio, sr, loopBpm, sliceAudio (audio, sr, loopBpm), size);
}

// ── SLICES / RHYTHM / locks (1.3.1) ───────────────────────────────────────────
int hookSlice (const std::vector<Slice>& slices, double sr)
{
    if (slices.empty()) return 0;
    Gen g (slices, sr, 1);
    return g.hook;
}

void keepLocked (Pattern& p, const Pattern& from)
{
    for (auto& e : from.events)
    {
        if (! e.locked || e.tick >= p.lengthTicks()) continue;
        const int step = e.tick / ticksPerStep;
        p.events.erase (std::remove_if (p.events.begin(), p.events.end(), [&] (const Event& x)
                        { return x.tick / ticksPerStep == step; }), p.events.end());
        p.events.push_back (e);
    }
    tidyPattern (p, p.numSlices);
}

// Distinct slices of the unlocked chops, most used first.
static std::vector<int> usedSlices (const Pattern& p)
{
    std::map<int, int> n; std::vector<int> order;
    for (auto& e : p.events) if (! e.locked) { if (n[e.slice]++ == 0) order.push_back (e.slice); }
    std::stable_sort (order.begin(), order.end(), [&] (int a, int b) { return n[a] > n[b]; });
    return order;
}

Pattern swapSlices (const Pattern& p, const std::vector<Slice>& slices, double sr, uint32_t seed, int picker,
                    const std::vector<int>* wordOf, const std::vector<Slice>* words)
{
    if (wordOf != nullptr && words != nullptr && wordOf->size() == slices.size() && ! words->empty()
        && std::any_of (p.events.begin(), p.events.end(), [] (const Event& e) { return e.word; }))
    {
        // 1.8 MIXED: the word chops swap among the words, the syllable chops among the syllables.
        Pattern pw = p, ps = p;
        pw.events.clear(); ps.events.clear(); pw.words = true; pw.numSlices = (int) words->size();
        for (auto e : p.events)
            if (e.word) { e.slice = (*wordOf)[(size_t) juce::jlimit (0, (int) wordOf->size() - 1, e.slice)]; pw.events.push_back (e); }
            else ps.events.push_back (e);
        const auto nw = swapSlices (pw, *words, sr, seed, picker), ns = swapSlices (ps, slices, sr, seed ^ 0x5171AB1Eu, picker);
        Pattern out = p;
        size_t iw = 0, is = 0;
        for (auto& e : out.events)
            if (e.word) { const int w = nw.events[iw++].slice; e.slice = juce::jmax (0, firstSyllableOf (*wordOf, w)); }
            else e.slice = ns.events[is++].slice;
        out.edited = true;
        annotateRepeats (out);
        return out;
    }
    Pattern out = p;
    const auto used = usedSlices (p);
    if (used.empty() || slices.size() < 2) return out;
    for (int attempt = 0; attempt < 8; ++attempt)
    {
        Gen g (slices, sr, ((uint64_t) seed << 8) ^ 0x51ED5ull ^ (uint64_t) attempt * 7919u);
        if (picker >= pickerSpread) g.useSpread (used);   // 1.5: new slices from all over the vocal, away from the ones playing
        const auto pal = g.palette ((int) used.size(), p.words);   // hook first, then weighted picks (no repeats)
        std::map<int, int> map;
        for (size_t i = 0; i < used.size(); ++i)
            map[used[i]] = pal.empty() ? used[i] : pal[i % pal.size()];
        if (picker < pickerSpread && attempt == 0 && g.rng.chance (0.5) && pal.size() > 1) std::swap (map[used[0]], map[used[std::min<size_t> (1, used.size() - 1)]]);   // the hook doesn't always lead
        bool differs = false;
        for (auto& [a, b] : map) if (a != b) differs = true;
        if (! differs && attempt < 7) continue;
        for (auto& e : out.events) if (! e.locked) e.slice = map[e.slice];
        break;
    }
    out.edited = true;
    annotateRepeats (out);
    return out;
}

Pattern newRhythm (const Pattern& p, const std::vector<Slice>& slices, double sr, int style, int bars, uint32_t seed, int size, int picker,
                   const std::vector<int>* wordOf, const std::vector<Slice>* words)
{
    Picks pk; pk.version = picker;
    const bool mixed = size == sizeMixed && wordOf != nullptr && words != nullptr;
    auto fresh = mixed ? generateMixed (slices, *wordOf, *words, sr, style, bars, seed, pk) : generatePattern (slices, sr, style, bars, seed, size, pk);
    // The slices the pattern plays now, kind by kind (1.8 MIXED: words stay words, syllables stay syllables).
    for (int kind = 0; kind < (mixed ? 2 : 1); ++kind)
    {
        auto only = [&] (const Pattern& x) { Pattern y = x; y.events.clear(); for (auto& e : x.events) if (! mixed || e.word == (kind == 1)) y.events.push_back (e); return y; };
        const auto oldUsed = usedSlices (only (p)), newUsed = usedSlices (only (fresh));
        if (oldUsed.empty()) continue;
        std::map<int, int> map;
        for (size_t i = 0; i < newUsed.size(); ++i) map[newUsed[i]] = oldUsed[i % oldUsed.size()];
        for (auto& e : fresh.events) if (! mixed || e.word == (kind == 1)) e.slice = map[e.slice];
    }
    keepLocked (fresh, p);
    fresh.edited = true;
    annotateRepeats (fresh);
    return fresh;
}

// ── 1.4: FILLS ────────────────────────────────────────────────────────────────
std::vector<Pattern> makeFills (const Pattern& p, const std::vector<Slice>& slices, double sr)
{
    std::vector<Pattern> out;
    const int lastBar = (p.bars - 1) * ticksPerBar;
    // the hook: the slice the pattern plays most
    std::map<int, int> n;
    for (auto& e : p.events) ++n[e.slice];
    int hook = slices.empty() ? 0 : hookSlice (slices, sr);
    int best = 0; for (auto& [k, c] : n) if (c > best) { best = c; hook = k; }
    for (int type = 1; type < numFillTypes; ++type)
        for (int half = 0; half < 2; ++half)
        {
            Pattern f; f.style = p.style; f.bars = 1; f.seed = p.seed; f.numSlices = p.numSlices; f.words = p.words;
            const int from = half ? ticksPerBar / 2 : 0;
            std::vector<Event> region;
            for (auto e : p.events)
                if (e.tick >= lastBar + from && e.tick < lastBar + ticksPerBar) { e.tick -= lastBar; e.locked = false; region.push_back (e); }
            switch (type)
            {
                case fillRoll:
                {
                    const int n32 = (ticksPerBar - from) / 6;
                    for (int j = 0; j < n32; ++j)
                    {
                        Event e; e.tick = from + j * 6; e.len = 5; e.slice = hook; e.level = 55 + 45 * j / juce::jmax (1, n32 - 1);
                        f.events.push_back (e);
                    }
                    break;
                }
                case fillReverse: for (auto e : region) { e.reverse = ! e.reverse; f.events.push_back (e); } break;
                case fillTape:
                {
                    Event e = region.empty() ? Event() : region.front();
                    if (region.empty()) e.slice = hook;
                    e.tick = from; e.len = ticksPerBar - from; e.tape = true; e.roll = rollOff;
                    f.events.push_back (e);
                    break;
                }
                case fillDrop: break;   // silence: the drop
                case fillRise:
                    for (auto e : region) { e.semis = juce::jlimit (-24, 24, e.semis + juce::jmin (12, (e.tick - from) / ticksPerStep)); f.events.push_back (e); }
                    break;
                case fillRamp:   // 1.8.1: the hook re-triggers on a slowing ramp, then plays whole on the last beat (half bar: last half beat)
                {
                    const int tail = half ? ticksPerBeat / 2 : ticksPerBeat;
                    Event r; r.tick = from; r.len = ticksPerBar - from - tail; r.slice = hook; r.roll = rollRamp;
                    Event w; w.tick = ticksPerBar - tail; w.len = tail; w.slice = hook;
                    f.events.push_back (r); f.events.push_back (w);
                    break;
                }
                default: break;
            }
            tidyPattern (f, p.numSlices);
            out.push_back (f);
        }
    return out;
}

// ── 1.4: RANDOM ───────────────────────────────────────────────────────────────
Vary varyChop (const Pattern& p, int k, juce::int64 bar, float amount, int picker, const std::vector<Slice>* slices)
{
    Vary v;
    if (amount <= 0.0f || k < 0 || k >= (int) p.events.size() || p.events[(size_t) k].locked) return v;
    const auto& e = p.events[(size_t) k];
    Rng r ((uint64_t) p.seed * 2654435761ull ^ (uint64_t) bar * 40503ull ^ (uint64_t) (e.tick + 1) * 977ull);
    const double a = juce::jlimit (0.0, 1.0, (double) amount / 100.0);
    if (r.chance (0.10 * a)) { v.skip = true; return v; }
    if (picker >= pickerSpread)
    {
        // 1.5: any other slice of the vocal (no allocation: this runs on the audio thread)
        if (r.chance (0.25 * a) && p.numSlices > 1)
        {
            // never a quiet breath or tail: up to 4 tries for a slice at least 30 % as loud as the loudest
            float mxr = 0.0f;
            if (slices != nullptr) for (auto& x : *slices) mxr = juce::jmax (mxr, x.rms);
            for (int tries = 0; tries < 4; ++tries)
            {
                const int j0 = r.below (p.numSlices - 1), j = j0 >= e.slice ? j0 + 1 : j0;
                if (slices == nullptr || j >= (int) slices->size() || (*slices)[(size_t) j].rms >= 0.25f * mxr) { v.slice = j; break; }
            }
        }
    }
    else if (r.chance (0.25 * a) && p.events.size() > 1)   // 1.4: another slice the pattern plays
        v.slice = p.events[(size_t) r.below ((int) p.events.size())].slice;
    if (e.len >= ticksPerStep && e.roll == rollOff && r.chance (0.12 * a)) v.rollSubs = juce::jlimit (2, 4, e.len / 6);
    if (r.chance (0.08 * a)) v.semis = r.chance (0.5) ? 12 : -12;
    v.pan = (int) std::lround ((r.uniform() * 2.0 - 1.0) * 35.0 * a);
    return v;
}

// ── 1.4: FORMANT (cepstral envelope warp, STFT 2048 / hop 512) ────────────────
void formantShift (const juce::AudioBuffer<float>& in, double sr, double semitones, juce::AudioBuffer<float>& out)
{
    const int n = in.getNumSamples(), ch = in.getNumChannels();
    out.setSize (ch, n, false, true, true);
    out.clear();
    if (std::abs (semitones) < 1.0e-3 || n < 4096) { out.makeCopyOf (in); return; }
    constexpr int order = 11, N = 1 << order, hop = N / 4;
    juce::dsp::FFT fft (order);
    std::vector<float> win ((size_t) N);
    for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) N);
    const double alpha = std::pow (2.0, semitones / 12.0);
    const int lifter = juce::jlimit (12, 200, (int) (sr * 0.0012));   // ~1.2 ms quefrency: the envelope, not the harmonics
    std::vector<std::complex<float>> X ((size_t) N), C ((size_t) N), tmp ((size_t) N);
    std::vector<float> logMag ((size_t) N), env ((size_t) N), norm ((size_t) n + N, 0.0f);
    for (int start = -N + hop; start < n; start += hop)
        for (int i = 0; i < N; ++i) { const int k = start + i; if (k >= 0 && k < n) norm[(size_t) k] += win[(size_t) i] * win[(size_t) i]; }
    for (int c = 0; c < ch; ++c)
    {
        const float* x = in.getReadPointer (c);
        float* y = out.getWritePointer (c);
        for (int start = -N + hop; start < n; start += hop)
        {
            for (int i = 0; i < N; ++i) { const int k = start + i; tmp[(size_t) i] = { (k >= 0 && k < n ? x[k] : 0.0f) * win[(size_t) i], 0.0f }; }
            fft.perform (tmp.data(), X.data(), false);
            for (int i = 0; i < N; ++i) logMag[(size_t) i] = std::log (std::abs (X[(size_t) i]) + 1.0e-9f);
            for (int i = 0; i < N; ++i) tmp[(size_t) i] = { logMag[(size_t) i], 0.0f };
            fft.perform (tmp.data(), C.data(), true);                       // real cepstrum
            for (int i = 0; i < N; ++i) if (i > lifter && i < N - lifter) C[(size_t) i] = 0.0f;
            fft.perform (C.data(), tmp.data(), false);                      // smoothed log envelope
            for (int i = 0; i < N; ++i) env[(size_t) i] = tmp[(size_t) i].real();   // (JUCE's inverse FFT is scaled 1/N, so inverse + forward = identity)
            auto envAt = [&] (double bin)
            {
                bin = juce::jlimit (0.0, (double) (N / 2), bin);
                const int b0 = (int) bin; const float t = (float) (bin - b0);
                return env[(size_t) b0] + (env[(size_t) juce::jmin (N / 2, b0 + 1)] - env[(size_t) b0]) * t;
            };
            for (int i = 0; i <= N / 2; ++i)
            {
                const float gainLog = envAt (i / alpha) - env[(size_t) i];
                const float g = std::exp (juce::jlimit (-6.0f, 6.0f, gainLog));
                X[(size_t) i] *= g;
                if (i > 0 && i < N / 2) X[(size_t) (N - i)] = std::conj (X[(size_t) i]);
            }
            fft.perform (X.data(), tmp.data(), true);
            for (int i = 0; i < N; ++i)
            {
                const int k = start + i;
                if (k >= 0 && k < n) y[k] += tmp[(size_t) i].real() * win[(size_t) i];
            }
        }
        for (int k = 0; k < n; ++k) y[k] /= juce::jmax (1.0e-3f, norm[(size_t) k]);
    }
}
} // namespace ac
