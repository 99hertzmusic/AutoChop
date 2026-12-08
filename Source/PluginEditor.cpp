// AutoChop – UI (99Hertz hardware look: brushed panel, knurled dials, lit keys, LED screens)
#include "PluginEditor.h"
#include "KeyShift.h"
#include "BinaryData.h"
#include "PromiseDrop.h"
#include <cmath>

#if JucePlugin_Build_Standalone
 #include <juce_audio_utils/juce_audio_utils.h>
 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif

using ACP = AutoChopAudioProcessor;

namespace Pal
{
    static const juce::Colour panelTop  { 0xff202124 };
    static const juce::Colour panelBot  { 0xff141517 };
    static const juce::Colour screen    { 0xff060707 };
    static const juce::Colour silk      { 0xffe4e5e7 };
    static const juce::Colour silkMid   { 0xffb4b7bc };
    static const juce::Colour silkLo    { 0xff7d8086 };
    static const juce::Colour lampOff   { 0xff3a3b3f };
    static const juce::Colour accent    { 0xffff5fa2 };   // AutoChop pink LED
    static const juce::Colour warn      { 0xffff9a2e };
    static const juce::Colour level     { 0xfff4f1e6 };
}

// ── Fonts (embedded, OFL: Barlow Condensed + Share Tech Mono) ────────────────
namespace Fonts
{
    static juce::Typeface::Ptr load (const char* data, int size) { return juce::Typeface::createSystemTypefaceFor (data, (size_t) size); }
    static juce::Typeface::Ptr bold()  { static auto t = load (BinaryData::BarlowCondensedBold_ttf,     BinaryData::BarlowCondensedBold_ttfSize);     return t; }
    static juce::Typeface::Ptr semi()  { static auto t = load (BinaryData::BarlowCondensedSemiBold_ttf, BinaryData::BarlowCondensedSemiBold_ttfSize); return t; }
    static juce::Typeface::Ptr med()   { static auto t = load (BinaryData::BarlowCondensedMedium_ttf,   BinaryData::BarlowCondensedMedium_ttfSize);   return t; }
    static juce::Typeface::Ptr mono()  { static auto t = load (BinaryData::ShareTechMonoRegular_ttf,    BinaryData::ShareTechMonoRegular_ttfSize);    return t; }
    static juce::Font make (juce::Typeface::Ptr t, float size, float spacing = 0.0f)
    {
        return juce::Font (juce::FontOptions (t).withPointHeight (size).withKerningFactor (spacing));
    }
    static juce::Font silkBold (float s, float sp = 0.2f)  { return make (bold(), s, sp); }
    static juce::Font silkSemi (float s, float sp = 0.16f) { return make (semi(), s, sp); }
    static juce::Font silkMed  (float s, float sp = 0.14f) { return make (med(), s, sp); }
    static juce::Font led      (float s, float sp = 0.06f) { return make (mono(), s, sp); }
}

static float textWidth (const juce::Font& f, const juce::String& t)
{
    juce::GlyphArrangement ga; ga.addLineOfText (f, t, 0, 0);
    return ga.getBoundingBox (0, -1, true).getWidth();
}

static void glowText (juce::Graphics& g, const juce::String& t, juce::Rectangle<float> r, juce::Justification j, juce::Colour c)
{
    g.setColour (c.withAlpha (0.18f));
    for (auto d : { juce::Point<float> (-1.0f, 0.0f), { 1.0f, 0.0f }, { 0.0f, -1.0f }, { 0.0f, 1.0f } })
        g.drawText (t, r.translated (d.x, d.y), j, false);
    g.setColour (c);
    g.drawText (t, r, j, false);
}

static void glowPath (juce::Graphics& g, const juce::Path& p, juce::Colour c, float w)
{
    g.setColour (c.withAlpha (0.12f)); g.strokePath (p, juce::PathStrokeType (w * 4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (c.withAlpha (0.25f)); g.strokePath (p, juce::PathStrokeType (w * 2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (c);                   g.strokePath (p, juce::PathStrokeType (w,        juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

static void drawScreen (juce::Graphics& g, juce::Rectangle<float> r, float rad = 5.0f)
{
    g.setColour (juce::Colours::white.withAlpha (0.09f));
    g.fillRoundedRectangle (r.translated (0, 1.0f), rad);
    g.setColour (Pal::screen);
    g.fillRoundedRectangle (r, rad);
    g.setGradientFill (juce::ColourGradient (juce::Colours::black, 0, r.getY(), juce::Colours::transparentBlack, 0, r.getY() + 10.0f, false));
    g.fillRoundedRectangle (r, rad);
    g.setColour (juce::Colours::black);
    g.drawRoundedRectangle (r, rad, 1.0f);
}

static void drawScrew (juce::Graphics& g, juce::Point<float> c, float angle)
{
    const float R = 7.0f;
    juce::ColourGradient gr (juce::Colour (0xff7a7c81), c.x - 1.5f, c.y - 2.5f, juce::Colour (0xff1c1d1f), c.x + R, c.y + R, true);
    gr.addColour (0.6, juce::Colour (0xff3b3c40));
    g.setColour (juce::Colours::black.withAlpha (0.8f));
    g.fillEllipse (c.x - R, c.y - R + 1.0f, 2 * R, 2 * R);
    g.setGradientFill (gr);
    g.fillEllipse (c.x - R, c.y - R, 2 * R, 2 * R);
    juce::Path slot;
    slot.addRoundedRectangle (-5.0f, -1.0f, 10.0f, 2.0f, 1.0f);
    g.setColour (juce::Colour (0xff101012));
    g.fillPath (slot, juce::AffineTransform::rotation (angle).translated (c));
}

static void padlock (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c)
{
    auto body = r.removeFromBottom (r.getHeight() * 0.58f);
    juce::Path shackle;
    shackle.addCentredArc (body.getCentreX(), body.getY(), body.getWidth() * 0.3f, r.getHeight() * 0.85f, 0,
                           -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi, true);
    g.setColour (c);
    g.strokePath (shackle, juce::PathStrokeType (1.4f));
    g.fillRoundedRectangle (body, 1.5f);
}

static constexpr float dialStart = juce::MathConstants<float>::pi * 1.25f, dialEnd = juce::MathConstants<float>::pi * 2.75f;

// ── LookAndFeel: knurled dials + hardware keys ───────────────────────────────
class HardwareLookAndFeel : public juce::LookAndFeel_V4
{
public:
    HardwareLookAndFeel() { setColourScheme (juce::LookAndFeel_V4::getDarkColourScheme()); }

    const juce::Image& knobBody (int D)
    {
        auto& img = bodies[D];
        if (img.isValid()) return img;
        const float sc = 2.0f;
        img = juce::Image (juce::Image::ARGB, (int) (D * sc), (int) (D * sc) + (int) (D * 0.2f * sc), true);
        juce::Graphics g (img);
        g.addTransform (juce::AffineTransform::scale (sc));
        const float R = D * 0.5f;
        const juce::Point<float> c (R, R);
        const float rs = R * 0.705f, rc = R * 0.564f;
        for (int i = 0; i < 6; ++i)
        {
            g.setColour (juce::Colours::black.withAlpha (0.10f));
            const float e = rs + i * 1.2f;
            g.fillEllipse (c.x - e, c.y - e + R * 0.14f, 2 * e, 2 * e);
        }
        juce::Path skirt; skirt.addEllipse (c.x - rs, c.y - rs, 2 * rs, 2 * rs);
        g.setColour (juce::Colour (0xff0d0d0f)); g.fillPath (skirt);
        g.setColour (juce::Colour (0xff303135));
        for (int k = 0; k < 60; ++k)
        {
            juce::Path w;
            const float a0 = k * juce::MathConstants<float>::twoPi / 60.0f, a1 = a0 + juce::MathConstants<float>::twoPi / 120.0f;
            w.addPieSegment (c.x - rs, c.y - rs, 2 * rs, 2 * rs, a0, a1, 0.0f);
            g.fillPath (w);
        }
        g.setColour (juce::Colour (0xff050506)); g.drawEllipse (c.x - rs, c.y - rs, 2 * rs, 2 * rs, 1.0f);
        juce::ColourGradient sh (juce::Colours::white.withAlpha (0.16f), 0, c.y - rs, juce::Colours::black.withAlpha (0.42f), 0, c.y + rs, false);
        sh.addColour (0.38, juce::Colours::transparentWhite);
        g.setGradientFill (sh); g.fillPath (skirt);
        juce::ColourGradient cg (juce::Colour (0xff404145), c.x, c.y - rc * 0.48f, juce::Colour (0xff17181a), c.x, c.y + rc * 1.1f, true);
        cg.addColour (0.52, juce::Colour (0xff26272a));
        g.setGradientFill (cg);
        g.fillEllipse (c.x - rc, c.y - rc, 2 * rc, 2 * rc);
        g.setColour (juce::Colours::white.withAlpha (0.2f));
        g.drawEllipse (c.x - rc + 0.5f, c.y - rc + 0.5f, 2 * rc - 1.0f, 2 * rc - 1.0f, 0.6f);
        g.setColour (juce::Colour (0xff08080a));
        g.drawEllipse (c.x - rc, c.y - rc, 2 * rc, 2 * rc, 1.0f);
        return img;
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider& s) override
    {
        const int D = juce::jmin (w, h);
        const float R = D * 0.5f;
        const juce::Point<float> c ((float) x + w * 0.5f, (float) y + R);
        const auto& props = s.getProperties();
        if (props.contains ("displayPos")) pos = (float) props["displayPos"];
        const int steps = (int) props.getWithDefault ("steps", 0);
        const bool locked = (bool) props.getWithDefault ("locked", false);
        const float angle = startAngle + juce::jlimit (0.0f, 1.0f, pos) * (endAngle - startAngle);
        if (locked) g.beginTransparencyLayer (0.55f);

        const int ticks = steps > 1 ? steps - 1 : 10;
        for (int k = 0; k <= ticks; ++k)
        {
            const float a = startAngle + k * (endAngle - startAngle) / ticks;
            const float sx = std::sin (a), sy = -std::cos (a);
            const bool strong = steps > 1 || k == 0 || k == ticks;
            g.setColour (juce::Colour (0xffd4d6da).withAlpha (strong ? 0.9f : 0.55f));
            g.drawLine (c.x + sx * R * 0.86f, c.y + sy * R * 0.86f, c.x + sx * R * 0.99f, c.y + sy * R * 0.99f, steps > 1 ? 1.6f : 1.3f);
        }
        {
            juce::Path arc;
            arc.addCentredArc (c.x, c.y, R * 0.79f, R * 0.79f, 0, startAngle, angle, true);
            g.setColour (Pal::accent.withAlpha (0.25f));
            g.strokePath (arc, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (Pal::accent);
            g.strokePath (arc, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        const auto& body = knobBody (D);
        g.drawImage (body, juce::Rectangle<float> (c.x - R, c.y - R, (float) D, (float) body.getHeight() / 2.0f));

        const float rc = R * 0.564f;
        const float sx = std::sin (angle), sy = -std::cos (angle);
        g.setColour (juce::Colours::black.withAlpha (0.5f));
        g.drawLine (c.x + sx * rc * 0.2f, c.y + sy * rc * 0.2f + 1.0f, c.x + sx * rc * 0.88f, c.y + sy * rc * 0.88f + 1.0f, D * 0.045f);
        g.setColour (juce::Colour (0xfff4f4f1));
        g.drawLine (c.x + sx * rc * 0.2f, c.y + sy * rc * 0.2f, c.x + sx * rc * 0.88f, c.y + sy * rc * 0.88f, D * 0.045f);
        if (locked)
        {
            g.endTransparencyLayer();
            // padlock badge on the cap
            auto badge = juce::Rectangle<float> (c.x - 9.0f, c.y - 10.0f, 18.0f, 20.0f);
            g.setColour (juce::Colour (0xff17181a).withAlpha (0.85f));
            g.fillEllipse (c.x - 11.0f, c.y - 11.0f, 22.0f, 22.0f);
            padlock (g, badge.reduced (3.5f, 3.0f), Pal::silk);
        }
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        if (b.getProperties().contains ("pill"))
        {
            auto r = b.getLocalBounds().toFloat().reduced (0.5f);
            const bool warnCol = (bool) b.getProperties()["warn"];
            const auto c = warnCol ? Pal::warn : Pal::accent;
            g.setColour (c.withAlpha (b.getToggleState() ? 0.38f : (over ? 0.22f : 0.12f)));   // (a selected tab is lit)
            g.fillRoundedRectangle (r, r.getHeight() / 2);
            g.setColour (c.withAlpha (0.7f));
            g.drawRoundedRectangle (r, r.getHeight() / 2, 1.0f);
            return;
        }
        auto r = b.getLocalBounds().toFloat().reduced (1.0f).withTrimmedBottom (3.0f);
        const bool on = b.getToggleState() || down;
        if (on) r.translate (0.0f, 2.0f);
        const float rad = 6.0f;
        g.setColour (juce::Colours::black);
        g.fillRoundedRectangle (r.translated (0.0f, on ? 1.0f : 3.0f), rad);
        g.setGradientFill (juce::ColourGradient (juce::Colour (over ? 0xff34353a : 0xff2e2f33), 0, r.getY(),
                                                 juce::Colour (0xff1c1d20), 0, r.getBottom(), false));
        g.fillRoundedRectangle (r, rad);
        g.setColour (juce::Colours::white.withAlpha (0.13f));
        g.drawLine (r.getX() + rad, r.getY() + 1.0f, r.getRight() - rad, r.getY() + 1.0f, 1.0f);
        g.setColour (juce::Colour (0xff050506));
        g.drawRoundedRectangle (r, rad, 1.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool down) override
    {
        if (b.getProperties().contains ("pill"))
        {
            const bool warnCol = (bool) b.getProperties()["warn"];
            float pf = 11.0f;   // 1.5: shrink to fit, never spill out of the pill
            while (pf > 7.5f && textWidth (Fonts::led (pf, 0.06f), b.getButtonText()) > b.getWidth() - 10.0f) pf -= 0.5f;
            g.setFont (Fonts::led (pf, 0.06f));
            g.setColour (warnCol ? Pal::warn : Pal::accent);
            g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (4, 0), juce::Justification::centred, 1, 0.9f);
            return;
        }
        const bool locked = (bool) b.getProperties().getWithDefault ("locked", false);
        const bool on  = b.getToggleState() && ! locked;
        const bool lit = on || ((bool) b.getProperties().getWithDefault ("lit", false) && ! locked);
        auto r = b.getLocalBounds().toFloat().reduced (1.0f).withTrimmedBottom (3.0f);
        if (on || down) r.translate (0.0f, 2.0f);
        const bool small = r.getHeight() < 34.0f;
        // 1.5: keys under 30 px tall (SLICES / RHYTHM, BPM +/-) show their lamp as a dot at the left, so the label has room.
        const bool tiny = r.getHeight() < 27.0f;

        const float lw = small ? 20.0f : 30.0f, lh = small ? 3.0f : 4.0f;
        auto lamp = tiny ? juce::Rectangle<float> (r.getX() + 7.0f, r.getCentreY() - 2.5f, 5.0f, 5.0f)
                         : juce::Rectangle<float> (r.getCentreX() - lw / 2, r.getY() + (small ? 6.0f : 9.0f), lw, lh);
        const bool showLamp = ! tiny || lit || (bool) b.getProperties().getWithDefault ("lamp", false);
        if (lit)
        {
            g.setColour (Pal::accent.withAlpha (0.25f));
            g.fillRoundedRectangle (lamp.expanded (3.0f, 2.5f), 3.0f);
            g.setColour (Pal::accent);
        }
        else g.setColour (Pal::lampOff);
        if (showLamp) g.fillRoundedRectangle (lamp, juce::jmin (lh, lamp.getHeight()) / 2);

        if (locked)
            padlock (g, { r.getRight() - 17.0f, r.getY() + 6.0f, 9.0f, 11.0f }, Pal::silkLo);
        auto textR = tiny ? r.withTrimmedLeft (showLamp ? 14.0f : 4.0f).withTrimmedRight (4.0f) : r.withTrimmedTop (lamp.getBottom() - r.getY());
        float fs = small ? 12.0f : 14.5f;   // shrink long labels (STUTTER HOUSE) to fit the key, in width and height
        fs = juce::jmin (fs, textR.getHeight() * 0.95f);
        while (fs > 8.0f && textWidth (Fonts::silkSemi (fs, fs < 13.0f ? 0.08f : 0.14f), b.getButtonText()) > textR.getWidth() - 8.0f) fs -= 0.5f;
        g.setFont (Fonts::silkSemi (fs, fs < 13.0f ? 0.08f : 0.14f));
        g.setColour (on ? juce::Colour (0xfff2f2ef) : Pal::silkMid.withAlpha (b.isEnabled() ? 1.0f : 0.5f));
        g.drawFittedText (b.getButtonText(), textR.toNearestInt(), juce::Justification::centred, 1, 0.85f);
    }

    // ── menus (1.7: AutoDrums' Look.h menu style, in AutoChop pink): dark panel, condensed type, lit lamp = current ──
    juce::Font getPopupMenuFont() override { return Fonts::silkSemi (16.0f, 0.06f); }
    int getPopupMenuBorderSize() override { return 6; }
    void drawPopupMenuBackground (juce::Graphics& g, int w, int h) override
    {
        g.fillAll (Pal::panelBot);
        g.setColour (Pal::lampOff);
        g.drawRect (0, 0, w, h, 1);
    }
    void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int, int& idealW, int& idealH) override
    {
        if (isSeparator) { idealW = 50; idealH = 9; return; }
        idealH = 28;
        idealW = (int) std::ceil (juce::GlyphArrangement::getStringWidth (getPopupMenuFont(), text)) + 60;
    }
    void drawPopupMenuSectionHeader (juce::Graphics& g, const juce::Rectangle<int>& area, const juce::String& name) override
    {
        g.setFont (Fonts::silkBold (12.5f, 0.22f));
        g.setColour (Pal::silkLo);
        g.drawFittedText (name.toUpperCase(), area.withTrimmedLeft (14).withTrimmedBottom (3), juce::Justification::bottomLeft, 1);
    }
    void drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator, bool isActive, bool isHighlighted,
                            bool isTicked, bool hasSubMenu, const juce::String& text, const juce::String& shortcut,
                            const juce::Drawable*, const juce::Colour* textColour) override
    {
        if (isSeparator)
        {
            g.setColour (Pal::lampOff);
            g.fillRect (area.reduced (10, 0).withHeight (1).withCentre (area.getCentre()));
            return;
        }
        auto r = area.toFloat().reduced (4.0f, 1.0f);
        const bool hot = isHighlighted && isActive;
        if (hot)
        {
            g.setColour (Pal::accent.withAlpha (0.13f));
            g.fillRoundedRectangle (r, 4.0f);
            g.setColour (Pal::accent.withAlpha (0.8f));
            g.fillRoundedRectangle (r.withWidth (3.0f), 1.5f);
        }
        if (isTicked)   // the current one: a lit lamp
        {
            const auto c = juce::Point<float> (r.getX() + 13.0f, r.getCentreY());
            g.setColour (Pal::accent.withAlpha (0.3f)); g.fillEllipse (c.x - 5.0f, c.y - 5.0f, 10.0f, 10.0f);
            g.setColour (Pal::accent);                  g.fillEllipse (c.x - 3.0f, c.y - 3.0f, 6.0f, 6.0f);
        }
        juce::Colour col = ! isActive ? Pal::silkLo.withAlpha (0.55f)
                         : hot ? Pal::silk
                         : isTicked ? Pal::accent
                         : (textColour != nullptr ? *textColour : Pal::silkMid);
        g.setColour (col);
        g.setFont (getPopupMenuFont());
        auto t = r.withTrimmedLeft (26.0f).withTrimmedRight (hasSubMenu ? 22.0f : 10.0f);
        g.drawFittedText (text, t.toNearestInt(), juce::Justification::centredLeft, 1, 0.85f);
        if (shortcut.isNotEmpty())
        {
            g.setColour (Pal::silkLo);
            g.drawText (shortcut, t, juce::Justification::centredRight);
        }
        if (hasSubMenu)
        {
            const float x = r.getRight() - 14.0f, y = r.getCentreY();
            juce::Path chev;
            chev.startNewSubPath (x - 2.5f, y - 4.5f); chev.lineTo (x + 2.0f, y); chev.lineTo (x - 2.5f, y + 4.5f);
            g.setColour (hot ? Pal::accent : Pal::silkLo);
            g.strokePath (chev, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    }

private:
    std::map<int, juce::Image> bodies;
};

// ── SegmentControl ────────────────────────────────────────────────────────────
SegmentControl::SegmentControl (juce::RangedAudioParameter& param, juce::StringArray labels)
    : attachment (param, [this] (float v) { showValue ((int) std::round (v)); })
{
    for (int i = 0; i < labels.size(); ++i)
    {
        auto* b = buttons.add (new juce::TextButton (labels[i]));
        b->onClick = [this, i]
        {
            if (i != shown && onBeforePick) onBeforePick();
            attachment.setValueAsCompleteGesture ((float) i);
            showValue (i);
            if (onPick) onPick (i);
        };
        addAndMakeVisible (b);
    }
    attachment.sendInitialUpdate();
}

void SegmentControl::showValue (int v)
{
    shown = v;
    for (int i = 0; i < buttons.size(); ++i)
        if (buttons[i]->getToggleState() != (i == v)) buttons[i]->setToggleState (i == v, juce::dontSendNotification);
}

void SegmentControl::resized()
{
    auto r = getLocalBounds();
    const int cols = buttons.size();
    const int w = (r.getWidth() - gap * (cols - 1)) / juce::jmax (1, cols);
    for (int i = 0; i < cols; ++i)
        buttons[i]->setBounds (r.getX() + i * (w + gap), r.getY(), i == cols - 1 ? r.getRight() - (r.getX() + i * (w + gap)) : w, r.getHeight());
}

// ── ProPanel ──────────────────────────────────────────────────────────────────
static void styleBox (juce::TextEditor& t, const juce::String& placeholder)
{
    t.setColour (juce::TextEditor::backgroundColourId, Pal::screen);
    t.setColour (juce::TextEditor::textColourId, Pal::accent);
    t.setColour (juce::TextEditor::outlineColourId, Pal::lampOff);
    t.setColour (juce::TextEditor::focusedOutlineColourId, Pal::accent);
    t.setColour (juce::CaretComponent::caretColourId, Pal::accent);
    t.setFont (Fonts::led (15.0f, 0.02f));
    t.setTextToShowWhenEmpty (placeholder, Pal::silkLo);
    t.setIndents (10, 10);
    t.setSelectAllWhenFocused (true);
}

ProPanel::ProPanel (AutoChopAudioProcessor& p) : proc (p)
{
    styleBox (emailBox, "you@email.com");
    styleBox (keyBox, "99HZ-...");
    subscribe.setColour (juce::ToggleButton::textColourId, Pal::silkMid);
    subscribe.setColour (juce::ToggleButton::tickColourId, Pal::accent);
    subscribe.setColour (juce::ToggleButton::tickDisabledColourId, Pal::silkLo);
    for (auto* c : std::initializer_list<juce::Component*> { &emailBox, &keyBox, &subscribe, &trialButton, &unlockButton, &buyButton, &closeButton,
                                                             &activateButton, &moveButton })
        addAndMakeVisible (c);
    activateButton.getProperties().set ("lit", true);
    buyButton.getProperties().set ("lit", true);
    trialButton.getProperties().set ("lit", true);

    closeButton.onClick = [this] { setVisible (false); };
    buyButton.onClick = [] { juce::URL (ac::buyUrl).launchInDefaultBrowser(); };
    // UNLOCK: a trial key is saved at once; a pro key activates this computer first (needs the internet once).
    unlockButton.onClick = [this]
    {
        busy = true; message = "ACTIVATING..."; messageIsError = false; refresh();
        juce::Component::SafePointer<ProPanel> safe (this);
        proc.licence.unlock (keyBox.getText(), [safe] (hz::LicenceInfo info, juce::String error)
        {
            if (safe == nullptr) return;
            if (error.isEmpty() && info.unlocked()) safe->keyBox.clear();
            safe->licenceResult (error, info.kind == hz::LicenceInfo::pro ? "AUTOCHOP UNLOCKED. THANK YOU!" : "TRIAL UNLOCKED");
        });
    };
    activateButton.onClick = [this]
    {
        busy = true; message = "ACTIVATING..."; messageIsError = false; refresh();
        juce::Component::SafePointer<ProPanel> safe (this);
        proc.licence.activate ([safe] (hz::LicenceInfo, juce::String error)
        {
            if (safe != nullptr) safe->licenceResult (error, "ACTIVATED. THANK YOU!");
        });
    };
    moveButton.onClick = [this]
    {
        busy = true; message = "MOVING..."; messageIsError = false; refresh();
        juce::Component::SafePointer<ProPanel> safe (this);
        proc.licence.deactivate ([safe] (hz::LicenceInfo, juce::String error)
        {
            if (safe != nullptr) safe->licenceResult (error, "DONE. PASTE YOUR KEY ON THE OTHER COMPUTER");
        });
    };
    trialButton.onClick = [this]
    {
        const auto email = emailBox.getText().trim();
        if (! email.containsChar ('@') || ! email.fromFirstOccurrenceOf ("@", false, false).containsChar ('.'))
        {
            message = "ENTER YOUR EMAIL TO START THE TRIAL"; messageIsError = true; refresh(); return;
        }
        busy = true; message = "STARTING YOUR TRIAL..."; messageIsError = false; refresh();
        juce::Component::SafePointer<ProPanel> safe (this);
        proc.licence.requestTrial (email, subscribe.getToggleState(), [safe] (hz::LicenceInfo info, juce::String error)
        {
            if (safe == nullptr) return;
            safe->busy = false;
            if (info.unlocked())
            {
                safe->proc.setLicenceInfo (info);
                safe->message = "UNLOCKED FOR 7 DAYS. YOUR KEY IS ON ITS WAY BY EMAIL.";
                safe->messageIsError = false;
                if (safe->onLicenceChanged) safe->onLicenceChanged();
            }
            else { safe->message = error.toUpperCase(); safe->messageIsError = true; }
            safe->refresh();
        });
    };
}

// After any licence request: re-read what's saved (the truth for this instance), then say how it went.
void ProPanel::licenceResult (const juce::String& error, const juce::String& okMessage)
{
    busy = false;
    proc.setLicenceInfo (proc.licence.check());
    message = error.isNotEmpty() ? error.toUpperCase() : okMessage;
    messageIsError = error.isNotEmpty();
    if (onLicenceChanged) onLicenceChanged();
    refresh();
}

void ProPanel::setMessage (const juce::String& text, bool isError)
{
    message = text; messageIsError = isError;
    refresh();
}

void ProPanel::licenceChanged()
{
    if (isVisible()) refresh();
}

void ProPanel::show (const juce::String& why)
{
    reason = why; message = {}; messageIsError = false;
    refresh();
    setVisible (true);
    toFront (true);
}

juce::Rectangle<int> ProPanel::card() const { return getLocalBounds().withSizeKeepingCentre (600, 456); }

void ProPanel::refresh()
{
    const auto k = proc.licenceInfo.kind;
    const bool canTrial = k == hz::LicenceInfo::none || k == hz::LicenceInfo::invalid;
    const bool isPro = k == hz::LicenceInfo::pro;
    const bool needsAct = k == hz::LicenceInfo::needsActivation;
    emailBox.setVisible (canTrial); subscribe.setVisible (canTrial); trialButton.setVisible (canTrial);
    keyBox.setVisible (! isPro && ! needsAct); unlockButton.setVisible (! isPro && ! needsAct); buyButton.setVisible (! isPro && ! needsAct);
    activateButton.setVisible (needsAct); moveButton.setVisible (isPro);
    for (auto* b : { &trialButton, &unlockButton, &activateButton, &moveButton }) b->setEnabled (! busy);
    getProperties().set ("hzMessage", message);
    trialButton.setButtonText (busy ? "STARTING..." : "START 7-DAY FREE TRIAL");
    resized();
    repaint();
}

void ProPanel::resized()
{
    const auto c = card();
    const int x = c.getX() + 36, w = c.getWidth() - 72;
    emailBox.setBounds (x, c.getY() + 222, w - 232, 38);
    trialButton.setBounds (x + w - 220, c.getY() + 218, 220, 46);
    subscribe.setBounds (x - 4, c.getY() + 264, 260, 24);
    keyBox.setBounds (x, c.getY() + 320, w - 232, 38);
    unlockButton.setBounds (x + w - 220, c.getY() + 316, 220, 46);
    buyButton.setBounds (x, c.getBottom() - 62, 220, 46);
    closeButton.setBounds (x + w - 120, c.getBottom() - 62, 120, 46);
    activateButton.setBounds (x, c.getY() + 218, 280, 46);
    moveButton.setBounds (x, c.getBottom() - 62, 270, 46);
}

void ProPanel::mouseDown (const juce::MouseEvent& e)
{
    if (! card().contains (e.getPosition())) setVisible (false);
}

void ProPanel::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black.withAlpha (0.62f));
    const auto c = card().toFloat();
    g.setColour (juce::Colours::black.withAlpha (0.6f));
    g.fillRoundedRectangle (c.translated (0, 8.0f).expanded (4.0f), 12.0f);
    g.setGradientFill (juce::ColourGradient (Pal::panelTop.brighter (0.04f), 0, c.getY(), Pal::panelBot, 0, c.getBottom(), false));
    g.fillRoundedRectangle (c, 10.0f);
    g.setColour (juce::Colours::white.withAlpha (0.12f));
    g.drawRoundedRectangle (c.reduced (0.5f), 10.0f, 1.0f);

    const float x = c.getX() + 36.0f, w = c.getWidth() - 72.0f;
    g.setFont (Fonts::silkSemi (12.0f, 0.34f));
    g.setColour (juce::Colour (0xffa9adb3));
    g.drawText ("99HERTZ", juce::Rectangle<float> (x, c.getY() + 24.0f, w, 14.0f), juce::Justification::centredLeft);
    const auto titleFont = Fonts::silkBold (28.0f, 0.06f);
    g.setFont (titleFont);
    g.setColour (Pal::silk);
    g.drawText ("AUTO", juce::Rectangle<float> (x, c.getY() + 38.0f, w, 34.0f), juce::Justification::centredLeft);
    g.setColour (Pal::accent);
    g.drawText ("CHOP", juce::Rectangle<float> (x + textWidth (titleFont, "AUTO") + 2.0f, c.getY() + 38.0f, 120.0f, 34.0f), juce::Justification::centredLeft);

    const auto k = proc.licenceInfo.kind;
    juce::String sub = reason;
    if (k == hz::LicenceInfo::trial)             sub = "FREE TRIAL: " + proc.licenceInfo.daysLeftText();
    else if (k == hz::LicenceInfo::trialExpired) sub = "YOUR FREE TRIAL HAS ENDED";
    else if (proc.licenceInfo.isProKey())          sub = proc.licenceInfo.licensedText();
    else if (sub.isEmpty())                      sub = "TRY AUTOCHOP FREE FOR 7 DAYS";
    g.setFont (Fonts::led (14.0f, 0.08f));
    glowText (g, sub, { x, c.getY() + 78.0f, w, 18.0f }, juce::Justification::centredLeft, k == hz::LicenceInfo::trialExpired ? Pal::warn : Pal::accent);

    const char* feats[] = { "Drop in a vocal (or RECORD it from your track): it slices it",
                            "16 chop styles, from stutter house to jersey club",
                            "Locks to your DAW tempo, with swing, gate and space",
                            "Drag the result into your track as audio" };
    g.setFont (Fonts::silkMed (16.0f, 0.03f));
    for (int i = 0; i < 4; ++i)
    {
        const float y = c.getY() + 106.0f + i * 22.0f;
        g.setColour (Pal::accent);
        g.fillEllipse (x + 1.0f, y + 7.0f, 6.0f, 6.0f);
        g.setColour (Pal::silk);
        g.drawText (feats[i], juce::Rectangle<float> (x + 16.0f, y, w - 16.0f, 20.0f), juce::Justification::centredLeft);
    }

    g.setFont (Fonts::silkSemi (12.5f, 0.16f));
    g.setColour (Pal::silkMid);
    if (k == hz::LicenceInfo::none || k == hz::LicenceInfo::invalid)
        g.drawText ("NO CARD NEEDED. IT STAYS SILENT UNTIL THE TRIAL OR A KEY IS ACTIVE.", juce::Rectangle<float> (x, c.getY() + 200.0f, w, 14.0f), juce::Justification::centredLeft);
    if (k == hz::LicenceInfo::needsActivation)
        g.drawText ("YOUR KEY IS SAVED. ONE CLICK TO ACTIVATE THIS COMPUTER.", juce::Rectangle<float> (x, c.getY() + 200.0f, w, 14.0f), juce::Justification::centredLeft);
    if (! proc.licenceInfo.isProKey())
        g.drawText ("ALREADY BOUGHT IT? PASTE YOUR KEY", juce::Rectangle<float> (x, c.getY() + 302.0f, w, 14.0f), juce::Justification::centredLeft);

    if (message.isNotEmpty())
    {
        const bool longMsg = message.length() > 70;   // e.g. the server's "already in use on <computer>" message
        g.setFont (Fonts::led (longMsg ? 11.5f : 13.0f, 0.04f));
        g.setColour (messageIsError ? Pal::warn : Pal::accent);
        g.drawFittedText (message, juce::Rectangle<int> ((int) x, (int) c.getBottom() - (longMsg ? 93 : 86), (int) w, longMsg ? 30 : 18),
                          juce::Justification::centredLeft, longMsg ? 2 : 1);
    }
}

// ── Chop display (waveform + slices + pattern lane) ───────────────────────────
void ChopDisplay::buildPeaks (const ac::Snapshot& s, int width)
{
    peaksFor = s.source.get(); peaksWidth = width;
    const auto& b = s.source->buf;
    const int total = b.getNumSamples(), ch = b.getNumChannels();
    const int v0 = juce::jmax (0, s.slices.front().start - total / 50), v1 = juce::jmin (total, s.slices.back().end + total / 50);
    peaksFrom = v0;
    const int n = juce::jmax (1, v1 - v0);
    pMin.assign ((size_t) width, 0.0f); pMax.assign ((size_t) width, 0.0f);
    for (int x = 0; x < width; ++x)
    {
        const int a = v0 + (int) ((juce::int64) n * x / width), e = juce::jmax (a + 1, v0 + (int) ((juce::int64) n * (x + 1) / width));
        float lo = 0.0f, hi = 0.0f;
        for (int i = a; i < juce::jmin (total, e); ++i)
        {
            float v = 0.0f;
            for (int c = 0; c < ch; ++c) v += b.getSample (c, i);
            v /= (float) ch;
            lo = juce::jmin (lo, v); hi = juce::jmax (hi, v);
        }
        pMin[(size_t) x] = lo; pMax[(size_t) x] = hi;
    }
}

static void pill (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& t, bool hot, bool enabled = true)
{
    const auto c = Pal::accent.withAlpha (enabled ? 1.0f : 0.35f);
    g.setColour (c.withAlpha (hot ? 0.25f : 0.1f));
    g.fillRoundedRectangle (r, r.getHeight() / 2);
    g.setColour (c.withAlpha (enabled ? 0.75f : 0.3f));
    g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() / 2, 1.0f);
    g.setFont (Fonts::led (11.0f, 0.06f));
    g.setColour (c);
    g.drawText (t, r, juce::Justification::centred, false);
}

int ChopDisplay::brush() const
{
    const auto s = proc.getSnapshot();
    if (s == nullptr || s->slices.empty()) return 0;
    if (brushSlice >= 0 && brushSlice < (int) s->slices.size()) return brushSlice;
    // Default: the slice the pattern uses most (its hook).
    std::vector<int> n (s->slices.size(), 0);
    for (auto& e : s->pattern.events) if (e.slice >= 0 && e.slice < (int) n.size()) ++n[(size_t) e.slice];
    return (int) (std::max_element (n.begin(), n.end()) - n.begin());
}

void ChopDisplay::selectEvent (int idx)
{
    const auto s = proc.getSnapshot();
    selectOnlyTick (s != nullptr && idx >= 0 && idx < (int) s->pattern.events.size() ? s->pattern.events[(size_t) idx].tick : -1);
}

std::vector<int> ChopDisplay::selectedIndices() const
{
    std::vector<int> out;
    const auto s = proc.getSnapshot();
    if (s == nullptr) return out;
    const auto& ev = s->pattern.events;
    for (size_t k = 0; k < ev.size(); ++k) if (ev[k].tick == selectedTick) out.push_back ((int) k);
    if (out.empty()) return out;   // (no primary chop: nothing is selected)
    for (size_t k = 0; k < ev.size(); ++k)
        if (ev[k].tick != selectedTick && std::find (selTicks.begin(), selTicks.end(), ev[k].tick) != selTicks.end()) out.push_back ((int) k);
    return out;
}

void ChopDisplay::toggleTick (int tick)
{
    if (selectedTick >= 0 && std::find (selTicks.begin(), selTicks.end(), selectedTick) == selTicks.end()) selTicks.push_back (selectedTick);
    const auto it = std::find (selTicks.begin(), selTicks.end(), tick);
    if (it != selTicks.end())
    {
        if (selTicks.size() > 1)   // (the last selected chop stays selected)
        {
            selTicks.erase (it);
            if (selectedTick == tick) selectedTick = selTicks.back();
        }
    }
    else { selTicks.push_back (tick); selectedTick = tick; }
    repaint();
}

void ChopDisplay::selectAll()
{
    const auto s = proc.getSnapshot();
    if (s == nullptr || s->pattern.events.empty()) return;
    selTicks.clear();
    for (auto& e : s->pattern.events) selTicks.push_back (e.tick);
    if (! isSelectedTick (selectedTick) || selectedTick < 0) selectedTick = selTicks.front();
    repaint();
}

int ChopDisplay::sampleAt (float x) const
{
    return viewFrom + (int) std::llround ((double) (x - waveR.getX()) / juce::jmax (1.0f, waveR.getWidth()) * viewLen);
}

ChopDisplay::Hit ChopDisplay::hitTest (juce::Point<float> pt) const
{
    Hit h;
    const auto s = proc.getSnapshot();
    if (s == nullptr || ! s->hasAudio()) return h;
    if (minusR.contains (pt)) { h.zone = pillMinus; return h; }
    if (plusR.contains (pt))  { h.zone = pillPlus; return h; }
    juce::ignoreUnused (undoR);
    if (waveR.expanded (0.0f, 6.0f).contains (pt))
    {
        int best = -1; float bd = 5.0f;
        for (size_t i = 0; i < markerX.size(); ++i)
            if (std::abs (markerX[i] - pt.x) <= bd) { bd = std::abs (markerX[i] - pt.x); best = (int) i; }
        if (best >= 0) { h.zone = marker; h.index = best; return h; }
        h.zone = wave;
        const int smp = sampleAt (pt.x);
        for (size_t i = 0; i < s->slices.size(); ++i)
            if (smp >= s->slices[i].start && smp < s->slices[i].end) h.index = (int) i;
        return h;
    }
    if (laneR.expanded (0.0f, 4.0f).contains (pt))
    {
        const auto& pat = s->pattern;
        const float swing = proc.apvts.getRawParameterValue ("swing")->load();
        const float gate = proc.apvts.getRawParameterValue ("gate")->load();
        const float totalBeats = (float) pat.bars * 4.0f;
        // On a chop block?
        for (int i = (int) pat.events.size(); --i >= 0;)
        {
            const auto& e = pat.events[(size_t) i];
            const float x0 = laneR.getX() + (float) ac::tickToBeats (e.tick, swing) / totalBeats * laneR.getWidth();
            const float w = juce::jmax (6.0f, (float) e.len * gate / 100.0f / (float) pat.lengthTicks() * laneR.getWidth());
            if (pt.x >= x0 && pt.x < x0 + w) { h.zone = chop; h.index = i; break; }
        }
        h.step = juce::jlimit (0, laneSteps - 1, (int) std::floor ((pt.x - laneR.getX()) / laneR.getWidth() * laneSteps));
        if (h.zone != chop) { h.zone = lane; const int e = ac::eventAtStep (pat, h.step); if (e >= 0) { h.zone = chop; h.index = e; } }
        return h;
    }
    return h;
}

void ChopDisplay::mouseMove (const juce::MouseEvent& e)
{
    const auto h = hitTest (e.position);
    if (h.zone != hover.zone || h.index != hover.index || h.step != hover.step) { hover = h; repaint(); }
    setMouseCursor (h.zone == marker ? juce::MouseCursor::LeftRightResizeCursor
                    : (h.zone == none ? juce::MouseCursor::NormalCursor : juce::MouseCursor::PointingHandCursor));
}

void ChopDisplay::mouseExit (const juce::MouseEvent&) { hover = {}; repaint(); }

void ChopDisplay::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    press = hitTest (e.position);
    dragStarted = false;
    auto msg = [this] (const juce::String& t, bool err = false) { if (onMessage) onMessage (t, err); };
    const auto s = proc.getSnapshot();
    if (s == nullptr || ! s->hasAudio()) return;
    const bool right = e.mods.isPopupMenu();
    switch (press.zone)
    {
        case pillMinus: if (proc.setSliceCount ((int) s->slices.size() - 1)) msg (juce::String ((int) proc.getSnapshot()->slices.size()) + " SLICES: NEW PATTERN"); break;
        case pillPlus:  if (proc.setSliceCount ((int) s->slices.size() + 1)) msg (juce::String ((int) proc.getSnapshot()->slices.size()) + " SLICES: NEW PATTERN");
                        else msg ("NO MORE ROOM TO SLICE", true); break;
        case pillUndo:  if (proc.undo()) msg ("UNDONE"); else msg ("NOTHING TO UNDO", true); break;
        case marker:
            if (right) { if (proc.removeMarker (press.index)) msg ("SLICE LINE REMOVED"); press = {}; }
            break;
        case wave:
            if (right)
            {
                const int smp = sampleAt (e.position.x);
                juce::PopupMenu m;
                m.setLookAndFeel (&getLookAndFeel());
                m.addItem (1, "Add a slice line here");
                m.addItem (2, "Back to auto slices");
                m.addItem (3, "Undo", proc.canUndo());
                juce::Component::SafePointer<ChopDisplay> safe (this);
                m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(), [safe, smp] (int r)
                {
                    if (safe == nullptr) return;
                    if (r == 1) safe->proc.addMarker (smp);
                    if (r == 2) safe->proc.resetSlices();
                    if (r == 3) safe->proc.undo();
                });
            }
            else if (press.index >= 0) { brushSlice = press.index; proc.audition (press.index); }
            break;
        case chop:
            if (right)
            {
                const int idx = press.index, step = s->pattern.events[(size_t) idx].tick / ac::ticksPerStep;
                const bool locked = s->pattern.events[(size_t) idx].locked;
                selectOnlyTick (s->pattern.events[(size_t) idx].tick);
                juce::PopupMenu m;
                m.setLookAndFeel (&getLookAndFeel());
                m.addItem (1, "Change its slice, pitch, length...");
                m.addItem (2, locked ? "Unlock" : "Lock (CHOP / SLICES / RHYTHM leave it alone)");
                m.addSeparator();
                m.addItem (3, "Remove");
                juce::Component::SafePointer<ChopDisplay> safe (this);
                m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(), [safe, idx, step, locked] (int r)
                {
                    if (safe == nullptr) return;
                    if (r == 1 && safe->onOpenChop) safe->onOpenChop();
                    if (r == 2) safe->proc.editChop (idx, [locked] (ac::Event& e) { e.locked = ! locked; });
                    if (r == 3) { safe->proc.removeChops (step); safe->selectOnlyTick (-1); }
                    safe->repaint();
                });
                press = {};
            }
            else
            {
                const int t = s->pattern.events[(size_t) press.index].tick;
                if (e.mods.isShiftDown() || addMode) { toggleTick (t); press = {}; }   // 1.8: building a selection (no drag)
                else if (isSelectedTick (t) && selTicks.size() > 1) selectedTick = t;   // a selected chop: the group stays
                else selectOnlyTick (t);
            }
            break;
        case lane:
            if (! right && proc.addChop (press.step, brush()))
            {
                selectOnlyTick (press.step * ac::ticksPerStep);
                proc.audition (brush());
            }
            break;
        case none: if (onCloseChop) onCloseChop(); break;
        default: break;
    }
    repaint();
}

void ChopDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (e.getDistanceFromDragStart() < 3 && ! dragStarted) return;
    if (press.zone == marker)
    {
        proc.moveMarker (press.index, sampleAt (e.position.x), ! dragStarted);
        dragStarted = true;
        repaint();
    }
    else if (press.zone == chop)
    {
        const auto s = proc.getSnapshot();
        int idx = -1;
        for (size_t k = 0; k < s->pattern.events.size(); ++k) if (s->pattern.events[k].tick == selectedTick) idx = (int) k;
        const int step = juce::jlimit (0, laneSteps - 1, (int) std::floor ((e.position.x - laneR.getX()) / laneR.getWidth() * laneSteps));
        if (idx >= 0 && proc.moveChop (idx, step, ! dragStarted))
        {
            dragStarted = true;
            const int old = selectedTick;
            selectedTick = step * ac::ticksPerStep + selectedTick % ac::ticksPerStep;
            for (auto& t : selTicks) if (t == old) t = selectedTick;
        }
        repaint();
    }
}

void ChopDisplay::mouseUp (const juce::MouseEvent&) { press = {}; dragStarted = false; }

void ChopDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    const auto h = hitTest (e.position);
    auto msg = [this] (const juce::String& t, bool err = false) { if (onMessage) onMessage (t, err); };
    if (h.zone == marker) { if (proc.removeMarker (h.index)) msg ("SLICE LINE REMOVED"); }
    else if (h.zone == wave)
    {
        const int idx = proc.addMarker (sampleAt (e.position.x));
        if (idx >= 0) { brushSlice = idx; msg ("SLICE LINE ADDED"); }
        else msg ("TOO CLOSE TO ANOTHER LINE", true);
    }
    else if (h.zone == chop)
    {
        const auto s = proc.getSnapshot();
        const int t = h.index >= 0 && h.index < (int) s->pattern.events.size() ? s->pattern.events[(size_t) h.index].tick : -1;
        if (isSelectedTick (t) && selTicks.size() > 1) selectedTick = t;   // 1.8: opens the whole selection
        else if (! e.mods.isShiftDown() && ! addMode) selectEvent (h.index);
        if (onOpenChop) onOpenChop();
    }
    repaint();
}

bool ChopDisplay::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::escapeKey) { if (onCloseChop) onCloseChop(); return true; }
    if ((k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) && selectedTick >= 0)
    {
        proc.removeChopsAt (selectedIndices());
        selectOnlyTick (-1);
        repaint();
        return true;
    }
    if (k.getModifiers().isCommandDown() && (k.getKeyCode() == 'Z' || k.getKeyCode() == 'z'))
    {
        if (k.getModifiers().isShiftDown()) proc.redo(); else proc.undo();
        repaint();
        return true;
    }
    return false;
}

void ChopDisplay::paint (juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();
    drawScreen (g, area);
    if (dragHover)
    {
        g.setColour (Pal::accent.withAlpha (0.8f));
        g.drawRoundedRectangle (area.reduced (2.0f), 5.0f, 2.0f);
    }
    const auto s = proc.getSnapshot();
    auto in = area.reduced (16.0f, 10.0f);
    auto head = in.removeFromTop (16.0f);
    minusR = plusR = undoR = waveR = laneR = {};
    markerX.clear();

    const int gs = proc.grabState.load();
    const bool grabbing = gs == AutoChopAudioProcessor::grabArmed || gs == AutoChopAudioProcessor::grabRecording;
    if (grabbing)
    {
        const bool rec = gs == AutoChopAudioProcessor::grabRecording;
        const int gb = proc.grabBarsUi.load();
        const juce::String bars = juce::String (gb) + (gb == 1 ? " BAR" : " BARS");
        g.setFont (Fonts::led (12.0f, 0.14f));
        glowText (g, "RECORD FROM THE SIDE CHAIN", head, juce::Justification::centredLeft, Pal::accent.withAlpha (0.55f));
        g.setFont (Fonts::led (26.0f, 0.08f));
        glowText (g, rec ? "RECORDING... " + bars : juce::String ("WAITING FOR THE NEXT BAR"), in.withTrimmedBottom (40.0f), juce::Justification::centred, Pal::accent);
        g.setFont (Fonts::led (13.0f, 0.1f));
        glowText (g, rec ? juce::String ("KEEP IT PLAYING") : juce::String (proc.uiPlaying.load() ? "IT STARTS ON THE NEXT BAR LINE" : "PRESS PLAY IN YOUR DAW"),
                  in.withTrimmedTop (30.0f).withTrimmedBottom (20.0f), juce::Justification::centred, Pal::accent.withAlpha (0.6f));
        auto bar = juce::Rectangle<float> (in.getX() + in.getWidth() * 0.2f, in.getBottom() - 26.0f, in.getWidth() * 0.6f, 6.0f);
        g.setColour (Pal::accent.withAlpha (0.18f)); g.fillRoundedRectangle (bar, 3.0f);
        g.setColour (Pal::accent); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, proc.grabProgress.load())), 3.0f);
        return;
    }
    if (s == nullptr || ! s->hasAudio())
    {
        g.setFont (Fonts::led (12.0f, 0.14f));
        glowText (g, "NO LOOP LOADED", head, juce::Justification::centredLeft, Pal::accent.withAlpha (0.55f));
        g.setFont (Fonts::led (26.0f, 0.08f));
        glowText (g, dragHover ? "DROP IT" : "DROP A VOCAL LOOP HERE", in.withTrimmedBottom (24.0f), juce::Justification::centred, Pal::accent);
        g.setFont (Fonts::led (13.0f, 0.1f));
        {   // 1.6: Sam's line
            const juce::String hint = "DROP A VOCAL HERE: FROM FINDER, YOUR DAW'S BROWSER OR A CLIP, OR USE RECORD / SIDE CHAIN TO GRAB IT FROM A TRACK";
            float hf = 13.0f;
            while (hf > 9.5f && textWidth (Fonts::led (hf, 0.1f), hint) > in.getWidth() - 20.0f) hf -= 0.5f;
            g.setFont (Fonts::led (hf, 0.1f));
            glowText (g, hint, in.withTrimmedTop (60.0f), juce::Justification::centred, Pal::accent.withAlpha (0.6f));
        }
        return;
    }

    const auto& pat = s->pattern;
    const float swing = proc.apvts.getRawParameterValue ("swing")->load();
    const float gate = proc.apvts.getRawParameterValue ("gate")->load();
    const int evIdx = proc.uiEvent.load();
    const int curSlice = evIdx >= 0 && evIdx < (int) pat.events.size() ? pat.events[(size_t) evIdx].slice : -1;
    const bool curWord = curSlice >= 0 && pat.events[(size_t) evIdx].word && s->mixed();   // 1.8 MIXED: a word chop lights its whole word
    auto wordOfSlice = [&] (int i) { return s->mixed() && i >= 0 && i < (int) s->wordOf.size() ? s->wordOf[(size_t) i] : -1; };
    const int brushNow = brush();

    // Header: [-] N SLICES [+]   STYLE   BARS   #seed  ...  [UNDO]  HOST BPM / hint
    g.setFont (Fonts::led (12.0f, 0.12f));
    minusR = { head.getX(), head.getY(), 22.0f, 16.0f };
    const juce::String count = juce::String ((int) s->slices.size()) + " SLICES";
    const float cw = textWidth (Fonts::led (12.0f, 0.12f), count);
    glowText (g, count, head.withX (minusR.getRight() + 6.0f).withWidth (cw + 4.0f), juce::Justification::centredLeft, Pal::accent.withAlpha (0.85f));
    plusR = { minusR.getRight() + 12.0f + cw, head.getY(), 22.0f, 16.0f };
    pill (g, minusR, "-", hover.zone == pillMinus);
    pill (g, plusR, "+", hover.zone == pillPlus);
    g.setFont (Fonts::led (12.0f, 0.12f));
    const juce::String speedTag = s->speed != 1.0f ? juce::String ("   SPEED ") + (s->speed == 0.5f ? "1/2" : juce::String (s->speed)) + "X" : juce::String();
    const juce::String left = juce::String ("   ") + ac::styleName (pat.style) + speedTag + "   " + juce::String (pat.bars) + (pat.bars == 1 ? " BAR" : " BARS")
                              + (pat.edited ? "   EDITED" : "   #" + juce::String (pat.seed % 10000).paddedLeft ('0', 4));
    glowText (g, left, head.withLeft (plusR.getRight() + 2.0f), juce::Justification::centredLeft, Pal::accent.withAlpha (0.7f));
    const float leftEnd = plusR.getRight() + 2.0f + textWidth (Fonts::led (12.0f, 0.12f), left);

    juce::String right;
    switch (hover.zone)
    {
        case wave:   right = "CLICK: HEAR IT   DOUBLE-CLICK: ADD A LINE"; break;
        case marker: right = "DRAG: MOVE   DOUBLE-CLICK: REMOVE"; break;
        case lane:   right = "CLICK: ADD A CHOP (SLICE " + juce::String (brushNow + 1) + ")"; break;
        case chop:   right = addMode ? juce::String ("CLICK: ADD TO / TAKE OUT OF THE SELECTION")
                                     : juce::String ("DRAG: MOVE   DOUBLE-CLICK: CHANGE ITS SLICE + MORE   SHIFT-CLICK: SELECT MORE   RIGHT-CLICK: LOCK / REMOVE"); break;
        case pillMinus: right = "FEWER SLICES"; break;
        case pillPlus:  right = "MORE SLICES"; break;
        case pillUndo:  right = "UNDO THE LAST CHANGE"; break;
        default: break;
    }
    const auto undoW = 48.0f;
    const float rw = textWidth (Fonts::led (12.0f, 0.12f), "DRAG: MOVE   DOUBLE-CLICK: EDIT   RIGHT-CLICK: REMOVE");   // fixed: UNDO never moves
    if (right.isEmpty())
    {
        const int sync = (int) proc.apvts.getRawParameterValue ("sync")->load();
        right = "HOST " + juce::String (proc.uiBpm.load(), 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " BPM   " + ac::syncName (sync);
        if (! proc.playParam()) right = "PLAY OFF: SILENT, STILL IN TIME   " + right;   // 1.8
        else if (proc.keysMode() == ac::keysGate) right = juce::String (proc.uiGateOpen.load() ? "PATTERN ON NOTES: NOTE HELD" : "PATTERN ON NOTES: NO NOTE HELD") + "   " + right;
    }
    // 1.5: the right-hand text gets the room left after the left part, shrinking (then dropping words) so the two never overlap.
    {
        const auto room = head.withLeft (leftEnd + 16.0f);
        float rf = 12.0f;
        while (rf > 9.0f && textWidth (Fonts::led (rf, 0.1f), right) > room.getWidth()) rf -= 0.5f;
        juce::String shown = right;
        while (shown.containsChar (' ') && textWidth (Fonts::led (rf, 0.1f), shown) > room.getWidth())
            shown = shown.upToLastOccurrenceOf ("   ", false, false).trimEnd();
        if (textWidth (Fonts::led (rf, 0.1f), shown) <= room.getWidth())
        {
            g.setFont (Fonts::led (rf, 0.1f));
            glowText (g, shown, room, juce::Justification::centredRight, Pal::accent.withAlpha (hover.zone != none ? 0.95f : 0.7f));
        }
    }
    juce::ignoreUnused (rw);
    undoR = { leftEnd + 18.0f, head.getY(), undoW, 16.0f };
    undoR = {};

    auto laneA = in.removeFromBottom (44.0f);
    in.removeFromBottom (10.0f);
    in.removeFromTop (6.0f);
    const auto waveArea = in;
    waveR = waveArea; laneR = laneA;

    // Waveform, coloured by slice: used slices lit, unused dim, the one playing glows.
    const int W = juce::jmax (1, (int) waveArea.getWidth());
    if (peaksFor != s->source.get() || peaksWidth != W || peaksFrom != juce::jmax (0, s->slices.front().start - s->source->buf.getNumSamples() / 50)) buildPeaks (*s, W);
    std::vector<bool> used (s->slices.size(), false);
    for (auto& e : pat.events)
    {
        if (e.slice < 0 || e.slice >= (int) used.size()) continue;
        used[(size_t) e.slice] = true;
        if (e.word && s->mixed()) for (size_t i = 0; i < used.size(); ++i) if (s->wordOf[i] == s->wordOf[(size_t) e.slice]) used[i] = true;
    }
    // Show the part of the file that has vocal in it (loops often start or end with silence).
    const int total = s->source->buf.getNumSamples();
    const int pad = total / 50;
    const int v0 = juce::jmax (0, s->slices.front().start - pad), v1 = juce::jmin (total, s->slices.back().end + pad);
    const int n = juce::jmax (1, v1 - v0);
    viewFrom = v0; viewLen = n;
    float pk = 0.02f;
    for (int x = 0; x < W; ++x) pk = juce::jmax (pk, -pMin[(size_t) x], pMax[(size_t) x]);
    const float mid = waveArea.getCentreY(), half = waveArea.getHeight() * 0.5f / pk * 0.92f;

    auto sliceX = [&] (int sample) { return waveArea.getX() + (float) (sample - v0) / (float) n * waveArea.getWidth(); };
    if (curSlice >= 0 && curSlice < (int) s->slices.size() && proc.uiPlaying.load())
    {
        const auto& sl = s->sliceFor (pat.events[(size_t) evIdx]);
        g.setColour (Pal::accent.withAlpha (0.13f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (sliceX (sl.start), waveArea.getY(), sliceX (sl.end), waveArea.getBottom()));
    }
    if (hover.zone == wave && hover.index >= 0 && hover.index < (int) s->slices.size())
    {
        const auto& sl = s->slices[(size_t) hover.index];
        g.setColour (Pal::level.withAlpha (0.06f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (sliceX (sl.start), waveArea.getY(), sliceX (sl.end), waveArea.getBottom()));
    }
    size_t si = 0;
    for (int x = 0; x < W; ++x)
    {
        const int sample = v0 + (int) ((juce::int64) n * x / W);
        while (si + 1 < s->slices.size() && s->slices[si].end <= sample) ++si;
        const auto& sl = s->slices[si];
        const bool inside = sample >= sl.start && sample < sl.end;
        juce::Colour c = Pal::silkLo.withAlpha (0.35f);
        if (inside && used[si]) c = Pal::accent.withAlpha (0.8f);
        else if (inside) c = Pal::silkMid.withAlpha (0.55f);
        if (inside && proc.uiPlaying.load() && ((int) si == curSlice || (curWord && wordOfSlice ((int) si) == wordOfSlice (curSlice)))) c = Pal::level;
        g.setColour (c);
        const float y0 = mid - pMax[(size_t) x] * half, y1 = mid - pMin[(size_t) x] * half;
        g.fillRect (waveArea.getX() + (float) x, y0, 1.0f, juce::jmax (1.0f, y1 - y0));
    }
    // The slice new chops will use: a bar under it.
    if (brushNow >= 0 && brushNow < (int) s->slices.size())
    {
        const auto& sl = s->slices[(size_t) brushNow];
        g.setColour (Pal::level.withAlpha (0.8f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (sliceX (sl.start) + 1.0f, waveArea.getBottom() + 2.0f, sliceX (sl.end) - 1.0f, waveArea.getBottom() + 4.0f));
    }
    // 1.8 MIXED: the words as brackets along the bottom of the waveform (W1, W2 ...).
    if (s->mixed())
    {
        g.setFont (Fonts::led (9.5f, 0.0f));
        for (size_t w = 0; w < s->words.size(); ++w)
        {
            const auto& wd = s->words[w];
            const float x0 = sliceX (wd.start) + 1.5f, x1 = sliceX (wd.end) - 1.5f, y = waveArea.getBottom() - 5.0f;
            if (x1 - x0 < 3.0f) continue;
            g.setColour (Pal::accent.withAlpha (0.55f));
            g.fillRect (x0, y, x1 - x0, 1.5f);
            g.fillRect (x0, y - 4.0f, 1.0f, 5.5f); g.fillRect (x1 - 1.0f, y - 4.0f, 1.0f, 5.5f);
            if (x1 - x0 > 18.0f) g.drawText ("W" + juce::String ((int) w + 1), juce::Rectangle<float> (x0 + 3.0f, y - 12.0f, 26.0f, 10.0f), juce::Justification::centredLeft, false);
        }
    }
    // Slice lines + numbers (a grip on top so they look draggable).
    g.setFont (Fonts::led (10.0f, 0.0f));
    float lastLabel = -100.0f;
    for (size_t i = 0; i < s->slices.size(); ++i)
    {
        const float x = sliceX (s->slices[i].start);
        markerX.push_back (x);
        const bool hot = (hover.zone == marker && hover.index == (int) i) || (press.zone == marker && press.index == (int) i);
        g.setColour (hot ? Pal::level : Pal::accent.withAlpha (used[i] ? 0.7f : 0.3f));
        g.fillRect (x, waveArea.getY(), hot ? 2.0f : 1.0f, waveArea.getHeight());
        juce::Path grip;
        grip.addTriangle (x - 3.5f, waveArea.getY() - 1.0f, x + 4.5f, waveArea.getY() - 1.0f, x + 0.5f, waveArea.getY() + 4.0f);
        g.fillPath (grip);
        if (x - lastLabel >= (ac::keysPlaySlices (proc.keysMode()) ? 30.0f : 16.0f))
        {
            g.setColour (Pal::accent.withAlpha (used[i] ? 0.95f : 0.45f));
            g.drawText (juce::String ((int) i + 1), juce::Rectangle<float> (x + 4.0f, waveArea.getY() - 2.0f, 20.0f, 11.0f), juce::Justification::centredLeft);
            if (ac::keysPlaySlices (proc.keysMode()))   // PLAY ON KEYBOARD: which key plays it (C3 = slice 1)
            {
                g.setColour (Pal::level.withAlpha (0.8f));
                g.drawText (juce::MidiMessage::getMidiNoteName (ac::keysBaseNote + (int) i, true, true, 3),
                            juce::Rectangle<float> (x + 4.0f, waveArea.getBottom() - 12.0f, 30.0f, 11.0f), juce::Justification::centredLeft);
            }
            lastLabel = x;
        }
    }

    // Pattern laneA.
    const float totalBeats = (float) pat.bars * 4.0f;
    const int steps = pat.bars * 16;
    laneSteps = steps;
    if (hover.zone == lane && hover.step >= 0)
    {
        const float x0 = laneA.getX() + (float) hover.step / steps * laneA.getWidth();
        g.setColour (Pal::level.withAlpha (0.10f));
        g.fillRoundedRectangle (juce::Rectangle<float> (x0 + 0.5f, laneA.getY() + 4.0f, laneA.getWidth() / steps - 1.0f, laneA.getHeight() - 8.0f), 2.0f);
    }
    for (int st = 0; st <= steps; ++st)
    {
        const float x = laneA.getX() + (float) ac::tickToBeats (st * ac::ticksPerStep, 50.0f) / totalBeats * laneA.getWidth();
        const float a = st % 16 == 0 ? 0.45f : (st % 4 == 0 ? 0.2f : 0.07f);
        g.setColour (Pal::accent.withAlpha (a));
        g.fillRect (x, laneA.getY(), 1.0f, laneA.getHeight());
    }
    g.setFont (Fonts::led (10.5f, 0.0f));
    for (size_t i = 0; i < pat.events.size(); ++i)
    {
        const auto& e = pat.events[i];
        const float x0 = laneA.getX() + (float) ac::tickToBeats (e.tick, swing) / totalBeats * laneA.getWidth();
        const float w = juce::jmax (3.0f, (float) e.len * gate / 100.0f / (float) pat.lengthTicks() * laneA.getWidth() - 1.0f);
        auto r = juce::Rectangle<float> (x0 + 0.5f, laneA.getY() + 4.0f, juce::jmin (w, laneA.getRight() - x0 - 0.5f), laneA.getHeight() - 8.0f);
        const bool now = (int) i == evIdx && proc.uiPlaying.load();
        const float dim = proc.uiGateOpen.load() || ! proc.uiPlaying.load() ? 1.0f : 0.4f;   // 1.8: PLAY off / no note held = silent
        g.setColour (Pal::accent.withAlpha ((now ? 0.95f : 0.25f + 0.45f * e.level / 100.0f) * dim));
        g.fillRoundedRectangle (r, 2.0f);
        if (e.roll == ac::rollRamp)   // 1.8.1 RAMP: a mark at every re-trigger (they spread out as it slows)
        {
            g.setColour (Pal::screen.withAlpha (0.8f));
            const int n = ac::repeatCount (e);
            const float tickW = laneA.getWidth() / (float) pat.lengthTicks();
            for (int k = 1; k < n; ++k)
            {
                const float x = r.getX() + (float) ac::repeatAt (e, k) * tickW;
                if (x < r.getRight() - 1.0f) g.fillRect (x, r.getBottom() - 6.0f, 1.0f, 6.0f);
            }
        }
        else if (e.roll != ac::rollOff)   // per-chop REPEAT: tick marks at the repeat rate
        {
            g.setColour (Pal::screen.withAlpha (0.8f));
            const float stepW = (float) ac::rollTicks (e.roll) / (float) pat.lengthTicks() * laneA.getWidth();
            for (float x = r.getX() + stepW; x < r.getRight() - 1.0f; x += stepW) g.fillRect (x, r.getBottom() - 6.0f, 1.0f, 6.0f);
        }
        if (e.tick == selectedTick)
        {
            g.setColour (Pal::level);
            g.drawRoundedRectangle (r.expanded (1.5f), 3.0f, 1.5f);
        }
        else if (isSelectedTick (e.tick))   // 1.8: the rest of the selection
        {
            g.setColour (Pal::level.withAlpha (0.8f));
            g.drawRoundedRectangle (r.expanded (1.5f), 3.0f, 1.0f);
            g.fillEllipse (r.getCentreX() - 2.0f, r.getBottom() + 0.5f, 4.0f, 4.0f);
        }
        if (e.locked)   // a small padlock in the corner
            padlock (g, juce::Rectangle<float> (r.getRight() - 10.0f, r.getY() + 2.0f, 8.0f, 10.0f), Pal::level);
        if (r.getWidth() >= 14.0f)
        {
            juce::String t = juce::String (e.slice + 1);
            if (e.word && s->mixed()) t = "W" + juce::String (wordOfSlice (e.slice) + 1);   // 1.8 MIXED: word chops say which word
            if (e.reverse) t = "R" + t;
            if (e.semis != 0)
            {
                const auto full = t + (e.semis > 0 ? "+" : "") + juce::String (e.semis);
                if (textWidth (Fonts::led (10.5f, 0.0f), full) <= r.getWidth() - 4.0f) t = full;   // never show a clipped pitch
            }
            g.setColour (Pal::screen);
            g.drawText (t, r.reduced (2.0f, 0.0f), juce::Justification::centredLeft, false);
        }
    }
    if (proc.uiPlaying.load())
    {
        double u = std::fmod (proc.uiPpq.load(), (double) totalBeats) / totalBeats;
        if (u < 0) u += 1.0;
        const float x = laneA.getX() + (float) u * laneA.getWidth();
        g.setColour (Pal::level);
        g.fillRect (x, laneA.getY() - 2.0f, 1.5f, laneA.getHeight() + 4.0f);
    }
}

// ── Drag out ──────────────────────────────────────────────────────────────────
void DragOutTile::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    drawScreen (g, r);
    const bool ready = proc.getSnapshot()->hasAudio();
    const auto c = ready ? Pal::accent : Pal::accent.withAlpha (0.35f);
    if (dragging) { g.setColour (Pal::accent.withAlpha (0.18f)); g.fillRoundedRectangle (r.reduced (2.0f), 4.0f); }
    // arrow out of a box
    auto icon = juce::Rectangle<float> (r.getX() + 12.0f, r.getCentreY() - 11.0f, 22.0f, 22.0f);
    juce::Path p;
    p.startNewSubPath (icon.getX() + 4.0f, icon.getY() + 6.0f);
    p.lineTo (icon.getX(), icon.getY() + 6.0f); p.lineTo (icon.getX(), icon.getBottom()); p.lineTo (icon.getRight() - 6.0f, icon.getBottom());
    p.lineTo (icon.getRight() - 6.0f, icon.getBottom() - 4.0f);
    p.startNewSubPath (icon.getX() + 8.0f, icon.getBottom() - 8.0f); p.lineTo (icon.getRight(), icon.getY());
    p.startNewSubPath (icon.getRight() - 8.0f, icon.getY()); p.lineTo (icon.getRight(), icon.getY()); p.lineTo (icon.getRight(), icon.getY() + 8.0f);
    glowPath (g, p, c, 1.6f);
    auto t = r.withTrimmedLeft (44.0f);
    g.setFont (Fonts::led (15.0f, 0.08f));
    glowText (g, "DRAG OUT", t.withTrimmedBottom (r.getHeight() * 0.42f).withTrimmedTop (6.0f), juce::Justification::centredLeft, c);
    g.setFont (Fonts::led (10.5f, 0.1f));
    glowText (g, "AUDIO WAV", t.withTrimmedTop (r.getHeight() * 0.55f).withTrimmedBottom (6.0f), juce::Justification::centredLeft, c.withAlpha (0.6f));
}

void DragOutTile::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() < 6) return;
    dragging = true;
    repaint();
    if (! proc.unlocked.load()) { if (onLocked) onLocked(); return; }
    if (! proc.getSnapshot()->hasAudio()) { if (onMessage) onMessage ("LOAD A VOCAL FIRST"); return; }
    juce::String err;
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("AutoChop");
    const auto f = proc.renderToFile (dir.getChildFile (proc.suggestedFileName()), err);
    if (! f.existsAsFile()) { if (onMessage) onMessage (err); return; }
    juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this, [this] { dragging = false; repaint(); });
}

// ── Style screen + browser ────────────────────────────────────────────────────
void StyleScreen::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    drawScreen (g, r);
    if (hover) { g.setColour (Pal::accent.withAlpha (0.5f)); g.drawRoundedRectangle (r.reduced (1.5f), 5.0f, 1.0f); }
    const int st = juce::jlimit (0, ac::numStyles - 1, (int) proc.apvts.getRawParameterValue ("style")->load());
    auto in = r.reduced (14.0f, 6.0f);
    auto arrow = in.removeFromRight (18.0f);
    float nf = 19.0f;
    while (nf > 12.0f && textWidth (Fonts::led (nf, 0.06f), ac::styleName (st)) > in.getWidth()) nf -= 0.5f;
    g.setFont (Fonts::led (nf, 0.06f));
    glowText (g, ac::styleName (st), in.removeFromTop (in.getHeight() * 0.58f), juce::Justification::bottomLeft, Pal::accent);
    const auto note = juce::String (ac::categoryName (ac::categoryOf (st))) + "  /  " + ac::styleNote (st);
    float sf = 10.5f;
    while (sf > 8.0f && textWidth (Fonts::led (sf, 0.1f), note) > in.getWidth()) sf -= 0.5f;
    g.setFont (Fonts::led (sf, 0.1f));
    glowText (g, note, in, juce::Justification::centredLeft, Pal::accent.withAlpha (0.6f));
    juce::Path tri;
    const float cx = arrow.getRight() - 5.0f, cy = arrow.getCentreY();
    tri.addTriangle (cx - 5.0f, cy - 3.0f, cx + 5.0f, cy - 3.0f, cx, cy + 3.0f);
    g.setColour (Pal::accent.withAlpha (hover ? 1.0f : 0.7f));
    g.fillPath (tri);
}

juce::Rectangle<float> StyleBrowser::closeRect() const
{
    return { (float) getWidth() - 106.0f, 10.0f, 90.0f, 22.0f };
}

juce::Rectangle<float> StyleBrowser::itemRect (int style) const
{
    const float pad = 16.0f, gap = 12.0f, top = 40.0f, rowH = 34.0f;
    const float colW = ((float) getWidth() - 2 * pad - gap * ac::numCategories) / (ac::numCategories + 1);   // + MY RHYTHMS
    const int c = ac::categoryOf (style);
    int row = 0;
    for (int s = 0; s < style; ++s) if (ac::categoryOf (s) == c) ++row;
    return { pad + c * (colW + gap), top + 20.0f + row * (rowH + 4.0f), colW, rowH };
}

juce::Rectangle<float> StyleBrowser::rhythmRect (int row) const
{
    const float pad = 16.0f, gap = 12.0f, top = 60.0f, rowH = 28.0f;
    const float colW = ((float) getWidth() - 2 * pad - gap * ac::numCategories) / (ac::numCategories + 1);
    return { pad + ac::numCategories * (colW + gap), top + row * (rowH + 3.0f), colW, rowH };
}

int StyleBrowser::itemAt (juce::Point<float> p) const
{
    if (closeRect().contains (p)) return -1;
    for (int s = 0; s < ac::numStyles; ++s) if (itemRect (s).contains (p)) return s;
    if (rhythmRect (0).contains (p)) return saveItem;
    for (int i = 0; i < juce::jmin (rhythms.size(), maxRhythmRows); ++i)
        if (rhythmRect (i + 1).contains (p)) return i == maxRhythmRows - 1 && rhythms.size() > maxRhythmRows ? moreItem : rhythmBase + i;
    return -2;
}

void StyleBrowser::loadRhythm (int i)
{
    if (i < 0 || i >= rhythms.size()) return;
    juce::String err;
    const bool ok = proc.loadRhythm (rhythms[i], err);
    if (onMessage) onMessage (ok ? "RHYTHM: " + rhythms[i].getFileNameWithoutExtension().toUpperCase() : err, ! ok);
    if (ok && onClose) onClose();
}

void StyleBrowser::rhythmMenu (int i)
{
    if (i < 0 || i >= rhythms.size()) return;
    juce::PopupMenu m;
    m.setLookAndFeel (&getLookAndFeel());
    m.addItem (1, "Use this rhythm");
    m.addItem (2, "Rename...");
    m.addItem (3, "Delete");
    m.addItem (4, "Show in Finder");
    juce::Component::SafePointer<StyleBrowser> safe (this);
    const auto f = rhythms[i];
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(), [safe, f, i] (int r)
    {
        if (safe == nullptr) return;
        if (r == 1) safe->loadRhythm (i);
        if (r == 3) { f.moveToTrash(); safe->refreshRhythms(); }
        if (r == 4) f.revealToUser();
        if (r == 2)
        {
            auto* w = new juce::AlertWindow ("Rename rhythm", "New name:", juce::MessageBoxIconType::NoIcon);
            w->addTextEditor ("name", f.getFileNameWithoutExtension());
            w->addButton ("Rename", 1, juce::KeyPress (juce::KeyPress::returnKey));
            w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, f, w] (int res)
            {
                if (res == 1 && safe != nullptr)
                {
                    const auto n = juce::File::createLegalFileName (w->getTextEditorContents ("name").trim());
                    if (n.isNotEmpty()) f.moveFileTo (f.getSiblingFile (n + ".json"));
                    safe->refreshRhythms();
                }
            }), true);
        }
    });
}

void StyleBrowser::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colours::black.withAlpha (0.55f));
    g.fillRoundedRectangle (r.translated (0, 4.0f), 6.0f);
    drawScreen (g, r);
    g.setColour (Pal::accent.withAlpha (0.4f));
    g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
    const int cur = juce::jlimit (0, ac::numStyles - 1, (int) proc.apvts.getRawParameterValue ("style")->load());
    g.setFont (Fonts::led (13.0f, 0.14f));
    glowText (g, "PICK A STYLE", { 16.0f, 12.0f, 300.0f, 18.0f }, juce::Justification::centredLeft, Pal::accent);
    pill (g, closeRect(), "CLOSE", hover == -1);
    // Column headings
    for (int c = 0; c < ac::numCategories; ++c)
    {
        int first = 0;
        while (ac::categoryOf (first) != c) ++first;
        const auto ir = itemRect (first);
        g.setFont (Fonts::silkBold (13.0f, 0.22f));
        g.setColour (Pal::silkMid);
        g.drawText (ac::categoryName (c), juce::Rectangle<float> (ir.getX() + 2.0f, 40.0f, ir.getWidth(), 16.0f), juce::Justification::centredLeft);
        g.setFont (Fonts::silkMed (11.0f, 0.1f));
        g.setColour (Pal::silkLo);
    }
    // MY RHYTHMS: your saved rhythms (put any of them on the vocal that's loaded now).
    {
        const auto hr = rhythmRect (0);
        g.setFont (Fonts::silkBold (13.0f, 0.22f));
        g.setColour (Pal::silkMid);
        g.drawText ("MY RHYTHMS", juce::Rectangle<float> (hr.getX() + 2.0f, 40.0f, hr.getWidth(), 16.0f), juce::Justification::centredLeft);
        pill (g, hr.reduced (0.0f, 3.0f), "+ SAVE THIS ONE", hover == saveItem);
        for (int i = 0; i < juce::jmin (rhythms.size(), maxRhythmRows); ++i)
        {
            const auto rr = rhythmRect (i + 1);
            const bool more = i == maxRhythmRows - 1 && rhythms.size() > maxRhythmRows;
            const bool hot = hover == (more ? moreItem : rhythmBase + i);
            g.setColour (Pal::accent.withAlpha (hot ? 0.12f : 0.05f));
            g.fillRoundedRectangle (rr, 4.0f);
            g.setColour (Pal::accent.withAlpha (hot ? 0.6f : 0.18f));
            g.drawRoundedRectangle (rr.reduced (0.5f), 4.0f, 1.0f);
            g.setFont (Fonts::led (12.0f, 0.04f));
            glowText (g, more ? "MORE (" + juce::String (rhythms.size() - maxRhythmRows + 1) + ")..." : rhythms[i].getFileNameWithoutExtension().toUpperCase(),
                      rr.reduced (8.0f, 0.0f), juce::Justification::centredLeft, Pal::accent.withAlpha (hot ? 1.0f : 0.85f));
        }
        if (rhythms.isEmpty())
        {
            g.setFont (Fonts::silkMed (11.0f, 0.06f));
            g.setColour (Pal::silkLo);
            g.drawFittedText ("Found a rhythm you like? Save it, then use it on any vocal.", rhythmRect (1).withHeight (60.0f).toNearestInt(), juce::Justification::topLeft, 3);
        }
    }
    for (int s = 0; s < ac::numStyles; ++s)
    {
        const auto ir = itemRect (s);
        const bool on = s == cur, hot = s == hover;
        g.setColour (Pal::accent.withAlpha (on ? 0.22f : (hot ? 0.12f : 0.05f)));
        g.fillRoundedRectangle (ir, 4.0f);
        g.setColour (Pal::accent.withAlpha (on ? 0.9f : (hot ? 0.6f : 0.18f)));
        g.drawRoundedRectangle (ir.reduced (0.5f), 4.0f, 1.0f);
        auto t = ir.reduced (10.0f, 3.0f);
        g.setFont (Fonts::led (13.5f, 0.06f));
        glowText (g, ac::styleName (s), t.removeFromTop (t.getHeight() * 0.55f), juce::Justification::bottomLeft, on || hot ? Pal::accent : Pal::accent.withAlpha (0.85f));
        g.setFont (Fonts::led (9.5f, 0.08f));
        g.setColour (Pal::accent.withAlpha (0.55f));
        g.drawText (ac::styleNote (s), t, juce::Justification::centredLeft, false);
    }
}

void StyleBrowser::mouseMove (const juce::MouseEvent& e)
{
    const int h = itemAt (e.position);
    if (h != hover) { hover = h; repaint(); }
    setMouseCursor (h >= -1 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void StyleBrowser::mouseDown (const juce::MouseEvent& e)
{
    const int h = itemAt (e.position);
    if (h == saveItem)
    {
        auto* w = new juce::AlertWindow ("Save this rhythm", "Name it (it works on any vocal):", juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", "Rhythm " + juce::String (rhythms.size() + 1));
        w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<StyleBrowser> safe (this);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int res)
        {
            if (res != 1 || safe == nullptr) return;
            juce::String err;
            const bool ok = safe->proc.saveRhythm (w->getTextEditorContents ("name"), err);
            if (safe->onMessage) safe->onMessage (ok ? juce::String ("RHYTHM SAVED") : err, ! ok);
            safe->refreshRhythms();
        }), true);
    }
    else if (h == moreItem)
    {
        juce::PopupMenu m;
        m.setLookAndFeel (&getLookAndFeel());
        for (int i = 0; i < rhythms.size(); ++i) m.addItem (i + 1, rhythms[i].getFileNameWithoutExtension());
        juce::Component::SafePointer<StyleBrowser> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(), [safe] (int r) { if (safe != nullptr && r > 0) safe->loadRhythm (r - 1); });
    }
    else if (h >= rhythmBase) { if (e.mods.isPopupMenu()) rhythmMenu (h - rhythmBase); else loadRhythm (h - rhythmBase); }
    else if (h >= 0) { if (onPick) onPick (h); }
    else if (h == -1) { if (onClose) onClose(); }
}

// ── Chop panel (one chop's settings) ──────────────────────────────────────────
static const int lengthTicks[] = { 6, 12, 18, 24, 36, 48, 72, 96, 144, 192 };
static const char* lengthNames[] = { "1/32", "1/16", "3/32", "1/8", "3/16", "1/4", "3/8", "1/2", "3/4", "1 BAR" };
static constexpr int numLengths = 10;

int ChopPanel::lengthIndexFor (int ticks)
{
    int best = 0;
    for (int i = 1; i < numLengths; ++i) if (std::abs (lengthTicks[i] - ticks) < std::abs (lengthTicks[best] - ticks)) best = i;
    return best;
}

ChopPanel::Knob& ChopPanel::addKnob (const juce::String& label, double lo, double hi, int steps)
{
    auto* k = knobs.add (new Knob());
    k->label = label;
    auto& s = k->slider;
    s.setSliderStyle (juce::Slider::RotaryVerticalDrag);
    s.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    s.setRotaryParameters (dialStart, dialEnd, true);
    s.setRange (lo, hi, 1.0);
    s.setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    if (steps > 1) s.getProperties().set ("steps", steps);
    s.onDragStart = [this] { newGesture = true; };
    s.onDragEnd = [this] { newGesture = true; };
    addAndMakeVisible (s);
    return *k;
}

ChopPanel::ChopPanel (AutoChopAudioProcessor& p, ChopDisplay& d) : proc (p), display (d)
{
    auto& kSlice = addKnob ("SLICE", 1, 2, 0);
    auto& kPitch = addKnob ("PITCH", -24, 24, 5);
    auto& kPan   = addKnob ("PAN", -100, 100, 3);
    auto& kVol   = addKnob ("VOLUME", 0, 100, 0);
    auto& kLen   = addKnob ("LENGTH", 0, numLengths - 1, numLengths);
    kPitch.slider.setDoubleClickReturnValue (true, 0.0);
    kPan.slider.setDoubleClickReturnValue (true, 0.0);
    kVol.slider.setDoubleClickReturnValue (true, 100.0);
    // SLICE: the syllable (or in MIXED, for a word chop, the word) every selected chop plays.
    kSlice.slider.onValueChange = [this, &kSlice]
    {
        if (refreshing) return;
        const int v = (int) kSlice.slider.getValue() - 1;
        const auto s = proc.getSnapshot();
        const int i = eventIndex();
        if (i < 0) return;
        const bool word = s->mixed() && s->pattern.events[(size_t) i].word;
        const int slice = word ? juce::jmax (0, ac::firstSyllableOf (s->wordOf, v)) : v;
        edit ([slice, word] (ac::Event& e) { e.slice = slice; e.word = word; });
        proc.audition (slice, word);
    };
    kPitch.slider.onValueChange = [this, &kPitch] { const int v = (int) kPitch.slider.getValue(); edit ([v] (ac::Event& e) { e.semis = v; }); };
    kPan.slider.onValueChange   = [this, &kPan]   { const int v = (int) kPan.slider.getValue(); edit ([v] (ac::Event& e) { e.pan = v; }); };
    kVol.slider.onValueChange   = [this, &kVol]   { const int v = (int) kVol.slider.getValue(); edit ([v] (ac::Event& e) { e.level = v; }); };
    kLen.slider.onValueChange   = [this, &kLen]   { const int v = lengthTicks[(int) kLen.slider.getValue()]; edit ([v] (ac::Event& e) { e.len = v; }); };

    reverseButton.setClickingTogglesState (false);
    reverseButton.onClick = [this]
    {
        const int i = eventIndex();
        if (i < 0) return;
        const bool rev = ! proc.getSnapshot()->pattern.events[(size_t) i].reverse;   // every selected chop the same way
        newGesture = true;
        edit ([rev] (ac::Event& e) { e.reverse = rev; });
    };
    removeButton.onClick = [this]
    {
        if (eventIndex() < 0) return;
        proc.removeChopsAt (display.selectedIndices());   // every selected chop, one UNDO step
        display.selectOnlyTick (-1);
        if (onClose) onClose();
    };
    for (auto* b : { &moreButton, &allButton, &oneButton }) { b->getProperties().set ("pill", true); addAndMakeVisible (b); }
    moreButton.setTooltip ("On: clicking chops in the lane adds them to (or takes them out of) the selection, like shift-click");
    allButton.setTooltip ("Select every chop: changes here then go to all of them");
    oneButton.setTooltip ("Back to just this chop");
    moreButton.onClick = [this] { display.addMode = ! display.addMode; refresh(); display.repaint(); };
    allButton.onClick = [this] { display.selectAll(); refresh(); };
    oneButton.onClick = [this] { display.addMode = false; display.selectOnlyTick (display.selectedTick); refresh(); };
    sylButton.setTooltip ("Plays one syllable");
    wordButton.setTooltip ("Plays the whole word this syllable is in");
    sylButton.onClick = [this] { if (! refreshing) { proc.setChopsWord (display.selectedIndices(), false); refresh(); } };
    wordButton.onClick = [this] { if (! refreshing) { proc.setChopsWord (display.selectedIndices(), true); refresh(); } };
    for (auto* b : { &sylButton, &wordButton }) { b->setClickingTogglesState (false); addChildComponent (b); }
    // 1.8.1 RAMP: direction + level rise (every selected chop)
    rampSlowButton.setTooltip ("The repeats start fast and slow down (the tech house vocal fill)");
    rampFastButton.setTooltip ("The repeats start slow and speed up");
    rampDbDown.setTooltip ("Less level rise across the ramp");
    rampDbUp.setTooltip ("More level rise across the ramp");
    rampSlowButton.onClick = [this] { newGesture = true; edit ([] (ac::Event& e) { const int a = juce::jmin (e.rampFrom, e.rampTo), b = juce::jmax (e.rampFrom, e.rampTo); e.rampFrom = a; e.rampTo = b; }); };
    rampFastButton.onClick = [this] { newGesture = true; edit ([] (ac::Event& e) { const int a = juce::jmax (e.rampFrom, e.rampTo), b = juce::jmin (e.rampFrom, e.rampTo); e.rampFrom = a; e.rampTo = b; }); };
    rampDbDown.onClick = [this] { newGesture = true; edit ([] (ac::Event& e) { e.rampDb = juce::jmax (-ac::rampDbMax, e.rampDb - 1); }); };
    rampDbUp.onClick = [this] { newGesture = true; edit ([] (ac::Event& e) { e.rampDb = juce::jmin (ac::rampDbMax, e.rampDb + 1); }); };
    for (auto* b : { &rampSlowButton, &rampFastButton, &rampDbDown, &rampDbUp }) { b->setClickingTogglesState (false); addChildComponent (b); }
    backButton.getProperties().set ("lit", true);
    backButton.onClick = [this] { if (onClose) onClose(); };
    for (int r = 0; r < ac::numRolls; ++r)
    {
        auto* b = repeatKeys.add (new juce::TextButton (ac::rollName (r)));
        b->onClick = [this, r] { newGesture = true; edit ([r] (ac::Event& e) { e.roll = r; }); };
        addAndMakeVisible (b);
    }
    for (auto* c : { &reverseButton, &removeButton, &backButton }) addAndMakeVisible (c);
    reverseButton.setTooltip ("Play this chop backwards");
    removeButton.setTooltip ("Take this chop out of the pattern");
}

int ChopPanel::eventIndex() const
{
    const auto s = proc.getSnapshot();
    if (s == nullptr || display.selectedTick < 0) return -1;
    for (size_t k = 0; k < s->pattern.events.size(); ++k) if (s->pattern.events[k].tick == display.selectedTick) return (int) k;
    return -1;
}

void ChopPanel::edit (const std::function<void (ac::Event&)>& change)
{
    if (refreshing) return;
    const int i = eventIndex();
    if (i < 0) return;
    proc.editChops (display.selectedIndices(), change, newGesture);   // 1.8: every selected chop, one UNDO step per gesture
    newGesture = ! knobs[0]->slider.isMouseButtonDown() && ! knobs[1]->slider.isMouseButtonDown() && ! knobs[2]->slider.isMouseButtonDown()
                 && ! knobs[3]->slider.isMouseButtonDown() && ! knobs[4]->slider.isMouseButtonDown();
    refresh();
}

void ChopPanel::refresh()
{
    const int i = eventIndex();
    if (i < 0) { if (isVisible() && onClose) onClose(); return; }
    const auto s = proc.getSnapshot();
    const auto& e = s->pattern.events[(size_t) i];
    const juce::ScopedValueSetter<bool> rs (refreshing, true);
    // (drop selected chops that are gone)
    display.selTicks.erase (std::remove_if (display.selTicks.begin(), display.selTicks.end(), [&] (int t)
                            { return std::none_of (s->pattern.events.begin(), s->pattern.events.end(), [t] (const ac::Event& x) { return x.tick == t; }); }),
                            display.selTicks.end());
    const int nSel = juce::jmax (1, (int) display.selectedIndices().size());
    const bool word = s->mixed() && e.word;
    const int wIdx = word ? s->wordOf[(size_t) juce::jlimit (0, (int) s->wordOf.size() - 1, e.slice)] : -1;
    const int count = word ? (int) s->words.size() : (int) s->slices.size();
    knobs[0]->label = word ? "WORD" : "SLICE";
    knobs[0]->slider.setRange (1.0, juce::jmax (2.0, (double) count), 1.0);
    knobs[0]->slider.setValue ((word ? wIdx : e.slice) + 1, juce::dontSendNotification);
    knobs[1]->slider.setValue (e.semis, juce::dontSendNotification);
    knobs[2]->slider.setValue (e.pan, juce::dontSendNotification);
    knobs[3]->slider.setValue (e.level, juce::dontSendNotification);
    const int li = lengthIndexFor (e.len);
    knobs[4]->slider.setValue (li, juce::dontSendNotification);
    knobs[0]->value = juce::String ((word ? wIdx : e.slice) + 1) + " OF " + juce::String (count);
    knobs[1]->value = e.semis == 0 ? juce::String ("0 ST") : (e.semis > 0 ? "+" : "") + juce::String (e.semis) + " ST";
    knobs[2]->value = e.pan == 0 ? juce::String ("CENTRE") : (e.pan < 0 ? "L " + juce::String (-e.pan) : "R " + juce::String (e.pan));
    knobs[3]->value = juce::String (e.level) + " %";
    knobs[4]->value = lengthNames[li];
    reverseButton.setToggleState (e.reverse, juce::dontSendNotification);
    for (int r = 0; r < repeatKeys.size(); ++r) repeatKeys[r]->setToggleState (r == e.roll, juce::dontSendNotification);
    const int step = e.tick / ac::ticksPerStep;
    if (nSel > 1)
    {
        title = juce::String (nSel) + " CHOPS";
        sub = "CHANGES GO TO ALL " + juce::String (nSel) + (display.addMode ? "   CLICK CHOPS TO ADD / TAKE OUT" : "   SHIFT-CLICK TO ADD / TAKE OUT");
    }
    else
    {
        title = "CHOP " + juce::String (i + 1);
        sub = "BAR " + juce::String (step / 16 + 1) + "  STEP " + juce::String (step % 16 + 1)
              + (display.addMode ? "   CLICK CHOPS TO SELECT MORE" : "   SHIFT-CLICK: SELECT MORE");
    }
    moreButton.setToggleState (display.addMode, juce::dontSendNotification);
    moreButton.getProperties().set ("lit", display.addMode);
    oneButton.setEnabled (nSel > 1);
    // MIXED: SYLLABLE / WORD (lit = what the shown chop plays)
    sylButton.setVisible (s->mixed()); wordButton.setVisible (s->mixed());
    sylButton.setToggleState (! word, juce::dontSendNotification);
    wordButton.setToggleState (word, juce::dontSendNotification);
    const bool ramp = e.roll == ac::rollRamp;
    for (auto* b : { &rampSlowButton, &rampFastButton, &rampDbDown, &rampDbUp }) b->setVisible (ramp);
    rampSlowButton.setToggleState (ramp && e.rampFrom <= e.rampTo, juce::dontSendNotification);
    rampFastButton.setToggleState (ramp && e.rampFrom > e.rampTo, juce::dontSendNotification);
    rampDbText = (e.rampDb > 0 ? "+" : "") + juce::String (e.rampDb) + " DB";
    repaint();
}

void ChopPanel::resized()
{
    const int D = 64, cy = 68, cell = 96;
    for (int i = 0; i < knobs.size(); ++i) knobs[i]->slider.setBounds (cell * i + (cell - D) / 2, cy - D / 2, D, D);
    backButton.setBounds (getWidth() - 96, 0, 96, 30);
    oneButton.setBounds (backButton.getX() - 10 - 52, 5, 52, 20);
    allButton.setBounds (oneButton.getX() - 6 - 52, 5, 52, 20);
    moreButton.setBounds (allButton.getX() - 6 - 112, 5, 112, 20);
    const int x = cell * knobs.size() + 8, w = getWidth() - x;
    sylButton.setBounds (x + 64, 150, (w - 64) / 2 - 3, 32);
    wordButton.setBounds (x + 64 + (w - 64) / 2 + 3, 150, w - 64 - (w - 64) / 2 - 3, 32);
    reverseButton.setBounds (x, 34, w / 2 - 3, 40);
    removeButton.setBounds (x + w / 2 + 3, 34, w - w / 2 - 3, 40);
    // RAMP row under the dials (left): RAMP  [SLOWS DOWN] [SPEEDS UP]   RISE [-] +7 DB [+]
    rampSlowButton.setBounds (52, 150, 112, 32);
    rampFastButton.setBounds (170, 150, 104, 32);
    rampDbDown.setBounds (330, 150, 34, 32);
    rampDbUp.setBounds (436, 150, 34, 32);
    const int kw = (w - (ac::numRolls - 1) * 4) / ac::numRolls;
    for (int r = 0; r < repeatKeys.size(); ++r) repeatKeys[r]->setBounds (x + r * (kw + 4), 104, r == ac::numRolls - 1 ? w - r * (kw + 4) : kw, 36);
}

void ChopPanel::paint (juce::Graphics& g)
{
    auto r = juce::Rectangle<float> (0, 0, (float) getWidth(), 20.0f);
    g.setColour (Pal::accent.withAlpha (0.3f)); g.fillEllipse (r.getX() - 2.5f, r.getCentreY() - 6.0f, 12.0f, 12.0f);
    g.setColour (Pal::accent); g.fillEllipse (r.getX() + 1.0f, r.getCentreY() - 3.5f, 7.0f, 7.0f);
    g.setFont (Fonts::silkBold (16.0f, 0.22f));
    g.setColour (Pal::silk);
    g.drawText (title, r.withTrimmedLeft (17.0f), juce::Justification::centredLeft);
    g.setFont (Fonts::silkMed (11.0f, 0.1f));
    g.setColour (Pal::silkLo);
    g.drawFittedText (sub, r.withTrimmedLeft (17.0f + textWidth (Fonts::silkBold (16.0f, 0.22f), title) + 14.0f).withRight ((float) moreButton.getX() - 8.0f).toNearestInt(),
                      juce::Justification::centredLeft, 1, 0.75f);
    for (auto* k : knobs)
    {
        const auto sb = k->slider.getBounds();
        auto cell = juce::Rectangle<float> ((float) sb.getCentreX() - 42.0f, (float) sb.getBottom() + 12.0f, 84.0f, 16.0f);
        g.setFont (Fonts::silkSemi (13.0f, 0.16f));
        g.setColour (Pal::silk);
        g.drawText (k->label, cell, juce::Justification::centred);
        g.setFont (Fonts::led (13.0f, 0.04f));
        g.setColour (Pal::accent);
        g.drawText (k->value, cell.translated (0, 17.0f), juce::Justification::centred);
    }
    g.setFont (Fonts::silkSemi (12.0f, 0.16f));
    g.setColour (Pal::silkMid);
    const auto rk = repeatKeys[0]->getBounds();
    g.drawText ("REPEAT", rk.getX(), rk.getY() - 20, 200, 16, juce::Justification::centredLeft);
    if (sylButton.isVisible()) g.drawText ("PLAYS", rk.getX(), sylButton.getY(), 60, sylButton.getHeight(), juce::Justification::centredLeft);
    if (rampSlowButton.isVisible())
    {
        g.drawText ("RAMP", 0, rampSlowButton.getY(), 50, rampSlowButton.getHeight(), juce::Justification::centredLeft);
        g.drawText ("RISE", rampFastButton.getRight() + 10, rampSlowButton.getY(), 44, rampSlowButton.getHeight(), juce::Justification::centredLeft);
        g.setFont (Fonts::led (13.0f, 0.04f));
        g.setColour (Pal::accent);
        g.drawText (rampDbText, rampDbDown.getRight(), rampDbDown.getY(), rampDbUp.getX() - rampDbDown.getRight(), rampDbDown.getHeight(), juce::Justification::centred);
    }
}

// ── Editor ────────────────────────────────────────────────────────────────────
static juce::RangedAudioParameter& P (AutoChopAudioProcessor& p, const char* id) { return *p.apvts.getParameter (id); }

// 1.5: a bigger panel (was 1000 x 620) so nothing is squeezed; the whole window scales (drag the corner, 80-160 %).
static constexpr int W = 1120, H = 700, padX = 44;
static constexpr float minScale = 0.8f, maxScale = 1.6f;

AutoChopAudioProcessorEditor::AutoChopAudioProcessorEditor (AutoChopAudioProcessor& p)
    : AudioProcessorEditor (&p), proc (p),
      barKeys (P (p, "bars"), { "1", "2", "4", "8" }),
      sizeKeys (P (p, "size"), { "SYL", "WORD", "PHRASE", "MIXED" }),
      syncKeys (P (p, "sync"), { "STRETCH", "VARI", "OFF" }),
      display (p), styleScreen (p), browser (p), chopPanel (p, display), dragTile (p), proPanel (p)
{
    laf.reset (new HardwareLookAndFeel());
    setLookAndFeel (laf.get());

    barKeys.gap = 6; syncKeys.gap = 6;
    for (auto* c : std::initializer_list<juce::Component*> { &prevStyle, &styleScreen, &nextStyle, &barKeys, &syncKeys, &loadButton, &chopButton, &saveButton,
                                                             &bpmDown, &bpmUp, &grabButton, &sizeKeys, &undoButton, &redoButton, &display, &dragTile, &licenceButton, &moveShapeButton })
        addAndMakeVisible (c);
    addChildComponent (chopPanel);
    addChildComponent (browser);

    prevStyle.setTooltip ("Previous style");
    nextStyle.setTooltip ("Next style");
    prevStyle.onClick = [this] { stepStyle (-1); };
    nextStyle.onClick = [this] { stepStyle (1); };
    styleScreen.onClick = [this] { showBrowser (! browser.isVisible()); };
    browser.onMessage = [this] (const juce::String& m, bool err) { flash (m, err); };
    browser.onPick = [this] (int st)
    {
        proc.pushUndoNow();
        pickStyle (st);
        showBrowser (false);
    };
    browser.onClose = [this] { showBrowser (false); };
    display.onOpenChop = [this] { openChop(); };
    display.onCloseChop = [this] { closeChop(); };
    display.onMessage = [this] (const juce::String& m, bool err) { flash (m, err); };
    chopPanel.onClose = [this] { closeChop(); };
    moveShapeButton.getProperties().set ("pill", true);
    moveShapeButton.setTooltip ("How MOVE shapes the repeats");
    moveShapeButton.onClick = [this] { showMoveMenu(); };
    barKeys.onPick = [this] (int) { proc.regenerateIfNeeded(); };
    sizeKeys.gap = 4;
    for (auto* sc : { &barKeys, &sizeKeys, &syncKeys }) sc->onBeforePick = [this] { proc.pushUndoNow(); };
    undoButton.setTooltip ("Undo (Cmd-Z): CHOP, style, slices, chops, knobs, RECORD, loading");
    redoButton.setTooltip ("Redo (Shift-Cmd-Z)");
    undoButton.onClick = [this] { closeChop(); if (proc.undo()) flash ("UNDONE"); };
    redoButton.onClick = [this] { closeChop(); if (proc.redo()) flash ("REDONE"); };
    setWantsKeyboardFocus (true);
    sizeKeys.onPick = [this] (int v) { closeChop(); proc.setSizeByHand (v); };   // stays when you change style
    sizeFollow.getProperties().set ("pill", true);
    sizeFollow.setButtonText ("HELD: USE STYLE'S");
    sizeFollow.setTooltip ("CHOP SIZE stays as you set it when you change style. Click to let each style set it again.");
    sizeFollow.onClick = [this] { proc.pushUndoNow(); proc.followStyleSize(); };
    addChildComponent (sizeFollow);
    for (auto* b : { &slicesButton, &rhythmButton }) addAndMakeVisible (b);   // 1.5: real keys next to CHOP (were tiny pills)
    slicesButton.setTooltip ("New slices, same rhythm: keeps every step, length, repeat and pitch");
    rhythmButton.setTooltip ("New rhythm, same slices");
    slicesButton.onClick = [this]
    {
        if (! proc.getSnapshot()->hasAudio()) { flash ("LOAD A VOCAL FIRST", true); return; }
        closeChop(); proc.swapSlices(); flash ("NEW SLICES, SAME RHYTHM");
    };
    rhythmButton.onClick = [this]
    {
        if (! proc.getSnapshot()->hasAudio()) { flash ("LOAD A VOCAL FIRST", true); return; }
        closeChop(); proc.newRhythm(); flash ("NEW RHYTHM, SAME SLICES");
    };

    chopButton.getProperties().set ("lit", true);
    chopButton.setTooltip ("New random chop pattern in this style");
    chopButton.onClick = [this]
    {
        if (! proc.getSnapshot()->hasAudio()) { flash ("LOAD A VOCAL FIRST", true); return; }
        proc.chop();
    };
    loadButton.setTooltip ("Load a vocal loop (WAV or AIFF). You can also drop one on the screen.");
    loadButton.onClick = [this] { browse(); };
    saveButton.onClick = [this] { saveWav(); };
    saveButton.setTooltip ("Saves the chopped loop as a WAV in Music/99Hertz/AutoChop and shows it");
    bpmDown.setTooltip ("Loop tempo -1 BPM (right-click the screen for x2 / half / reset)");
    bpmUp.setTooltip ("Loop tempo +1 BPM (right-click the screen for x2 / half / reset)");
    auto nudge = [this] (double d)
    {
        auto s = proc.getSnapshot();
        if (! s->hasAudio()) return;
        proc.setLoopBpm (std::round (s->loopBpm) + d);
    };
    bpmDown.onClick = [nudge] { nudge (-1.0); };
    grabButton.setTooltip ("Records the track you pick in the Side Chain menu: starts on the next bar line, for the number of BARS below, then chops it. Press again to cancel.");
    grabButton.onClick = [this]
    {
        if (! proc.unlocked.load()) { openPro ("START YOUR FREE TRIAL TO RECORD AND CHOP"); return; }
        closeChop();
        if (proc.armGrab()) flash ("RECORD: WAITING FOR THE NEXT BAR");
    };
    bpmUp.onClick = [nudge] { nudge (1.0); };

    dragTile.onLocked = [this] { openPro ("START YOUR FREE TRIAL TO DRAG OUT AUDIO"); };
    dragTile.onMessage = [this] (const juce::String& m) { flash (m, true); };

    licenceButton.getProperties().set ("pill", true);
    licenceButton.onClick = [this] { openPro ({}); };
    proPanel.onLicenceChanged = [this] { updateLicence(); repaint(); };

    addKnob ("pitch", "PITCH");
    addKnob ("tone", "TONE");
    addKnob ("swing", "SWING");
    addKnob ("gate", "GATE");
    addKnob ("fade", "FADE").slider.setTooltip ("Softer chop edges: longer, curved fades, and chops ring on into empty steps");
    addKnob ("space", "SPACE");
    addKnob ("mix", "MIX");
    addKnob ("move", "MOVE").slider.setTooltip ("Stutter movement: pans and fades the repeats (shape above)");
    // ── 1.4 tabs: PITCH / VARY / KEYS ──
    for (auto* name : { "SOUND", "PITCH+SPEED", "VARY", "KEYS", "TRACK KEY" })
    {
        auto* b = tabButtons.add (new juce::TextButton (name));
        b->getProperties().set ("pill", true);
        const int t = tabButtons.size() - 1;
        b->onClick = [this, t] { showTab (t); };
        addAndMakeVisible (b);
    }
    addKnob ("pitch", "PITCH", tabPitch).slider.setTooltip ("Pitch in whole semitones");
    addKnob ("formant", "FORMANT", tabPitch).slider.setTooltip ("Moves the voice's character up or down without changing the note");
    addKnob ("random", "RANDOM", tabVary).slider.setTooltip ("Changes a few chops a little each bar (the same way for the same bar)");
    for (auto* b : { &chipmunkKey, &fillsKey, &chokeKey, &keepPitchKey }) { b->setClickingTogglesState (false); addChildComponent (b); }
    keepPitchKey.setTooltip ("On: faster words at the same pitch (time-stretched). Off: tape-style, 2X = an octave up");
    speedKeys = std::make_unique<SegmentControl> (P (p, "speed"), juce::StringArray { "1/2X", "1X", "1.5X", "2X" });
    speedKeys->gap = 4;
    speedKeys->onBeforePick = [this] { proc.pushUndoNow(); };
    speedKeys->onPick = [this] (int) { closeChop(); proc.regenerateIfNeeded(); };
    addChildComponent (*speedKeys);
    // (no ButtonAttachment: it re-fires onClick when the parameter changes, which looped. The timer shows the state.)
    chipmunkKey.setTooltip ("On: the voice goes up with the pitch (the garage chipmunk). Off: same voice, new note");
    fillsKey.setTooltip ("A fill in the last bar (or half-bar) of every 4 or 8 bars");
    chokeKey.setTooltip ("On: a new key cuts the last one. Off: keys ring together");
    for (auto [b, id] : { std::pair<juce::TextButton*, const char*> { &chipmunkKey, "chipmunk" }, { &fillsKey, "fills" }, { &chokeKey, "keyChoke" }, { &keepPitchKey, "keepPitch" } })
        b->onClick = [this, id = juce::String (id)]
        {
            proc.pushUndoNow();   // (UNDO first, then flip the switch)
            auto* prm = proc.apvts.getParameter (id);
            prm->beginChangeGesture(); prm->setValueNotifyingHost (prm->getValue() > 0.5f ? 0.0f : 1.0f); prm->endChangeGesture();
        };
    fillTypeKeys = std::make_unique<SegmentControl> (P (p, "fillType"), juce::StringArray { "AUTO", "ROLL", "REV", "TAPE", "DROP", "RISE", "RAMP" });
    fillEveryKeys = std::make_unique<SegmentControl> (P (p, "fillEvery"), juce::StringArray { "4", "8" });
    fillLenKeys = std::make_unique<SegmentControl> (P (p, "fillLen"), juce::StringArray { "HALF", "BAR" });
    keysModeKeys = std::make_unique<SegmentControl> (P (p, "keys"), juce::StringArray { "OFF", "KEYS", "KEYS+PATTERN", "ON NOTES" });
    keyPlayKeys = std::make_unique<SegmentControl> (P (p, "keyPlay"), juce::StringArray { "ONE-SHOT", "HOLD" });
    for (auto* sc : { fillTypeKeys.get(), fillEveryKeys.get(), fillLenKeys.get(), keysModeKeys.get(), keyPlayKeys.get() })
    {
        sc->gap = 4;
        sc->onBeforePick = [this] { proc.pushUndoNow(); };
        addChildComponent (sc);
    }
    // 1.7 TRACK KEY: every action is a key on the panel (menus open from the two key buttons).
    vocalKeyButton.setTooltip ("The vocal's key: found when it loads. Click to set it yourself");
    trackKeyButton.setTooltip ("Your track's key: the whole vocal moves (up to 6 semitones) to fit it");
    keyDownButton.setTooltip ("Whole vocal down a semitone");
    keyUpButton.setTooltip ("Whole vocal up a semitone");
    vocalKeyButton.onClick = [this] { showKeyMenu (false); };
    trackKeyButton.onClick = [this] { showKeyMenu (true); };
    keyDownButton.onClick = [this] { proc.pushUndoNow(); setKeyParam ("keyNudge", juce::jlimit (-12, 12, proc.keyNudgeParam() - 1)); };
    keyUpButton.onClick = [this] { proc.pushUndoNow(); setKeyParam ("keyNudge", juce::jlimit (-12, 12, proc.keyNudgeParam() + 1)); };
    for (auto* b : { &vocalKeyButton, &trackKeyButton, &keyDownButton, &keyUpButton, &keyOnButton }) addChildComponent (b);
    // 1.8: TRACK KEY on / off. OFF = the vocal exactly as loaded (the track key and -/+ are kept, just not used).
    keyOnButton.setClickingTogglesState (false);
    keyOnButton.setTooltip ("Track key on / off. Off: the vocal plays exactly as loaded");
    keyOnButton.onClick = [this] { flipParam ("keyOn"); };
    // 1.8: PLAY on / off. Off: the chops fade out, the pattern keeps its place in the bar (automate it in your DAW).
    playButton.setClickingTogglesState (false);
    playButton.setTooltip ("Chops on / off. Off: silent, but the pattern keeps its place, so on again lands in time. Automate it in your DAW");
    playButton.onClick = [this] { flipParam ("play"); };
    addAndMakeVisible (playButton);
    sliceWavsButton.setButtonText ("SAVE SLICES");
    sliceWavsButton.setTooltip ("Saves every slice as its own WAV in Music/99Hertz/AutoChop/Slices and shows the folder");
    sliceWavsButton.onClick = [this] { exportSliceWavs(); };
    addAndMakeVisible (sliceWavsButton);
    // 1.8.1 STUTTER FILL: one key builds the tech house vocal fill (4 bars) from the loaded vocal; UNDO takes it back.
    stutterFillButton.setTooltip ("A new 4-bar pattern: the first strong word re-triggers faster-to-slower, then plays whole into the echo");
    stutterFillButton.onClick = [this]
    {
        if (! proc.unlocked.load()) { openPro ("START YOUR FREE TRIAL TO CHOP"); return; }
        if (! proc.stutterFill (true)) { flash ("LOAD A VOCAL FIRST", true); return; }
        flash ("STUTTER FILL: CLICK THE FIRST CHOP FOR SLOWS DOWN / SPEEDS UP");
    };
    addAndMakeVisible (stutterFillButton);

    addChildComponent (proPanel);   // last, so it sits on top
    setResizable (true, true);
    setResizeLimits ((int) (W * minScale), (int) (H * minScale), (int) (W * maxScale), (int) (H * maxScale));
    if (auto* c = getConstrainer()) c->setFixedAspectRatio ((double) W / (double) H);
    const float sc = juce::jlimit (minScale, maxScale, proc.uiScale.load());
    setSize (juce::roundToInt (W * sc), juce::roundToInt (H * sc));
    updateLicence();
    if (! proc.unlocked.load()) { proPanel.show ({}); shownLockedPanel = true; }
    timerCallback();
    startTimerHz (30);
}

AutoChopAudioProcessorEditor::~AutoChopAudioProcessorEditor() { promisedrop::detach (*this); setLookAndFeel (nullptr); }

AutoChopAudioProcessorEditor::Knob& AutoChopAudioProcessorEditor::addKnob (const juce::String& id, const juce::String& label, int tabIndex)
{
    auto* k = knobs.add (new Knob());
    k->label = label; k->paramId = id; k->tab = tabIndex;
    auto& s = k->slider;
    s.setSliderStyle (juce::Slider::RotaryVerticalDrag);
    s.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    s.setRotaryParameters (dialStart, dialEnd, true);
    auto* prm = proc.apvts.getParameter (id);
    s.setDoubleClickReturnValue (true, (double) prm->convertFrom0to1 (prm->getDefaultValue()));
    s.setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    addAndMakeVisible (s);
    k->att = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, id, s);
    s.onValueChange = [this] { timerCallback(); };
    s.onDragStart = [this] { proc.pushUndoNow(); };   // knob moves undo too
    return *k;
}

AutoChopAudioProcessorEditor::Knob* AutoChopAudioProcessorEditor::knob (const juce::String& id)
{
    for (auto* k : knobs) if (k->paramId == id) return k;
    return nullptr;
}

void AutoChopAudioProcessorEditor::resized()
{
    // Everything is laid out on a W x H design panel, then scaled to the window (resizable, fixed aspect).
    scale = juce::jlimit (minScale, maxScale, (float) getWidth() / (float) W);
    proc.uiScale.store (scale);

    // ── Header: logo | loop screen | BPM -/+ | RECORD LOAD | UNDO REDO ──
    // 1.8: PLAY joins the header (the LED a little narrower, the keys a little slimmer)
    ledArea = { 290, 30, 340, 66 };
    bpmUp.setBounds (638, 34, 36, 28);
    bpmDown.setBounds (638, 64, 36, 28);
    playButton.setBounds (686, 36, 84, 54);
    grabButton.setBounds (782, 36, 90, 54);
    loadButton.setBounds (878, 36, 82, 54);
    undoButton.setBounds (970, 36, 50, 54);
    redoButton.setBounds (W - padX - 50, 36, 50, 54);

    // ── The screen ──
    display.setBounds (padX, 122, W - 2 * padX, 240);
    browser.setBounds (padX - 6, 122, W - 2 * padX + 12, 344);   // (covers the STYLE row and its captions)

    // ── PATTERN row: STYLE < screen >  |  CHOP SIZE  |  BARS  |  CHOP + SLICES / RHYTHM ──
    const int ry = 388, rh = 52;
    secStyle = { padX, ry, W - 2 * padX, rh };
    prevStyle.setBounds (padX + 80, ry, 40, rh);
    styleScreen.setBounds (padX + 124, ry + 2, 300, rh - 4);
    nextStyle.setBounds (padX + 428, ry, 40, rh);
    sizeKeys.gap = 4;
    sizeKeys.setBounds (526, ry, 202, rh);   // 1.8: + MIXED
    barKeys.gap = 4;
    barKeys.setBounds (742, ry, 140, rh);
    chopButton.setBounds (902, ry, 92, rh);
    slicesButton.setBounds (1000, ry, W - padX - 1000, 25);
    rhythmButton.setBounds (1000, ry + rh - 25, W - padX - 1000, 25);
    sizeFollow.setBounds (sizeKeys.getX(), ry + rh + 6, sizeKeys.getWidth(), 17);

    // ── Bottom left: tabs SOUND | PITCH | VARY | KEYS ──
    secSound = { padX, 484, 760, 192 };
    chopPanel.setBounds (secSound);
    const int x0 = secSound.getX();
    for (int t = 0; t < tabButtons.size(); ++t) tabButtons[t]->setBounds (x0 + t * 92, secSound.getY(), 84, 20);
    moveShapeButton.setBounds (secSound.getRight() - 136, secSound.getY(), 136, 20);
    const int D = 64, cy = 566, cell = secSound.getWidth() / 8;
    int i = 0;
    for (auto* k : knobs) if (k->tab == tabSound) k->slider.setBounds (x0 + cell * i++ + (cell - D) / 2, cy - D / 2, D, D);
    // PITCH: PITCH + FORMANT dials, CHIPMUNK, and TEMPO SYNC (moved here from the main view: set it once)
    { int j = 0; for (auto* k : knobs) if (k->tab == tabPitch) k->slider.setBounds (x0 + 110 * j++ + (110 - D) / 2, cy - D / 2, D, D); }
    chipmunkKey.setBounds (x0 + 232, 540, 124, 48);
    // 1.6 SPEED + KEEP PITCH on the first row, TEMPO SYNC on the second
    speedKeys->setBounds (x0 + 384, 522, 236, 42);
    keepPitchKey.setBounds (x0 + 632, 522, 128, 42);
    syncKeys.gap = 6;
    syncKeys.setBounds (x0 + 384, 590, 376, 42);
    // VARY: FILLS on + type on the first row, how often + how long on the second, RANDOM on the right
    fillsKey.setBounds (x0, 522, 84, 42);
    fillTypeKeys->setBounds (x0 + 100, 522, 380, 42);
    fillEveryKeys->setBounds (x0 + 100, 590, 100, 42);
    fillLenKeys->setBounds (x0 + 216, 590, 140, 42);
    stutterFillButton.setBounds (x0 + 380, 590, 156, 42);   // 1.8.1
    { for (auto* k : knobs) if (k->tab == tabVary) k->slider.setBounds (x0 + 560 + (100 - D) / 2, 530, D, D); }
    // KEYS: play mode, key mode, CHOKE; SAVE SLICES (each slice as a WAV) on the second row
    keysModeKeys->setBounds (x0, 522, 430, 42);   // 1.8: + ON NOTES
    keyPlayKeys->setBounds (x0 + 446, 522, 180, 42);
    chokeKey.setBounds (x0 + 642, 522, 100, 42);
    sliceWavsButton.setBounds (x0, 590, 160, 42);
    // TRACK KEY: VOCAL KEY > TRACK KEY = SHIFT, - / + by hand; the note strip under them
    // 1.8: ON / OFF first
    keyOnButton.setBounds (x0, 522, 76, 42);
    vocalKeyButton.setBounds (x0 + 94, 522, 140, 42);
    trackKeyButton.setBounds (x0 + 270, 522, 140, 42);
    keyShiftScreen = { x0 + 446, 522, 130, 42 };
    keyDownButton.setBounds (x0 + 598, 522, 56, 42);
    keyUpButton.setBounds (x0 + 662, 522, 56, 42);
    keyStrip = { x0, 586, 718, 56 };
    showTab (tab);

    // ── Bottom right: EXPORT ──
    secSync = {};
    secExport = { 828, 484, W - padX - 828, 192 };
    dragTile.setBounds (828, 516, W - padX - 828, 70);
    saveButton.setBounds (828, 598, W - padX - 828, 46);

    proPanel.setBounds (0, 0, W, H);
    // Scale every child (their bounds stay in design units).
    const auto t = juce::AffineTransform::scale (scale);
    for (auto* c : getChildren())
        if (dynamic_cast<juce::ResizableCornerComponent*> (c) == nullptr) c->setTransform (t);   // (the host-size corner grip stays as it is)
    renderBackground();
    updateLicence();
}

void AutoChopAudioProcessorEditor::repaintDesign (juce::Rectangle<int> r)
{
    repaint (r.toFloat().transformedBy (juce::AffineTransform::scale (scale)).getSmallestIntegerContainer().expanded (1));
}

void AutoChopAudioProcessorEditor::renderBackground()
{
    const float sc = 2.0f;
    background = juce::Image (juce::Image::ARGB, (int) (W * sc), (int) (H * sc), true);
    juce::Graphics g (background);
    g.addTransform (juce::AffineTransform::scale (sc));

    auto panel = juce::Rectangle<float> (0, 0, (float) W, (float) H);
    g.setColour (juce::Colour (0xff0a0a0b)); g.fillAll();
    g.setGradientFill (juce::ColourGradient (Pal::panelTop, 0, 0, Pal::panelBot, 0, (float) H, false));
    g.fillRoundedRectangle (panel, 10.0f);
    g.setColour (juce::Colours::white.withAlpha (0.022f));
    for (int x = 0; x < W; x += 3) g.fillRect ((float) x, 0.0f, 1.0f, (float) H);
    g.setColour (juce::Colours::white.withAlpha (0.10f));
    g.drawLine (10.0f, 0.5f, W - 10.0f, 0.5f, 1.0f);
    g.setColour (juce::Colours::black.withAlpha (0.7f));
    g.drawLine (10.0f, H - 1.0f, W - 10.0f, H - 1.0f, 2.0f);

    drawScrew (g, { 19.0f, 19.0f }, 0.49f);
    drawScrew (g, { W - 19.0f, 19.0f }, -0.91f);
    drawScrew (g, { 19.0f, H - 19.0f }, 1.29f);
    drawScrew (g, { W - 19.0f, H - 19.0f }, -0.21f);

    g.setFont (Fonts::silkSemi (12.0f, 0.34f));
    g.setColour (juce::Colour (0xffa9adb3));
    g.drawText ("99HERTZ", padX, 34, 240, 16, juce::Justification::centredLeft);
    const auto logo = Fonts::silkBold (31.0f, 0.06f);
    g.setFont (logo);
    g.setColour (Pal::silk);
    g.drawText ("AUTO", padX, 50, 240, 36, juce::Justification::centredLeft);
    g.setColour (Pal::accent);
    g.drawText ("CHOP", padX + (int) textWidth (logo, "AUTO") + 2, 50, 120, 36, juce::Justification::centredLeft);

    g.setColour (juce::Colours::white.withAlpha (0.16f));
    g.fillRect ((float) padX, 110.0f, (float) (W - 2 * padX), 1.0f);
    g.fillRect ((float) padX, 374.0f, (float) (W - 2 * padX), 1.0f);
    g.fillRect ((float) padX, 472.0f, (float) (W - 2 * padX), 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.10f));
    g.fillRect (816.0f, 484.0f, 1.0f, 188.0f);
    g.fillRect (516.0f, 392.0f, 1.0f, 64.0f);   // STYLE | CHOP SIZE | BARS | NEW groups
    g.fillRect (733.0f, 392.0f, 1.0f, 64.0f);
    g.fillRect (892.0f, 392.0f, 1.0f, 64.0f);

    // Notes under the style screen, BARS under the bar keys.
    g.setFont (Fonts::silkMed (11.0f, 0.1f));
    g.setColour (Pal::silkLo);
    {
        const auto kb = styleScreen.getBounds();
        g.drawText ("CLICK THE SCREEN FOR ALL " + juce::String (ac::numStyles) + " STYLES", kb.getX(), kb.getBottom() + 8, kb.getWidth(), 14, juce::Justification::centred);
        // (CHOP SIZE caption: drawn in paint, it swaps with the HELD pill)
        const auto bb = barKeys.getBounds();
        g.drawText ("BARS", bb.getX(), bb.getBottom() + 6, bb.getWidth(), 14, juce::Justification::centred);
        const auto cb = chopButton.getBounds().getUnion (slicesButton.getBounds());
        g.drawText ("NEW PATTERN / SLICES / RHYTHM", cb.getX() - 6, cb.getBottom() + 6, cb.getWidth() + 12, 14, juce::Justification::centred);
    }
}

void AutoChopAudioProcessorEditor::updateLicence()
{
    const auto& li = proc.licenceInfo;
    const auto t = li.buttonText();   // UPGRADE / TRIAL · N DAYS LEFT · UPGRADE / TRIAL ENDED · UPGRADE / LICENSED
    const bool warnCol = ! li.unlocked();   // no free tier: locked = silent, so the pill stays amber
    if (licenceButton.getButtonText() != t || (bool) licenceButton.getProperties()["warn"] != warnCol || licenceButton.getWidth() == 0)
    {
        licenceButton.setButtonText (t);
        licenceButton.getProperties().set ("warn", warnCol);
        const int w = (int) std::ceil (textWidth (Fonts::led (11.0f, 0.06f), t)) + 24;
        licenceButton.setBounds (padX, 88, w, 20);
        licenceButton.repaint();
    }
}

void AutoChopAudioProcessorEditor::pickStyle (int s)
{
    // A style sets its SWING, SPACE and MOVE (part of its sound), and CHOP SIZE unless you set that yourself.
    proc.pickStyle (s);
}

bool AutoChopAudioProcessorEditor::keyPressed (const juce::KeyPress& k)
{
    // Only while AutoChop's window has keyboard focus; otherwise the DAW gets Cmd-Z as usual.
    if (k.getModifiers().isCommandDown() && (k.getKeyCode() == 'Z' || k.getKeyCode() == 'z'))
    {
        closeChop();
        if (k.getModifiers().isShiftDown() ? proc.redo() : proc.undo()) flash (k.getModifiers().isShiftDown() ? "REDONE" : "UNDONE");
        return true;
    }
    return false;
}

void AutoChopAudioProcessorEditor::stepStyle (int delta)
{
    proc.pushUndoNow();
    const int cur = juce::jlimit (0, ac::numStyles - 1, (int) proc.apvts.getRawParameterValue ("style")->load());
    pickStyle (ac::styleAtBrowseIndex ((ac::browseIndexOf (cur) + delta + ac::numStyles) % ac::numStyles));
}

void AutoChopAudioProcessorEditor::showTab (int t)
{
    tab = juce::jlimit (0, numTabs - 1, t);
    const bool panelOpen = chopPanel.isVisible();
    for (int i = 0; i < tabButtons.size(); ++i) { tabButtons[i]->setVisible (! panelOpen); tabButtons[i]->getProperties().set ("warn", false); tabButtons[i]->setToggleState (i == tab, juce::dontSendNotification); }
    for (auto* k : knobs) k->slider.setVisible (! panelOpen && k->tab == tab);
    moveShapeButton.setVisible (! panelOpen && tab == tabSound);
    chipmunkKey.setVisible (! panelOpen && tab == tabPitch);
    syncKeys.setVisible (! panelOpen && tab == tabPitch);
    speedKeys->setVisible (! panelOpen && tab == tabPitch);
    keepPitchKey.setVisible (! panelOpen && tab == tabPitch);
    sliceWavsButton.setVisible (! panelOpen && tab == tabKeys);
    for (auto* b : { &vocalKeyButton, &trackKeyButton, &keyDownButton, &keyUpButton, &keyOnButton }) b->setVisible (! panelOpen && tab == tabKey);
    for (auto* c : std::initializer_list<juce::Component*> { &fillsKey, fillTypeKeys.get(), fillEveryKeys.get(), fillLenKeys.get(), &stutterFillButton }) c->setVisible (! panelOpen && tab == tabVary);
    for (auto* c : std::initializer_list<juce::Component*> { keysModeKeys.get(), keyPlayKeys.get(), &chokeKey }) c->setVisible (! panelOpen && tab == tabKeys);
    repaintDesign (secSound.expanded (4));
}

void AutoChopAudioProcessorEditor::exportSliceWavs()
{
    if (! proc.unlocked.load()) { openPro ("START YOUR FREE TRIAL TO EXPORT"); return; }
    juce::String err;
    const auto dir = proc.exportSlices (err);
    if (dir.isDirectory()) { flash ("SLICES SAVED TO MUSIC/99HERTZ/AUTOCHOP"); dir.revealToUser(); }
    else flash (err, true);
}

void AutoChopAudioProcessorEditor::openChop()
{
    if (chopPanel.eventIndex() < 0) return;
    for (auto* k : knobs) k->slider.setVisible (false);
    moveShapeButton.setVisible (false);
    chopPanel.setVisible (true);
    showTab (tab);
    chopPanel.setVisible (true);
    chopPanel.refresh();
    repaintDesign (secSound);
}

void AutoChopAudioProcessorEditor::closeChop()
{
    if (! chopPanel.isVisible()) return;
    chopPanel.setVisible (false);
    showTab (tab);
}

void AutoChopAudioProcessorEditor::showMoveMenu()
{
    juce::PopupMenu m;
    m.setLookAndFeel (&getLookAndFeel());
    m.addSectionHeader ("MOVE SHAPE (HOW THE REPEATS MOVE)");
    const int cur = (int) proc.apvts.getRawParameterValue ("moveShape")->load();
    for (int i = 0; i < ac::numMoveShapes; ++i)
        m.addItem (i + 1, juce::String (ac::moveShapeName (i)) + "  -  " + ac::moveShapeNote (i), true, i == cur);
    juce::Component::SafePointer<AutoChopAudioProcessorEditor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&moveShapeButton), [safe] (int r)
    {
        if (safe == nullptr || r == 0) return;
        safe->proc.pushUndoNow();
        auto* prm = safe->proc.apvts.getParameter ("moveShape");
        prm->beginChangeGesture(); prm->setValueNotifyingHost (prm->convertTo0to1 ((float) (r - 1))); prm->endChangeGesture();
        safe->timerCallback();
    });
}

void AutoChopAudioProcessorEditor::flipParam (const char* id)
{
    proc.pushUndoNow();
    auto* prm = proc.apvts.getParameter (id);
    prm->beginChangeGesture(); prm->setValueNotifyingHost (prm->getValue() > 0.5f ? 0.0f : 1.0f); prm->endChangeGesture();
    timerCallback();
}

void AutoChopAudioProcessorEditor::setKeyParam (const char* id, int index)
{
    auto* prm = proc.apvts.getParameter (id);
    prm->beginChangeGesture(); prm->setValueNotifyingHost (prm->convertTo0to1 ((float) index)); prm->endChangeGesture();
    timerCallback();
}

// 1.7: the VOCAL KEY / TRACK KEY menus: AUTO or OFF, then MAJOR | MINOR in two columns. In the TRACK KEY menu
// each key shows the shift it gives this vocal.
void AutoChopAudioProcessorEditor::showKeyMenu (bool track)
{
    const auto s = proc.getSnapshot();
    const int vocal = proc.vocalKeyNow (*s);
    const int cur = track ? proc.trackKeyParam() : proc.vocalKeyParam();
    auto shiftText = [] (int st) { return st == 0 ? juce::String ("0 ST") : (st > 0 ? "+" : "") + juce::String (st) + " ST"; };
    juce::PopupMenu m;
    m.setLookAndFeel (&getLookAndFeel());
    m.addSectionHeader (track ? "TRACK KEY" : "VOCAL KEY");
    {
        juce::PopupMenu::Item it (track ? juce::String ("OFF") : juce::String ("AUTO"));
        it.itemID = 1; it.isTicked = cur < 0;
        if (! track) it.shortcutKeyDescription = s->detectedKey >= 0 ? ac::keyName (s->detectedKey) : (s->hasAudio() ? juce::String ("NOT FOUND") : juce::String());
        m.addItem (it);
    }
    for (int mode = 0; mode < 2; ++mode)
    {
        if (mode == 1) m.addColumnBreak();
        m.addSectionHeader (mode == 0 ? "MAJOR" : "MINOR");
        for (int t = 0; t < 12; ++t)
        {
            const int k = mode * 12 + t;
            juce::PopupMenu::Item it (ac::keyName (k));
            it.itemID = k + 2; it.isTicked = cur == k;
            if (track && vocal >= 0) it.shortcutKeyDescription = shiftText (ac::keyShift (vocal, k));
            m.addItem (it);
        }
    }
    juce::Component::SafePointer<AutoChopAudioProcessorEditor> safe (this);
    auto* target = track ? &trackKeyButton : &vocalKeyButton;
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target), [safe, track] (int r)
    {
        if (safe == nullptr || r == 0) return;
        safe->proc.pushUndoNow();
        safe->setKeyParam (track ? "trackKey" : "vocalKey", r - 1);
        if (track && r > 1 && ! safe->proc.keyOnParam()) safe->setKeyParam ("keyOn", 1);   // 1.8: picking a track key turns it on
        const auto snap = safe->proc.getSnapshot();
        if (track && r > 1 && snap->hasAudio())
        {
            const int st = safe->proc.wantedKeyShift (*snap);
            safe->flash ("TRACK KEY " + ac::keyName (r - 2) + ": VOCAL " + (st == 0 ? juce::String ("ALREADY IN KEY") : (st > 0 ? "+" : "") + juce::String (st) + " ST"));
        }
    });
}

void AutoChopAudioProcessorEditor::flash (const juce::String& text, bool error)
{
    flashText = text; flashError = error; flashTicks = 90;
    timerCallback();
}

void AutoChopAudioProcessorEditor::loadFile (const juce::File& f)
{
    juce::String err;
    if (proc.loadFile (f, err)) flash ("LOADED " + f.getFileNameWithoutExtension().toUpperCase());
    else flash (err, true);
}

void AutoChopAudioProcessorEditor::browse()
{
    auto s = proc.getSnapshot();
    const juce::File start = s->path.isNotEmpty() ? juce::File (s->path).getParentDirectory()
                                                  : juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Load a vocal loop", start, "*.wav;*.aif;*.aiff;*.aifc;*.caf;*.flac;*.mp3;*.m4a;*.ogg");
    juce::Component::SafePointer<AutoChopAudioProcessorEditor> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              const auto f = fc.getResult();
                              if (f.existsAsFile()) safe->loadFile (f);
                          });
}

void AutoChopAudioProcessorEditor::saveWav()
{
    // Works in every host: saves to Music/99Hertz/AutoChop and shows the file in Finder / Explorer.
    if (! proc.unlocked.load()) { openPro ("START YOUR FREE TRIAL TO SAVE AUDIO"); return; }
    if (! proc.getSnapshot()->hasAudio()) { flash ("LOAD A VOCAL FIRST", true); return; }
    const auto dir = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("99Hertz").getChildFile ("AutoChop");
    auto f = dir.getChildFile (proc.suggestedFileName());
    if (f.existsAsFile()) f = f.getNonexistentSibling();
    juce::String err;
    const auto out = proc.renderToFile (f, err);
    if (out.existsAsFile()) { flash ("SAVED TO MUSIC/99HERTZ/AUTOCHOP"); out.revealToUser(); }
    else flash (err, true);
}

bool AutoChopAudioProcessorEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;aif;aiff;aifc;caf;flac;mp3;m4a;ogg")) return true;
    return false;
}

void AutoChopAudioProcessorEditor::setDropHover (bool on)
{
    if (dropHover == on) return;
    dropHover = on;   // (the whole-window overlay replaces the screen's own drop look)
    repaint();
}

void AutoChopAudioProcessorEditor::paintOverChildren (juce::Graphics& g)
{
    if (! dropHover) return;
    g.addTransform (juce::AffineTransform::scale (scale));
    auto r = juce::Rectangle<float> (0, 0, (float) W, (float) H);
    g.setColour (juce::Colours::black.withAlpha (0.7f));
    g.fillRoundedRectangle (r, 10.0f);
    g.setColour (Pal::accent);
    g.drawRoundedRectangle (r.reduced (6.0f), 10.0f, 3.0f);
    auto card = r.withSizeKeepingCentre (460.0f, 130.0f);
    drawScreen (g, card);
    g.setColour (Pal::accent.withAlpha (0.8f));
    g.drawRoundedRectangle (card, 5.0f, 1.5f);
    g.setFont (Fonts::led (34.0f, 0.1f));
    glowText (g, "DROP TO CHOP", card.withTrimmedBottom (40.0f), juce::Justification::centred, Pal::accent);
    g.setFont (Fonts::led (13.0f, 0.1f));
    glowText (g, "ANYWHERE ON AUTOCHOP", card.withTrimmedTop (60.0f), juce::Justification::centred, Pal::accent.withAlpha (0.7f));
}

void AutoChopAudioProcessorEditor::filesDropped (const juce::StringArray& files, int, int)
{
    setDropHover (false);
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;aif;aiff;aifc;caf;flac;mp3;m4a;ogg")) { loadFile (juce::File (f)); break; }
    display.repaint();
}

void AutoChopAudioProcessorEditor::mouseDown (const juce::MouseEvent& e)
{
    const auto pos = (e.position / scale).toInt();   // design units
    // Clicking empty panel space: close the chop controls / style browser.
    if (! e.mods.isPopupMenu() && ! ledArea.contains (pos)) { closeChop(); showBrowser (false); }
    if (! e.mods.isPopupMenu() || ! ledArea.contains (pos)) return;
    auto s = proc.getSnapshot();
    if (! s->hasAudio()) return;
    juce::PopupMenu m;
    m.setLookAndFeel (&getLookAndFeel());
    m.addSectionHeader ("LOOP TEMPO");
    m.addItem (1, "Double (" + juce::String (s->loopBpm * 2.0, 1) + " BPM)");
    m.addItem (2, "Half (" + juce::String (s->loopBpm * 0.5, 1) + " BPM)");
    m.addItem (3, "Back to detected (" + juce::String (s->detectedBpm, 1) + " BPM)");
    juce::Component::SafePointer<AutoChopAudioProcessorEditor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition(), [safe, s] (int r)
    {
        if (safe == nullptr || r == 0) return;
        safe->proc.setLoopBpm (r == 1 ? s->loopBpm * 2.0 : (r == 2 ? s->loopBpm * 0.5 : 0.0));
    });
}

void AutoChopAudioProcessorEditor::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (ledArea.contains ((e.position / scale).toInt())) proc.setLoopBpm (0.0);
}

static juce::String fmtBpm (double b)
{
    return std::abs (b - std::round (b)) < 0.05 ? juce::String (juce::roundToInt (b)) : juce::String (b, 1);
}

void AutoChopAudioProcessorEditor::timerCallback()
{
    {   // 1.6: Logic region drags (file promises); cheap when the window hasn't changed
        promisedrop::Handlers h;
        juce::Component::SafePointer<AutoChopAudioProcessorEditor> safe (this);
        h.onHover = [safe] (bool on) { if (safe != nullptr) safe->setDropHover (on); };
        h.onReceiving = [safe] { if (safe != nullptr) safe->flash ("GETTING THE REGION FROM YOUR DAW..."); };
        h.onFile = [safe] (const juce::File& f) { if (safe != nullptr) safe->loadFile (f); };
        h.onError = [safe] (const juce::String& e) { if (safe != nullptr) safe->flash (e.toUpperCase(), true); };
        promisedrop::attach (*this, std::move (h));
    }
    proc.collectGarbage();
    proc.regenerateIfNeeded();
    if (const int v = proc.licenceVersion.load(); v != seenLicenceVersion)
    {
        seenLicenceVersion = v;   // another instance unlocked, a trial ended, or the panel saved a key
        proPanel.licenceChanged();
        repaint();
    }
    updateLicence();
    if (! proc.unlocked.load() && ! shownLockedPanel) { proPanel.show ({}); shownLockedPanel = true; }

    auto v = [this] (const char* id) { return proc.apvts.getRawParameterValue (id)->load(); };
    const float pitch = v ("pitch");
    const int pst = juce::roundToInt (pitch);   // 1.5.1: whole semitones only
    const auto pitchText = pst == 0 ? juce::String ("0 ST") : (pst > 0 ? "+" : "") + juce::String (pst) + " ST";
    for (auto* k : knobs) if (k->paramId == "pitch") k->value = pitchText;
    const float fm = v ("formant");
    knob ("formant")->value = std::abs (fm) < 0.005f ? juce::String ("0") : (fm > 0 ? "+" : "") + juce::String (fm, 1);
    const int rnd = juce::roundToInt (v ("random"));
    knob ("random")->value = rnd <= 0 ? juce::String ("OFF") : juce::String (rnd) + " %";
    const int tone = juce::roundToInt (v ("tone"));
    knob ("tone")->value = tone == 0 ? juce::String ("FLAT") : (tone < 0 ? "DARK " + juce::String (-tone) : "THIN " + juce::String (tone));
    const float sw = v ("swing");
    knob ("swing")->value = sw < 50.25f ? juce::String ("STRAIGHT") : juce::String (sw, std::abs (sw - std::round (sw)) < 0.05f ? 0 : 1) + " %";
    knob ("gate")->value = juce::String (juce::roundToInt (v ("gate"))) + " %";
    const int fd = juce::roundToInt (v ("fade"));
    knob ("fade")->value = fd <= 0 ? juce::String ("TIGHT") : juce::String (fd) + " %";
    knob ("space")->value = juce::String (juce::roundToInt (v ("space"))) + " %";
    const int mix = juce::roundToInt (v ("mix"));
    knob ("mix")->value = mix >= 100 ? juce::String ("CHOPS") : (mix <= 0 ? juce::String ("LOOP") : juce::String (mix) + " % CHOPS");
    const int mv = juce::roundToInt (v ("move"));
    knob ("move")->value = mv <= 0 ? juce::String ("OFF") : juce::String (mv) + " %";
    const auto shapeText = "SHAPE: " + juce::String (ac::moveShapeName ((int) v ("moveShape")));
    if (moveShapeButton.getButtonText() != shapeText) moveShapeButton.setButtonText (shapeText);
    if (chopPanel.isVisible()) chopPanel.refresh();

    const auto s = proc.getSnapshot();
    {   // 1.7 TRACK KEY
        const int vk = proc.vocalKeyNow (*s), tk = proc.trackKeyParam();
        const auto vt = ! s->hasAudio() ? juce::String ("NO VOCAL") : s->detectedKey == -2 && proc.vocalKeyParam() < 0 ? juce::String ("LISTENING...") : (vk >= 0 ? ac::keyName (vk) : juce::String ("NOT FOUND"));
        if (vocalKeyButton.getButtonText() != vt) vocalKeyButton.setButtonText (vt);
        const auto tt = ac::keyName (tk);
        if (trackKeyButton.getButtonText() != tt) trackKeyButton.setButtonText (tt);
        trackKeyButton.getProperties().set ("lit", tk >= 0);
        vocalKeyButton.getProperties().set ("lit", proc.vocalKeyParam() >= 0);
        const int st = s->hasAudio() ? s->keySemis : proc.wantedKeyShift (*s);
        const bool kon = proc.keyOnParam();
        const auto tabText = ! kon ? juce::String ("KEY: OFF") : st == 0 ? juce::String ("KEY: ON") : "KEY " + juce::String (st > 0 ? "+" : "") + juce::String (st) + " ST";
        if (keyOnButton.getButtonText() != (kon ? "ON" : "OFF")) keyOnButton.setButtonText (kon ? "ON" : "OFF");
        keyOnButton.setToggleState (kon, juce::dontSendNotification);
        keyOnButton.getProperties().set ("lit", kon);
        keyDownButton.setEnabled (kon); keyUpButton.setEnabled (kon);
        if (tabButtons[tabKey]->getButtonText() != tabText) tabButtons[tabKey]->setButtonText (tabText);
        shownShift += ((float) st - shownShift) * 0.25f;   // the note strip slides to the new key
        if (std::abs ((float) st - shownShift) < 0.01f) shownShift = (float) st;
    }
    const bool has = s->hasAudio();
    bpmDown.setEnabled (has); bpmUp.setEnabled (has);
    {   // 1.8 PLAY
        const bool on = proc.playParam();
        if (playButton.getButtonText() != (on ? "PLAY ON" : "PLAY OFF")) playButton.setButtonText (on ? "PLAY ON" : "PLAY OFF");
        playButton.setToggleState (on, juce::dontSendNotification);
        playButton.getProperties().set ("lit", on);
        playButton.getProperties().set ("warn", ! on);
    }
    if (sizeFollow.isVisible() != proc.sizeHeld.load()) { sizeFollow.setVisible (proc.sizeHeld.load()); repaintDesign (sizeFollow.getBounds().expanded (24)); }
    for (auto [b, id] : { std::pair<juce::TextButton*, const char*> { &chipmunkKey, "chipmunk" }, { &fillsKey, "fills" }, { &chokeKey, "keyChoke" }, { &keepPitchKey, "keepPitch" } })
    {
        const bool on = proc.apvts.getRawParameterValue (id)->load() > 0.5f;
        if (b->getToggleState() != on) b->setToggleState (on, juce::dontSendNotification);
    }
    if (undoButton.isEnabled() != proc.canUndo()) undoButton.setEnabled (proc.canUndo());   // greyed out when there's nothing to undo
    if (redoButton.isEnabled() != proc.canRedo()) redoButton.setEnabled (proc.canRedo());
    const int gs = proc.grabState.load();
    const bool grabbing = gs == ACP::grabArmed || gs == ACP::grabRecording;
    const bool blink = grabbing && (juce::Time::getMillisecondCounter() / 300) % 2 == 0;
    if (grabButton.getToggleState() != blink) grabButton.setToggleState (blink, juce::dontSendNotification);
    grabButton.getProperties().set ("lit", grabbing);
    if (const auto m = proc.takeMessage(); m.isNotEmpty()) flash (m, m.contains ("CANCEL") || m.startsWith ("NOTHING") || m.startsWith ("SET"));
    if (grabbing)
    {
        ledLabel = "RECORD";
        ledText = gs == ACP::grabRecording ? "RECORDING... " + juce::String (proc.grabBarsUi.load()) + (proc.grabBarsUi.load() == 1 ? " BAR" : " BARS")
                                           : juce::String ("WAITING FOR THE BAR");
        ledRightLabel = "HOST BPM";
        ledRightText = fmtBpm (proc.uiBpm.load());
    }
    else if (has)
    {
        ledLabel = "LOOP  " + juce::String (s->loopBeats) + " BEATS";
        if (! proc.keyOnParam()) ledLabel << "   KEY OFF";   // 1.8: no key shift at all
        else if (const int vk = proc.vocalKeyNow (*s); vk >= 0)   // 1.7: the vocal's key (as it plays) on the main screen
            ledLabel << "   " << ac::keyName (ac::keyTransposed (vk, s->keySemis));
        ledText = juce::File::createFileWithoutCheckingPath ("/" + s->name).getFileNameWithoutExtension().toUpperCase();
        ledRightLabel = "LOOP BPM";
        ledRightText = fmtBpm (s->loopBpm);
    }
    else
    {
        ledLabel = "AUTOCHOP";
        ledText = "DROP A VOCAL LOOP";
        ledRightLabel = "HOST BPM";
        ledRightText = fmtBpm (proc.uiBpm.load());
    }
    if (! proc.unlocked.load()) { ledLabel = "LOCKED: NO SOUND"; if (proc.licenceInfo.kind == hz::LicenceInfo::needsActivation) ledText = "ACTIVATE THIS COMPUTER"; else if (! has) ledText = "START YOUR FREE TRIAL"; }
    if (flashTicks > 0) { --flashTicks; ledText = flashText; }

    display.repaint();
    styleScreen.repaint();
    if (browser.isVisible()) browser.repaint();
    dragTile.repaint();
    repaintDesign (ledArea.expanded (12));
    repaintDesign (secSound);
}

// 1.7 TRACK KEY tab: captions, the SHIFT screen and the note strip (what the vocal sings, sliding with the shift;
// the lamps show the notes of the track's key).
void AutoChopAudioProcessorEditor::paintKeyTab (juce::Graphics& g)
{
    const auto s = proc.getSnapshot();
    const bool has = s->hasAudio();
    auto cap = [&] (juce::Rectangle<int> b, const juce::String& t)
    {
        g.setFont (Fonts::silkMed (11.0f, 0.08f));
        g.setColour (Pal::silkLo);
        g.drawFittedText (t, b.getX() - 4, b.getBottom() + 4, b.getWidth() + 8, 14, juce::Justification::centred, 1, 0.8f);
    };
    const bool byHand = proc.vocalKeyParam() >= 0;
    // (a found key with a small lead over a key a fifth away is right about half the time: say so)
    const bool kon = proc.keyOnParam();
    cap (keyOnButton.getBounds(), kon ? "KEY SHIFT" : "KEY SHIFT OFF");
    cap (vocalKeyButton.getBounds(), byHand ? "VOCAL KEY (SET BY YOU)" : s->keyFromName ? "VOCAL KEY (FILE NAME)"
                                   : AutoChopAudioProcessor::keyNeedsCheck (*s) ? "VOCAL KEY (FOUND: CHECK IT)" : "VOCAL KEY (FOUND)");
    cap (trackKeyButton.getBounds(), kon ? "TRACK KEY" : "TRACK KEY: PICK ONE TO TURN ON");
    const int want = proc.wantedKeyShift (*s);
    const bool busy = has && want != s->keySemis;
    cap (keyShiftScreen, ! kon ? "AS LOADED" : busy ? "SHIFTING..." : "WHOLE VOCAL");
    const int nudge = proc.keyNudgeParam();
    cap (keyDownButton.getBounds().getUnion (keyUpButton.getBounds()), ! kon ? juce::String ("BY HAND (OFF)") : nudge == 0 ? juce::String ("BY HAND") : "BY HAND " + juce::String (nudge > 0 ? "+" : "") + juce::String (nudge));

    // > between the key buttons, = before the shift
    g.setColour (Pal::silkLo);
    {
        const float y = (float) vocalKeyButton.getBounds().getCentreY() - 1.0f;
        const float x1 = (float) vocalKeyButton.getRight() + 15.0f;
        juce::Path a; a.startNewSubPath (x1, y - 7.0f); a.lineTo (x1 + 9.0f, y); a.lineTo (x1, y + 7.0f);
        g.strokePath (a, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        const float x2 = (float) trackKeyButton.getRight() + 14.0f;
        g.fillRect (x2, y - 4.0f, 12.0f, 2.0f); g.fillRect (x2, y + 2.0f, 12.0f, 2.0f);
    }
    // SHIFT screen
    {
        auto r = keyShiftScreen.toFloat();
        drawScreen (g, r);
        const int st = has ? s->keySemis : want;
        const auto t = ! kon && ! busy ? juce::String ("OFF") : st == 0 ? juce::String ("0 ST") : (st > 0 ? "+" : "") + juce::String (st) + " ST";
        g.setFont (Fonts::led (22.0f, 0.04f));
        glowText (g, t, r, juce::Justification::centred, (busy || ! kon ? Pal::accent.withAlpha (0.55f) : Pal::accent));
    }
    // Note strip
    {
        const auto R = keyStrip.toFloat();
        const float cw = R.getWidth() / 12.0f;
        const auto bars = R.withTrimmedBottom (16.0f);
        const int track = kon ? proc.trackKeyParam() : -1;
        const int vk = proc.vocalKeyNow (*s);
        const int scaleKey = track >= 0 ? track : (vk >= 0 ? ac::keyTransposed (vk, s->keySemis) : -1);
        const int root = scaleKey >= 0 ? ac::keyScaleRoot (scaleKey) : -1;
        auto inScale = [root] (int pc) { if (root < 0) return false; const int d = ((pc - root) % 12 + 12) % 12; return d == 0 || d == 2 || d == 4 || d == 5 || d == 7 || d == 9 || d == 11; };
        for (int pc = 0; pc < 12; ++pc)
        {
            auto c = juce::Rectangle<float> (R.getX() + pc * cw, bars.getY(), cw, bars.getHeight()).reduced (2.0f, 0.0f);
            const bool lit = inScale (pc), tonic = scaleKey >= 0 && pc == ac::keyTonic (scaleKey);
            g.setColour (Pal::screen);
            g.fillRoundedRectangle (c, 3.0f);
            g.setColour (lit ? Pal::accent.withAlpha (tonic ? 0.9f : 0.45f) : Pal::lampOff);
            g.fillRoundedRectangle (c.withHeight (3.0f), 1.5f);
            g.setFont (Fonts::silkSemi (12.0f, 0.08f));
            g.setColour (lit ? (tonic ? Pal::accent : Pal::silk) : Pal::silkLo);
            g.drawText (ac::noteName (pc), juce::Rectangle<float> (R.getX() + pc * cw, bars.getBottom() + 2.0f, cw, 14.0f), juce::Justification::centred, false);
        }
        if (has && s->detectedKey >= -1)
        {
            float mx = 0.0f;
            for (auto v : s->chroma) mx = juce::jmax (mx, v);
            const int speedSemis = s->keepPitch || std::abs (s->speed - 1.0f) < 1.0e-4f ? 0 : (int) std::lround (12.0 * std::log2 ((double) s->speed));
            g.saveState();
            g.reduceClipRegion (bars.toNearestInt());
            for (int j = 0; j < 12 && mx > 0.0f; ++j)
            {
                const float v = s->chroma[(size_t) j] / mx;
                if (v < 0.02f) continue;
                float pos = std::fmod ((float) (j + speedSemis) + shownShift, 12.0f);
                if (pos < 0.0f) pos += 12.0f;
                const float h = (bars.getHeight() - 8.0f) * v;
                for (float wrap : { 0.0f, -12.0f })   // a bar sliding off the right comes back on the left
                {
                    auto b = juce::Rectangle<float> (R.getX() + (pos + wrap) * cw + cw * 0.22f, bars.getBottom() - 2.0f - h, cw * 0.56f, h);
                    g.setColour (Pal::accent.withAlpha (0.22f));
                    g.fillRoundedRectangle (b.expanded (2.0f, 1.0f), 3.0f);
                    g.setColour (Pal::accent.withAlpha (0.85f));
                    g.fillRoundedRectangle (b, 2.0f);
                }
            }
            g.restoreState();
        }
    }
}

void AutoChopAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.addTransform (juce::AffineTransform::scale (scale));
    g.drawImage (background, juce::Rectangle<float> (0, 0, (float) W, (float) H));

    // Licensed: the licence email in small print beside the LICENSED pill.
    if (proc.licenceInfo.kind == hz::LicenceInfo::pro && proc.licenceInfo.email.isNotEmpty())
    {
        const auto lb = licenceButton.getBounds();
        g.setFont (Fonts::silkMed (12.0f, 0.04f));
        g.setColour (Pal::silkMid);
        g.drawFittedText (proc.licenceInfo.ownerText(), { lb.getRight() + 8, lb.getY(), ledArea.getX() - lb.getRight() - 16, lb.getHeight() },
                          juce::Justification::centredLeft, 1, 0.8f);
    }

    // ── LED display ──
    {
        auto r = ledArea.toFloat();
        drawScreen (g, r);
        auto in = r.reduced (20.0f, 11.0f);
        auto right = in.removeFromRight (84.0f);
        const bool warnLabel = ! proc.unlocked.load();
        g.setFont (Fonts::led (12.0f, 0.14f));
        glowText (g, ledLabel, in.removeFromTop (16.0f), juce::Justification::centredLeft, (warnLabel ? Pal::warn : Pal::accent).withAlpha (0.8f));
        float fs = 21.0f;
        while (fs > 12.0f && textWidth (Fonts::led (fs, 0.04f), ledText) > in.getWidth() - 6.0f) fs -= 1.0f;
        g.setFont (Fonts::led (fs, 0.04f));
        juce::String shown = ledText;
        while (shown.length() > 4 && textWidth (Fonts::led (fs, 0.04f), shown) > in.getWidth() - 6.0f) shown = shown.dropLastCharacters (2) + juce::String::fromUTF8 ("\xe2\x80\xa6");
        glowText (g, shown, in, juce::Justification::centredLeft, flashTicks > 0 && flashError ? Pal::warn : Pal::accent);
        g.setFont (Fonts::led (12.0f, 0.14f));
        glowText (g, ledRightLabel, right.removeFromTop (16.0f), juce::Justification::centredRight, Pal::accent.withAlpha (0.75f));
        g.setFont (Fonts::led (21.0f, 0.04f));
        glowText (g, ledRightText, right, juce::Justification::centredRight, Pal::accent);
    }

    // ── Section titles ──
    auto title = [&] (juce::Rectangle<int> s, const juce::String& t, bool on)
    {
        auto r = s.toFloat().withHeight (20.0f);
        if (on) { g.setColour (Pal::accent.withAlpha (0.3f)); g.fillEllipse (r.getX() - 2.5f, r.getCentreY() - 6.0f, 12.0f, 12.0f); }
        g.setColour (on ? Pal::accent : Pal::lampOff);
        g.fillEllipse (r.getX() + 1.0f, r.getCentreY() - 3.5f, 7.0f, 7.0f);
        g.setFont (Fonts::silkBold (16.0f, 0.22f));
        g.setColour (Pal::silk);
        g.drawText (t, r.withTrimmedLeft (17.0f), juce::Justification::centredLeft);
    };
    const bool on = proc.unlocked.load();
    title ({ padX, secStyle.getCentreY() - 10, 80, 20 }, "STYLE", on);
    if (! sizeFollow.isVisible())
    {
        const auto zb = sizeKeys.getBounds();
        g.setFont (Fonts::silkMed (11.0f, 0.1f));
        g.setColour (Pal::silkLo);
        g.drawText ("CHOP SIZE", zb.getX() - 6, zb.getBottom() + 6, zb.getWidth() + 12, 14, juce::Justification::centred);
    }
    if (! chopPanel.isVisible())
    {
        // (the tabs are in the title row) + captions + one short line of help per tab
        g.setFont (Fonts::silkMed (11.0f, 0.08f));
        g.setColour (Pal::silkLo);
        auto help = [&] (const juce::String& t) { g.drawFittedText (t, secSound.getX(), secSound.getBottom() - 18, secSound.getWidth(), 16, juce::Justification::centredLeft, 1, 0.85f); };
        auto cap = [&] (juce::Component& c, const juce::String& t) { g.drawFittedText (t, c.getX() - 4, c.getBottom() + 4, c.getWidth() + 8, 14, juce::Justification::centred, 1, 0.8f); };
        if (tab == tabPitch)
        {
            const int si = (int) proc.apvts.getRawParameterValue ("speed")->load();
            const bool keep = proc.apvts.getRawParameterValue ("keepPitch")->load() > 0.5f;
            const float sp = ac::speedFor (si);
            const int st = juce::roundToInt (12.0f * std::log2 (sp));
            cap (chipmunkKey, "VOICE FOLLOWS PITCH"); cap (syncKeys, "TEMPO SYNC");
            cap (*speedKeys, sp == 1.0f ? juce::String ("SPEED OF THE VOCAL")
                                        : "SPEED " + juce::String (ac::speedName (si)) + (keep ? " (SAME PITCH)" : " (" + juce::String (st > 0 ? "+" : "") + juce::String (st) + " ST)"));
            cap (keepPitchKey, "OFF = TAPE STYLE");
            help ("SPEED CHOPS A FASTER OR SLOWER VOCAL. CHIPMUNK ON = THE PITCH-UP SOUND. OFF = SAME VOICE, NEW NOTE.");
        }
        if (tab == tabVary)
        {
            cap (fillsKey, "ON / OFF"); cap (*fillTypeKeys, "FILL"); cap (*fillEveryKeys, "EVERY (BARS)"); cap (*fillLenKeys, "LENGTH");
            cap (stutterFillButton, "TECH HOUSE VOCAL FILL");
            help ("FILLS: A ROLL, REVERSE, TAPE STOP, DROP, RISE OR RAMP AT THE END OF EVERY 4 OR 8 BARS. STUTTER FILL: A NEW 4-BAR PATTERN.");
        }
        if (tab == tabKey) paintKeyTab (g);
        if (tab == tabKeys)
        {
            cap (*keysModeKeys, "PLAY ON KEYBOARD"); cap (*keyPlayKeys, "KEY"); cap (chokeKey, "NEW KEY CUTS");
            cap (sliceWavsButton, "EACH SLICE AS A WAV");
            if (proc.keysMode() == ac::keysGate)
                help ("ON NOTES: THE PATTERN PLAYS ONLY WHILE A MIDI NOTE IS HELD. DRAW NOTES WHERE YOU WANT CHOPS.");
            else help ("C3 PLAYS SLICE 1, C#3 SLICE 2... BELOW C3 TRANSPOSES. KEYS STOPS THE PATTERN. ON NOTES: CHOPS ONLY WHILE A NOTE IS HELD.");
        }
    }
    title (secExport, "EXPORT", on);
    {
        g.setFont (Fonts::silkMed (11.0f, 0.08f));
        g.setColour (Pal::silkLo);
        const auto sb = saveButton.getBounds();
        g.drawFittedText ("SAVES TO MUSIC / 99HERTZ / AUTOCHOP", sb.getX(), sb.getBottom() + 6, sb.getWidth(), 14, juce::Justification::centred, 1, 0.8f);
    }

    // ── Dial labels + values ──
    for (auto* k : knobs)
    {
        if (! k->slider.isVisible()) continue;
        const auto sb = k->slider.getBounds();
        auto cell = juce::Rectangle<float> ((float) sb.getCentreX() - 46.0f, (float) sb.getBottom() + 10.0f, 92.0f, 16.0f);
        g.setFont (Fonts::silkSemi (13.0f, 0.16f));
        g.setColour (Pal::silk);
        g.drawFittedText (k->label, cell.toNearestInt(), juce::Justification::centred, 1, 0.8f);
        g.setFont (Fonts::led (13.0f, 0.04f));
        g.setColour (Pal::accent);
        g.drawFittedText (k->value, cell.translated (0, 17.0f).toNearestInt(), juce::Justification::centred, 1, 0.75f);
    }
}
