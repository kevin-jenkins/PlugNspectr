// Biltroy Scope - Frame/ScopeSnapshot.cpp: the image clipboard (#58). JUCE's
// clipboard holds text only. macOS' pasteboard is in ScopePasteboardMac.mm.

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
#endif

namespace scope::snapshot
{
#if JUCE_MAC
bool pasteboardPng (const void* data, std::size_t size);   // ScopePasteboardMac.mm
#endif

juce::Image capture (juce::Component& view, juce::Colour background, float scale)
{
    const int w = juce::roundToInt ((float) view.getWidth() * scale), h = juce::roundToInt ((float) view.getHeight() * scale);
    if (w <= 0 || h <= 0) return {};
    juce::Image img (juce::Image::ARGB, w, h, true);
    juce::Graphics g (img);
    g.addTransform (juce::AffineTransform::scale (scale));
    g.fillAll (background);   // the window behind it: a view that leaves it to the window isn't see-through
    view.paintEntireComponent (g, true);
    return img;
}

juce::String fileName (const juce::String& tab, const juce::String& extension, juce::Time when)
{
    return juce::File::createLegalFileName ("Biltroy Scope " + tab.replaceCharacters ("/\\", "--") + " "
                                            + when.formatted ("%Y-%m-%d %H%M%S") + extension);
}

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
    return pasteboardPng (pngData.getData(), pngData.getSize());
   #else
    return false;
   #endif
}
} // namespace scope::snapshot
