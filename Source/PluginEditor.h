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
    std::function<void()> onBeforePick;       // just before (UNDO saves the state here)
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

// The hero screen: waveform with slice lines, the pattern lane under it, and the playhead.
// It is also where you take over by hand (all optional, AUTO stays the default flow):
//   waveform: click a slice to hear it (and pick it for new chops), drag a line to move it,
//             double-click to add a line, double-click a line (or right-click it) to remove it
//   lane:     click an empty step to add a chop, drag a chop to move it, double-click a chop to
//             open its controls, right-click a chop to remove it
//   header:   - / + slice count, UNDO
class ChopDisplay : public juce::Component
{
public:
    explicit ChopDisplay (AutoChopAudioProcessor& p) : proc (p) { setWantsKeyboardFocus (true); }
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    bool dragHover = false;
    int selectedTick = -1;      // the chop picked in the lane (-1 none): the one the chop panel shows
    // 1.8 multi-select: every selected chop (by tick, selectedTick included). Shift-click, or SELECT MORE on the chop
    // panel, adds / removes; a plain click on a chop that isn't selected picks just that one.
    std::vector<int> selTicks;
    bool addMode = false;       // SELECT MORE (the visible twin of shift-click)
    std::vector<int> selectedIndices() const;   // event indices of the selection (selectedTick's first)
    void selectOnlyTick (int tick) { selectedTick = tick; selTicks.clear(); if (tick >= 0) selTicks.push_back (tick); repaint(); }
    void toggleTick (int tick);
    void selectAll();
    bool isSelectedTick (int tick) const { return tick == selectedTick || std::find (selTicks.begin(), selTicks.end(), tick) != selTicks.end(); }
    int brushSlice = -1;        // slice new chops play (-1 = the pattern's main slice)
    std::function<void()> onOpenChop, onCloseChop;
    std::function<void (const juce::String&, bool)> onMessage;
    int brush() const;
    void selectEvent (int eventIndex);
private:
    enum Zone { none, wave, marker, lane, chop, pillMinus, pillPlus, pillUndo };
    struct Hit { Zone zone = none; int index = -1; int step = -1; };
    Hit hitTest (juce::Point<float>) const;
    int sampleAt (float x) const;
    void buildPeaks (const ac::Snapshot& s, int width);
    AutoChopAudioProcessor& proc;
    const void* peaksFor = nullptr;
    int peaksWidth = 0, peaksFrom = 0;
    std::vector<float> pMin, pMax;
    // Geometry from the last paint (mouse handling uses it).
    juce::Rectangle<float> waveR, laneR, minusR, plusR, undoR;
    int viewFrom = 0, viewLen = 1, laneSteps = 32;
    std::vector<float> markerX;
    Hit hover, press;
    bool dragStarted = false;
};

// The style name screen in the STYLE row: click it to browse all styles.
class StyleScreen : public juce::Component
{
public:
    explicit StyleScreen (AutoChopAudioProcessor& p) : proc (p) { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { if (onClick) onClick(); }
    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hover = false; repaint(); }
    std::function<void()> onClick;
private:
    AutoChopAudioProcessor& proc;
    bool hover = false;
};

// All styles in four columns (HOUSE / GARAGE / CLUB / MELODIC). Click one to use it.
class StyleBrowser : public juce::Component
{
public:
    explicit StyleBrowser (AutoChopAudioProcessor& p) : proc (p) {}
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { hover = -2; repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    std::function<void (int style)> onPick;
    std::function<void()> onClose;
    std::function<void (const juce::String&, bool)> onMessage;
    void refreshRhythms() { rhythms = proc.rhythmFiles(); repaint(); }
    void visibilityChanged() override { if (isVisible()) refreshRhythms(); }
private:
    static constexpr int saveItem = 999, rhythmBase = 1000, moreItem = 998, maxRhythmRows = 7;
    juce::Rectangle<float> itemRect (int style) const;
    juce::Rectangle<float> rhythmRect (int row) const;   // MY RHYTHMS column, row 0 = SAVE
    juce::Rectangle<float> closeRect() const;
    int itemAt (juce::Point<float>) const;   // style, -1 close, -2 nothing, saveItem, rhythmBase + i, moreItem
    void loadRhythm (int i);
    void rhythmMenu (int i);
    juce::Array<juce::File> rhythms;
    AutoChopAudioProcessor& proc;
    int hover = -2;
};

// One chop's own settings. Double-click a chop: these replace the SOUND dials until BACK.
class ChopPanel : public juce::Component
{
public:
    ChopPanel (AutoChopAudioProcessor& p, ChopDisplay& d);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();              // follow the selected chop (closes if it's gone)
    std::function<void()> onClose;
    int eventIndex() const;
    static int lengthIndexFor (int ticks);
private:
    struct Knob { juce::Slider slider; juce::String label, value; };
    Knob& addKnob (const juce::String& label, double lo, double hi, int steps);
    void edit (const std::function<void (ac::Event&)>& change);
    AutoChopAudioProcessor& proc;
    ChopDisplay& display;
    juce::OwnedArray<Knob> knobs;   // slice, pitch, pan, volume, length
    juce::TextButton reverseButton { "REVERSE" }, removeButton { "REMOVE" }, backButton { "BACK" };
    // 1.8: the selection (SELECT MORE = the visible twin of shift-click; ALL; ONE = back to this chop only) and,
    // in MIXED, what the chop plays: a SYLLABLE or the WORD around it.
    juce::TextButton moreButton { "SELECT MORE" }, allButton { "ALL" }, oneButton { "ONE" }, sylButton { "SYLLABLE" }, wordButton { "WORD" };
    // 1.8.1 RAMP (shown when the chop's REPEAT is RAMP): which way it goes, and how much the level rises.
    juce::TextButton rampSlowButton { "SLOWS DOWN" }, rampFastButton { "SPEEDS UP" }, rampDbDown { "-" }, rampDbUp { "+" };
    juce::String rampDbText;
    juce::OwnedArray<juce::TextButton> repeatKeys;
    bool newGesture = true, refreshing = false;
    juce::String title, sub;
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
    bool keyPressed (const juce::KeyPress&) override;   // Cmd-Z / Shift-Cmd-Z while AutoChop's window has focus

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { setDropHover (true); }
    void fileDragExit (const juce::StringArray&) override { setDropHover (false); }
    void paintOverChildren (juce::Graphics&) override;   // 1.6: the whole window lights up while you drag a vocal over it
    void setDropHover (bool on);
    bool dropHoverForTest() const { return dropHover; }
    void filesDropped (const juce::StringArray& files, int, int) override;

    void flash (const juce::String& text, bool error = false);
    // Test hooks (UI snapshots).
    void showBrowser (bool b) { browser.setVisible (b); if (b) browser.toFront (false); }
    void openChopAt (int eventIndex) { display.selectEvent (eventIndex); openChop(); }
    void showTabForTest (int t) { showTab (t); }
    ChopPanel& chopPanelForTest() { return chopPanel; }
    ChopDisplay& displayForTest() { return display; }
    float uiScaleForTest() const { return scale; }

private:
    struct Knob
    {
        juce::Slider slider;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
        juce::String label, paramId, value;
        int tab = 0;   // 0 SOUND, 1 PITCH, 2 VARY
    };
    Knob& addKnob (const juce::String& id, const juce::String& label, int tab = 0);
    // 1.4: the bottom-left panel has tabs, so the main view stays as it was.
    enum Tab { tabSound = 0, tabPitch, tabVary, tabKeys, tabKey, numTabs };   // 1.7: TRACK KEY appended
    void showTab (int t);
    int tab = tabSound;
    juce::OwnedArray<juce::TextButton> tabButtons;
    juce::TextButton stutterFillButton { "STUTTER FILL" };   // 1.8.1: the tech house vocal fill, one key
    juce::TextButton chipmunkKey { "CHIPMUNK" }, fillsKey { "FILLS" }, chokeKey { "CHOKE" }, sliceWavsButton { "SLICES" }, keepPitchKey { "KEEP PITCH" };
    std::unique_ptr<SegmentControl> speedKeys;   // 1.6
    std::unique_ptr<SegmentControl> fillTypeKeys, fillEveryKeys, fillLenKeys, keysModeKeys, keyPlayKeys;
    void exportSliceWavs();
    // 1.7 TRACK KEY: the vocal's key (AUTO or set by hand), the track's key, the shift, -/+ by hand.
    juce::TextButton vocalKeyButton, trackKeyButton, keyDownButton { "-" }, keyUpButton { "+" };
    juce::TextButton keyOnButton { "OFF" };   // 1.8: TRACK KEY on / off
    juce::TextButton playButton { "PLAY ON" };     // 1.8: PLAY on / off (header)
    void flipParam (const char* id);
    void showKeyMenu (bool track);
    void setKeyParam (const char* id, int index);
    void paintKeyTab (juce::Graphics&);
    juce::Rectangle<int> keyShiftScreen, keyStrip;
    float shownShift = 0.0f;   // the note strip slides to the shift that is playing
    Knob* knob (const juce::String& id);
    void renderBackground();
    void updateLicence();
    void loadFile (const juce::File& f);
    void browse();
    void saveWav();
    void pickStyle (int s);

    AutoChopAudioProcessor& proc;
    std::unique_ptr<HardwareLookAndFeel> laf;

    void stepStyle (int delta);
    void openChop();
    void closeChop();
    void showMoveMenu();

    SegmentControl barKeys, syncKeys, sizeKeys;
    juce::TextButton loadButton { "LOAD" }, chopButton { "CHOP" }, saveButton { "SAVE WAV" },
                     bpmDown { "-" }, bpmUp { "+" }, grabButton { "RECORD" }, undoButton { "UNDO" }, redoButton { "REDO" }, sizeFollow,
                     slicesButton { "SLICES" }, rhythmButton { "RHYTHM" }, prevStyle { "<" }, nextStyle { ">" }, moveShapeButton;
    ChopDisplay display;
    StyleScreen styleScreen;
    StyleBrowser browser;
    ChopPanel chopPanel;
    DragOutTile dragTile;
    juce::TextButton licenceButton;
    ProPanel proPanel;
    juce::OwnedArray<Knob> knobs;
    std::unique_ptr<juce::FileChooser> chooser;

    bool dropHover = false;
    float scale = 1.0f;                              // window size / design size (1.5: resizable)
    void repaintDesign (juce::Rectangle<int> designArea);
    juce::Image background;
    juce::Rectangle<int> ledArea, secStyle, secSound, secSync, secExport;
    juce::String ledLabel, ledText, ledRightLabel, ledRightText, flashText;
    bool flashError = false;
    int flashTicks = 0;
    bool shownLockedPanel = false;
    int seenLicenceVersion = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoChopAudioProcessorEditor)
};
