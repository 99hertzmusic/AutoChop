#include "PromiseDrop.h"
#import <AppKit/AppKit.h>
#include <objc/runtime.h>
#include <map>

namespace promisedrop
{
namespace
{
struct Entry { juce::Component::SafePointer<juce::Component> comp; Handlers h; };
std::map<NSView*, Entry>& registry() { static std::map<NSView*, Entry> r; return r; }
std::map<juce::Component*, NSView*>& viewOf() { static std::map<juce::Component*, NSView*> r; return r; }

// Original implementations per (class, selector): JUCE's (or NSView's when JUCE has none).
std::map<std::pair<Class, SEL>, IMP>& originals() { static std::map<std::pair<Class, SEL>, IMP> r; return r; }
IMP original (id self, SEL sel)
{
    for (Class c = object_getClass (self); c != nil; c = class_getSuperclass (c))
    {
        auto it = originals().find ({ c, sel });
        if (it != originals().end()) return it->second;
    }
    return nullptr;
}

Entry* entryFor (id self)
{
    auto it = registry().find ((NSView*) self);
    if (it == registry().end() || it->second.comp == nullptr) return nullptr;
    return &it->second;
}

// Only a promise (no real file URL on the pasteboard), and it looks like audio (or doesn't say).
bool isAudioPromiseOnly (id<NSDraggingInfo> info)
{
    if (@available (macOS 10.12, *))
    {
        NSPasteboard* pb = [info draggingPasteboard];
        NSArray* urls = [pb readObjectsForClasses: @[[NSURL class]] options: @{ NSPasteboardURLReadingFileURLsOnlyKey: @YES }];
        if (urls != nil && [urls count] > 0) return false;
        if (! [pb canReadObjectForClasses: @[[NSFilePromiseReceiver class]] options: nil]) return false;
        NSArray* receivers = [pb readObjectsForClasses: @[[NSFilePromiseReceiver class]] options: nil];
        for (NSFilePromiseReceiver* r in receivers)
        {
            NSArray<NSString*>* types = [r fileTypes];
            if (types == nil || [types count] == 0) return true;
            for (NSString* t in types)
                if (UTTypeConformsTo ((__bridge CFStringRef) t, kUTTypeAudio) || [t containsString: @"aif"] || [t containsString: @"wav"]
                    || [t containsString: @"audio"] || [t containsString: @"caf"])
                    return true;
        }
    }
    return false;
}

NSDragOperation dragEntered (id self, SEL sel, id<NSDraggingInfo> info)
{
    if (auto* e = entryFor (self); e != nullptr && isAudioPromiseOnly (info))
    {
        if (e->h.onHover) e->h.onHover (true);
        return NSDragOperationCopy;
    }
    if (auto imp = original (self, sel)) return ((NSDragOperation (*) (id, SEL, id)) imp) (self, sel, info);
    return NSDragOperationNone;
}

void dragExited (id self, SEL sel, id<NSDraggingInfo> info)
{
    if (auto* e = entryFor (self); e != nullptr && e->h.onHover) e->h.onHover (false);
    if (auto imp = original (self, sel)) ((void (*) (id, SEL, id)) imp) (self, sel, info);
}

BOOL prepareDrop (id self, SEL sel, id<NSDraggingInfo> info)
{
    if (entryFor (self) != nullptr && isAudioPromiseOnly (info)) return YES;
    if (auto imp = original (self, sel)) return ((BOOL (*) (id, SEL, id)) imp) (self, sel, info);
    return YES;
}

BOOL performDrop (id self, SEL sel, id<NSDraggingInfo> info)
{
    auto* e = entryFor (self);
    if (e == nullptr || ! isAudioPromiseOnly (info))
    {
        if (auto imp = original (self, sel)) return ((BOOL (*) (id, SEL, id)) imp) (self, sel, info);
        return NO;
    }
    if (e->h.onHover) e->h.onHover (false);
    if (@available (macOS 10.12, *))
    {
        NSArray* receivers = [[info draggingPasteboard] readObjectsForClasses: @[[NSFilePromiseReceiver class]] options: nil];
        if ([receivers count] == 0) return NO;
        auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("AutoChop Drops")
                                                                              .getChildFile (juce::Uuid().toString());
        dir.createDirectory();
        NSURL* dest = [NSURL fileURLWithPath: [NSString stringWithUTF8String: dir.getFullPathName().toRawUTF8()] isDirectory: YES];
        static NSOperationQueue* queue = [[NSOperationQueue alloc] init];
        if (e->h.onReceiving) e->h.onReceiving();
        auto comp = e->comp;
        auto onFile = e->h.onFile;
        auto onError = e->h.onError;
        __block bool done = false;   // only the first file (AutoChop takes one vocal)
        [(NSFilePromiseReceiver*) [receivers objectAtIndex: 0] receivePromisedFilesAtDestination: dest options: @{} operationQueue: queue
                                                                                         reader: ^(NSURL* fileURL, NSError* error)
        {
            if (done) return;
            done = true;
            const juce::String path = fileURL != nil ? juce::String::fromUTF8 ([[fileURL path] UTF8String]) : juce::String();
            const juce::String err = error != nil ? juce::String::fromUTF8 ([[error localizedDescription] UTF8String]) : juce::String();
            juce::MessageManager::callAsync ([comp, onFile, onError, path, err]
            {
                if (comp == nullptr) return;
                if (path.isNotEmpty() && err.isEmpty()) { if (onFile) onFile (juce::File (path)); }
                else if (onError) onError (err.isNotEmpty() ? err : juce::String ("THE DAW DIDN'T HAND OVER A FILE"));
            });
        }];
        return YES;
    }
    return NO;
}

void hook (Class cls, SEL sel, IMP fn, const char* types)
{
    if (originals().count ({ cls, sel }) > 0) return;
    Method m = class_getInstanceMethod (cls, sel);
    IMP prev = m != nullptr ? method_getImplementation (m) : nullptr;
    originals()[{ cls, sel }] = prev;
    if (! class_addMethod (cls, sel, fn, types))   // the class has its own: replace it (on this class only)
        method_setImplementation (class_getInstanceMethod (cls, sel), fn);
}

void hookClass (Class cls)
{
    hook (cls, @selector (draggingEntered:), (IMP) dragEntered, "Q@:@");
    hook (cls, @selector (draggingUpdated:), (IMP) dragEntered, "Q@:@");
    hook (cls, @selector (draggingExited:), (IMP) dragExited, "v@:@");
    hook (cls, @selector (prepareForDragOperation:), (IMP) prepareDrop, "c@:@");
    hook (cls, @selector (performDragOperation:), (IMP) performDrop, "c@:@");
}
} // namespace

void attach (juce::Component& c, Handlers h)
{
    auto* peer = c.getPeer();
    NSView* v = peer != nullptr ? (NSView*) peer->getNativeHandle() : nil;
    auto& vo = viewOf();
    if (vo.count (&c) > 0 && vo[&c] == v) return;
    detach (c);
    if (v == nil) return;
    hookClass (object_getClass (v));
    registry()[v] = Entry { juce::Component::SafePointer<juce::Component> (&c), std::move (h) };
    vo[&c] = v;
}

void detach (juce::Component& c)
{
    auto& vo = viewOf();
    auto it = vo.find (&c);
    if (it == vo.end()) return;
    registry().erase (it->second);
    vo.erase (it);
}
}
