// AutoChop – UI (99Hertz hardware look: brushed panel, knurled dials, lit keys, LED screens)
#include "PluginEditor.h"
#include "BinaryData.h"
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
            g.setColour (c.withAlpha (over ? 0.22f : 0.12f));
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
            g.setFont (Fonts::led (11.0f, 0.06f));
            g.setColour (warnCol ? Pal::warn : Pal::accent);
            g.drawText (b.getButtonText(), b.getLocalBounds(), juce::Justification::centred);
            return;
        }
        const bool locked = (bool) b.getProperties().getWithDefault ("locked", false);
        const bool on  = b.getToggleState() && ! locked;
        const bool lit = on || ((bool) b.getProperties().getWithDefault ("lit", false) && ! locked);
        auto r = b.getLocalBounds().toFloat().reduced (1.0f).withTrimmedBottom (3.0f);
        if (on || down) r.translate (0.0f, 2.0f);
        const bool small = r.getHeight() < 34.0f;

        const float lw = small ? 20.0f : 30.0f, lh = small ? 3.0f : 4.0f;
        auto lamp = juce::Rectangle<float> (r.getCentreX() - lw / 2, r.getY() + (small ? 6.0f : 9.0f), lw, lh);
        if (lit)
        {
            g.setColour (Pal::accent.withAlpha (0.25f));
            g.fillRoundedRectangle (lamp.expanded (3.0f, 2.5f), 3.0f);
            g.setColour (Pal::accent);
        }
        else g.setColour (Pal::lampOff);
        g.fillRoundedRectangle (lamp, lh / 2);

        if (locked)
            padlock (g, { r.getRight() - 17.0f, r.getY() + 6.0f, 9.0f, 11.0f }, Pal::silkLo);
        float fs = small ? 12.0f : 14.5f;   // shrink long labels (STUTTER HOUSE) to fit the key
        while (fs > 10.0f && textWidth (Fonts::silkSemi (fs, 0.14f), b.getButtonText()) > r.getWidth() - 10.0f) fs -= 0.5f;
        g.setFont (Fonts::silkSemi (fs, fs < 13.0f ? 0.08f : 0.14f));
        g.setColour (on ? juce::Colour (0xfff2f2ef) : Pal::silkMid.withAlpha (b.isEnabled() ? 1.0f : 0.5f));
        g.drawText (b.getButtonText(), r.withTrimmedTop (lamp.getBottom() - r.getY()), juce::Justification::centred);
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

    const char* feats[] = { "Drop in a vocal loop: it finds the syllables and slices it",
                            "Five chop styles, from deep house to stutter house",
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

    if (s == nullptr || ! s->hasAudio())
    {
        g.setFont (Fonts::led (12.0f, 0.14f));
        glowText (g, "NO LOOP LOADED", head, juce::Justification::centredLeft, Pal::accent.withAlpha (0.55f));
        g.setFont (Fonts::led (26.0f, 0.08f));
        glowText (g, dragHover ? "DROP IT" : "DROP A VOCAL LOOP HERE", in.withTrimmedBottom (24.0f), juce::Justification::centred, Pal::accent);
        g.setFont (Fonts::led (13.0f, 0.1f));
        glowText (g, "WAV OR AIFF  -  OR PRESS LOAD", in.withTrimmedTop (60.0f), juce::Justification::centred, Pal::accent.withAlpha (0.6f));
        return;
    }

    const auto& pat = s->pattern;
    const float swing = proc.apvts.getRawParameterValue ("swing")->load();
    const float gate = proc.apvts.getRawParameterValue ("gate")->load();
    const int evIdx = proc.uiEvent.load();
    const int curSlice = evIdx >= 0 && evIdx < (int) pat.events.size() ? pat.events[(size_t) evIdx].slice : -1;

    g.setFont (Fonts::led (12.0f, 0.12f));
    const juce::String left = juce::String ((int) s->slices.size()) + " SLICES   " + ac::styleName (pat.style) + "   " + juce::String (pat.bars)
                              + (pat.bars == 1 ? " BAR" : " BARS") + "   #" + juce::String (pat.seed % 10000).paddedLeft ('0', 4);
    glowText (g, left, head, juce::Justification::centredLeft, Pal::accent.withAlpha (0.7f));
    const int sync = (int) proc.apvts.getRawParameterValue ("sync")->load();
    glowText (g, "HOST " + juce::String (proc.uiBpm.load(), 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " BPM   " + ac::syncName (sync),
              head, juce::Justification::centredRight, Pal::accent.withAlpha (0.7f));

    auto lane = in.removeFromBottom (44.0f);
    in.removeFromBottom (10.0f);
    in.removeFromTop (6.0f);
    const auto wave = in;

    // Waveform, coloured by slice: used slices lit, unused dim, the one playing glows.
    const int W = juce::jmax (1, (int) wave.getWidth());
    if (peaksFor != s->source.get() || peaksWidth != W || peaksFrom != juce::jmax (0, s->slices.front().start - s->source->buf.getNumSamples() / 50)) buildPeaks (*s, W);
    std::vector<bool> used (s->slices.size(), false);
    for (auto& e : pat.events) if (e.slice >= 0 && e.slice < (int) used.size()) used[(size_t) e.slice] = true;
    // Show the part of the file that has vocal in it (loops often start or end with silence).
    const int total = s->source->buf.getNumSamples();
    const int pad = total / 50;
    const int v0 = juce::jmax (0, s->slices.front().start - pad), v1 = juce::jmin (total, s->slices.back().end + pad);
    const int n = juce::jmax (1, v1 - v0);
    float pk = 0.02f;
    for (int x = 0; x < W; ++x) pk = juce::jmax (pk, -pMin[(size_t) x], pMax[(size_t) x]);
    const float mid = wave.getCentreY(), half = wave.getHeight() * 0.5f / pk * 0.92f;

    auto sliceX = [&] (int sample) { return wave.getX() + (float) (sample - v0) / (float) n * wave.getWidth(); };
    if (curSlice >= 0 && proc.uiPlaying.load())
    {
        const auto& sl = s->slices[(size_t) curSlice];
        g.setColour (Pal::accent.withAlpha (0.13f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (sliceX (sl.start), wave.getY(), sliceX (sl.end), wave.getBottom()));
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
        if (inside && (int) si == curSlice && proc.uiPlaying.load()) c = Pal::level;
        g.setColour (c);
        const float y0 = mid - pMax[(size_t) x] * half, y1 = mid - pMin[(size_t) x] * half;
        g.fillRect (wave.getX() + (float) x, y0, 1.0f, juce::jmax (1.0f, y1 - y0));
    }
    // Slice markers + numbers.
    g.setFont (Fonts::led (10.0f, 0.0f));
    float lastLabel = -100.0f;
    for (size_t i = 0; i < s->slices.size(); ++i)
    {
        const float x = sliceX (s->slices[i].start);
        g.setColour (Pal::accent.withAlpha (used[i] ? 0.7f : 0.3f));
        g.fillRect (x, wave.getY(), 1.0f, wave.getHeight());
        if (x - lastLabel >= 16.0f)
        {
            g.setColour (Pal::accent.withAlpha (used[i] ? 0.95f : 0.45f));
            g.drawText (juce::String ((int) i + 1), juce::Rectangle<float> (x + 2.0f, wave.getY() - 2.0f, 20.0f, 11.0f), juce::Justification::centredLeft);
            lastLabel = x;
        }
    }

    // Pattern lane.
    const float totalBeats = (float) pat.bars * 4.0f;
    const int steps = pat.bars * 16;
    for (int st = 0; st <= steps; ++st)
    {
        const float x = lane.getX() + (float) ac::tickToBeats (st * ac::ticksPerStep, 50.0f) / totalBeats * lane.getWidth();
        const float a = st % 16 == 0 ? 0.45f : (st % 4 == 0 ? 0.2f : 0.07f);
        g.setColour (Pal::accent.withAlpha (a));
        g.fillRect (x, lane.getY(), 1.0f, lane.getHeight());
    }
    g.setFont (Fonts::led (10.5f, 0.0f));
    for (size_t i = 0; i < pat.events.size(); ++i)
    {
        const auto& e = pat.events[i];
        const float x0 = lane.getX() + (float) ac::tickToBeats (e.tick, swing) / totalBeats * lane.getWidth();
        const float w = juce::jmax (3.0f, (float) e.len * gate / 100.0f / (float) pat.lengthTicks() * lane.getWidth() - 1.0f);
        auto r = juce::Rectangle<float> (x0 + 0.5f, lane.getY() + 4.0f, juce::jmin (w, lane.getRight() - x0 - 0.5f), lane.getHeight() - 8.0f);
        const bool now = (int) i == evIdx && proc.uiPlaying.load();
        g.setColour (Pal::accent.withAlpha (now ? 0.95f : 0.25f + 0.45f * e.level / 100.0f));
        g.fillRoundedRectangle (r, 2.0f);
        if (r.getWidth() >= 14.0f)
        {
            juce::String t = juce::String (e.slice + 1);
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
        const float x = lane.getX() + (float) u * lane.getWidth();
        g.setColour (Pal::level);
        g.fillRect (x, lane.getY() - 2.0f, 1.5f, lane.getHeight() + 4.0f);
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

// ── Editor ────────────────────────────────────────────────────────────────────
static juce::RangedAudioParameter& P (AutoChopAudioProcessor& p, const char* id) { return *p.apvts.getParameter (id); }

static constexpr int W = 1000, H = 620, padX = 44;

AutoChopAudioProcessorEditor::AutoChopAudioProcessorEditor (AutoChopAudioProcessor& p)
    : AudioProcessorEditor (&p), proc (p),
      styleKeys (P (p, "style"), { "DEEP HOUSE", "STUTTER HOUSE", "UK GARAGE", "FUTURE POP", "AMBIENT" }),
      barKeys (P (p, "bars"), { "1", "2", "4" }),
      syncKeys (P (p, "sync"), { "STRETCH", "VARI", "OFF" }),
      display (p), dragTile (p), proPanel (p)
{
    laf.reset (new HardwareLookAndFeel());
    setLookAndFeel (laf.get());

    barKeys.gap = 6; syncKeys.gap = 6; styleKeys.gap = 8;
    for (auto* c : std::initializer_list<juce::Component*> { &styleKeys, &barKeys, &syncKeys, &loadButton, &chopButton, &saveButton,
                                                             &bpmDown, &bpmUp, &display, &dragTile, &licenceButton })
        addAndMakeVisible (c);

    styleKeys.onPick = [this] (int s) { pickStyle (s); };
    barKeys.onPick = [this] (int) { proc.regenerateIfNeeded(); };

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
    bpmDown.setTooltip ("Loop tempo -1 BPM (right-click the screen for x2 / half / reset)");
    bpmUp.setTooltip ("Loop tempo +1 BPM (right-click the screen for x2 / half / reset)");
    auto nudge = [this] (double d)
    {
        auto s = proc.getSnapshot();
        if (! s->hasAudio()) return;
        proc.setLoopBpm (std::round (s->loopBpm) + d);
    };
    bpmDown.onClick = [nudge] { nudge (-1.0); };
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
    addKnob ("space", "SPACE");
    addKnob ("mix", "MIX");

    addChildComponent (proPanel);   // last, so it sits on top
    setSize (W, H);
    updateLicence();
    if (! proc.unlocked.load()) { proPanel.show ({}); shownLockedPanel = true; }
    timerCallback();
    startTimerHz (30);
}

AutoChopAudioProcessorEditor::~AutoChopAudioProcessorEditor() { setLookAndFeel (nullptr); }

AutoChopAudioProcessorEditor::Knob& AutoChopAudioProcessorEditor::addKnob (const juce::String& id, const juce::String& label)
{
    auto* k = knobs.add (new Knob());
    k->label = label; k->paramId = id;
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
    return *k;
}

AutoChopAudioProcessorEditor::Knob* AutoChopAudioProcessorEditor::knob (const juce::String& id)
{
    for (auto* k : knobs) if (k->paramId == id) return k;
    return nullptr;
}

void AutoChopAudioProcessorEditor::resized()
{
    ledArea = { 300, 30, 400, 66 };
    bpmDown.setBounds (712, 36, 40, 54);
    bpmUp.setBounds (756, 36, 40, 54);
    loadButton.setBounds (W - padX - 130, 36, 130, 54);

    display.setBounds (padX, 122, W - 2 * padX, 214);

    secStyle = { padX, 352, W - 2 * padX, 80 };
    styleKeys.setBounds (padX + 80, 360, 524, 50);
    barKeys.setBounds (668, 360, 128, 50);
    chopButton.setBounds (812, 360, W - padX - 812, 50);

    secSound = { padX, 452, 672, 160 };
    const int D = 64, cy = 520, cell = 112;
    int i = 0;
    for (auto* k : knobs) k->slider.setBounds (secSound.getX() + cell * i++ + (cell - D) / 2, cy - D / 2, D, D);

    secSync = { 730, 452, W - padX - 730, 64 };
    syncKeys.setBounds (730, 474, W - padX - 730, 42);
    secExport = { 730, 528, W - padX - 730, 80 };
    dragTile.setBounds (730, 550, 142, 54);
    saveButton.setBounds (880, 550, W - padX - 880, 54);

    proPanel.setBounds (getLocalBounds());
    renderBackground();
    updateLicence();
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
    g.fillRect ((float) padX, 346.0f, (float) (W - 2 * padX), 1.0f);
    g.fillRect ((float) padX, 442.0f, (float) (W - 2 * padX), 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.10f));
    g.fillRect (716.0f, 452.0f, 1.0f, 150.0f);

    // Notes under the style keys, BARS under the bar keys.
    g.setFont (Fonts::silkMed (11.0f, 0.1f));
    g.setColour (Pal::silkLo);
    {
        const auto kb = styleKeys.getBounds();
        const int kw = (kb.getWidth() - 4 * styleKeys.gap) / 5;
        for (int i = 0; i < 5; ++i)
            g.drawText (ac::styleNote (i), kb.getX() + i * (kw + styleKeys.gap) - 4, kb.getBottom() + 4, kw + 8, 14, juce::Justification::centred);
        const auto bb = barKeys.getBounds();
        g.drawText ("BARS", bb.getX(), bb.getBottom() + 4, bb.getWidth(), 14, juce::Justification::centred);
        const auto cb = chopButton.getBounds();
        g.drawText ("NEW RANDOM PATTERN", cb.getX(), cb.getBottom() + 4, cb.getWidth(), 14, juce::Justification::centred);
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
    // A style key also sets SWING and SPACE to suit it (the dials stay free to move after).
    for (auto [id, v] : { std::pair<const char*, float> { "swing", ac::styleSwing (s) }, { "space", ac::styleSpace (s) } })
    {
        auto* prm = proc.apvts.getParameter (id);
        prm->beginChangeGesture();
        prm->setValueNotifyingHost (prm->convertTo0to1 (v));
        prm->endChangeGesture();
    }
    proc.regenerateIfNeeded();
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
    chooser = std::make_unique<juce::FileChooser> ("Load a vocal loop", start, "*.wav;*.aif;*.aiff;*.flac;*.mp3");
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
    if (! proc.unlocked.load()) { openPro ("START YOUR FREE TRIAL TO SAVE AUDIO"); return; }
    if (! proc.getSnapshot()->hasAudio()) { flash ("LOAD A VOCAL FIRST", true); return; }
    const auto start = juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile (proc.suggestedFileName());
    chooser = std::make_unique<juce::FileChooser> ("Save the chopped vocal", start, "*.wav");
    juce::Component::SafePointer<AutoChopAudioProcessorEditor> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              auto f = fc.getResult();
                              if (f == juce::File()) return;
                              f = f.withFileExtension ("wav");
                              juce::String err;
                              const auto out = safe->proc.renderToFile (f, err);
                              if (out.existsAsFile()) safe->flash ("SAVED " + out.getFileNameWithoutExtension().toUpperCase());
                              else safe->flash (err, true);
                          });
}

bool AutoChopAudioProcessorEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;aif;aiff;flac;mp3")) return true;
    return false;
}

void AutoChopAudioProcessorEditor::filesDropped (const juce::StringArray& files, int, int)
{
    display.dragHover = false;
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;aif;aiff;flac;mp3")) { loadFile (juce::File (f)); break; }
    display.repaint();
}

void AutoChopAudioProcessorEditor::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu() || ! ledArea.contains (e.getPosition())) return;
    auto s = proc.getSnapshot();
    if (! s->hasAudio()) return;
    juce::PopupMenu m;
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
    if (ledArea.contains (e.getPosition())) proc.setLoopBpm (0.0);
}

static juce::String fmtBpm (double b)
{
    return std::abs (b - std::round (b)) < 0.05 ? juce::String (juce::roundToInt (b)) : juce::String (b, 1);
}

void AutoChopAudioProcessorEditor::timerCallback()
{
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
    const int pitch = juce::roundToInt (v ("pitch"));
    knob ("pitch")->value = (pitch > 0 ? "+" : "") + juce::String (pitch) + " ST";
    const int tone = juce::roundToInt (v ("tone"));
    knob ("tone")->value = tone == 0 ? juce::String ("FLAT") : (tone < 0 ? "DARK " + juce::String (-tone) : "THIN " + juce::String (tone));
    const float sw = v ("swing");
    knob ("swing")->value = sw < 50.25f ? juce::String ("STRAIGHT") : juce::String (sw, std::abs (sw - std::round (sw)) < 0.05f ? 0 : 1) + " %";
    knob ("gate")->value = juce::String (juce::roundToInt (v ("gate"))) + " %";
    knob ("space")->value = juce::String (juce::roundToInt (v ("space"))) + " %";
    const int mix = juce::roundToInt (v ("mix"));
    knob ("mix")->value = mix >= 100 ? juce::String ("CHOPS") : (mix <= 0 ? juce::String ("LOOP") : juce::String (mix) + " % CHOPS");

    const auto s = proc.getSnapshot();
    const bool has = s->hasAudio();
    bpmDown.setEnabled (has); bpmUp.setEnabled (has);
    if (has)
    {
        ledLabel = "LOOP  " + juce::String (s->loopBeats) + " BEATS";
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
    dragTile.repaint();
    repaint (ledArea.expanded (12));
    repaint (secSound);
}

void AutoChopAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.drawImage (background, getLocalBounds().toFloat());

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
    title ({ padX, 375, 80, 20 }, "STYLE", on);
    title (secSound, "SOUND", on);
    title (secSync, "TEMPO SYNC", on);
    title (secExport, "EXPORT", on);

    // ── Dial labels + values ──
    for (auto* k : knobs)
    {
        const auto sb = k->slider.getBounds();
        auto cell = juce::Rectangle<float> ((float) sb.getCentreX() - 56.0f, (float) sb.getBottom() + 12.0f, 112.0f, 16.0f);
        g.setFont (Fonts::silkSemi (13.0f, 0.16f));
        g.setColour (Pal::silk);
        g.drawText (k->label, cell, juce::Justification::centred);
        g.setFont (Fonts::led (13.0f, 0.04f));
        g.setColour (Pal::accent);
        g.drawText (k->value, cell.translated (0, 17.0f), juce::Justification::centred);
    }
}
