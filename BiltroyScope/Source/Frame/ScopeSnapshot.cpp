// Biltroy Scope - Frame/ScopeSnapshot.cpp: the image clipboard (#58). JUCE's
// clipboard holds text only. On macOS this file builds as Objective-C++.

#include "ScopeSnapshot.h"

#include <cstring>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#elif JUCE_MAC
 #import <AppKit/AppKit.h>
#endif

namespace scope::snapshot
{
namespace
{
void putLE (juce::uint8* p, juce::uint32 v, int bytes)
{
    for (int i = 0; i < bytes; ++i) p[i] = (juce::uint8) (v >> (8 * i));
}

juce::MemoryBlock png (const juce::Image& img)
{
    juce::MemoryOutputStream out;
    juce::PNGImageFormat().writeImageToStream (img, out);
    return out.getMemoryBlock();
}
} // namespace

juce::MemoryBlock dib (const juce::Image& img)
{
    const int w = img.getWidth(), h = img.getHeight();
    if (w <= 0 || h <= 0) return {};
    const size_t header = 40, rowBytes = (size_t) w * 4;
    juce::MemoryBlock m (header + rowBytes * (size_t) h, true);
    auto* p = static_cast<juce::uint8*> (m.getData());
    putLE (p + 0,  40, 4);                                   // biSize
    putLE (p + 4,  (juce::uint32) w, 4);                     // biWidth
    putLE (p + 8,  (juce::uint32) h, 4);                     // biHeight: bottom-up
    putLE (p + 12, 1, 2);                                    // biPlanes
    putLE (p + 14, 32, 2);                                   // biBitCount
    putLE (p + 16, 0, 4);                                    // biCompression: BI_RGB
    putLE (p + 20, (juce::uint32) (rowBytes * (size_t) h), 4);   // biSizeImage
    const juce::Image::BitmapData bd (img, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < h; ++y)
    {
        auto* row = p + header + rowBytes * (size_t) (h - 1 - y);
        for (int x = 0; x < w; ++x)
        {
            const auto c = bd.getPixelColour (x, y);   // over black if not opaque
            row[4 * x + 0] = (juce::uint8) (c.getBlue()  * c.getAlpha() / 255);
            row[4 * x + 1] = (juce::uint8) (c.getGreen() * c.getAlpha() / 255);
            row[4 * x + 2] = (juce::uint8) (c.getRed()   * c.getAlpha() / 255);
            row[4 * x + 3] = 0xff;
        }
    }
    return m;
}

bool copyImage (const juce::Image& img)
{
    if (! img.isValid()) return false;
   #if JUCE_WINDOWS
    const auto bitmap = dib (img), pngData = png (img);
    if (! OpenClipboard (nullptr)) return false;
    EmptyClipboard();
    auto put = [] (UINT format, const juce::MemoryBlock& data)
    {
        HGLOBAL mem = GlobalAlloc (GMEM_MOVEABLE, data.getSize());
        if (mem == nullptr) return false;
        if (void* dst = GlobalLock (mem))
        {
            std::memcpy (dst, data.getData(), data.getSize());
            GlobalUnlock (mem);
            if (SetClipboardData (format, mem) != nullptr) return true;   // the clipboard owns it now
        }
        GlobalFree (mem);
        return false;
    };
    const bool ok = put (CF_DIB, bitmap);
    put (RegisterClipboardFormatW (L"PNG"), pngData);   // kept with alpha, for apps that read it
    CloseClipboard();
    return ok;
   #elif JUCE_MAC
    const auto pngData = png (img);
    @autoreleasepool
    {
        NSData* data = [NSData dataWithBytes: pngData.getData() length: pngData.getSize()];
        NSPasteboard* board = [NSPasteboard generalPasteboard];
        [board clearContents];
        return [board setData: data forType: NSPasteboardTypePNG];
    }
   #else
    return false;
   #endif
}
} // namespace scope::snapshot
