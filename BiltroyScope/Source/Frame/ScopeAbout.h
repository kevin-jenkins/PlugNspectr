/*
  ==============================================================================
    Biltroy Scope  -  Frame/ScopeAbout.h

    The title bar's About button, and the About window it opens: a card over a
    scrim with the full mark, the product and maker, the version, format and
    OS, and links to the manual and the website.

    About holds the keyboard while it shows: open() puts the focus on its
    close button, Tab moves only between its own controls (About is a focus
    container that doesn't take the focus itself), Escape closes it, and so
    does a click outside the card. Closing hands the focus back: to the About
    button if About was opened from the keyboard, else to nothing in Scope,
    so the host keeps its keys. Screen readers hear it as a dialog with its
    information as the description.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "ScopeBrand.h"
#include "../Theme/ScopeTheme.h"

namespace scope
{
// The title bar's "i" in a ring.
class AboutButton : public juce::Button
{
public:
    AboutButton() : juce::Button ("About")
    {
        setTooltip ("About Biltroy Scope");
        setMouseClickGrabsKeyboardFocus (false);
        setWantsKeyboardFocus (true);
    }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        namespace tk = ::biltroy::theme;
        const auto b = getLocalBounds().toFloat();
        const float d = juce::jmin (b.getWidth(), b.getHeight()) - 8.0f;
        const auto ring = juce::Rectangle<float> (d, d).withCentre (b.getCentre());
        g.setColour (theme::colour ((over || down) ? tk::colour::text::primary : tk::colour::text::secondary));
        g.drawEllipse (ring, tk::stroke::icon);
        const float cx = ring.getCentreX(), cy = ring.getCentreY(), dot = d * 0.16f, stem = d * 0.14f;
        g.fillEllipse (cx - dot * 0.5f, cy - d * 0.28f, dot, dot);
        g.fillRoundedRectangle (cx - stem * 0.5f, cy - d * 0.06f, stem, d * 0.33f, stem * 0.5f);
        if (hasKeyboardFocus (false))
        {
            g.setColour (theme::colour (tk::colour::text::cursor));
            g.drawEllipse (ring.expanded (2.5f), 1.0f);
        }
    }
};

class ScopeAbout : public juce::Component
{
public:
    struct Info { juce::String version, format, os; };
    struct Link { juce::String label; juce::URL url; };

    // Where About's links go. Defined here once.
    static constexpr const char* kManualUrl  = "https://www.biltroyaudio.com/scope/manual";
    static constexpr const char* kWebsiteUrl = "https://www.biltroyaudio.com";
    static constexpr const char* kSupportAddress = "support@biltroyaudio.com";
    static constexpr const char* kSupportUrl     = "mailto:support@biltroyaudio.com";

    static constexpr int kCardW = 400, kCardH = 400;
    static constexpr int kLinkMargin = 32, kLinkGap = 12, kLinkPad = 16;   // link text keeps kLinkPad each side

    ScopeAbout()
    {
        setFocusContainerType (FocusContainerType::keyboardFocusContainer);
        setTitle ("About Biltroy Scope");

        m_close.onClick = [this] { close(); };
        addAndMakeVisible (m_close);

        for (auto& l : links())
        {
            auto* b = m_linkBtns.add (new LinkButton (l.label));
            const auto url = l.url;
            const bool mail = url.toString (false).startsWith ("mailto:");
            b->onClick = [this, url, mail]
            {
                // No mail client (webmail users): the address goes on the
                // clipboard, and the card says so.
                if (! launch (url) && mail)
                {
                    juce::SystemClipboard::copyTextToClipboard (kSupportAddress);
                    m_note = juce::String ("Address copied: ") + kSupportAddress;
                    repaint();
                }
            };
            addAndMakeVisible (b);
        }
    }

    // The links About offers, in order.
    static std::vector<Link> links()
    {
        return { { "Manual",           juce::URL (kManualUrl) },
                 { "biltroyaudio.com", juce::URL (kWebsiteUrl) },
                 { "Support",          juce::URL (kSupportUrl) } };
    }

    // The year this build was made ("Mmm dd yyyy" in __DATE__), so the
    // copyright line never goes stale.
    static juce::String buildYear() { return juce::String (__DATE__).getLastCharacters (4); }
    static juce::String copyrightLine()
    {
        return juce::String::fromUTF8 ("\xc2\xa9 ") + buildYear() + " Biltroy Audio";
    }

    void setInfo (Info i) { m_info = std::move (i); repaint(); }
    const Info& info() const { return m_info; }

    // Shows About and puts the keyboard on its close button. byKeyboard: it
    // was opened from the keyboard, so closing hands the focus back.
    void open (bool byKeyboard)
    {
        m_byKeyboard = byKeyboard;
        m_note = {};
        setVisible (true);
        toFront (false);
        if (isShowing()) m_close.grabKeyboardFocus();
    }
    void close()
    {
        if (! isVisible()) return;
        setVisible (false);
        if (onClosed) onClosed (m_byKeyboard);
    }
    // After it closes: whether About had been opened from the keyboard.
    std::function<void (bool byKeyboard)> onClosed;
    // How a link opens (a seam: tests stand in for the browser).
    std::function<bool (const juce::URL&)> launch = [] (const juce::URL& u) { return u.launchInDefaultBrowser(); };
    const juce::String& noteForTest() const { return m_note; }

    // What a screen reader hears after the title.
    juce::String accessibleDescription() const
    {
        return "Scope by Biltroy Audio. Version " + m_info.version + ". Format " + m_info.format
             + ". " + m_info.os + ". " + copyrightLine() + ". Support: " + kSupportAddress + ".";
    }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        struct Handler : juce::AccessibilityHandler
        {
            explicit Handler (ScopeAbout& a) : juce::AccessibilityHandler (a, juce::AccessibilityRole::dialogWindow), about (a) {}
            juce::String getTitle() const override       { return about.getTitle(); }
            juce::String getDescription() const override { return about.accessibleDescription(); }
            ScopeAbout& about;
        };
        return std::make_unique<Handler> (*this);
    }

    juce::Rectangle<int> cardBounds() const
    {
        return juce::Rectangle<int> (kCardW, kCardH).withCentre (getLocalBounds().getCentre());
    }

    // Test seams.
    juce::Button& closeButtonForTest()           { return m_close; }
    juce::Button& linkButtonForTest (int i)      { return *m_linkBtns[i]; }
    int           linkCountForTest() const       { return m_linkBtns.size(); }

    void paint (juce::Graphics& g) override
    {
        namespace tk = ::biltroy::theme;
        using theme::colour;
        using theme::font;

        g.fillAll (colour (tk::colour::surface::scrim));

        const auto card = cardBounds().toFloat();
        g.setColour (colour (tk::colour::surface::bar));
        g.fillRoundedRectangle (card, (float) tk::size::radiusControl);
        g.setColour (colour (tk::colour::surface::hairline));
        g.drawRoundedRectangle (card.reduced (0.5f), (float) tk::size::radiusControl, (float) tk::size::hairline);

        auto c = cardBounds().reduced (32, 28);

        const auto markH = (float) tk::size::aboutMark;
        brand::drawMark (g, c.removeFromTop ((int) markH).toFloat(), juce::RectanglePlacement::centred);
        c.removeFromTop (14);

        g.setColour (colour (tk::colour::text::primary));
        g.setFont (font (tk::font::aboutTitle));
        g.drawText ("Scope", c.removeFromTop (44), juce::Justification::centred, false);

        g.setColour (colour (tk::colour::text::secondary));
        g.setFont (font (tk::font::groupLabel));
        g.drawText (makerLine(), c.removeFromTop (16), juce::Justification::centred, false);
        c.removeFromTop (22);

        struct Row { const char* key; const juce::String& value; };
        const Row rows[] = { { "Version", m_info.version }, { "Format", m_info.format }, { "OS", m_info.os } };
        g.setFont (font (tk::font::body));
        for (const auto& r : rows)
        {
            auto row = c.removeFromTop (24);
            auto key = row.removeFromLeft (row.getWidth() / 2 - 8);
            row.removeFromLeft (16);
            g.setColour (colour (tk::colour::text::secondary));
            g.drawText (r.key, key, juce::Justification::centredRight, false);
            g.setColour (colour (tk::colour::text::primary));
            g.drawText (r.value, row, juce::Justification::centredLeft, true);
        }

        g.setColour (colour (tk::colour::text::secondary));
        g.setFont (font (tk::font::legend));
        g.drawText (m_note.isNotEmpty() ? m_note : copyrightLine() + juce::String::fromUTF8 (kFooterDot) + kSupportAddress,
                    cardBounds().reduced (32, 20).removeFromBottom (16), juce::Justification::centred, false);
    }

    // "BILTROY AUDIO" in spaced capitals.
    static juce::String makerLine() { return "B I L T R O Y   A U D I O"; }

    void resized() override
    {
        const auto card = cardBounds();
        m_close.setBounds (card.getRight() - 36, card.getY() + 8, 28, 28);

        // Each link as wide as its label, the row centred in the card.
        constexpr int bh = 32;
        juce::Array<int> widths;
        int total = 0;
        for (auto* b : m_linkBtns)
        {
            juce::GlyphArrangement ga;
            ga.addLineOfText (theme::font (::biltroy::theme::font::control), b->getName(), 0.0f, 0.0f);
            const int w = (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth()) + 2 * kLinkPad;
            widths.add (w);
            total += w;
        }
        total += juce::jmax (0, m_linkBtns.size() - 1) * kLinkGap;
        int x = card.getCentreX() - total / 2;
        for (int i = 0; i < m_linkBtns.size(); ++i)
        {
            m_linkBtns[i]->setBounds (x, card.getBottom() - 92, widths[i], bh);
            x += widths[i] + kLinkGap;
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! cardBounds().contains (e.getPosition())) close();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::escapeKey) { close(); return true; }
        return false;
    }


private:
    class CloseButton : public juce::Button
    {
    public:
        CloseButton() : juce::Button ("Close") { setTooltip ("Close"); setWantsKeyboardFocus (true); }
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            namespace tk = ::biltroy::theme;
            const auto b = getLocalBounds().toFloat().reduced (8.0f);
            g.setColour (theme::colour ((over || down || hasKeyboardFocus (false)) ? tk::colour::text::primary
                                                                                  : tk::colour::text::secondary));
            juce::Path x;
            x.addLineSegment ({ b.getTopLeft(), b.getBottomRight() }, tk::stroke::icon);
            x.addLineSegment ({ b.getBottomLeft(), b.getTopRight() }, tk::stroke::icon);
            g.fillPath (x);
        }
    };

    class LinkButton : public juce::Button
    {
    public:
        explicit LinkButton (const juce::String& label) : juce::Button (label) { setWantsKeyboardFocus (true); }
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            namespace tk = ::biltroy::theme;
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (theme::colour (tk::colour::surface::control));
            g.fillRoundedRectangle (b, (float) tk::size::radiusControl);
            g.setColour (theme::colour ((over || down || hasKeyboardFocus (false)) ? tk::colour::text::cursor
                                                                                  : tk::colour::surface::hairline));
            g.drawRoundedRectangle (b, (float) tk::size::radiusControl, (float) tk::size::hairline);
            g.setColour (theme::colour (tk::colour::text::primary));
            g.setFont (theme::font (tk::font::control));
            g.drawText (getName(), getLocalBounds(), juce::Justification::centred, false);
        }
    };

    static constexpr const char* kFooterDot = "  \xc2\xb7  ";
    Info m_info;
    bool m_byKeyboard = false;
    juce::String m_note;   // replaces the footer after a fallback
    CloseButton m_close;
    juce::OwnedArray<LinkButton> m_linkBtns;
};
} // namespace scope
