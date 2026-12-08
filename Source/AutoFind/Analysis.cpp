// Copied unchanged from AutoFind 1.2.3 (~/Desktop/Business/Plugins/AutoFind/Source/Analysis.cpp, commit c13875c) for AutoChop 1.8
// key detection. There is no shared library: if AutoFind's key model or file-name reader changes, copy it again.
// AutoFind: key + tempo detection (see Analysis.h).
#include "Analysis.h"
#include "KeyModel.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <regex>

namespace af
{
namespace
{
constexpr double pi = 3.14159265358979323846;

// Key profiles, C first (major then minor). Sources: Essentia key.cpp (Faraldo et al. 2016 EDMA / bgate / braw,
// Temperley 1999, Krumhansl 1990, Shaath 2011).
struct Prof { float maj[12], min[12]; };
const Prof& profile (int p)
{
    p -= 1;   // profLoops isn't a profile
    static const Prof v[] = {
        { { 1.00f, 0.29f, 0.50f, 0.40f, 0.60f, 0.56f, 0.32f, 0.80f, 0.31f, 0.45f, 0.42f, 0.39f },     // edma
          { 1.00f, 0.31f, 0.44f, 0.58f, 0.33f, 0.49f, 0.29f, 0.78f, 0.43f, 0.29f, 0.53f, 0.32f } },
        { { 1.00f, 0.00f, 0.42f, 0.00f, 0.53f, 0.37f, 0.00f, 0.77f, 0.00f, 0.38f, 0.21f, 0.30f },     // bgate
          { 1.00f, 0.00f, 0.36f, 0.39f, 0.00f, 0.38f, 0.00f, 0.74f, 0.27f, 0.00f, 0.42f, 0.23f } },
        { { 5.0f, 2.0f, 3.5f, 2.0f, 4.5f, 4.0f, 2.0f, 4.5f, 2.0f, 3.5f, 1.5f, 4.0f },                // temperley
          { 5.0f, 2.0f, 3.5f, 4.5f, 2.0f, 4.0f, 2.0f, 4.5f, 3.5f, 2.0f, 1.5f, 4.0f } },
        { { 6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f },     // krumhansl
          { 6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f } },
        { { 6.6f, 2.0f, 3.5f, 2.3f, 4.6f, 4.0f, 2.5f, 5.2f, 2.4f, 3.7f, 2.3f, 3.4f },                // shaath
          { 6.5f, 2.7f, 3.5f, 5.4f, 2.6f, 3.5f, 2.5f, 5.2f, 4.0f, 2.7f, 4.3f, 3.2f } },
        { { 1.0000f, 0.1573f, 0.4200f, 0.1570f, 0.5296f, 0.3669f, 0.1632f, 0.7711f, 0.1676f, 0.3827f, 0.2113f, 0.2965f },   // braw
          { 1.0000f, 0.2330f, 0.3615f, 0.3905f, 0.2925f, 0.3777f, 0.1961f, 0.7425f, 0.2701f, 0.2161f, 0.4228f, 0.2272f } },
    };
    return v[p >= 0 && p < (int) (sizeof (v) / sizeof (v[0])) ? p : 0];
}

float pearson (const float* a, const float* b, int n)
{
    double ma = 0, mb = 0;
    for (int i = 0; i < n; ++i) { ma += a[i]; mb += b[i]; }
    ma /= n; mb /= n;
    double sab = 0, saa = 0, sbb = 0;
    for (int i = 0; i < n; ++i) { const double x = a[i] - ma, y = b[i] - mb; sab += x * y; saa += x * x; sbb += y * y; }
    return saa > 1e-20 && sbb > 1e-20 ? (float) (sab / std::sqrt (saa * sbb)) : 0.0f;
}

void scoreKeys (const std::array<float, 12>& c, int prof, std::array<float, 24>& out)
{
    const auto& P = profile (prof);
    for (int k = 0; k < 12; ++k)
    {
        float rot[12];
        for (int i = 0; i < 12; ++i) rot[i] = c[(size_t) ((i + k) % 12)];
        out[(size_t) k]      = pearson (rot, P.maj, 12);
        out[(size_t) k + 12] = pearson (rot, P.min, 12);
    }
}

struct Peak { float freq, mag; };

// Spectral peaks of every frame (Hann window), magnitudes interpolated on a log scale.
void framePeaks (const std::vector<float>& x, double rate, int order, int hop, float minHz, float maxHz, int maxPeaks,
                 std::vector<std::vector<Peak>>& frames, std::vector<float>& energy)
{
    const int N = 1 << order;
    juce::dsp::FFT fft (order);
    std::vector<float> win ((size_t) N), buf ((size_t) N * 2);
    for (int i = 0; i < N; ++i) win[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * pi * i / N));
    const int kMin = std::max (2, (int) std::floor (minHz * N / rate)), kMax = std::min (N / 2 - 2, (int) std::ceil (maxHz * N / rate));
    const int n = (int) x.size();
    for (int start = -N / 2; start + N / 2 < n; start += hop)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        double e = 0;
        for (int i = 0; i < N; ++i)
        {
            const int j = start + i;
            if (j >= 0 && j < n) { buf[(size_t) i] = x[(size_t) j] * win[(size_t) i]; e += (double) x[(size_t) j] * x[(size_t) j]; }
        }
        fft.performFrequencyOnlyForwardTransform (buf.data(), true);
        float fmax = 0;
        for (int k = kMin; k <= kMax; ++k) fmax = std::max (fmax, buf[(size_t) k]);
        std::vector<Peak> pk;
        if (fmax > 1e-9f)
        {
            const float thr = fmax * 0.001f;   // -60 dB
            for (int k = kMin; k <= kMax; ++k)
            {
                const float m = buf[(size_t) k];
                if (m < thr || m <= buf[(size_t) k - 1] || m < buf[(size_t) k + 1]) continue;
                const float a = std::log (buf[(size_t) k - 1] + 1e-12f), b = std::log (m + 1e-12f), c = std::log (buf[(size_t) k + 1] + 1e-12f);
                const float den = a - 2 * b + c;
                const float d = std::abs (den) > 1e-12f ? juce::jlimit (-0.5f, 0.5f, 0.5f * (a - c) / den) : 0.0f;
                pk.push_back ({ (float) ((k + d) * rate / N), std::exp (b - 0.25f * (a - c) * d) });
            }
            if ((int) pk.size() > maxPeaks)
            {
                std::partial_sort (pk.begin(), pk.begin() + maxPeaks, pk.end(), [] (const Peak& p, const Peak& q) { return p.mag > q.mag; });
                pk.resize ((size_t) maxPeaks);
            }
        }
        frames.push_back (std::move (pk));
        energy.push_back ((float) (e / N));
    }
}
} // namespace

std::vector<float> downsample (const float* x, int n, double sr, double& outRate)
{
    const int factor = std::max (1, (int) std::lround (sr / 11025.0));
    outRate = sr / factor;
    if (factor == 1) return std::vector<float> (x, x + n);
    // Windowed-sinc low-pass at 0.45 of the new rate.
    const int half = 16 * factor;
    const double fc = 0.45 / factor;
    std::vector<float> h ((size_t) (2 * half + 1));
    double sum = 0;
    for (int i = -half; i <= half; ++i)
    {
        const double s = i == 0 ? 2 * fc : std::sin (2 * pi * fc * i) / (pi * i);
        const double w = 0.42 + 0.5 * std::cos (pi * i / half) + 0.08 * std::cos (2 * pi * i / half);   // Blackman
        h[(size_t) (i + half)] = (float) (s * w); sum += s * w;
    }
    for (auto& v : h) v = (float) (v / sum);
    const int m = n / factor;
    std::vector<float> y ((size_t) m);
    for (int o = 0; o < m; ++o)
    {
        const int c = o * factor;
        float acc = 0;
        const int a = std::max (-half, -c), b = std::min (half, n - 1 - c);
        for (int i = a; i <= b; ++i) acc += h[(size_t) (i + half)] * x[c + i];
        y[(size_t) o] = acc;
    }
    return y;
}

namespace
{
// 1.2 key model (KeyModel.h): for each candidate home note k, every frame's note-salience and bass-root chromas are rotated
// so k comes first and made to sum to 1 (minus 1/12); two 1-D convolutions run over time, the result is pooled (mean
// weighted by loudness + max) and a small network gives a major and a minor score. Five nets, averaged. The same
// weights judge every candidate, so the model is the same in every key. Mirrors scripts/keymodel/seqmodel.py exactly.
void sequenceScores (const std::vector<KeyFrame>& X, std::array<float, 24>& out)
{
    using namespace keymodel;
    const int T = (int) X.size();
    std::vector<float> z ((size_t) T * numIn), h1 ((size_t) T * numHidden), h2 ((size_t) T * numHidden);
    out.fill (0.0f);
    for (int k = 0; k < 12; ++k)
    {
        for (int t = 0; t < T; ++t)
        {
            const auto& x = X[(size_t) t];
            float* zt = z.data() + (size_t) t * numIn;
            const float v = x[26];
            for (int b = 0; b < 2; ++b)
            {
                float sum = 0;
                for (int i = 0; i < 12; ++i) sum += x[(size_t) (b * 12 + (i + k) % 12)];
                const float d = std::max (sum, 1e-6f);
                for (int i = 0; i < 12; ++i) zt[b * 12 + i] = (x[(size_t) (b * 12 + (i + k) % 12)] / d - 1.0f / 12.0f) * v;
            }
            zt[24] = x[24]; zt[25] = x[25]; zt[26] = x[26];
        }
        float sMaj = 0, sMin = 0;
        for (int n = 0; n < numNets; ++n)
        {
            const auto& N = net (n);
            for (int t = 0; t < T; ++t)
                for (int o = 0; o < numHidden; ++o)
                {
                    float a = N.c1b[o];
                    for (int j = 0; j < kernel1; ++j)
                    {
                        const int u = t + j - kernel1 / 2;
                        if (u < 0 || u >= T) continue;
                        const float* zu = z.data() + (size_t) u * numIn;
                        for (int i = 0; i < numIn; ++i) a += N.c1w[o][i][j] * zu[i];
                    }
                    h1[(size_t) t * numHidden + (size_t) o] = std::max (0.0f, a);
                }
            for (int t = 0; t < T; ++t)
                for (int o = 0; o < numHidden; ++o)
                {
                    float a = N.c2b[o];
                    for (int j = 0; j < kernel2; ++j)
                    {
                        const int u = t + j - kernel2 / 2;
                        if (u < 0 || u >= T) continue;
                        const float* hu = h1.data() + (size_t) u * numHidden;
                        for (int i = 0; i < numHidden; ++i) a += N.c2w[o][i][j] * hu[i];
                    }
                    h2[(size_t) t * numHidden + (size_t) o] = std::max (0.0f, a);
                }
            float pooled[2 * numHidden];
            float wsum = 0;
            for (int t = 0; t < T; ++t) wsum += X[(size_t) t][26] * std::max (0.0f, X[(size_t) t][24]);
            for (int o = 0; o < numHidden; ++o)
            {
                float m = 0, mx = -1e30f;
                for (int t = 0; t < T; ++t)
                {
                    const float v = X[(size_t) t][26], hv = h2[(size_t) t * numHidden + (size_t) o];
                    m += hv * v * std::max (0.0f, X[(size_t) t][24]);
                    mx = std::max (mx, v > 0 ? hv : -1e4f);
                }
                pooled[o] = m / std::max (wsum, 1e-6f);
                pooled[numHidden + o] = mx;
            }
            float g[numHidden];
            for (int o = 0; o < numHidden; ++o)
            {
                float a = N.g1b[o];
                for (int i = 0; i < 2 * numHidden; ++i) a += N.g1w[o][i] * pooled[i];
                g[o] = std::max (0.0f, a);
            }
            float a0 = N.g2b[0], a1 = N.g2b[1];
            for (int i = 0; i < numHidden; ++i) { a0 += N.g2w[0][i] * g[i]; a1 += N.g2w[1][i] * g[i]; }
            sMaj += a0; sMin += a1;
        }
        out[(size_t) k] = sMaj / numNets;
        out[(size_t) k + 12] = sMin / numNets;
    }
}
} // namespace

KeyResult keyFromChroma (const std::array<float, 12>& full, const std::array<float, 12>& bass, const KeyOptions& o,
                         const std::array<float, 12>& roots, const std::array<float, 12>& salience, const std::vector<KeyFrame>* frames)
{
    KeyResult r;
    std::array<float, 12> c {};
    float mf = 0, mb = 0;
    for (int i = 0; i < 12; ++i) { mf = std::max (mf, full[(size_t) i]); mb = std::max (mb, bass[(size_t) i]); }
    if (mf <= 0) return r;
    for (int i = 0; i < 12; ++i)
    {
        r.full[(size_t) i] = full[(size_t) i] / mf;
        r.bass[(size_t) i] = mb > 0 ? bass[(size_t) i] / mb : 0.0f;
        c[(size_t) i] = r.full[(size_t) i] + o.bassWeight * r.bass[(size_t) i];
    }
    float mc = *std::max_element (c.begin(), c.end());
    for (int i = 0; i < 12; ++i) r.chroma[(size_t) i] = c[(size_t) i] / mc;

    {
        float ms = 0; for (float v : salience) ms = std::max (ms, v);
        for (int i = 0; i < 12; ++i) r.salience[(size_t) i] = ms > 0 ? salience[(size_t) i] / ms : r.full[(size_t) i];
    }
    const bool useModel = o.profile == profLoops && frames != nullptr && ! frames->empty();
    if (useModel) sequenceScores (*frames, r.scores);
    else if (o.profile == profLoopsV1)
    {
        // 1.0.0: rotation-equivariant linear key model (multinomial logistic regression) on the full chroma, fitted on 513
        // labelled Splice loops from packs the benchmark never uses (scripts/benchmark_list.py writes both lists).
        // Plain correlation with a key profile can't tell a loop's home note from its fifth often enough; this learned
        // what the home note looks like in short loops. Weights are per scale degree, tonic first.
        static const float wMaj[12] = { 4.2403f, -2.2106f, 2.8318f, -1.4529f, 3.3718f, -2.3948f, -2.4340f, 3.4496f, -2.5780f, -0.1743f, -2.9027f, 0.2538f };
        static const float wMin[12] = { 8.4627f, -5.9175f, 1.1846f, 5.7888f, -5.0184f, 3.9212f, -0.8810f, 10.4685f, -6.3653f, -7.8645f, 0.7654f, -4.5445f };
        static const float bMaj = -0.7161f, bMin = 0.7161f;
        float sum = 0; for (float v : r.full) sum += v;
        float v[12];
        for (int i = 0; i < 12; ++i) v[i] = r.full[(size_t) i] / std::max (1e-9f, sum) - 1.0f / 12.0f;
        for (int k = 0; k < 12; ++k)
        {
            float a = bMaj, b = bMin;
            for (int i = 0; i < 12; ++i) { a += wMaj[i] * v[(i + k) % 12]; b += wMin[i] * v[(i + k) % 12]; }
            r.scores[(size_t) k] = a; r.scores[(size_t) k + 12] = b;
        }
    }
    else if (o.profile == profMix || o.profile == profLoops)
    {
        // Sum of the EDM profiles and Temperley (they disagree in different places).
        std::array<float, 24> s {};
        for (int p : { profEdma, profBgate, profTemperley })
        {
            scoreKeys (r.chroma, p, s);
            for (int k = 0; k < 24; ++k) r.scores[(size_t) k] += s[(size_t) k] / 3.0f;
        }
    }
    else scoreKeys (r.chroma, o.profile, r.scores);

    int best = 0;
    for (int k = 1; k < 24; ++k) if (r.scores[(size_t) k] > r.scores[(size_t) best]) best = k;
    if (useModel)
    {
        // Pick the PAIR first (a major key and its relative minor share every note, and shift the same), then which of
        // the two is home, with a small lean to major: the training loops are mostly minor (chosen on validation loops).
        int bestPair = 0; float bp = -1e30f;
        for (int k = 0; k < 12; ++k)
        {
            const float a = r.scores[(size_t) k], b = r.scores[(size_t) (12 + (k + 9) % 12)];
            const float m = std::max (a, b), ps = m + std::log (std::exp (a - m) + std::exp (b - m));
            if (ps > bp) { bp = ps; bestPair = k; }
        }
        const int mnr = 12 + (bestPair + 9) % 12;
        const int pick = r.scores[(size_t) bestPair] + keymodel::majorBias > r.scores[(size_t) mnr] ? bestPair : mnr;
        if (r.scores[(size_t) pick] < r.scores[(size_t) best]) std::swap (r.scores[(size_t) pick], r.scores[(size_t) best]);
        best = pick;
    }
    else if (o.profile == profLoopsV1)
    {
        // The model is very good at the PAIR (a major key and its relative minor share every note) but, trained on
        // mostly-minor loops, it almost never says major. Which one of the pair is home is settled by the Krumhansl
        // profile (bias 0.1 towards minor, chosen on the training loops).
        const int root = best % 12;
        const int maj = best >= 12 ? (root + 3) % 12 : root, mnr = best >= 12 ? root : (root + 9) % 12;
        const auto& K = profile (profKrumhansl);
        float a[12], b[12];
        for (int i = 0; i < 12; ++i) { a[i] = r.full[(size_t) ((i + maj) % 12)]; b[i] = r.full[(size_t) ((i + mnr) % 12)]; }
        const int pick = pearson (a, K.maj, 12) > pearson (b, K.min, 12) + 0.1f ? maj : 12 + mnr;
        if (pick != best) std::swap (r.scores[(size_t) pick], r.scores[(size_t) best]);
        best = pick;
    }
    float second = -2;
    for (int k = 0; k < 24; ++k) if (k != best) second = std::max (second, r.scores[(size_t) k]);
    r.root = best % 12;
    r.minor = best >= 12;
    // Probabilities (softmax) for the key wheel; the loops model's scores are log-odds already, correlations are scaled.
    {
        const float scale = (useModel || o.profile == profLoopsV1) ? 1.0f : 12.0f;
        float mx = r.scores[(size_t) best] * scale, z = 0;
        for (int k = 0; k < 24; ++k) { r.prob[(size_t) k] = std::exp (r.scores[(size_t) k] * scale - mx); z += r.prob[(size_t) k]; }
        for (auto& p : r.prob) p /= z;
    }
    // Tonality: how far from flat the chroma is (a drum loop is nearly flat).
    float mean = 0; for (float v : r.chroma) mean += v; mean /= 12.0f;
    r.tonality = juce::jlimit (0.0f, 1.0f, (1.0f - mean) * 1.6f);
    // Two guesses: the probability of each pair (major k + its relative minor), the runner-up pair, and which of its two keys.
    {
        auto pairOf = [] (int key) { return key < 12 ? key : (key - 12 + 3) % 12; };   // the major root of the pair
        std::array<float, 12> pp {};
        for (int k = 0; k < 24; ++k) pp[(size_t) pairOf (k)] += r.prob[(size_t) k];
        const int bp = pairOf (best);
        int ap = -1;
        for (int k = 0; k < 12; ++k) if (k != bp && (ap < 0 || pp[(size_t) k] > pp[(size_t) ap])) ap = k;
        r.pairSure = pp[(size_t) bp]; r.altSure = pp[(size_t) ap];
        const float lean = useModel ? keymodel::majorBias : 0.0f;
        const int am = 12 + (ap + 9) % 12;
        if (r.scores[(size_t) ap] + lean > r.scores[(size_t) am]) { r.altRoot = ap; r.altMinor = false; }
        else { r.altRoot = (ap + 9) % 12; r.altMinor = true; }
    }
    const int rel = r.minor ? 12 * 0 + (r.root + 3) % 12 : 12 + (r.root + 9) % 12;
    r.confidence = juce::jlimit (0.0f, 1.0f, r.prob[(size_t) best] + r.prob[(size_t) rel]) * juce::jmin (1.0f, r.tonality * 1.5f);
    (void) second;
    return r;
}

void keyFramePeaks (const std::vector<float>& mono, double rate, std::vector<std::vector<std::pair<float, float>>>& out,
                    std::vector<float>& energy, double& hopSeconds)
{
    const KeyOptions o;
    const int order = rate > 16000 ? 14 : 13;
    std::vector<std::vector<Peak>> frames;
    framePeaks (mono, rate, order, (1 << order) / 4, o.minHz, o.maxHz, 60, frames, energy);
    hopSeconds = (double) ((1 << order) / 4) / rate;
    out.clear();
    for (auto& f : frames) { out.emplace_back(); for (auto& p : f) out.back().push_back ({ p.freq, p.mag }); }
}

KeyResult detectKey (const std::vector<float>& mono, double rate, const KeyOptions& o)
{
    KeyResult r;
    if (mono.size() < (size_t) (rate * 0.5)) return r;
    const int order = rate > 16000 ? 14 : 13;   // ~0.7 s frames (1.3 Hz bins)
    std::vector<std::vector<Peak>> frames;
    std::vector<float> energy;
    framePeaks (mono, rate, order, (1 << order) / 4, o.minHz, o.maxHz, 60, frames, energy);
    if (frames.empty()) return r;
    const float emax = *std::max_element (energy.begin(), energy.end());
    if (emax <= 1e-12f) return r;

    // Tuning: weighted circular mean of every peak's offset from A440 equal temperament.
    double tuning = 0.0;
    if (o.tuning)
    {
        double sx = 0, sy = 0;
        for (size_t f = 0; f < frames.size(); ++f)
        {
            if (energy[f] < emax * 1e-4f) continue;
            for (auto& p : frames[f])
            {
                if (p.freq < 80.0f) continue;   // low bins are too coarse to say anything about tuning
                const double cents = 1200.0 * std::log2 (p.freq / 440.0);
                const double a = 2 * pi * cents / 100.0;
                sx += p.mag * std::cos (a); sy += p.mag * std::sin (a);
            }
        }
        if (sx * sx + sy * sy > 0) tuning = std::atan2 (sy, sx) / (2 * pi) * 100.0;
    }
    r.tuningCents = (float) tuning;
    const double ref = 440.0 * std::pow (2.0, tuning / 1200.0);

    std::array<double, 12> full {}, bass {}, start {}, end {}, lowest {}, roots {}, salience {};
    std::array<double, 24> chords {};
    std::vector<double> sal, salOut;
    const double hopSecs = (double) ((1 << order) / 4) / rate, startSecs = 1.3;
    std::vector<KeyFrame> seq;   // the key model's input, one row per frame
    seq.reserve (frames.size());
    float prevE = 0.0f;
    for (size_t f = 0; f < frames.size(); ++f)
    {
        seq.emplace_back();
        auto& row = seq.back();
        row.fill (0.0f);
        const float ePrev = prevE;
        prevE = energy[f];
        if (energy[f] < emax * 1e-4f || frames[f].empty()) continue;   // silent frame
        std::array<double, 12> fc {}, bc {};
        float pmax = 0;
        for (auto& p : frames[f]) pmax = std::max (pmax, p.mag);
        // Harmonic suppression: the 3rd / 5th / 6th / 7th harmonics of a note land on its fifth and major third, which
        // pulls the answer a fifth up (and minor towards major). A peak that sits on one of those harmonics of a lower
        // peak counts much less.
        auto& pk = frames[f];
        std::sort (pk.begin(), pk.end(), [] (const Peak& a, const Peak& b) { return a.freq < b.freq; });
        std::vector<float> hw (pk.size(), 1.0f);
        if (o.harmonicCut < 1.0f)
            for (size_t i = 0; i < pk.size(); ++i)
                for (int h : { 3, 5, 6, 7, 9, 10 })
                {
                    const float target = pk[i].freq / (float) h;
                    if (target < 30.0f) break;
                    bool found = false;
                    for (size_t j = 0; j < i && ! found; ++j)
                        if (std::abs (pk[j].freq / target - 1.0f) < 0.012f && pk[j].mag >= o.harmonicRatio * pk[i].mag) found = true;
                    if (found) { hw[i] = o.harmonicCut; break; }
                }
        // Bass roots: a low peak that is the 2nd..6th harmonic of a lower peak counts for that lower note (a bass
        // sound's upper harmonics would otherwise vote for its fifth and third).
        std::array<double, 12> rc {};
        for (size_t i = 0; i < pk.size() && pk[i].freq <= 400.0f; ++i)
        {
            if (pk[i].freq < o.minHz) continue;
            float f0 = pk[i].freq;
            for (size_t j = 0; j < i; ++j)
            {
                const float q = pk[i].freq / pk[j].freq;
                const float h = std::round (q);
                if (h >= 2.0f && h <= 6.0f && std::abs (q / h - 1.0f) < 0.012f && pk[j].mag >= 0.05f * pk[i].mag && pk[j].freq >= o.minHz) { f0 = pk[j].freq; break; }
            }
            const double semis = 12.0 * std::log2 (f0 / ref) + 9.0;
            const double w = std::sqrt (pk[i].mag / pmax) * std::pow (std::cos (pi * (semis - std::round (semis))), 2.0);
            rc[(size_t) (((int) std::round (semis) % 12 + 12) % 12)] += w;
        }
        for (size_t q = 0; q < pk.size(); ++q)
        {
            const auto& p = pk[q];
            const double m = (o.compress ? std::sqrt (p.mag / pmax) : p.mag / pmax) * hw[q];
            for (int h = 1; h <= o.harmonics; ++h)
            {
                const double f0 = p.freq / h;
                if (f0 < o.minHz) break;
                const double semis = 12.0 * std::log2 (f0 / ref) + 9.0;   // C = 0
                const double nearest = std::round (semis);
                const double d = semis - nearest;
                const double w = m * std::pow (0.6, h - 1) * std::pow (std::cos (pi * d), 2.0);
                const int pc = ((int) nearest % 12 + 12) % 12;
                fc[(size_t) pc] += w;
                if (f0 <= o.bassMaxHz && h == 1) bc[(size_t) pc] += w;
            }
        }
        // 1.2: note salience. Each peak taken as a fundamental scores its own level plus its harmonics (2..6) found in the
        // frame; a peak that is itself a harmonic of a stronger note mostly belongs to that note (its 3rd harmonic would
        // otherwise vote for the fifth). Closer to "which notes are playing" than raw peaks.
        std::array<double, 12> sc {};
        {
            const size_t n = pk.size();
            sal.assign (n, 0.0); salOut.assign (n, 0.0);
            for (size_t i = 0; i < n; ++i)
            {
                if (pk[i].freq < o.minHz || pk[i].freq > 2000.0f) continue;
                double tot = std::sqrt ((double) pk[i].mag / pmax);
                double g = 1.0;
                for (int k = 2; k <= 6; ++k)
                {
                    g *= 0.8;
                    const double target = (double) k * pk[i].freq;
                    double best = -1.0;
                    for (size_t j = 0; j < n; ++j)
                        if (std::abs ((double) pk[j].freq / target - 1.0) < 0.015) best = std::max (best, std::sqrt ((double) pk[j].mag / pmax));
                    if (best >= 0.0) tot += g * best;
                }
                sal[i] = tot;
            }
            for (size_t i = 0; i < n; ++i)
            {
                salOut[i] = sal[i];
                for (int k = 2; k <= 6; ++k)
                {
                    const double t = (double) pk[i].freq / k;
                    if (t < o.minHz) break;
                    bool found = false;
                    for (size_t j = 0; j < n && ! found; ++j)
                        if (std::abs ((double) pk[j].freq / t - 1.0) < 0.015 && sal[j] >= sal[i]) found = true;
                    if (found) { salOut[i] *= (k == 3 || k == 5 || k == 6) ? 0.25 : 0.5; break; }
                }
                const double semis = 12.0 * std::log2 (std::max (1.0, (double) pk[i].freq) / ref) + 9.0;
                const double nearest = std::round (semis);
                sc[(size_t) (((int) nearest % 12 + 12) % 12)] += salOut[i] * std::pow (std::cos (pi * (semis - nearest)), 2.0);
            }
        }
        // Each frame counts by its loudness (louder parts say more), but compressed so quiet sections still count.
        const double fw = std::pow (energy[f] / emax, 0.25);
        { double ms = 0; for (double v : sc) ms = std::max (ms, v); if (ms > 0) for (int i = 0; i < 12; ++i) salience[(size_t) i] += fw * sc[(size_t) i] / ms; }
        {
            double ms = 0, mr0 = 0;
            for (int i = 0; i < 12; ++i) { ms = std::max (ms, sc[(size_t) i]); mr0 = std::max (mr0, rc[(size_t) i]); }
            for (int i = 0; i < 12; ++i)
            {
                row[(size_t) i] = ms > 0 ? (float) (sc[(size_t) i] / ms) : 0.0f;
                row[(size_t) (12 + i)] = mr0 > 0 ? (float) (rc[(size_t) i] / mr0) : 0.0f;
            }
            row[24] = (float) fw;
            row[25] = (float) std::min (3.0, std::max (0.0, std::log (((double) energy[f] + 1e-12) / ((double) ePrev + 1e-12))));
            row[26] = 1.0f;
        }
        double mf = 0, mb = 0;
        double mr = 0;
        for (int i = 0; i < 12; ++i) { mf = std::max (mf, fc[(size_t) i]); mb = std::max (mb, bc[(size_t) i]); mr = std::max (mr, rc[(size_t) i]); }
        for (int i = 0; i < 12; ++i)
        {
            if (mr > 0) roots[(size_t) i] += fw * rc[(size_t) i] / mr;
            if (mf > 0) full[(size_t) i] += fw * fc[(size_t) i] / mf;
            if (mb > 0) bass[(size_t) i] += fw * bc[(size_t) i] / mb;
            if (mf > 0 && f * hopSecs < startSecs) start[(size_t) i] += fw * fc[(size_t) i] / mf;
            if (mf > 0 && (frames.size() - 1 - f) * hopSecs < startSecs) end[(size_t) i] += fw * fc[(size_t) i] / mf;
        }
        if (mf > 0)
        {
            // Which triad this frame sounds most like (major 0..11, minor 12..23).
            int bestChord = 0; double bestSim = -1;
            for (int c = 0; c < 24; ++c)
            {
                const int r0 = c % 12, third = c < 12 ? 4 : 3;
                const double in = fc[(size_t) r0] + fc[(size_t) ((r0 + third) % 12)] + fc[(size_t) ((r0 + 7) % 12)];
                double tot = 0; for (double v : fc) tot += v;
                const double sim = in / std::max (1e-9, tot) + 0.1 * fc[(size_t) r0] / mf;
                if (sim > bestSim) { bestSim = sim; bestChord = c; }
            }
            chords[(size_t) bestChord] += fw;
            // The lowest clear note.
            for (auto& p : pk)
                if (p.mag >= 0.15f * pmax && p.freq >= o.minHz)
                {
                    const int pc = ((int) std::round (12.0 * std::log2 (p.freq / ref) + 9.0) % 12 + 12) % 12;
                    lowest[(size_t) pc] += fw;
                    break;
                }
        }
    }
    std::array<float, 12> F {}, B {};
    for (int i = 0; i < 12; ++i) { F[(size_t) i] = (float) full[(size_t) i]; B[(size_t) i] = (float) bass[(size_t) i]; }
    std::array<float, 12> Rt {}, Sl {};
    for (int i = 0; i < 12; ++i) { Rt[(size_t) i] = (float) roots[(size_t) i]; Sl[(size_t) i] = (float) salience[(size_t) i]; }
    r = keyFromChroma (F, B, o, Rt, Sl, &seq);
    if (o.frameDump != nullptr) *o.frameDump = seq;
    r.tuningCents = (float) tuning;
    auto norm = [] (const std::array<double, 12>& a, std::array<float, 12>& out)
    {
        const double m = *std::max_element (a.begin(), a.end());
        for (int i = 0; i < 12; ++i) out[(size_t) i] = m > 0 ? (float) (a[(size_t) i] / m) : 0.0f;
    };
    norm (start, r.start); norm (end, r.end); norm (lowest, r.lowest); norm (roots, r.roots); norm (salience, r.salience);
    { const double m = *std::max_element (chords.begin(), chords.end()); for (int i = 0; i < 24; ++i) r.chords[(size_t) i] = m > 0 ? (float) (chords[(size_t) i] / m) : 0.0f; }
    return r;
}

// ── Tempo ────────────────────────────────────────────────────────────────────
namespace
{
// Onset strength: log-magnitude spectral flux, ~172 frames a second.
std::vector<float> onsetEnvelope (const std::vector<float>& x, double rate, double& envRate)
{
    const int order = 10, N = 1 << order;
    const int hop = std::max (1, (int) std::lround (rate / 172.0));
    envRate = rate / hop;
    juce::dsp::FFT fft (order);
    std::vector<float> win ((size_t) N), buf ((size_t) N * 2), prev ((size_t) N / 2 + 1, 0.0f);
    for (int i = 0; i < N; ++i) win[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * pi * i / N));
    const int n = (int) x.size();
    std::vector<float> env;
    const int kMax = std::min (N / 2, (int) (8000.0 * N / rate));
    for (int start = -N / 2; start + N / 2 < n; start += hop)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        for (int i = 0; i < N; ++i)
        {
            const int j = start + i;
            if (j >= 0 && j < n) buf[(size_t) i] = x[(size_t) j] * win[(size_t) i];
        }
        fft.performFrequencyOnlyForwardTransform (buf.data(), true);
        double flux = 0;
        for (int k = 1; k <= kMax; ++k)
        {
            const float l = std::log1p (1000.0f * buf[(size_t) k]);
            const float d = l - prev[(size_t) k];
            if (d > 0) flux += d;
            prev[(size_t) k] = l;
        }
        env.push_back (env.empty() ? 0.0f : (float) flux);   // the first frame has nothing before it
    }
    // Remove the slow trend (local mean over ~0.25 s), keep the rises.
    const int w = std::max (1, (int) (0.125 * envRate));
    std::vector<float> out (env.size());
    double run = 0; int cnt = 0;
    std::vector<double> cs (env.size() + 1, 0.0);
    for (size_t i = 0; i < env.size(); ++i) cs[i + 1] = cs[i] + env[i];
    for (size_t i = 0; i < env.size(); ++i)
    {
        const size_t a = i >= (size_t) w ? i - (size_t) w : 0, b = std::min (env.size(), i + (size_t) w + 1);
        const double mean = (cs[b] - cs[a]) / (double) (b - a);
        out[i] = (float) std::max (0.0, env[i] - mean);
    }
    (void) run; (void) cnt;
    return out;
}

double interp (const std::vector<double>& a, double i)
{
    if (i < 0 || i >= (double) a.size() - 1) return 0.0;
    const int k = (int) i; const double f = i - k;
    return a[(size_t) k] * (1 - f) + a[(size_t) k + 1] * f;
}
} // namespace

TempoResult detectTempo (const std::vector<float>& mono, double rate, const TempoOptions& o)
{
    TempoResult r;
    if (mono.size() < (size_t) (rate * 1.5)) return r;
    double envRate = 0;
    auto env = onsetEnvelope (mono, rate, envRate);
    const int n = (int) env.size();
    const double duration = (double) mono.size() / rate;

    // Autocorrelation up to 4 beats at the slowest tempo. A loop wraps around (circular), anything else doesn't.
    const int maxLag = std::min (n - 1, (int) std::ceil (4.0 * 60.0 / o.minBpm * envRate) + 2);
    if (maxLag < 8) return r;
    std::vector<double> acf ((size_t) maxLag + 1, 0.0);
    double e0 = 0; for (float v : env) e0 += (double) v * v;
    if (e0 <= 1e-12) return r;
    for (int L = 0; L <= maxLag; ++L)
    {
        double s = 0;
        if (o.loopLength) for (int i = 0; i < n; ++i) s += (double) env[(size_t) i] * env[(size_t) ((i + L) % n)];
        else { for (int i = 0; i + L < n; ++i) s += (double) env[(size_t) i] * env[(size_t) (i + L)]; s *= (double) n / (n - L); }
        acf[(size_t) L] = s / e0;
    }
    // Comb: a tempo whose beat AND bar repeat scores higher. Sub-beats (1/2, 1/4) add a little.
    auto comb = [&] (double bpm)
    {
        const double T = 60.0 / bpm * envRate;
        double s = 0;
        for (int k = 1; k <= 4; ++k) s += o.beatW[k - 1] * interp (acf, k * T);
        s += o.halfW * interp (acf, T * 0.5);
        return s;
    };
    auto prior = [&] (double bpm)
    {
        const double z = std::log2 (bpm / o.priorCentre) / o.priorOctaves;
        return std::exp (-0.5 * z * z);
    };
    double best = 0, bestScore = -1e9, sumScore = 0; int cnt = 0;
    for (double b = o.minBpm; b <= o.maxBpm + 1e-9; b += 0.05)
    {
        const double s = comb (b);
        sumScore += s; ++cnt;
        const double ps = s * prior (b);
        if (ps > bestScore) { bestScore = ps; best = b; }
    }
    if (best <= 0) return r;
    const double meanScore = sumScore / std::max (1, cnt);

    // Half / double time: the song tempo settles it when one of them is within 4 % of it.
    if (o.hostBpm > 0)
        for (double m : { 0.5, 2.0, 2.0 / 3.0, 1.5 })
        {
            const double c = best * m;
            if (std::abs (c / o.hostBpm - 1.0) < 0.04 && std::abs (best / o.hostBpm - 1.0) >= 0.04 && comb (c) > 0.6 * comb (best)) { best = c; break; }
        }

    // A loop: the tempo that fits a whole number of bars into its length, near what the audio says.
    if (o.loopLength)
    {
        double lb = 0, ls = -1e9; int lbars = 0;
        for (int bars : { 1, 2, 4, 8, 16, 32, 3, 6, 12 })
        {
            const double bpm = 240.0 * bars / duration;
            if (bpm < o.minBpm || bpm > o.maxBpm) continue;
            const double s = comb (bpm) * prior (bpm) * (bars == 3 || bars == 6 || bars == 12 ? 0.8 : 1.0);
            if (s > ls) { ls = s; lb = bpm; lbars = bars; }
        }
        if (lb > 0 && ls > 0.5 * bestScore) { best = lb; r.bars = lbars; }
    }
    // A tempo in the file name wins if the audio agrees with it (or with half / double of it).
    if (o.filenameBpm > 0)
    {
        const double f = o.filenameBpm;
        bool agrees = false;
        for (double m : { 1.0, 0.5, 2.0, 2.0 / 3.0, 1.5 })
            if (std::abs (best / (f * m) - 1.0) < 0.03) agrees = true;
        if (agrees || comb (f) > 0.5 * comb (best)) { best = f; r.fromFilename = true; r.bars = o.loopLength ? (int) std::lround (duration * f / 240.0) : 0; }
    }
    if (! r.fromFilename && r.bars == 0)
    {
        // Refine to 0.01 BPM, then snap to a whole number when it's close (nearly all music is).
        double lo = best - 0.1, bestFine = best, bs = -1e9;
        for (double b = lo; b <= best + 0.1; b += 0.01) { const double s = comb (b); if (s > bs) { bs = s; bestFine = b; } }
        best = bestFine;
        if (std::abs (best - std::round (best)) < 0.3) best = std::round (best);
    }
    else if (r.bars > 0 && ! r.fromFilename && std::abs (best - std::round (best)) < 0.05) best = std::round (best);

    r.bpm = best;
    const double peak = comb (best);
    r.confidence = (float) juce::jlimit (0.0, 1.0, (peak - meanScore) / std::max (1e-9, std::abs (peak)) * 1.2);
    return r;
}

// ── Hits ─────────────────────────────────────────────────────────────────────
HitResult detectHitPitch (const std::vector<float>& x, double rate, const HitOptions& o)
{
    HitResult r;
    const int n = (int) x.size();
    if (n < (int) (rate * 0.05)) return r;
    // Envelope peak = the hit; the body runs from just after the click until it has died away (-45 dB).
    int ip = 0; float pk = 0;
    for (int i = 0; i < n; ++i) if (std::abs (x[(size_t) i]) > pk) { pk = std::abs (x[(size_t) i]); ip = i; }
    if (pk <= 1e-6f) return r;
    const int smooth = std::max (1, (int) (rate * 0.005));
    int end = ip;
    {
        double acc = 0; int last = ip;
        for (int i = ip; i < n; ++i)
        {
            acc += std::abs (x[(size_t) i]);
            if (i - ip >= smooth) acc -= std::abs (x[(size_t) (i - smooth)]);
            if (acc / smooth > pk * 0.0056) last = i;   // -45 dB
        }
        end = last;
    }
    const int start = std::min (end, ip + (int) (rate * o.skipMs / 1000.0));
    const int len = std::min (end - start, (int) (rate * o.maxBodyMs / 1000.0));
    if (len < (int) (rate * 0.03)) return r;
    // One long, finely-resolved spectrum of the body (Tukey window, zero padded to ~0.3 Hz bins).
    int order = 12;
    while ((1 << order) < len * 4 || (rate / (1 << order)) > 0.35) ++order;
    order = std::min (order, 18);
    const int N = 1 << order;
    juce::dsp::FFT fft (order);
    std::vector<float> buf ((size_t) N * 2, 0.0f);
    const int taper = std::max (1, len / 10);
    for (int i = 0; i < len; ++i)
    {
        float w = 1.0f;
        if (i < taper) w = 0.5f - 0.5f * (float) std::cos (pi * i / taper);
        else if (i > len - taper) w = 0.5f - 0.5f * (float) std::cos (pi * (len - i) / taper);
        buf[(size_t) i] = x[(size_t) (start + i)] * w;
    }
    if (o.flatten > 0.0f)
    {
        // Even out the decay (divide by the 20 ms envelope, partly): the settled tail is the note people hear.
        const int ew = std::max (1, (int) (rate * 0.02));
        std::vector<float> env ((size_t) len);
        double acc = 0;
        for (int i = 0; i < len + ew; ++i)
        {
            if (i < len) acc += (double) buf[(size_t) i] * buf[(size_t) i];
            if (i - 2 * ew >= 0 && i - 2 * ew < len) acc -= (double) buf[(size_t) (i - 2 * ew)] * buf[(size_t) (i - 2 * ew)];
            if (i - ew >= 0 && i - ew < len) env[(size_t) (i - ew)] = (float) std::sqrt (std::max (0.0, acc) / (2 * ew));
        }
        float emax = 1e-9f; for (float v : env) emax = std::max (emax, v);
        for (int i = 0; i < len; ++i) buf[(size_t) i] *= std::pow (emax / std::max (env[(size_t) i], emax * 1e-3f), o.flatten);
    }
    fft.performFrequencyOnlyForwardTransform (buf.data(), true);
    const double bin = rate / N;
    auto magAt = [&] (double f)
    {
        const double k = f / bin;
        const int k0 = (int) k;
        if (k0 < 1 || k0 + 1 >= N / 2) return 0.0;
        const double a = std::max (buf[(size_t) k0], buf[(size_t) k0 + 1]);
        return std::max (a, (double) std::max (buf[(size_t) k0 - 1], buf[(size_t) k0 + 2]) * 0.5);
    };
    // Harmonic sum over a fine log grid (1/16 semitone); low harmonics count most.
    double best = -1, bestF = 0, sum = 0; int cnt = 0;
    const double maxF = std::min (o.maxHz, rate * 0.45 / 2);
    for (double m = 12.0 * std::log2 (o.minHz / 440.0) + 69.0; ; m += 1.0 / 16.0)
    {
        const double f = 440.0 * std::pow (2.0, (m - 69.0) / 12.0);
        if (f > maxF) break;
        double s = 0;
        for (int h = 1; h <= o.harmonics; ++h) { if (f * h > rate * 0.45) break; s += magAt (f * h) * std::pow (0.6, h - 1); }
        sum += s; ++cnt;
        if (s > best) { best = s; bestF = f; }
    }
    if (best <= 0) return r;
    // Refine on the actual spectral peak near the winner (parabolic, on magnitudes).
    {
        const int kc = (int) std::lround (bestF / bin);
        const int w = std::max (2, (int) std::lround (bestF * 0.03 / bin));
        int kb = kc;
        for (int k = std::max (1, kc - w); k <= std::min (N / 2 - 2, kc + w); ++k) if (buf[(size_t) k] > buf[(size_t) kb]) kb = k;
        const double a = buf[(size_t) kb - 1], b = buf[(size_t) kb], c = buf[(size_t) kb + 1];
        const double den = a - 2 * b + c;
        const double d = std::abs (den) > 1e-12 ? juce::jlimit (-0.5, 0.5, 0.5 * (a - c) / den) : 0.0;
        if (b > 0) bestF = (kb + d) * bin;
    }
    r.midi = 69.0 + 12.0 * std::log2 (bestF / 440.0);
    r.clarity = (float) juce::jlimit (0.0, 1.0, (best / std::max (1e-12, sum / std::max (1, cnt)) - 1.0) / 8.0);
    return r;
}

HitResult detectLoopHitPitch (const std::vector<float>& x, double rate);

// Share of the energy that is percussive: harmonic / percussive split by median filters on the spectrogram
// (sustained partials are smooth across time, hits are smooth across frequency).
static float percussiveShare (const std::vector<float>& x, double rate, float* aboveShare = nullptr, double aboveHz = 150.0)
{
    const int order = 10, N = 1 << order, hop = N / 4, bins = N / 2;
    const int frames = (int) x.size() / hop - 3;
    if (frames < 20) return 0.0f;
    const int F = std::min (frames, (int) (25.0 * rate / hop));   // at most 25 s
    juce::dsp::FFT fft (order);
    std::vector<float> win ((size_t) N), buf ((size_t) N * 2);
    for (int i = 0; i < N; ++i) win[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * pi * i / N));
    std::vector<float> S ((size_t) F * bins);
    for (int f = 0; f < F; ++f)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        for (int i = 0; i < N && f * hop + i < (int) x.size(); ++i) buf[(size_t) i] = x[(size_t) (f * hop + i)] * win[(size_t) i];
        fft.performFrequencyOnlyForwardTransform (buf.data(), true);
        std::copy (buf.begin(), buf.begin() + bins, S.begin() + (size_t) f * bins);
    }
    const int kh = 8, kp = 8;
    std::vector<float> tmp (17);
    double pE = 0, tE = 0, pA = 0, tA = 0;
    const int firstAbove = (int) std::ceil (aboveHz * N / rate);
    for (int f = 0; f < F; ++f)
        for (int b = 1; b < bins; ++b)
        {
            int n = 0;
            for (int d = -kh; d <= kh; ++d) { const int ff = std::clamp (f + d, 0, F - 1); tmp[(size_t) n++] = S[(size_t) ff * bins + b]; }
            std::nth_element (tmp.begin(), tmp.begin() + n / 2, tmp.begin() + n);
            const double H = tmp[(size_t) (n / 2)];
            n = 0;
            for (int d = -kp; d <= kp; ++d) { const int bb = std::clamp (b + d, 1, bins - 1); tmp[(size_t) n++] = S[(size_t) f * bins + bb]; }
            std::nth_element (tmp.begin(), tmp.begin() + n / 2, tmp.begin() + n);
            const double P = tmp[(size_t) (n / 2)];
            const double X = S[(size_t) f * bins + b];
            const double e = X * X;
            const double pe = H * H + P * P > 0 ? e * (P * P) / (H * H + P * P) : 0.0;
            tE += e; pE += pe;
            if (b >= firstAbove) { tA += e; pA += pe; }
        }
    if (aboveShare != nullptr) *aboveShare = tA > 0 ? (float) (pA / tA) : 0.0f;
    return tE > 0 ? (float) (pE / tE) : 0.0f;
}

MaterialInfo classifyMaterial (const std::vector<float>& x, double rate, const KeyResult& key, float drumShare)
{
    MaterialInfo m;
    m.seconds = x.size() / rate;
    if (x.empty()) return m;
    for (float v : key.chroma) if (v >= 0.6f) ++m.strongNotes;
    double envRate = 0;
    const auto env = onsetEnvelope (x, rate, envRate);
    double mx = 0; for (float v : env) mx = std::max (mx, (double) v);
    int onsets = 0;
    for (size_t i = 1; i + 1 < env.size(); ++i)
        if (env[i] > 0.3 * mx && env[i] >= env[i - 1] && env[i] > env[i + 1]) ++onsets;
    m.onsetsPerSecond = onsets / std::max (0.1, m.seconds);
    m.percussive = m.hitShare = percussiveShare (x, rate, &m.hitShareAbove);
    // Attacks: the loudness (10 ms steps) jumps by 2x within 30 ms to at least a quarter of the loudest point.
    int attacks = 0;
    {
        const int w = std::max (1, (int) (rate * 0.01));
        std::vector<double> e (x.size() / (size_t) w + 1, 0.0);
        for (size_t i = 0; i < x.size(); ++i) e[i / (size_t) w] += (double) x[i] * x[i];
        const double emx = *std::max_element (e.begin(), e.end());
        for (size_t i = 3; i < e.size(); ++i)
            if (e[i] > 0.25 * emx && e[i] > 4.0 * e[i - 3]) { ++attacks; i += 5; }
        if (e.size() > 0 && e[0] > 0.25 * emx) ++attacks;   // starts on the hit
    }
    if (m.seconds < 3.0 && attacks <= 1) m.kind = Material::oneShot;
    else if (m.percussive > drumShare) m.kind = Material::drumLoop;
    // Full drum loops: a kick's long low body reads as "sustained", which pulls the overall share under drumShare.
    // Above 150 Hz (hats, snares, claps, the kick's click) a drum loop is still mostly hits; melodic loops aren't.
    // (1.1.1: 400 + 319 melodic loops keep a key 93.7% -> 93.6%; Splice drum loops 93.4% -> 96.2%; Sam's own
    // drum loops and breaks 66% -> 87%.)
    else if (m.percussive > 0.4f && m.hitShareAbove > 0.65f && m.onsetsPerSecond >= 1.0) m.kind = Material::drumLoop;
    // The same pitch hit over and over (a clap / tom / kick pattern with a ringing body): nearly every hit agrees on
    // one note. (Tuned on 612 Splice loops: drum loops 93% found, melodic loops 93-94% keep a key.)
    else if (m.onsetsPerSecond >= 1.0)
    {
        const auto h = detectLoopHitPitch (x, rate);
        m.hitAgreement = h.clarity;
        if (h.valid() && h.clarity >= 0.95f) m.kind = Material::drumLoop;
    }
    else m.kind = Material::tonal;
    return m;
}

HitResult detectLoopHitPitch (const std::vector<float>& x, double rate)
{
    // Cut at each strong onset, pitch every hit, vote by loudness x clarity (kicks + toms usually win).
    double envRate = 0;
    const auto env = onsetEnvelope (x, rate, envRate);
    double mx = 0; for (float v : env) mx = std::max (mx, (double) v);
    std::vector<int> at;
    for (size_t i = 1; i + 1 < env.size(); ++i)
        if (env[i] > 0.3 * mx && env[i] >= env[i - 1] && env[i] > env[i + 1]) at.push_back ((int) std::lround (i * rate / envRate));
    std::array<double, 12> vote {}; std::array<double, 12> midiSum {}, wSum {};
    for (size_t k = 0; k < at.size() && k < 64; ++k)
    {
        const int a = std::max (0, at[k] - (int) (rate * 0.01));
        const int b = k + 1 < at.size() ? at[k + 1] - (int) (rate * 0.005) : (int) x.size();
        if (b - a < (int) (rate * 0.06)) continue;
        std::vector<float> seg (x.begin() + a, x.begin() + std::min ((int) x.size(), b));
        float pk = 0; for (float v : seg) pk = std::max (pk, std::abs (v));
        const auto h = detectHitPitch (seg, rate);
        if (! h.valid() || h.clarity < 0.15f) continue;
        const double wgt = pk * pk * h.clarity;
        vote[(size_t) h.pitchClass()] += wgt; midiSum[(size_t) h.pitchClass()] += wgt * h.midi; wSum[(size_t) h.pitchClass()] += wgt;
    }
    HitResult r;
    int bp = -1; double bv = 0, tv = 0;
    for (int i = 0; i < 12; ++i) { tv += vote[(size_t) i]; if (vote[(size_t) i] > bv) { bv = vote[(size_t) i]; bp = i; } }
    if (bp < 0) return r;
    r.midi = midiSum[(size_t) bp] / wSum[(size_t) bp];
    r.clarity = (float) (bv / tv);
    return r;
}

double bpmFromFilename (const std::string& name)
{
    static const std::regex withBpm (R"((\d{2,3}(?:\.\d+)?)\s*-?\s*bpm)", std::regex::icase);
    static const std::regex bare (R"((?:^|[_\-\s\(\[,])(\d{2,3})(?=$|[_\-\s\)\]\.,]))");
    std::smatch m;
    if (std::regex_search (name, m, withBpm))
    {
        const double v = std::stod (m[1].str());
        if (v >= 60 && v <= 200) return v;
    }
    auto it = std::sregex_iterator (name.begin(), name.end(), bare);
    for (; it != std::sregex_iterator(); ++it)
    {
        const double v = std::stod ((*it)[1].str());
        if (v >= 60 && v <= 200) return v;
    }
    return 0.0;
}

bool keyFromFilename (const std::string& name, int& root, bool& minor)
{
    // "_Fm", "_F#m", "_Bbmin", "_C_Major", "_Ebmaj", "_A" (a lone note between separators = major), and (1.2.2) a note with an
    // octave number ("C3", "Eb1", "A#-1": one-shots and multisamples), "Fsharp" / "Bflat". Only a lowercase b is a flat, so
    // "DBM_..." isn't D flat. A note that carries an accidental, octave or mode beats a bare letter ("F9 808 Tone A B3" = B; a lone
    // capital M doesn't count, so "03_BM_Bass_Loop_126_C" stays C); otherwise the last note wins.
    // (1.2.2, 274 labelled one-shots: names read right 162 -> 226 of 226, wrong 18 -> 0; 719 labelled loops unchanged.)
    // (1.2.3) A mode WORD may sit after a separator: "_C_Min", "_G#_MINOR", "C-MINOR", "C MIN" (1.2.2 read those as major).
    // A lone m / M still has to touch its note ("A_m" is not A minor).
    static const std::regex re (R"((?:^|[_\-\s\(\[,])([A-Ga-g])(#|b|[Ss][Hh][Aa][Rr][Pp]|[Ff][Ll][Aa][Tt])?(-?[0-8](?![0-9]))?(?:[_\-\s]*([Mm][Ii][Nn][Oo][Rr]|[Mm][Ii][Nn]|[Mm][Aa][Jj][Oo][Rr]|[Mm][Aa][Jj])|\s*(m|M))?(?=$|[_\-\s\)\]\.,]))");
    int lr = -1; bool lm = false, strongSeen = false;
    for (auto it = std::sregex_iterator (name.begin(), name.end(), re); it != std::sregex_iterator(); ++it)
    {
        const auto& mm = *it;
        const bool strong = mm[2].matched || mm[3].matched || mm[4].matched || (mm[5].matched && mm[5].str() != "M");   // "BM_" pack prefixes stay weak
        if (strongSeen && ! strong) continue;   // a bare letter never overrides a qualified note
        const char c = (char) std::toupper (mm[1].str()[0]);
        static const int base[] = { 9, 11, 0, 2, 4, 5, 7 };   // A..G
        int r = base[c - 'A'];
        auto acc = mm[2].str();
        for (auto& ch : acc) ch = (char) std::tolower (ch);
        if (acc == "#" || acc == "sharp") r = (r + 1) % 12;
        if (acc == "b" || acc == "flat") r = (r + 11) % 12;
        auto q = mm[4].matched ? mm[4].str() : mm[5].str();
        if (q != "M") for (auto& ch : q) ch = (char) std::tolower (ch);   // "M" alone = major; "MIN" / "Min" = minor
        lr = r; lm = (q == "m" || q == "min" || q == "minor");
        strongSeen = strongSeen || strong;
    }
    if (lr < 0) return false;
    root = lr; minor = lm;
    return true;
}
} // namespace af
