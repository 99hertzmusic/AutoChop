#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

class HardwareLookAndFeel;

// Row of hardware lamp keys bound to a choice parameter.
class SegmentControl : public juce::Component
{
public:
    SegmentControl (juce::RangedAudioParameter& param, juce::StringArray labels);
    void resized() override;
    void showValue (int value);
    std::function<void (int value)> onPick;   // after a click has set the value
    int gap = 10;
    int numKeys() const { return buttons.size(); }
private:
    juce::OwnedArray<juce::TextButton> buttons;
    juce::ParameterAttachment attachment;
    int shown = -1;
};

// Licence panel: start the 7-day trial, paste a key, or buy. Without one AutoChop is silent.
class ProPanel : public juce::Component
{
public:
    explicit ProPanel (AutoChopAudioProcessor& p);
    void show (const juce::String& reason);
    void licenceChanged();   // the processor's licence changed (another instance, trial expiry): redraw if open
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent& e) override;   // click outside the card closes it
    std::function<void()> onLicenceChanged;
    void setMessage (const juce::String& text, bool isError);   // (also used by the test renders)
private:
    void refresh();
    void licenceResult (const juce::String& error, const juce::String& okMessage);
    juce::Rectangle<int> card() const;
    AutoChopAudioProcessor& proc;
    juce::String reason, message;
    bool messageIsError = false, busy = false;
    juce::TextEditor emailBox, keyBox;
    juce::ToggleButton subscribe { "Send me tips and offers" };
    juce::TextButton trialButton { "START 7-DAY FREE TRIAL" }, unlockButton { "UNLOCK" },
                     buyButton { "UPGRADE" }, closeButton { "CLOSE" },
                     activateButton { "ACTIVATE THIS COMPUTER" }, moveButton { "MOVE TO ANOTHER COMPUTER" };
};

// The hero screen: waveform with slice markers, the pattern lane under it, and the playhead.
class ChopDisplay : public juce::Component
{
public:
    explicit ChopDisplay (AutoChopAudioProcessor& p) : proc (p) {}
    void paint (juce::Graphics&) override;
    bool dragHover = false;
private:
    void buildPeaks (const ac::Snapshot& s, int width);
    AutoChopAudioProcessor& proc;
    const void* peaksFor = nullptr;
    int peaksWidth = 0, peaksFrom = 0;
    std::vector<float> pMin, pMax;
};

// Drag this into the DAW: renders the chopped loop to a WAV (audio only) and hands the file over.
class DragOutTile : public juce::Component
{
public:
    explicit DragOutTile (AutoChopAudioProcessor& p) : proc (p) { setMouseCursor (juce::MouseCursor::DraggingHandCursor); }
    void paint (juce::Graphics&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override { dragging = false; repaint(); }
    std::function<void()> onLocked;
    std::function<void (const juce::String&)> onMessage;
private:
    AutoChopAudioProcessor& proc;
    bool dragging = false;
};

class AutoChopAudioProcessorEditor : public juce::AudioProcessorEditor,
                                     public juce::FileDragAndDropTarget,
                                     private juce::Timer
{
public:
    explicit AutoChopAudioProcessorEditor (AutoChopAudioProcessor&);
    ~AutoChopAudioProcessorEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void timerCallback() override;
    void openPro (const juce::String& reason) { proPanel.show (reason); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { display.dragHover = true; display.repaint(); }
    void fileDragExit (const juce::StringArray&) override { display.dragHover = false; display.repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

    void flash (const juce::String& text, bool error = false);

private:
    struct Knob
    {
        juce::Slider slider;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
        juce::String label, paramId, value;
    };
    Knob& addKnob (const juce::String& id, const juce::String& label);
    Knob* knob (const juce::String& id);
    void renderBackground();
    void updateLicence();
    void loadFile (const juce::File& f);
    void browse();
    void saveWav();
    void pickStyle (int s);

    AutoChopAudioProcessor& proc;
    std::unique_ptr<HardwareLookAndFeel> laf;

    SegmentControl styleKeys, barKeys, syncKeys;
    juce::TextButton loadButton { "LOAD" }, chopButton { "CHOP" }, saveButton { "SAVE WAV" },
                     bpmDown { "-" }, bpmUp { "+" };
    ChopDisplay display;
    DragOutTile dragTile;
    juce::TextButton licenceButton;
    ProPanel proPanel;
    juce::OwnedArray<Knob> knobs;
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Image background;
    juce::Rectangle<int> ledArea, secStyle, secSound, secSync, secExport;
    juce::String ledLabel, ledText, ledRightLabel, ledRightText, flashText;
    bool flashError = false;
    int flashTicks = 0;
    bool shownLockedPanel = false;
    int seenLicenceVersion = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoChopAudioProcessorEditor)
};
