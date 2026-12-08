#pragma once
// AutoChop: styles, bar lengths, sync modes, stutter movement and THE licence gate.
// Everything about what is locked lives in this file: the processor (audio), the editor (panel)
// and the tests all read it.
//
// The order of the lists below is the parameter order saved in sessions and automation.
// Never reorder or insert: only append (and then bump the parameter version).
#include <cstring>

namespace ac
{
// v1.0 had the first five. v1.1 appended the rest (the first five make exactly the same patterns as before).
enum Style
{
    deepHouse = 0, stutterHouse, ukGarage, futurePop, ambient,
    stutterDark, flutterGate, speedGarage, bassline, futureGarage, jerseyClub, afroHouse, techHouse, drumAndBass, tranceGate, trap,
    numStyles
};

struct StyleInfo
{
    const char* name;      // screen text
    const char* note;      // one line under the name
    const char* category;  // browser column
    float swing, space;    // what picking the style sets SWING (MPC %) and SPACE (%) to
    float move;            // ... and MOVE (%)
    float bpm;             // tempo the demos render at (the plugin always follows the host)
};

inline const StyleInfo& styleInfo (int s)
{
    static const StyleInfo v[] = {
        { "DEEP HOUSE",     "SPARSE + SWUNG",          "HOUSE",   56.0f, 28.0f, 30.0f, 124.0f },
        { "STUTTER HOUSE",  "ROLLS + REPEATS",         "HOUSE",   52.0f, 22.0f, 70.0f, 132.0f },
        { "UK GARAGE",      "2-STEP + OCTAVES",        "GARAGE",  64.0f, 18.0f, 35.0f, 132.0f },
        { "FUTURE POP",     "MELODIC CHOPS",           "MELODIC", 50.0f, 24.0f, 30.0f, 125.0f },
        { "AMBIENT",        "SLOW + REVERSED",         "MELODIC", 50.0f, 60.0f, 20.0f, 100.0f },
        { "STUTTER DARK",   "OCTAVE-DOWN REPEATS",     "HOUSE",   52.0f, 25.0f, 60.0f, 132.0f },
        { "FLUTTER GATE",   "GATED + PING-PONG",       "HOUSE",   50.0f, 35.0f, 70.0f, 130.0f },
        { "SPEED GARAGE",   "PITCHED-DOWN STABS",      "GARAGE",  55.0f, 18.0f, 40.0f, 134.0f },
        { "BASSLINE",       "HIGH + BOUNCY",           "GARAGE",  58.0f, 15.0f, 45.0f, 138.0f },
        { "FUTURE GARAGE",  "DARK + SHUFFLED",         "GARAGE",  64.0f, 55.0f, 50.0f, 132.0f },
        { "JERSEY CLUB",    "TRIPLET BOUNCE",          "CLUB",    50.0f, 12.0f, 50.0f, 140.0f },
        { "AFRO HOUSE",     "LAID-BACK CALLS",         "HOUSE",   58.0f, 30.0f, 35.0f, 122.0f },
        { "TECH HOUSE",     "ONE-WORD GROOVE",         "HOUSE",   54.0f, 15.0f, 30.0f, 126.0f },
        { "DRUM & BASS",    "SNARE CHOPS + ROLLS",     "CLUB",    52.0f, 25.0f, 60.0f, 174.0f },
        { "TRANCE GATE",    "16-STEP VOCAL GATE",      "MELODIC", 50.0f, 30.0f, 50.0f, 138.0f },
        { "TRAP",           "HALF-TIME + HAT ROLLS",   "CLUB",    50.0f, 20.0f, 50.0f, 140.0f },
    };
    static_assert (sizeof (v) / sizeof (v[0]) == numStyles, "one row per style");
    return v[s >= 0 && s < numStyles ? s : 0];
}
inline const char* styleName (int s)  { return styleInfo (s).name; }
inline const char* styleNote (int s)  { return styleInfo (s).note; }
inline float styleSwing (int s)       { return styleInfo (s).swing; }
inline float styleSpace (int s)       { return styleInfo (s).space; }
inline float styleMove (int s)        { return styleInfo (s).move; }

// CHOP SIZE (1.3): what a slice is. SYLLABLE = the 1.0 slicer (short, can sound like a lead);
// WORD = syllables grouped into words at pauses / dips; PHRASE = words grouped into short lines.
// WORD and PHRASE also switch the style to word patterns: longer steps, repeated words, call + response.
// 1.8 MIXED (appended): the pattern plays words AND syllables; each chop has its own SYL / WORD switch (Event::word).
enum ChopSize { sizeSyllable = 0, sizeWord, sizePhrase, sizeMixed, numSizes };
inline const char* sizeName (int z) { static const char* n[] = { "SYL", "WORD", "PHRASE", "MIXED" }; return n[z >= 0 && z < numSizes ? z : 1]; }
// What picking a style sets CHOP SIZE to: WORD for most; the melodic "lead" styles keep SYLLABLE, Ambient PHRASE.
inline int styleSize (int s)
{
    if (s == futurePop || s == flutterGate || s == tranceGate) return sizeSyllable;
    if (s == ambient) return sizePhrase;
    return sizeWord;
}

// Style browser columns, in display order.
inline constexpr int numCategories = 4;
inline const char* categoryName (int c) { static const char* n[] = { "HOUSE", "GARAGE", "CLUB", "MELODIC" }; return n[c >= 0 && c < numCategories ? c : 0]; }
inline int categoryOf (int s)
{
    for (int i = 0; i < numCategories; ++i) if (std::strcmp (styleInfo (s).category, categoryName (i)) == 0) return i;
    return 0;
}
// Browse order (the < > keys step through this): by category, then as listed above.
inline int styleAtBrowseIndex (int i)
{
    int k = 0;
    for (int c = 0; c < numCategories; ++c)
        for (int s = 0; s < numStyles; ++s)
            if (categoryOf (s) == c && k++ == i) return s;
    return 0;
}
inline int browseIndexOf (int style)
{
    for (int i = 0; i < numStyles; ++i) if (styleAtBrowseIndex (i) == style) return i;
    return 0;
}

// ── Stutter movement (MOVE dial + MOVE shape) ─────────────────────────────────
// A "repeat" is the same chop played again straight after itself (a stutter or a roll).
// The first hit of a run plays centred at full level; the movement shapes the repeats.
enum MoveShape { moveAuto = 0, moveFadeOut, moveFadeIn, movePingPong, moveGater, numMoveShapes };
inline const char* moveShapeName (int m)
{
    static const char* n[] = { "AUTO", "FADE OUT", "FADE IN", "PING-PONG", "GATER" };
    return n[m >= 0 && m < numMoveShapes ? m : 0];
}
inline const char* moveShapeNote (int m)
{
    static const char* n[] = { "What suits the style", "Each repeat quieter, panned left and right",
                               "Rolls swell up into the next hit", "Repeats bounce hard left and right",
                               "Fast 1/32 volume chop on every hit" };
    return n[m >= 0 && m < numMoveShapes ? m : 0];
}
// Per style, at MOVE 100 %: how wide repeats pan (0..1), dB lost per repeat, dB a roll starts below its
// last hit, and whether AUTO adds the 1/32 gater. MOVE scales all of it (0 % = no movement at all).
struct MoveProfile { float panWidth, decayDb, riseDb; bool gater; };
inline MoveProfile moveProfile (int s)
{
    static const MoveProfile v[] = {
        { 0.50f, 3.0f, 12.0f, false },   // deep house
        { 0.75f, 2.5f, 12.0f, false },   // stutter house
        { 0.40f, 2.5f, 12.0f, false },   // uk garage
        { 0.50f, 3.0f, 12.0f, false },   // future pop
        { 0.60f, 4.0f, 12.0f, false },   // ambient
        { 0.50f, 3.5f, 15.0f, false },   // stutter dark
        { 1.00f, 2.0f, 12.0f, true  },   // flutter gate
        { 0.20f, 4.5f, 12.0f, false },   // speed garage
        { 0.45f, 2.0f, 12.0f, false },   // bassline
        { 0.70f, 4.0f, 15.0f, false },   // future garage
        { 0.70f, 2.5f, 12.0f, false },   // jersey club
        { 0.40f, 2.0f, 10.0f, false },   // afro house
        { 0.25f, 2.0f, 10.0f, false },   // tech house
        { 0.60f, 2.5f, 15.0f, false },   // drum & bass
        { 0.50f, 0.0f, 10.0f, false },   // trance gate (the gate is the pattern itself)
        { 0.60f, 3.5f, 15.0f, false },   // trap
    };
    static_assert (sizeof (v) / sizeof (v[0]) == numStyles, "one row per style");
    return v[s >= 0 && s < numStyles ? s : 0];
}

// ── 1.4: FILLS (an option, off by default) ───────────────────────────────────
// Every 4 or 8 bars (host bars), the last bar or half-bar plays a variation instead of the pattern.
// 1.8.1: RAMP appended (the stutter ramp: the hook re-triggering on a slowing curve, then played whole).
enum FillType { fillAuto = 0, fillRoll, fillReverse, fillTape, fillDrop, fillRise, fillRamp, numFillTypes };
inline const char* fillName (int f) { static const char* n[] = { "AUTO", "ROLL", "REVERSE", "TAPE STOP", "DROP", "RISE", "RAMP" }; return n[f >= 0 && f < numFillTypes ? f : 0]; }
inline constexpr int numFillKinds = 5;   // the ones AUTO picks from (ROLL..RISE, as 1.4-1.8: old sessions' fills stay the same)

// ── 1.4: PLAY ON KEYBOARD ─────────────────────────────────────────────────────
// KEYS off: as before, a held note transposes (C3 = no change). KEYS on: C3 up plays slice 1, 2, 3...;
// notes below C3 transpose (C2 = no change).
// 1.8 PATTERN ON NOTES (appended): the pattern plays (locked to the host) only while a MIDI note is held, any note,
// any velocity; no notes = silence (short fades). Notes don't transpose in this mode.
enum KeysMode { keysOff = 0, keysOnly, keysPlus, keysGate, numKeysModes };
inline const char* keysName (int k) { static const char* n[] = { "OFF", "KEYS", "KEYS + PATTERN", "PATTERN ON NOTES" }; return n[k >= 0 && k < numKeysModes ? k : 0]; }
inline bool keysPlaySlices (int k) { return k == keysOnly || k == keysPlus; }
inline constexpr int keysBaseNote = 60;   // C3 (Logic / Ableton naming)

// Per-chop REPEAT (chop controls): re-trigger the chop at this rate for its whole length.
// 1.8.1 RAMP (appended): re-triggers on a smooth curve from one rate to another over the chop (Event::rampFrom / rampTo /
// rampDb, see rampCount / rampAt in ChopCore.h); rollTicks is 0 for it (it has no fixed rate).
enum Roll { rollOff = 0, roll16, roll32, roll16T, rollRamp, numRolls };
inline const char* rollName (int r) { static const char* n[] = { "OFF", "1/16", "1/32", "1/16T", "RAMP" }; return n[r >= 0 && r < numRolls ? r : 0]; }
inline int rollTicks (int r) { static const int t[] = { 0, 12, 6, 8, 0 }; return t[r >= 0 && r < numRolls ? r : 0]; }   // 48 ticks per beat

inline constexpr int numBarChoices = 4;
inline constexpr int barChoices[numBarChoices] = { 1, 2, 4, 8 };   // 8 added in 1.4
inline int barsFor (int idx) { return barChoices[idx >= 0 && idx < numBarChoices ? idx : 0]; }
inline constexpr int defaultBarsIdx = 1;   // 2 bars

// How the loop follows the host tempo.
enum Sync { syncStretch = 0, syncVari, syncOff, numSync };
inline const char* syncName (int s)
{
    static const char* n[] = { "STRETCH", "VARI", "OFF" };
    return n[s >= 0 && s < numSync ? s : 0];
}

// 1.6 SPEED: the vocal is sped up / slowed down before it's sliced (so the slices and patterns follow it).
// Index = saved parameter value: never reorder. KEEP PITCH off = tape-style (2x = +12 st), on = time-stretched.
inline constexpr int numSpeeds = 4, speedNormalIdx = 1;
inline float speedFor (int i) { static const float f[] = { 0.5f, 1.0f, 1.5f, 2.0f }; return f[i >= 0 && i < numSpeeds ? i : speedNormalIdx]; }
inline const char* speedName (int i) { static const char* n[] = { "1/2X", "1X", "1.5X", "2X" }; return n[i >= 0 && i < numSpeeds ? i : speedNormalIdx]; }

inline constexpr double maxSourceSeconds = 64.0;   // longer files are trimmed (vocal loops are short)
inline constexpr double minSliceSeconds  = 0.06;   // no slice is ever shorter than this
inline constexpr int    maxSlices        = 48;

// ── THE LICENCE GATE ───────────────────────────────────────────────────────────
// AutoChop has no free tier: a valid 7-day trial or a bought key unlocks everything (all 16 styles,
// MOVE, slice + chop editing). Without one the plugin outputs silence and shows the licence panel.
namespace gate
{
    inline constexpr bool freeTier = false;
    inline bool audioAllowed (bool unlocked) { return freeTier || unlocked; }
}

inline constexpr const char* licenceProduct = "autochop";
inline constexpr const char* buyUrl = "https://99hertz.com/autochop?utm_source=plugin&utm_medium=autochop&utm_campaign=upgrade";
} // namespace ac
