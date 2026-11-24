#pragma once
// AutoChop: styles, bar lengths, sync modes and THE licence gate.
// Everything about what is locked lives in this file: the processor (audio), the editor (panel)
// and the tests all read it.
//
// The order of the lists below is the parameter order saved in sessions and automation.
// Never reorder or insert: only append (and then bump the parameter version).

namespace ac
{
enum Style { deepHouse = 0, stutterHouse, ukGarage, futurePop, ambient, numStyles };

inline const char* styleName (int s)
{
    static const char* n[] = { "DEEP HOUSE", "STUTTER HOUSE", "UK GARAGE", "FUTURE POP", "AMBIENT" };
    return n[s >= 0 && s < numStyles ? s : 0];
}
// One line under each style key.
inline const char* styleNote (int s)
{
    static const char* n[] = { "SPARSE + SWUNG", "ROLLS + REPEATS", "2-STEP + OCTAVES", "MELODIC CHOPS", "SLOW + REVERSED" };
    return n[s >= 0 && s < numStyles ? s : 0];
}
// What pressing a style key sets the SWING (MPC %) and SPACE (%) dials to.
inline float styleSwing (int s) { static const float v[] = { 56.0f, 52.0f, 64.0f, 50.0f, 50.0f }; return v[s >= 0 && s < numStyles ? s : 0]; }
inline float styleSpace (int s) { static const float v[] = { 28.0f, 22.0f, 18.0f, 24.0f, 60.0f }; return v[s >= 0 && s < numStyles ? s : 0]; }

inline constexpr int numBarChoices = 3;
inline constexpr int barChoices[numBarChoices] = { 1, 2, 4 };
inline int barsFor (int idx) { return barChoices[idx >= 0 && idx < numBarChoices ? idx : 0]; }
inline constexpr int defaultBarsIdx = 1;   // 2 bars

// How the loop follows the host tempo.
enum Sync { syncStretch = 0, syncVari, syncOff, numSync };
inline const char* syncName (int s)
{
    static const char* n[] = { "STRETCH", "VARI", "OFF" };
    return n[s >= 0 && s < numSync ? s : 0];
}

inline constexpr double maxSourceSeconds = 64.0;   // longer files are trimmed (vocal loops are short)
inline constexpr double minSliceSeconds  = 0.06;   // no slice is ever shorter than this
inline constexpr int    maxSlices        = 48;

// ── THE LICENCE GATE ───────────────────────────────────────────────────────────
// AutoChop has no free tier: a valid 7-day trial or a bought key unlocks everything.
// Without one the plugin outputs silence and shows the licence panel.
namespace gate
{
    inline constexpr bool freeTier = false;
    inline bool audioAllowed (bool unlocked) { return freeTier || unlocked; }
}

inline constexpr const char* licenceProduct = "autochop";
inline constexpr const char* buyUrl = "https://99hertz.com/autochop?utm_source=plugin&utm_medium=autochop&utm_campaign=upgrade";
} // namespace ac
