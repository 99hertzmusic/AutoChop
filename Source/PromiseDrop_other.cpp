// 1.6: file promises are a macOS thing; elsewhere dropping uses JUCE's normal file drop only.
#include "PromiseDrop.h"
#if ! JUCE_MAC
namespace promisedrop
{
void attach (juce::Component&, Handlers) {}
void detach (juce::Component&) {}
}
#endif
