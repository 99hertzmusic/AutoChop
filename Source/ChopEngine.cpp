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
    gateUp = (float) (1.0 / (0.002 * sr)); gateDown = (float) (1.0 / (0.012 * sr));
    reset();
}

void ChopEngine::reset()
{
    for (auto& v : voices) { v.active = false; v.data = nullptr; }
    for (auto& d : dl) std::fill (d.begin(), d.end(), 0.0f);
    dlPos = 0; dlTime = 0.0f; echoLp[0] = echoLp[1] = 0.0f;
    for (int c = 0; c < 2; ++c) { lp[c] = {}; hp[c] = {}; hlp[c] = {}; hhp[c] = {}; }
    handTail = 0;
    lastLpHz = lastHpHz = -1.0f;
    reverb.reset();
    anchorValid = false; wasPlaying = false; sinceAnchor = 0;
    sMix = 1.0f; sSpace = 0.0f; sCut = 0.0f; gateG = 1.0f;
    totalSamples = 0; currentEvent = -1; voiceCounter = 0;
    lastSnap = nullptr; lastHash = 0;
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

void ChopEngine::startVoice (const Snapshot& s, const EngineParams& p, int idx, int sub, int nsub, double bpm, const Pattern* pat, const Vary* vary)
{
    const Pattern& pt = pat != nullptr ? *pat : s.pattern;
    Event e = pt.events[(size_t) idx];
    if (vary != nullptr)   // RANDOM: this bar's small change
    {
        if (vary->slice >= 0 && vary->slice < (int) s.slices.size()) e.slice = vary->slice;
        e.semis = juce::jlimit (-24, 24, e.semis + vary->semis);
        if (vary->pan != 0) e.pan = juce::jlimit (-100, 100, e.pan + vary->pan);
        if (vary->rollSubs > 1 && e.roll == rollOff) e.roll = roll32;
    }
    if (nsub > 1) startVoiceFor (s, p, e, sub, nsub, rollTicks (e.roll), bpm);
    else
    {
        // FADE lets a chop ring on through empty steps, up to the next chop.
        const auto& ev = pt.events;
        const int next = idx + 1 < (int) ev.size() ? ev[(size_t) idx + 1].tick : pt.lengthTicks() + (ev.empty() ? 0 : ev[0].tick);
        startVoiceFor (s, p, e, e.rep, e.run, e.len, bpm, next - e.tick);
    }
    if (pat == nullptr) currentEvent = idx;
}

bool ChopEngine::inFill (const EngineParams& p, double beat) const
{
    if (! p.fills) return false;
    const double bar = std::floor (beat / 4.0 + 1.0e-9);
    if (std::fmod (bar + 1.0, (double) juce::jmax (1, p.fillEvery)) != 0.0 || bar < 0.0) return false;
    return beat - bar * 4.0 >= (p.fillHalf ? 2.0 : 0.0) - 1.0e-9;
}

int ChopEngine::fillIndex (const Snapshot& s, const EngineParams& p, juce::int64 bar) const
{
    int type = p.fillType;
    if (type <= fillAuto || type >= numFillTypes)   // AUTO: a different fill each time, the same for the same bar
        type = 1 + (int) (((juce::uint64) bar * 2654435761ull ^ (juce::uint64) s.pattern.seed) % (juce::uint64) numFillKinds);
    const int idx = (type - 1) * 2 + (p.fillHalf ? 1 : 0);
    return idx < (int) s.fills.size() ? idx : -1;
}

void ChopEngine::noteOn (const Snapshot* snap, const EngineParams& p, int slice, float velocity, int note, double bpm)
{
    if (snap == nullptr || ! snap->hasAudio() || slice < 0 || slice >= (int) snap->slices.size()) return;
    if (! p.keyChoke)   // (with CHOKE on, startVoiceFor's hand-over fades the last chop as usual)
        for (auto& v : voices) v.chokeStep = v.active ? 0.0f : v.chokeStep;
    Event e;
    e.slice = slice;
    e.level = juce::jlimit (1, 100, (int) std::lround (velocity * 100.0f));
    const auto& sl = snap->slices[(size_t) slice];
    const double secs = sl.length() / juce::jmax (1.0, snap->source->rate);
    const double b = juce::jlimit (20.0, 400.0, bpm);
    e.len = p.keyHold ? 16 * ticksPerBar : juce::jlimit (3, 8 * ticksPerBeat, (int) std::ceil (secs * b / 60.0 * ticksPerBeat) + 1);
    EngineParams q = p; q.gate = 100.0f; q.move = 0.0f;
    startVoiceFor (*snap, q, e, 0, 1, e.len, b);
    for (auto& v : voices) if (v.active && ! v.releasing && v.age == voiceCounter) { v.note = note; v.gated = false; }
}

void ChopEngine::noteOff (int note)
{
    for (auto& v : voices)
        if (v.active && v.note == note && ! v.releasing) { v.releasing = true; v.relStep = juce::jmax (v.gateStep, 1.0e-6f); v.note = -1; }
}

void ChopEngine::audition (const Snapshot* snap, const EngineParams& p, int slice, double bpm, bool word)
{
    if (snap == nullptr || ! snap->hasAudio() || slice < 0 || slice >= (int) snap->slices.size()) return;
    Event e;
    e.slice = slice;
    e.word = word;
    const auto& sl = snap->sliceFor (e);
    const double secs = sl.length() / juce::jmax (1.0, snap->source->rate);
    e.len = juce::jlimit (3, 8 * ticksPerBeat, (int) std::ceil (secs * juce::jlimit (20.0, 400.0, bpm) / 60.0 * ticksPerBeat) + 1);
    EngineParams q = p;
    q.gate = 100.0f; q.move = 0.0f; q.pitch = p.pitch;
    startVoiceFor (*snap, q, e, 0, 1, e.len, juce::jlimit (20.0, 400.0, bpm));
    for (auto& v : voices) if (v.active && v.age == voiceCounter) v.gated = false;   // a click is always heard
}

void ChopEngine::startVoiceFor (const Snapshot& s, const EngineParams& p, const Event& e, int rep, int run, int gateTicks, double bpm, int ringTicks,
                                juce::int64 elapsed)
{
    const auto& sl = s.sliceFor (e);   // 1.8: a WORD chop in MIXED plays the whole word
    // STRETCH uses the time-stretched loop; while it's being rebuilt for a new tempo (tempo change, duplicated
    // track, new sample) it uses the nearest one, sped up / slowed down to the exact tempo, or the original
    // at vari-speed. Never the original at its own speed: that's what put chops out of time (1.3.0).
    const bool useStretch = p.sync == syncStretch && s.stretched != nullptr && s.stretchedBpm > 0.0 && std::abs (s.stretchedBpm - bpm) < 3.0;
    AudioData* d = useStretch ? s.stretched.get() : s.source.get();
    const double f = useStretch ? (double) d->buf.getNumSamples() / (double) s.source->buf.getNumSamples() : 1.0;

    // Choke: a new chop cuts the one before with a 3 ms fade (no clicks, no mush).
    for (auto& v : voices)
        if (v.active)
        {
            const float step = v.chokeStep;   // each chop's own hand-over fade (3 ms at FADE 0, as 1.0)
            if (step <= 0.0f) continue;         // (KEYS with CHOKE off: notes ring on together)
            if (! v.releasing || v.relStep < step) { v.releasing = true; v.relStep = step; }
        }

    Voice* v = nullptr;
    for (auto& x : voices) if (! x.active) { v = &x; break; }
    if (v == nullptr) { v = &voices[0]; for (auto& x : voices) if (x.age < v->age) v = &x; }

    v->active = true; v->releasing = false; v->rel = 1.0f; v->relStep = 0.0f;
    v->data = d;
    v->a = sl.start * f; v->b = juce::jmax (v->a + 2.0, sl.end * f);
    v->dir = e.reverse ? -1 : 1;
    // FORMANT: use the background-rendered copy with the formants moved for this pitch (if it's ready).
    {
        const double total = e.semis + (double) p.pitch + p.transpose;
        if (std::abs (formantShiftFor (p, total)) > 0.01f)
        {
            const int key = formantKey (total);
            const double base = useStretch ? s.stretchedBpm : 0.0;
            for (auto& vr : s.variants)
                if (vr.key == key && vr.base == base && vr.data != nullptr && vr.data->buf.getNumSamples() == d->buf.getNumSamples()
                    && std::abs (vr.shift - formantShiftFor (p, total)) < 0.01f)
                { d = vr.data.get(); v->data = d; break; }
        }
    }
    double rate = d->rate / sr;
    if (useStretch) { if (s.stretchedBpm != bpm) rate *= bpm / s.stretchedBpm; }
    else if (p.sync == syncVari || p.sync == syncStretch) rate *= bpm / juce::jmax (1.0, s.loopBpm);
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
    const bool ramp = e.roll == rollRamp && run > 1;   // 1.8.1: a RAMP re-trigger plays to the next one (GATE leaves no gap)
    double beats = ramp ? rampLength (e, rep, run) / (double) ticksPerBeat : gateTicks / (double) ticksPerBeat * juce::jlimit (0.05, 1.0, p.gate / 100.0);
    const float fd = juce::jlimit (0.0f, 1.0f, p.fade / 100.0f);
    if (fd > 0.0f && ringTicks > 0) beats += fd * juce::jmax (0.0, ringTicks / (double) ticksPerBeat - beats);   // ring into empty steps
    v->gateLeft = juce::jmax ((juce::int64) 1, (juce::int64) std::llround (beats * 60.0 / bpm * sr));
    // Edges. FADE 0 = exactly 1.0's (1.5 ms in, 3 ms hand-over, 4 ms release). Up to FADE 100: 5 ms equal-power in,
    // a curved tail of 15-40 ms that scales with the chop (longer chops get longer tails).
    if (fd <= 0.0f)
    {
        v->curve = false;
        v->fadeInLen = juce::jmax (1, (int) (0.0015 * sr));
        v->chokeStep = (float) (1.0 / (0.003 * sr));
        v->gateStep = (float) (1.0 / (0.004 * sr));
        v->endFade = (float) (0.004 * sr);
    }
    else
    {
        const double chopMs = juce::jmin ((double) v->gateLeft, (v->b - v->a) / v->rate) / sr * 1000.0;
        const double tailMs = juce::jlimit (15.0, 40.0, 0.3 * chopMs);
        v->curve = true;
        v->fadeInLen = juce::jmax (1, (int) ((1.5 + fd * 3.5) * 0.001 * sr));
        v->chokeStep = (float) (1.0 / ((3.0 + fd * (tailMs - 3.0)) * 0.001 * sr));
        v->gateStep = (float) (1.0 / ((4.0 + fd * (tailMs - 4.0)) * 0.001 * sr));
        v->endFade = (float) ((4.0 + fd * (juce::jmin (tailMs, 20.0) - 4.0)) * 0.001 * sr);
    }
    v->fadeIn = 0;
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
    if (ramp) gainDb += rampGainDb (e, rep, run);   // RAMP: the level climbs to the chop's own on the last re-trigger
    if (gainDb != 0.0f) v->level *= juce::Decibels::decibelsToGain (gainDb);
    if (pan == 0.0f) { v->gL = 1.0f; v->gR = 1.0f; }
    else
    {
        const float th = (juce::jlimit (-1.0f, 1.0f, pan) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        v->gL = juce::jmin (1.0f, juce::MathConstants<float>::sqrt2 * std::cos (th));
        v->gR = juce::jmin (1.0f, juce::MathConstants<float>::sqrt2 * std::sin (th));
    }
    v->age = ++voiceCounter;
    v->startBeat = nextStartBeat; v->sig = chopSig (e, rep, run, gateTicks, ringTicks);
    v->note = -1;
    v->gated = true;
    v->tape = e.tape; v->tapeT = 0.0; v->tapeLen = juce::jmax (1.0, (double) v->gateLeft);
    nextStartBeat = -1.0;
    if (elapsed > 0)   // catch-up: already this far into the chop
    {
        v->fadeInLen = juce::jmax (v->fadeInLen, (int) (0.005 * sr));   // 1.5: starts mid-wave, so a 5 ms fade in at any FADE
        v->gateLeft -= elapsed;
        v->pos += (double) elapsed * v->rate * v->dir;
        v->gaterPos = std::fmod ((double) elapsed, juce::jmax (1.0, v->gaterPeriod));
        if (v->gateLeft <= 0 || v->pos >= v->b - 1.0 || v->pos <= v->a) v->active = false;
    }
}

juce::uint64 ChopEngine::chopSig (const Event& e, int rep, int run, int gateTicks, int ringTicks)
{
    juce::uint64 h = 1469598103934665603ull;
    for (juce::int64 x : { (juce::int64) e.slice, (juce::int64) e.semis, (juce::int64) e.reverse, (juce::int64) e.len, (juce::int64) e.level, (juce::int64) e.pan,
                           (juce::int64) e.roll, (juce::int64) e.offset, (juce::int64) rep, (juce::int64) run, (juce::int64) gateTicks, (juce::int64) ringTicks,
                           (juce::int64) e.word, (juce::int64) (e.roll == rollRamp ? e.rampFrom * 1000000 + e.rampTo * 100 + e.rampDb : 0) })
        h = (h ^ (juce::uint64) x) * 1099511628211ull;
    return h;
}

juce::uint64 ChopEngine::patternHash (const Snapshot& s)
{
    juce::uint64 h = 1469598103934665603ull;
    auto mix = [&h] (juce::int64 x) { h = (h ^ (juce::uint64) x) * 1099511628211ull; };
    mix ((juce::int64) (juce::pointer_sized_int) s.source.get());
    mix (s.pattern.bars);
    for (auto& e : s.pattern.events) { mix (e.tick); mix (e.len); mix (e.slice); mix (e.semis); mix (e.reverse); mix (e.level); mix (e.pan); mix (e.roll); mix (e.offset); mix (e.word);
                                       if (e.roll == rollRamp) { mix (e.rampFrom); mix (e.rampTo); mix (e.rampDb); } }
    for (auto& x : s.slices) { mix (x.start); mix (x.end); }
    for (auto& x : s.words) { mix (x.start); mix (x.end); }
    return h;
}

void ChopEngine::catchUp (const Snapshot& s, const EngineParams& p, double now, double bpm, bool chokeOthers)
{
    const auto& ev = s.pattern.events;
    const double loopBeats = s.pattern.bars * 4.0, bps = bpm / (60.0 * sr);
    const float fd = juce::jlimit (0.0f, 1.0f, p.fade / 100.0f);
    const double g = juce::jlimit (0.05, 1.0, p.gate / 100.0);
    int best = -1, bestSub = 0, bestN = 1; double bestStart = -1e30;
    for (double c = std::floor (now / loopBeats) - 1.0; c <= std::floor (now / loopBeats); c += 1.0)
        for (int k = 0; k < (int) ev.size(); ++k)
        {
            const auto& x = ev[(size_t) k];
            const int rt = rollTicks (x.roll);
            const int nsub = repeatCount (x);
            const double e0 = c * loopBeats + tickToBeats (x.tick, p.swing);
            if (p.fills && inFill (p, e0)) continue;
            if (p.random > 0.0f && varyChop (s.pattern, k, (juce::int64) std::floor (e0 / 4.0 + 1.0e-9), p.random, s.picker, &s.slices).skip) continue;
            for (int sub = 0; sub < nsub; ++sub)
            {
                const double eb = c * loopBeats + tickToBeats (x.tick + repeatAt (x, sub), p.swing);
                if (eb >= now - 1.0e-9 || eb <= bestStart) continue;   // only chops that started before now (the rest fire normally)
                if (eb < -1.0e-9) continue;                              // nothing plays before the song's start
                double dur;
                if (nsub > 1) dur = x.roll == rollRamp ? rampLength (x, sub, nsub) / (double) ticksPerBeat : rt / (double) ticksPerBeat * g;
                else
                {
                    const int next = k + 1 < (int) ev.size() ? ev[(size_t) k + 1].tick : s.pattern.lengthTicks() + ev[0].tick;
                    dur = x.len / (double) ticksPerBeat * g;
                    if (fd > 0.0f) dur += fd * juce::jmax (0.0, (next - x.tick) / (double) ticksPerBeat - dur);
                }
                if (now < eb + dur) { best = k; bestSub = sub; bestN = nsub; bestStart = eb; }
                else if (eb > bestStart) { best = -1; bestStart = eb; }   // a later chop that already ended: nothing should be sounding
            }
        }
    // The chop that should be sounding is already sounding (an edit somewhere else): leave it alone.
    if (best >= 0)
    {
        const auto& e = ev[(size_t) best];
        const int next = best + 1 < (int) ev.size() ? ev[(size_t) best + 1].tick : s.pattern.lengthTicks() + ev[0].tick;
        const auto sig = bestN > 1 ? chopSig (e, bestSub, bestN, rollTicks (e.roll), 0) : chopSig (e, e.rep, e.run, e.len, next - e.tick);
        for (auto& v : voices)
            if (v.active && ! v.releasing && std::abs (v.startBeat - bestStart) < 1.0e-6 && v.sig == sig)
                return;
    }
    // 1.5: a jump / edit cuts mid-chop at any point of the wave, so it never fades faster than 5 ms (FADE 0's 3 ms
    // hand-over clicked on cycle jumps). Straight playback keeps its own edges.
    const float jumpStep = (float) (1.0 / (0.005 * sr));
    if (chokeOthers)
        for (auto& v : voices)
        {
            const float st = juce::jmin (v.chokeStep > 0.0f ? v.chokeStep : jumpStep, jumpStep);
            if (v.active && (! v.releasing || v.relStep > st || v.relStep <= 0.0f)) { v.releasing = true; v.relStep = st; }
        }
    if (best < 0) return;
    // The chop started on the first sample at / after its beat: count whole samples from there (as if it had played).
    const auto elapsed = (juce::int64) std::floor ((now - bestStart) / bps + 1.0e-6);
    if (elapsed <= 0) return;
    Event e = ev[(size_t) best];
    if (p.random > 0.0f)
    {
        const auto vy = varyChop (s.pattern, best, (juce::int64) std::floor ((bestStart - (bestN > 1 ? repeatAt (e, bestSub) / (double) ticksPerBeat : 0.0)) / 4.0 + 1.0e-9), p.random, s.picker, &s.slices);
        if (vy.slice >= 0 && vy.slice < (int) s.slices.size()) e.slice = vy.slice;
        e.semis = juce::jlimit (-24, 24, e.semis + vy.semis);
        if (vy.pan != 0) e.pan = juce::jlimit (-100, 100, e.pan + vy.pan);
    }
    nextStartBeat = bestStart;
    if (bestN > 1) startVoiceFor (s, p, e, bestSub, bestN, rollTicks (e.roll), bpm, 0, elapsed);
    else
    {
        const int next = best + 1 < (int) ev.size() ? ev[(size_t) best + 1].tick : s.pattern.lengthTicks() + ev[0].tick;
        startVoiceFor (s, p, e, e.rep, e.run, e.len, bpm, next - e.tick, elapsed);
    }
    currentEvent = best;
}

void ChopEngine::renderSpan (const Snapshot* s, const EngineParams& p, float* L, float* R, int from, int to, double bpm)
{
    constexpr float halfPi = juce::MathConstants<float>::halfPi;
    auto ep = [halfPi] (float x) { return x >= 1.0f ? 1.0f : (x <= 0.0f ? 0.0f : std::sin (x * halfPi)); };   // equal-power edge
    const bool loopOn = s != nullptr && s->hasAudio() && wasPlaying;
    const AudioData* loopData = nullptr;
    double loopLen = 0.0;
    if (loopOn)
    {
        const bool useStretch = p.sync == syncStretch && s->stretched != nullptr && s->stretchedBpm > 0.0 && std::abs (s->stretchedBpm - bpm) < 3.0;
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
        // 1.8 PLAY / PATTERN ON NOTES: the pattern's chops (and the dry loop) fade; echo + reverb tails ring on,
        // and chops played by hand (keys, a click on a slice) are always heard.
        float gg = 1.0f;
        if (! p.gateOpen || gateG < 1.0f)
        {
            gateG = p.gateOpen ? juce::jmin (1.0f, gateG + gateUp) : juce::jmax (0.0f, gateG - gateDown);
            gg = gateG * gateG * (3.0f - 2.0f * gateG);
        }
        float cl = 0.0f, cr = 0.0f, hl = 0.0f, hr = 0.0f;
        for (auto& v : voices)
        {
            if (! v.active) continue;
            const double dist = (v.dir > 0 ? (v.b - 1.0 - v.pos) : (v.pos - v.a)) / v.rate;
            if (dist <= 0.0) { v.active = false; continue; }
            float envIn = juce::jmin (1.0f, (float) (v.fadeIn + 1) / (float) v.fadeInLen);
            if (v.fadeIn < v.fadeInLen) ++v.fadeIn;
            float envEnd = juce::jmin (1.0f, (float) dist / v.endFade);
            if (v.gateLeft > 0 && --v.gateLeft == 0 && (! v.releasing || v.relStep < v.gateStep)) { v.releasing = true; v.relStep = v.gateStep; }
            if (v.releasing) { v.rel -= v.relStep; if (v.rel <= 0.0f) { v.active = false; continue; } }
            float g;
            // FADE on: equal-power fade-in, smooth S-curve fade-outs (no slope at the end: tails die away, never stop).
            auto sc = [] (float x) { x = juce::jlimit (0.0f, 1.0f, x); return x * x * (3.0f - 2.0f * x); };
            if (v.curve) g = v.level * ep (envIn) * sc (envEnd) * sc (v.rel);
            else         g = v.level * envIn * envEnd * v.rel;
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
            float& sl = v.gated ? cl : hl;
            float& sr2 = v.gated ? cr : hr;
            if (v.gL == 1.0f && v.gR == 1.0f) { sl += l * g; sr2 += r * g; }   // centred: exactly as 1.0 did
            else { sl += l * (g * v.gL); sr2 += r * (g * v.gR); }
            if (v.tape)   // FILLS tape stop: the speed falls to nothing over the fill
            {
                const double k = juce::jmax (0.0, 1.0 - v.tapeT / v.tapeLen);
                v.tapeT += 1.0;
                v.pos += v.rate * k * k * v.dir;
            }
            else v.pos += v.rate * v.dir;
        }

        sMix += (mixT - sMix) * smooth;
        sSpace += (spaceT - sSpace) * smooth;
        sCut += (toneT - sCut) * smooth;

        float yl = cl * sMix, yr = cr * sMix;
        // Gate fully open: hand-played chops share the pattern's TONE filter, exactly as 1.7. While the gate is moving or
        // shut they go through their own copy of it, so only the pattern (after its filter, same state as if it never
        // stopped) is faded.
        const bool split = gg < 1.0f;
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
        if (! split && (hl != 0.0f || hr != 0.0f)) { yl += hl * sMix; yr += hr * sMix; }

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
        if (split)
        {
            yl *= gg; yr *= gg;
            if (hl != 0.0f || hr != 0.0f) handTail = (int) (0.25 * sr);
        }
        if (handTail > 0)
        {
            const float xl = split ? hl * sMix : 0.0f, xr = split ? hr * sMix : 0.0f;
            yl += svf (hhp[0], svf (hlp[0], xl, lpG, false), hpG, true);
            yr += svf (hhp[1], svf (hlp[1], xr, lpG, false), hpG, true);
            if (--handTail == 0) for (int c = 0; c < 2; ++c) { hlp[c] = {}; hhp[c] = {}; }
        }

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
            const bool jumped = ! anchorValid || ! wasPlaying || std::abs (chunkPpq - predicted) > 1.5 * bps;
            if (jumped || std::abs (bpm - anchorBpm) > 1.0e-9)
            {
                anchorValid = true; anchorPpq = chunkPpq; anchorBpm = bpm; sinceAnchor = 0;
            }
            if (! wasPlaying) gateG = p.gateOpen ? 1.0f : 0.0f;   // 1.8: starting with the gate shut = no blip on the first chop
            wasPlaying = true;
            // Pattern / slices changed (CHOP, style, size, edits, UNDO...) or the song jumped / started mid-chop:
            // pick up the chop that belongs at this exact point of the bar.
            const auto h = patternHash (*snap);   // cheap (a pass over the events + slices)
            const bool changed = lastSnap != nullptr && h != lastHash;
            lastSnap = snap; lastHash = h;
            if (jumped || changed) catchUp (*snap, p, chunkPpq, bpm, true);

            // Which events start in this chunk? Sample k fires when ppq(k) first reaches the event.
            const auto& ev = snap->pattern.events;
            const double loopBeats = snap->pattern.bars * 4.0;
            const double lo = anchorPpq + (double) sinceAnchor * bps, hi = anchorPpq + (double) (sinceAnchor + m) * bps;
            // src: -1 = the pattern, else a FILLS pattern. vary: RANDOM's change for this bar (if any).
            struct Trig { int at, event, sub, nsub, src; double beat; Vary vary; bool varied; };
            std::array<Trig, 96> trig;
            int nt = 0;
            for (double c = std::floor ((lo - bps) / loopBeats); c <= std::floor (hi / loopBeats) && nt < (int) trig.size(); c += 1.0)
                for (int k = 0; k < (int) ev.size() && nt < (int) trig.size(); ++k)
                {
                    const auto& x = ev[(size_t) k];
                    const double e0 = c * loopBeats + tickToBeats (x.tick, p.swing);
                    if (p.fills && inFill (p, e0)) continue;                 // the fill plays here instead
                    Vary vy; bool varied = false;
                    if (p.random > 0.0f)
                    {
                        vy = varyChop (snap->pattern, k, (juce::int64) std::floor (e0 / 4.0 + 1.0e-9), p.random, snap->picker, &snap->slices);
                        varied = true;
                        if (vy.skip) continue;
                    }
                    const bool vroll = varied && vy.rollSubs > 1 && x.roll == rollOff;   // RANDOM's roll
                    const int nsub = vroll ? vy.rollSubs : repeatCount (x);              // per-chop REPEAT (1.8.1: or RAMP)
                    for (int sub = 0; sub < nsub && nt < (int) trig.size(); ++sub)
                    {
                        const double e = c * loopBeats + tickToBeats (x.tick + (vroll ? (double) (sub * rollTicks (roll32)) : repeatAt (x, sub)), p.swing);
                        const auto at = (juce::int64) std::ceil ((e - anchorPpq) / bps - 1.0e-6);
                        if (at >= sinceAnchor && at < sinceAnchor + m)
                        {
                            trig[(size_t) nt++] = { (int) (at - sinceAnchor), k, sub, nsub, -1, e, vy, varied };
                            if (log != nullptr && sub == 0) log->push_back ({ totalSamples + (at - sinceAnchor), k, e });
                        }
                    }
                }
            if (p.fills && ! snap->fills.empty())   // FILLS: the variation in the last bar / half-bar of every 4th or 8th bar
                for (double bar = std::floor ((lo - bps) / 4.0); bar <= std::floor (hi / 4.0) && nt < (int) trig.size(); bar += 1.0)
                {
                    if (! inFill (p, bar * 4.0 + 3.999)) continue;
                    const int fi = fillIndex (*snap, p, (juce::int64) bar);
                    if (fi < 0) continue;
                    const auto& fe = snap->fills[(size_t) fi].events;
                    for (int k = 0; k < (int) fe.size() && nt < (int) trig.size(); ++k)
                    {
                        const auto& x = fe[(size_t) k];
                        const int nsub = repeatCount (x);
                        for (int sub = 0; sub < nsub && nt < (int) trig.size(); ++sub)
                        {
                            const double e = bar * 4.0 + tickToBeats (x.tick + repeatAt (x, sub), p.swing);
                            if (! inFill (p, e)) continue;
                            const auto at = (juce::int64) std::ceil ((e - anchorPpq) / bps - 1.0e-6);
                            if (at >= sinceAnchor && at < sinceAnchor + m)
                                trig[(size_t) nt++] = { (int) (at - sinceAnchor), k, sub, nsub, fi, e, Vary(), false };
                        }
                    }
                }
            std::sort (trig.begin(), trig.begin() + nt, [] (const Trig& x, const Trig& y)
                       { return x.at != y.at ? x.at < y.at : (x.src != y.src ? x.src < y.src : (x.event != y.event ? x.event < y.event : x.sub < y.sub)); });
            int cur = 0;
            for (int t = 0; t < nt; ++t)
            {
                renderSpan (snap, p, l, r, cur, trig[(size_t) t].at, bpm);
                cur = trig[(size_t) t].at;
                const auto& tg = trig[(size_t) t];
                nextStartBeat = tg.beat;
                startVoice (*snap, p, tg.event, tg.sub, tg.nsub, bpm, tg.src >= 0 ? &snap->fills[(size_t) tg.src] : nullptr, tg.varied ? &tg.vary : nullptr);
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
} // namespace ac
