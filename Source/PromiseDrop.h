#pragma once
// 1.6: dropping things that arrive as a macOS FILE PROMISE (Logic's regions dragged from the tracks area: Logic
// bounces the region and hands over the file only when it's dropped). JUCE 8 accepts the drag type but never
// asks for the file, so the drop did nothing. This hooks AutoChop's own window view (its class is private to
// this plugin) and receives the promised file into a temp folder. Real files (Finder, browsers, Ableton / FL
// clips) still go through JUCE's normal FileDragAndDropTarget path. Windows: nothing to do (no-op).
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace promisedrop
{
struct Handlers
{
    std::function<void (bool hovering)> onHover;              // a promise drag entered / left the window
    std::function<void()> onReceiving;                        // dropped: the DAW is writing the file
    std::function<void (const juce::File&)> onFile;           // message thread: the file is ready
    std::function<void (const juce::String&)> onError;        // message thread
};
// Call whenever the component's peer may have changed (cheap if nothing changed).
void attach (juce::Component& c, Handlers h);
void detach (juce::Component& c);
}
