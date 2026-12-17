// Biltroy Scope - Frame/ScopePasteboardMac.mm: a PNG on the macOS pasteboard
// (#58). AppKit only, no JUCE: JuceHeader's `using namespace juce` would
// clash with Carbon's global Point and Component.

#import <AppKit/AppKit.h>
#include <cstddef>

namespace scope::snapshot
{
bool pasteboardPng (const void* data, std::size_t size)
{
    @autoreleasepool
    {
        NSData* png = [NSData dataWithBytes: data length: size];
        NSPasteboard* board = [NSPasteboard generalPasteboard];
        [board clearContents];
        return [board setData: png forType: NSPasteboardTypePNG];
    }
}
} // namespace scope::snapshot
