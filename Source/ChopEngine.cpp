#include "ChopEngine.h"
#include <cmath>

namespace ac
{
static constexpr int chunk = 256;

void ChopEngine::prepare (double sampleRate)
{
    sr = sampleRate > 0 ? sampleRate : 48000.0;
    for (auto& d : dl) d.assign ((size_t) (sr * 3.0) + 4, 0.0f);
    sendL.assign (chunk, 0.0f); sendR.assign (chunk, 0.0f);
    reverb.setSampleRate (sr);
    smooth = (float) (1.0 - std::exp (-1.0 / (0.02 * sr)));   // 20 ms control smoothing
    gaterSmooth = (float) (1.0 - std::exp (-1.0 / (0.0025 * sr)));   // gater edges: 2.5 ms, no clicks
    edge = (float) (1.0 - std::exp (-1.0 / (0.0006 * sr)));         // LIVE gate edges: two 0.6 ms stages (S-curve)
    size_t rs = 1; while (rs < (size_t) (sr * 8.0)) rs <<= 1;        // rolling input buffer, 8 s+
    ringL.assign (rs, 0.0f); ringR.assign (rs, 0.0f); ringMask = (juce::int64) rs - 1;
    captureAt.assign (1024, -1);
    reset();
}

void ChopEngine::reset()
{
    for (auto& v : voices) { v.active = false; v.data = nullptr; }
    for (auto& d : dl) std::fill (d.begin(), d.end(), 0.0f);
    dlPos = 0; dlTime = 0.0f; echoLp[0] = echoLp[1] = 0.0f;
    for (int c = 0; c < 2; ++c) { lp[c] = {}; hp[c] = {}; }
    lastLpHz = lastHpHz = -1.0f;
    reverb.reset();
    anchorValid = false; wasPlaying = false; sinceAnchor = 0;
    sMix = 1.0f; sSpace = 0.0f; sCut = 0.0f;
    totalSamples = 0; currentEvent = -1; voiceCounter = 0;
    std::fill (ringL.begin(), ringL.end(), 0.0f); std::fill (ringR.begin(), ringR.end(), 0.0f);
    liveClock = 0; lg = {}; rollCapture = -1; captureFor = nullptr; reverbBusy = false;
    std::fill (captureAt.begin(), captureAt.end(), (juce::int64) -1);
}

float ChopEngine::read (const juce::AudioBuffer<float>& b, int ch, double pos)
{
    const int len = b.getNumSamples();
    const float* d = b.getReadPointer (juce::jmin (ch, b.getNumChannels() - 1));
    const int i = (int) std::floor (pos);
    const float t = (float) (pos - i);
    auto at = [&] (int k) { return d[juce::jlimit (0, len - 1, k)]; };
    const float x0 = at (i - 1), x1 = at (i), x2 = at (i + 1), x3 = at (i + 2);
    const float c1 = 0.5f * (x2 - x0), c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3, c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
    return ((c3 * t + c2) * t + c1) * t + x1;
}

void ChopEngine::startVoice (const Snapshot& s, const EngineParams& p, int idx, int sub, int nsub, double bpm)
{
    const auto& e = s.pattern.events[(size_t) idx];
    if (nsub > 1) startVoiceFor (s, p, e, sub, nsub, rollTicks (e.roll), bpm);
    else          startVoiceFor (s, p, e, e.rep, e.run, e.len, bpm);
    currentEvent = idx;
}

void ChopEngine::audition (const Snapshot* snap, const EngineParams& p, int slice, double bpm)
{
    if (snap == nullptr || ! snap->hasAudio() || slice < 0 || slice >= (int) snap->slices.size()) return;
    Event e;
    e.slice = slice;
    const auto& sl = snap->slices[(size_t) slice];
    const double secs = sl.length() / juce::jmax (1.0, snap->source->rate);
    e.len = juce::jlimit (3, 8 * ticksPerBeat, (int) std::ceil (secs * juce::jlimit (20.0, 400.0, bpm) / 60.0 * ticksPerBeat) + 1);
    EngineParams q = p;
    q.gate = 100.0f; q.move = 0.0f; q.pitch = p.pitch;
    startVoiceFor (*snap, q, e, 0, 1, e.len, juce::jlimit (20.0, 400.0, bpm));
}

void ChopEngine::startVoiceFor (const Snapshot& s, const EngineParams& p, const Event& e, int rep, int run, int gateTicks, double bpm)
{
    const auto& sl = s.slices[(size_t) juce::jlimit (0, (int) s.slices.size() - 1, e.slice)];
    const bool useStretch = p.sync == syncStretch && s.stretched != nullptr && std::abs (s.stretchedBpm - bpm) < 0.05;
    AudioData* d = useStretch ? s.stretched.get() : s.source.get();
    const double f = useStretch ? (double) d->buf.getNumSamples() / (double) s.source->buf.getNumSamples() : 1.0;

    // Choke: a new chop cuts the one before with a 3 ms fade (no clicks, no mush).
    for (auto& v : voices)
        if (v.active)
        {
            const float step = (float) (1.0 / (0.003 * sr));
            if (! v.releasing || v.relStep < step) { v.releasing = true; v.relStep = step; }
        }

    Voice* v = nullptr;
    for (auto& x : voices) if (! x.active) { v = &x; break; }
    if (v == nullptr) { v = &voices[0]; for (auto& x : voices) if (x.age < v->age) v = &x; }

    v->active = true; v->releasing = false; v->rel = 1.0f; v->relStep = 0.0f;
    v->data = d; v->ring = false;
    v->a = sl.start * f; v->b = juce::jmax (v->a + 2.0, sl.end * f);
    v->dir = e.reverse ? -1 : 1;
    double rate = d->rate / sr;
    if (p.sync == syncVari) rate *= bpm / juce::jmax (1.0, s.loopBpm);
    rate *= std::pow (2.0, (e.semis + (double) p.pitch + p.transpose) / 12.0);
    v->rate = juce::jlimit (0.05, 16.0, rate);
    // OFFSET: start part-way into the slice (a gated vowel carries on). Wraps if the slice is shorter.
    double off = 0.0;
    if (e.offset > 0)
    {
        const double len = v->b - v->a;
        off = e.offset / (double) ticksPerBeat * 60.0 / bpm * sr * v->rate;
        off = std::fmod (off, juce::jmax (1.0, len * 0.85));
    }
    v->pos = e.reverse ? v->b - 1.0 - off : v->a + off;
    const double beats = gateTicks / (double) ticksPerBeat * juce::jlimit (0.05, 1.0, p.gate / 100.0);
    v->gateLeft = juce::jmax ((juce::int64) 1, (juce::int64) std::llround (beats * 60.0 / bpm * sr));
    v->fadeInLen = juce::jmax (1, (int) (0.0015 * sr)); v->fadeIn = 0;
    v->level = e.level / 100.0f * s.norm;

    // ── Stutter movement: pan + volume per repeat, or the gater ──
    float pan = 0.0f, gainDb = 0.0f;
    v->gater = false; v->gaterLow = 1.0f; v->gaterEnv = 1.0f; v->gaterPos = 0.0;
    const float amt = juce::jlimit (0.0f, 1.0f, p.move / 100.0f);
    if (amt > 0.0f)
    {
        const auto prof = moveProfile (s.pattern.style);
        int shape = juce::jlimit (0, numMoveShapes - 1, p.moveShape);
        if (shape == moveAuto) shape = prof.gater ? moveGater : (run >= 4 ? moveFadeIn : moveFadeOut);
        if (rep > 0)
            pan = (rep % 2 == 1 ? -1.0f : 1.0f) * (shape == movePingPong ? amt : prof.panWidth * amt);
        if (shape == moveFadeOut && rep > 0)
            gainDb = juce::jmax (-12.0f, -juce::jmax (prof.decayDb, 1.5f) * amt * (float) rep);   // long rolls never vanish
        if (shape == moveFadeIn && run > 1)
            gainDb = -prof.riseDb * amt * (float) (run - 1 - rep) / (float) (run - 1);
        if (shape == moveGater)
        {
            v->gater = true;
            v->gaterLow = 1.0f - 0.92f * amt;
            v->gaterPeriod = juce::jmax (8.0, 0.125 * 60.0 / bpm * sr);   // 1/32 note
        }
    }
    if (e.pan != 0) pan = e.pan / 100.0f;   // a hand-set pan always wins
    if (gainDb != 0.0f) v->level *= juce::Decibels::decibelsToGain (gainDb);
    if (pan == 0.0f) { v->gL = 1.0f; v->gR = 1.0f; }
    else
    {
        const float th = (juce::jlimit (-1.0f, 1.0f, pan) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        v->gL = juce::jmin (1.0f, juce::MathConstants<float>::sqrt2 * std::cos (th));
        v->gR = juce::jmin (1.0f, juce::MathConstants<float>::sqrt2 * std::sin (th));
    }
    v->age = ++voiceCounter;
}

void ChopEngine::renderSpan (const Snapshot* s, const EngineParams& p, float* L, float* R, int from, int to, double bpm)
{
    const float fadeOut = (float) (0.004 * sr);
    const float relGate = (float) (1.0 / (0.004 * sr));
    const bool loopOn = s != nullptr && s->hasAudio() && wasPlaying;
    const AudioData* loopData = nullptr;
    double loopLen = 0.0;
    if (loopOn)
    {
        const bool useStretch = p.sync == syncStretch && s->stretched != nullptr && std::abs (s->stretchedBpm - bpm) < 0.05;
        loopData = useStretch ? s->stretched.get() : s->source.get();
        loopLen = loopData->buf.getNumSamples();
    }
    const double bps = bpm / (60.0 * sr);
    const float mixT = juce::jlimit (0.0f, 1.0f, p.mix / 100.0f), spaceT = juce::jlimit (0.0f, 1.0f, p.space / 100.0f);
    const float toneT = juce::jlimit (-100.0f, 100.0f, p.tone);
    const float dlTarget = (float) juce::jlimit (1.0, (double) dl[0].size() - 4, 0.75 * 60.0 / bpm * sr);
    if (dlTime <= 0.0f) dlTime = dlTarget;
    const int dlN = (int) dl[0].size();
    const float nyq = (float) (0.45 * sr);

    for (int i = from; i < to; ++i)
    {
        float cl = 0.0f, cr = 0.0f;
        for (auto& v : voices)
        {
            if (! v.active || v.ring) continue;
            const double dist = (v.dir > 0 ? (v.b - 1.0 - v.pos) : (v.pos - v.a)) / v.rate;
            if (dist <= 0.0) { v.active = false; continue; }
            const float envIn = juce::jmin (1.0f, (float) (v.fadeIn + 1) / (float) v.fadeInLen);
            if (v.fadeIn < v.fadeInLen) ++v.fadeIn;
            const float envEnd = juce::jmin (1.0f, (float) dist / fadeOut);
            if (v.gateLeft > 0 && --v.gateLeft == 0 && (! v.releasing || v.relStep < relGate)) { v.releasing = true; v.relStep = relGate; }
            if (v.releasing) { v.rel -= v.relStep; if (v.rel <= 0.0f) { v.active = false; continue; } }
            float g = v.level * envIn * envEnd * v.rel;
            if (v.gater)
            {
                const float target = v.gaterPos < v.gaterPeriod * 0.5 ? 1.0f : v.gaterLow;
                v.gaterEnv += (target - v.gaterEnv) * gaterSmooth;
                if ((v.gaterPos += 1.0) >= v.gaterPeriod) v.gaterPos -= v.gaterPeriod;
                g *= v.gaterEnv;
            }
            const auto& b = v.data->buf;
            const float l = read (b, 0, v.pos);
            const float r = b.getNumChannels() > 1 ? read (b, 1, v.pos) : l;
            if (v.gL == 1.0f && v.gR == 1.0f) { cl += l * g; cr += r * g; }   // centred: exactly as 1.0 did
            else { cl += l * (g * v.gL); cr += r * (g * v.gR); }
            v.pos += v.rate * v.dir;
        }

        sMix += (mixT - sMix) * smooth;
        sSpace += (spaceT - sSpace) * smooth;
        sCut += (toneT - sCut) * smooth;

        float yl = cl * sMix, yr = cr * sMix;
        if (loopOn && sMix < 0.9999f)
        {
            const double ppq = anchorPpq + (double) (sinceAnchor + i) * bps;
            const double beats = (double) s->loopBeats;
            double u = std::fmod (ppq, beats) / beats;
            if (u < 0) u += 1.0;
            const double pos = u * loopLen;
            const float g = (1.0f - sMix) * s->norm;
            const float l = read (loopData->buf, 0, pos);
            const float r = loopData->buf.getNumChannels() > 1 ? read (loopData->buf, 1, pos) : l;
            yl += l * g; yr += r * g;
        }

        // TONE: low-pass (left) / high-pass (right), both always running so the sweep is smooth.
        const float lpHz = sCut < 0.0f ? juce::jmin (nyq, 20000.0f * std::pow (0.02f, -sCut / 100.0f)) : juce::jmin (nyq, 20000.0f);
        const float hpHz = sCut > 0.0f ? 20.0f * std::pow (100.0f, sCut / 100.0f) : 20.0f;
        if (std::abs (lpHz - lastLpHz) > lastLpHz * 0.0005f) { lpG = std::tan (juce::MathConstants<float>::pi * lpHz / (float) sr); lastLpHz = lpHz; }
        if (std::abs (hpHz - lastHpHz) > lastHpHz * 0.0005f) { hpG = std::tan (juce::MathConstants<float>::pi * hpHz / (float) sr); lastHpHz = hpHz; }
        auto svf = [] (Svf& st, float x, float gg, bool high)
        {
            const float k = 1.41421356f;
            const float a1 = 1.0f / (1.0f + gg * (gg + k)), a2 = gg * a1, a3 = gg * a2;
            const float v3 = x - st.ic2;
            const float v1 = a1 * st.ic1 + a2 * v3;
            const float v2 = st.ic2 + a2 * st.ic1 + a3 * v3;
            st.ic1 = 2.0f * v1 - st.ic1; st.ic2 = 2.0f * v2 - st.ic2;
            return high ? x - k * v1 - v2 : v2;
        };
        yl = svf (hp[0], svf (lp[0], yl, lpG, false), hpG, true);
        yr = svf (hp[1], svf (lp[1], yr, lpG, false), hpG, true);

        // SPACE: dotted-1/8 echo (ported from the VocalChop delay) feeding a reverb.
        dlTime += (dlTarget - dlTime) * smooth;
        const float sl = yl * sSpace, srr = yr * sSpace;
        double rp = dlPos - (double) dlTime;
        if (rp < 0) rp += dlN;
        const int r0 = (int) rp; const float fr = (float) (rp - r0);
        const int r1 = (r0 + 1) % dlN;
        const float el = dl[0][(size_t) r0] + (dl[0][(size_t) r1] - dl[0][(size_t) r0]) * fr;
        const float er = dl[1][(size_t) r0] + (dl[1][(size_t) r1] - dl[1][(size_t) r0]) * fr;
        echoLp[0] += (el - echoLp[0]) * 0.35f; echoLp[1] += (er - echoLp[1]) * 0.35f;
        dl[0][(size_t) dlPos] = sl + echoLp[1] * 0.38f;   // ping-pong feedback
        dl[1][(size_t) dlPos] = srr + echoLp[0] * 0.38f;
        dlPos = (dlPos + 1) % dlN;
        sendL[(size_t) i] = sl * 0.8f + el * 0.35f;
        sendR[(size_t) i] = srr * 0.8f + er * 0.35f;
        L[i] = yl + el * 0.45f;
        R[i] = yr + er * 0.45f;
    }
}

void ChopEngine::process (const Snapshot* snap, const EngineParams& p, float* L, float* R, int n, double ppq, double bpm, bool playing)
{
    bpm = juce::jlimit (20.0, 400.0, bpm);
    int done = 0;
    while (done < n)
    {
        const int m = juce::jmin (chunk, n - done);
        float* l = L + done; float* r = R + done;
        const double bps = bpm / (60.0 * sr);
        const double chunkPpq = ppq + done * bps;
        const bool active = playing && snap != nullptr && snap->hasAudio() && ! snap->pattern.events.empty();

        if (! active)
        {
            if (wasPlaying)
                for (auto& v : voices)
                    if (v.active) { v.releasing = true; v.relStep = juce::jmax (v.relStep, (float) (1.0 / (0.005 * sr))); }
            wasPlaying = false; anchorValid = false;
            renderSpan (snap, p, l, r, 0, m, bpm);
        }
        else
        {
            const double predicted = anchorPpq + (double) sinceAnchor * bps;
            if (! anchorValid || ! wasPlaying || std::abs (bpm - anchorBpm) > 1.0e-9 || std::abs (chunkPpq - predicted) > 1.5 * bps)
            {
                anchorValid = true; anchorPpq = chunkPpq; anchorBpm = bpm; sinceAnchor = 0;
            }
            wasPlaying = true;

            // Which events start in this chunk? Sample k fires when ppq(k) first reaches the event.
            const auto& ev = snap->pattern.events;
            const double loopBeats = snap->pattern.bars * 4.0;
            const double lo = anchorPpq + (double) sinceAnchor * bps, hi = anchorPpq + (double) (sinceAnchor + m) * bps;
            struct Trig { int at, event, sub, nsub; };
            std::array<Trig, 96> trig;
            int nt = 0;
            for (double c = std::floor ((lo - bps) / loopBeats); c <= std::floor (hi / loopBeats) && nt < (int) trig.size(); c += 1.0)
                for (int k = 0; k < (int) ev.size() && nt < (int) trig.size(); ++k)
                {
                    const auto& x = ev[(size_t) k];
                    const int rt = rollTicks (x.roll);
                    const int nsub = rt > 0 ? juce::jmax (1, x.len / rt) : 1;   // per-chop REPEAT
                    for (int sub = 0; sub < nsub && nt < (int) trig.size(); ++sub)
                    {
                        const double e = c * loopBeats + tickToBeats (x.tick + sub * rt, p.swing);
                        const auto at = (juce::int64) std::ceil ((e - anchorPpq) / bps - 1.0e-6);
                        if (at >= sinceAnchor && at < sinceAnchor + m)
                        {
                            trig[(size_t) nt++] = { (int) (at - sinceAnchor), k, sub, nsub };
                            if (log != nullptr && sub == 0) log->push_back ({ totalSamples + (at - sinceAnchor), k, e });
                        }
                    }
                }
            std::sort (trig.begin(), trig.begin() + nt, [] (const Trig& x, const Trig& y)
                       { return x.at != y.at ? x.at < y.at : (x.event != y.event ? x.event < y.event : x.sub < y.sub); });
            int cur = 0;
            for (int t = 0; t < nt; ++t)
            {
                renderSpan (snap, p, l, r, cur, trig[(size_t) t].at, bpm);
                cur = trig[(size_t) t].at;
                startVoice (*snap, p, trig[(size_t) t].event, trig[(size_t) t].sub, trig[(size_t) t].nsub, bpm);
            }
            renderSpan (snap, p, l, r, cur, m, bpm);
            sinceAnchor += m;
        }

        juce::Reverb::Parameters rp;
        rp.roomSize = 0.8f; rp.damping = 0.45f; rp.wetLevel = 1.0f; rp.dryLevel = 0.0f; rp.width = 1.0f;
        reverb.setParameters (rp);
        reverb.processStereo (sendL.data(), sendR.data(), m);
        for (int i = 0; i < m; ++i)
        {
            float a = l[i] + sendL[(size_t) i] * 0.9f, b = r[i] + sendR[(size_t) i] * 0.9f;
            // Gentle safety limiter above -1 dBFS.
            auto soft = [] (float x)
            {
                const float t = 0.89f, ax = std::abs (x);
                return ax <= t ? x : std::copysign (t + (1.0f - t) * std::tanh ((ax - t) / (1.0f - t)), x);
            };
            l[i] = soft (a); r[i] = soft (b);
        }
        totalSamples += m;
        done += m;
    }
}

// ── LIVE mode ─────────────────────────────────────────────────────────────────
ChopEngine::Move ChopEngine::moveFor (int style, const EngineParams& p, int rep, int run, double bpm, double sr)
{
    Move m;
    const float amt = juce::jlimit (0.0f, 1.0f, p.move / 100.0f);
    if (amt <= 0.0f) return m;
    const auto prof = moveProfile (style);
    int shape = juce::jlimit (0, numMoveShapes - 1, p.moveShape);
    if (shape == moveAuto) shape = prof.gater ? moveGater : (run >= 4 ? moveFadeIn : moveFadeOut);
    if (rep > 0) m.pan = (rep % 2 == 1 ? -1.0f : 1.0f) * (shape == movePingPong ? amt : prof.panWidth * amt);
    if (shape == moveFadeOut && rep > 0) m.gainDb = juce::jmax (-12.0f, -juce::jmax (prof.decayDb, 1.5f) * amt * (float) rep);
    if (shape == moveFadeIn && run > 1) m.gainDb = -prof.riseDb * amt * (float) (run - 1 - rep) / (float) (run - 1);
    if (shape == moveGater) { m.gater = true; m.gaterLow = 1.0f - 0.92f * amt; m.gaterPeriod = juce::jmax (8.0, 0.125 * 60.0 / bpm * sr); }
    return m;
}

float ChopEngine::readRing (const std::vector<float>& r, double pos) const
{
    const auto i = (juce::int64) std::floor (pos);
    const float t = (float) (pos - (double) i);
    auto at = [&] (juce::int64 k) { return r[(size_t) (k & ringMask)]; };
    const float x0 = at (i - 1), x1 = at (i), x2 = at (i + 1), x3 = at (i + 2);
    const float c1 = 0.5f * (x2 - x0), c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3, c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
    return ((c3 * t + c2) * t + c1) * t + x1;
}

void ChopEngine::startLive (const Pattern& pat, int style, const EngineParams& p, int idx, int sub, int nsub, int offset, double bpm)
{
    const auto& e = pat.events[(size_t) idx];
    const int rep = nsub > 1 ? sub : e.rep, run = nsub > 1 ? nsub : e.run;
    const int gateTicks = nsub > 1 ? rollTicks (e.roll) : e.len;
    const double spt = 60.0 / bpm * sr / ticksPerBeat;   // samples per tick
    const auto gateSamples = juce::jmax ((juce::int64) 1, (juce::int64) std::llround (gateTicks * spt * juce::jlimit (0.05, 1.0, p.gate / 100.0)));
    const auto now = liveClock + offset;
    const auto mv = moveFor (style, p, rep, run, bpm, sr);
    float pan = e.pan != 0 ? e.pan / 100.0f : mv.pan;
    const float gain = e.level / 100.0f * (mv.gainDb != 0.0f ? juce::Decibels::decibelsToGain (mv.gainDb) : 1.0f);
    float gL = 1.0f, gR = 1.0f;
    if (pan != 0.0f)
    {
        const float th = (juce::jlimit (-1.0f, 1.0f, pan) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        gL = juce::jmin (1.0f, juce::MathConstants<float>::sqrt2 * std::cos (th));
        gR = juce::jmin (1.0f, juce::MathConstants<float>::sqrt2 * std::sin (th));
    }
    currentEvent = idx;
    const bool firstHit = nsub > 1 ? sub == 0 : e.rep == 0;
    const bool live = firstHit && e.semis == 0 && ! e.reverse && e.offset == 0;
    if (idx < (int) captureAt.size() && firstHit) captureAt[(size_t) idx] = now;
    if (nsub > 1 && sub == 0) rollCapture = now;

    // Any repeat still sounding is cut (3 ms) by the next step.
    for (auto& v : voices)
        if (v.active)
        {
            const float step = (float) (1.0 / (0.003 * sr));
            if (! v.releasing || v.relStep < step) { v.releasing = true; v.relStep = step; }
        }

    if (live)   // the input itself, through the gate
    {
        lg.tL = gain * gL; lg.tR = gain * gR;
        lg.gateLeft = gateSamples;
        lg.gater = mv.gater; lg.gaterLow = mv.gaterLow; lg.gaterPeriod = mv.gaterPeriod; lg.gaterPos = 0.0;
        if (! mv.gater) lg.gaterEnv = 1.0f;
        return;
    }
    // A repeat: a piece of what was just heard.
    lg.tL = lg.tR = 0.0f; lg.gateLeft = 0;
    juce::int64 S = -1, L = 0;
    if (nsub > 1)
    {
        S = rollCapture; L = (juce::int64) std::llround (rollTicks (e.roll) * spt);
    }
    else if (e.rep > 0)
    {
        const int first = idx - e.rep;
        const int spacing = first + 1 < (int) pat.events.size() ? pat.events[(size_t) first + 1].tick - pat.events[(size_t) first].tick : e.len;
        L = (juce::int64) std::llround (juce::jmax (3, juce::jmin (pat.events[(size_t) first].len, spacing)) * spt);
        S = first >= 0 && first < (int) captureAt.size() ? captureAt[(size_t) first] : -1;
    }
    else L = (juce::int64) std::llround (juce::jmax (3, e.len) * spt);
    L = juce::jlimit ((juce::int64) 16, (juce::int64) (ringMask / 2), L);
    if (S < 0 || S + L > now || now - S > ringMask / 2) S = now - L;   // not captured (yet): the most recent piece
    if (S < 0) return;                                                // nothing heard yet

    Voice* v = nullptr;
    for (auto& x : voices) if (! x.active) { v = &x; break; }
    if (v == nullptr) { v = &voices[0]; for (auto& x : voices) if (x.age < v->age) v = &x; }
    v->active = true; v->releasing = false; v->rel = 1.0f; v->relStep = 0.0f;
    v->ring = true; v->data = nullptr;
    v->a = (double) S; v->b = (double) (S + L);
    v->dir = e.reverse ? -1 : 1;
    v->pos = e.reverse ? v->b - 1.0 : v->a;
    v->rate = juce::jlimit (0.05, 4.0, std::pow (2.0, (e.semis + (double) p.pitch) / 12.0));
    v->gateLeft = gateSamples;
    v->fadeInLen = juce::jmax (1, (int) (0.002 * sr)); v->fadeIn = 0;
    v->level = gain;
    v->gL = gL; v->gR = gR;
    v->gater = mv.gater; v->gaterLow = mv.gaterLow; v->gaterPeriod = mv.gaterPeriod; v->gaterEnv = 1.0f; v->gaterPos = 0.0;
    v->age = ++voiceCounter;
}

void ChopEngine::renderSpanLive (const EngineParams& p, const float* inL, const float* inR, float* L, float* R, int from, int to)
{
    const float fadeOut = (float) (0.004 * sr);
    const float relGate = (float) (1.0 / (0.004 * sr));
    const float mixT = juce::jlimit (0.0f, 1.0f, p.mix / 100.0f), spaceT = juce::jlimit (0.0f, 1.0f, p.space / 100.0f);
    const float toneT = juce::jlimit (-100.0f, 100.0f, p.tone);
    const float dlTarget = (float) juce::jlimit (1.0, (double) dl[0].size() - 4, 0.75 * 60.0 / juce::jmax (20.0, (double) anchorBpm) * sr);
    if (dlTime <= 0.0f) dlTime = dlTarget;
    const int dlN = (int) dl[0].size();
    const float nyq = (float) (0.45 * sr);
    auto approach = [] (float& x, float t, float c) { x += (t - x) * c; if (std::abs (t - x) < 1.0e-6f) x = t; };

    for (int i = from; i < to; ++i)
    {
        const float xl = inL[i], xr = inR[i];
        const auto now = liveClock + i;
        ringL[(size_t) (now & ringMask)] = xl;
        ringR[(size_t) (now & ringMask)] = xr;

        // The gate on the input (two smoothing stages = soft S-curve edges, no clicks).
        if (lg.gateLeft > 0 && --lg.gateLeft == 0) { lg.tL = 0.0f; lg.tR = 0.0f; }
        approach (lg.mL, lg.tL, edge); approach (lg.mR, lg.tR, edge);
        approach (lg.gL, lg.mL, edge); approach (lg.gR, lg.mR, edge);
        float cl = 0.0f, cr = 0.0f;
        if (lg.gL != 0.0f || lg.gR != 0.0f)
        {
            float gl = lg.gL, gr = lg.gR;
            if (lg.gater)
            {
                const float target = lg.gaterPos < lg.gaterPeriod * 0.5 ? 1.0f : lg.gaterLow;
                lg.gaterEnv += (target - lg.gaterEnv) * gaterSmooth;
                if ((lg.gaterPos += 1.0) >= lg.gaterPeriod) lg.gaterPos -= lg.gaterPeriod;
                gl *= lg.gaterEnv; gr *= lg.gaterEnv;
            }
            cl = gl == 1.0f ? xl : xl * gl;   // fully open = the input, bit for bit
            cr = gr == 1.0f ? xr : xr * gr;
        }
        // Repeats from the rolling buffer.
        for (auto& v : voices)
        {
            if (! v.active || ! v.ring) continue;
            const double dist = (v.dir > 0 ? (v.b - 1.0 - v.pos) : (v.pos - v.a)) / v.rate;
            if (dist <= 0.0) { v.active = false; continue; }
            // S-curve edges (zero slope at both ends): no clicks on any input.
            auto ss = [] (float x) { x = juce::jlimit (0.0f, 1.0f, x); return x * x * (3.0f - 2.0f * x); };
            const float envIn = ss ((float) (v.fadeIn + 1) / (float) v.fadeInLen);
            if (v.fadeIn < v.fadeInLen) ++v.fadeIn;
            const float envEnd = ss ((float) dist / fadeOut);
            if (v.gateLeft > 0 && --v.gateLeft == 0 && (! v.releasing || v.relStep < relGate)) { v.releasing = true; v.relStep = relGate; }
            if (v.releasing) { v.rel -= v.relStep; if (v.rel <= 0.0f) { v.active = false; continue; } }
            float g = v.level * envIn * envEnd * ss (v.rel);
            if (v.gater)
            {
                const float target = v.gaterPos < v.gaterPeriod * 0.5 ? 1.0f : v.gaterLow;
                v.gaterEnv += (target - v.gaterEnv) * gaterSmooth;
                if ((v.gaterPos += 1.0) >= v.gaterPeriod) v.gaterPos -= v.gaterPeriod;
                g *= v.gaterEnv;
            }
            cl += readRing (ringL, v.pos) * g * v.gL;
            cr += readRing (ringR, v.pos) * g * v.gR;
            v.pos += v.rate * v.dir;
        }

        approach (sMix, mixT, smooth);
        approach (sSpace, spaceT, smooth);
        approach (sCut, toneT, smooth);
        float yl = sMix == 1.0f ? cl : cl * sMix + xl * (1.0f - sMix);
        float yr = sMix == 1.0f ? cr : cr * sMix + xr * (1.0f - sMix);

        if (sCut != 0.0f)   // TONE (off = untouched)
        {
            const float lpHz = sCut < 0.0f ? juce::jmin (nyq, 20000.0f * std::pow (0.02f, -sCut / 100.0f)) : juce::jmin (nyq, 20000.0f);
            const float hpHz = sCut > 0.0f ? 20.0f * std::pow (100.0f, sCut / 100.0f) : 20.0f;
            if (std::abs (lpHz - lastLpHz) > lastLpHz * 0.0005f) { lpG = std::tan (juce::MathConstants<float>::pi * lpHz / (float) sr); lastLpHz = lpHz; }
            if (std::abs (hpHz - lastHpHz) > lastHpHz * 0.0005f) { hpG = std::tan (juce::MathConstants<float>::pi * hpHz / (float) sr); lastHpHz = hpHz; }
            auto svf = [] (Svf& st, float x, float gg, bool high)
            {
                const float k = 1.41421356f;
                const float a1 = 1.0f / (1.0f + gg * (gg + k)), a2 = gg * a1, a3 = gg * a2;
                const float v3 = x - st.ic2;
                const float v1 = a1 * st.ic1 + a2 * v3;
                const float v2 = st.ic2 + a2 * st.ic1 + a3 * v3;
                st.ic1 = 2.0f * v1 - st.ic1; st.ic2 = 2.0f * v2 - st.ic2;
                return high ? x - k * v1 - v2 : v2;
            };
            yl = svf (hp[0], svf (lp[0], yl, lpG, false), hpG, true);
            yr = svf (hp[1], svf (lp[1], yr, lpG, false), hpG, true);
        }

        dlTime += (dlTarget - dlTime) * smooth;
        const float sl = yl * sSpace, srr = yr * sSpace;
        double rp = dlPos - (double) dlTime;
        if (rp < 0) rp += dlN;
        const int r0 = (int) rp; const float fr = (float) (rp - r0);
        const int r1 = (r0 + 1) % dlN;
        const float el = dl[0][(size_t) r0] + (dl[0][(size_t) r1] - dl[0][(size_t) r0]) * fr;
        const float er = dl[1][(size_t) r0] + (dl[1][(size_t) r1] - dl[1][(size_t) r0]) * fr;
        echoLp[0] += (el - echoLp[0]) * 0.35f; echoLp[1] += (er - echoLp[1]) * 0.35f;
        dl[0][(size_t) dlPos] = sl + echoLp[1] * 0.38f;
        dl[1][(size_t) dlPos] = srr + echoLp[0] * 0.38f;
        dlPos = (dlPos + 1) % dlN;
        sendL[(size_t) i] = sl * 0.8f + el * 0.35f;
        sendR[(size_t) i] = srr * 0.8f + er * 0.35f;
        L[i] = el == 0.0f ? yl : yl + el * 0.45f;
        R[i] = er == 0.0f ? yr : yr + er * 0.45f;
    }
}

void ChopEngine::processLive (const Pattern& pat, int style, const EngineParams& p, const float* inL, const float* inR,
                              float* L, float* R, int n, double ppq, double bpm, bool playing)
{
    bpm = juce::jlimit (20.0, 400.0, bpm);
    const float spaceT = juce::jlimit (0.0f, 1.0f, p.space / 100.0f);
    if (captureFor != (const void*) &pat || (int) captureAt.size() < 1)
    {
        std::fill (captureAt.begin(), captureAt.end(), (juce::int64) -1);
        captureFor = &pat;
    }
    int done = 0;
    while (done < n)
    {
        const int m = juce::jmin (chunk, n - done);
        const float* il = inL + done; const float* ir = inR + done;
        float* l = L + done; float* r = R + done;
        const double bps = bpm / (60.0 * sr);
        const double chunkPpq = ppq + done * bps;
        const bool active = playing && ! pat.events.empty();
        anchorBpm = bpm;
        if (! active)
        {
            if (wasPlaying)
            {
                for (auto& v : voices) if (v.active) { v.releasing = true; v.relStep = juce::jmax (v.relStep, (float) (1.0 / (0.005 * sr))); }
                lg.tL = lg.tR = 0.0f; lg.gateLeft = 0;
            }
            wasPlaying = false; anchorValid = false;
            renderSpanLive (p, il, ir, l, r, 0, m);
        }
        else
        {
            const double predicted = anchorPpq + (double) sinceAnchor * bps;
            if (! anchorValid || ! wasPlaying || std::abs (chunkPpq - predicted) > 1.5 * bps)
            {
                anchorValid = true; anchorPpq = chunkPpq; sinceAnchor = 0;
            }
            wasPlaying = true;
            const auto& ev = pat.events;
            const double loopBeats = pat.bars * 4.0;
            const double lo = anchorPpq + (double) sinceAnchor * bps, hi = anchorPpq + (double) (sinceAnchor + m) * bps;
            struct Trig { int at, event, sub, nsub; };
            std::array<Trig, 96> trig;
            int nt = 0;
            for (double c = std::floor ((lo - bps) / loopBeats); c <= std::floor (hi / loopBeats) && nt < (int) trig.size(); c += 1.0)
                for (int k = 0; k < (int) ev.size() && nt < (int) trig.size(); ++k)
                {
                    const auto& x = ev[(size_t) k];
                    const int rt = rollTicks (x.roll);
                    const int nsub = rt > 0 ? juce::jmax (1, x.len / rt) : 1;
                    for (int sub = 0; sub < nsub && nt < (int) trig.size(); ++sub)
                    {
                        const double e = c * loopBeats + tickToBeats (x.tick + sub * rt, p.swing);
                        const auto at = (juce::int64) std::ceil ((e - anchorPpq) / bps - 1.0e-6);
                        if (at >= sinceAnchor && at < sinceAnchor + m)
                        {
                            trig[(size_t) nt++] = { (int) (at - sinceAnchor), k, sub, nsub };
                            if (log != nullptr && sub == 0) log->push_back ({ totalSamples + (at - sinceAnchor), k, e });
                        }
                    }
                }
            std::sort (trig.begin(), trig.begin() + nt, [] (const Trig& x, const Trig& y)
                       { return x.at != y.at ? x.at < y.at : (x.event != y.event ? x.event < y.event : x.sub < y.sub); });
            int cur = 0;
            for (int t = 0; t < nt; ++t)
            {
                renderSpanLive (p, il, ir, l, r, cur, trig[(size_t) t].at);
                cur = trig[(size_t) t].at;
                startLive (pat, style, p, trig[(size_t) t].event, trig[(size_t) t].sub, trig[(size_t) t].nsub, cur, bpm);
            }
            renderSpanLive (p, il, ir, l, r, cur, m);
            sinceAnchor += m;
        }

        if (sSpace > 0.0f || spaceT > 0.0f || reverbBusy)
        {
            juce::Reverb::Parameters rp;
            rp.roomSize = 0.8f; rp.damping = 0.45f; rp.wetLevel = 1.0f; rp.dryLevel = 0.0f; rp.width = 1.0f;
            reverb.setParameters (rp);
            reverb.processStereo (sendL.data(), sendR.data(), m);
            float mx = 0.0f;
            for (int i = 0; i < m; ++i) { l[i] += sendL[(size_t) i] * 0.9f; r[i] += sendR[(size_t) i] * 0.9f; mx = juce::jmax (mx, std::abs (sendL[(size_t) i]), std::abs (sendR[(size_t) i])); }
            reverbBusy = mx > 1.0e-7f || sSpace > 0.0f;
            if (! reverbBusy) reverb.reset();
        }
        for (int i = 0; i < m; ++i)
        {
            auto soft = [] (float x)
            {
                const float t = 0.89f, ax = std::abs (x);
                return ax <= t ? x : std::copysign (t + (1.0f - t) * std::tanh ((ax - t) / (1.0f - t)), x);
            };
            l[i] = soft (l[i]); r[i] = soft (r[i]);
        }
        liveClock += m;
        totalSamples += m;
        done += m;
    }
}
} // namespace ac
