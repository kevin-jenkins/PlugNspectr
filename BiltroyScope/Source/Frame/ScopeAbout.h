/*
  ==============================================================================
    Biltroy Scope  -  Frame/ScopeAbout.h

    The title bar's About button, and the About window it opens: a card over a
    scrim with the full mark, the product and maker, the version, format and
    OS, and links to the manual and the website. When the update check
    (ScopeUpdateCheck.h, #172) finds a newer Scope, "2.0.x available" sits
    beside the version and opens the Scope page, and the About button wears a
    small dot.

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
        if (m_dot)
        {
            // A newer Scope is out (#172): a brand dot on the ring's top right.
            const float r = d * 0.2f;
            g.setColour (theme::colour (tk::colour::accent::brand));
            g.fillEllipse (ring.getRight() - r * 1.4f, ring.getY() - r * 0.4f, r * 1.8f, r * 1.8f);
        }
    }
    // Shows the dot, and says why in the tooltip.
    void setDot (bool on)
    {
        if (on == m_dot) return;
        m_dot = on;
        setTooltip (on ? "About Biltroy Scope: a newer version is available" : "About Biltroy Scope");
        repaint();
    }
    bool hasDot() const { return m_dot; }

private:
    bool m_dot = false;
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

    static constexpr const char* kScopePageUrl = "https://www.biltroyaudio.com/scope";   // a newer version's link

    static constexpr int kCardW = 400, kCardH = 488;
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
                    copyText (kSupportAddress);
                    m_note = juce::String ("Address copied: ") + kSupportAddress;
                    repaint();
                }
            };
            addAndMakeVisible (b);
        }

        // The data palette, a user default (#73): segments, as the tabs' own.
        for (int i = 0; i < 2; ++i)
        {
            auto& b = m_paletteBtn[(size_t) i];
            b.setButtonText (paletteChoices()[(size_t) i].label);
            b.setClickingTogglesState (true);
            b.setRadioGroupId (0x7330, juce::dontSendNotification);
            b.setConnectedEdges (i == 0 ? juce::Button::ConnectedOnRight : juce::Button::ConnectedOnLeft);
            b.setDescription ("Curve colors");   // what a screen reader hears it choose
            b.onClick = [this, i]
            {
                // The one turned on, even if it already was: what the window
                // shows is what gets saved.
                if (! m_paletteBtn[(size_t) i].getToggleState()) return;
                if (onPaletteChosen && ! onPaletteChosen (paletteChoices()[(size_t) i].name))
                {
                    say ("Couldn't save the colors: this window only");
                }
            };
            addAndMakeVisible (b);
        }
        setPaletteName ("standard");

        // The user's defaults (#59): what a new Scope opens with.
        m_saveDefaults.setButtonText ("Save as default");
        m_saveDefaults.onClick = [this]
        {
            const bool ok = onSaveDefaults && onSaveDefaults();
            say (ok ? "Saved: a new Scope opens like this one" : "Couldn't save the default settings");
        };
        m_resetDefaults.setButtonText ("Reset to factory");
        m_resetDefaults.onClick = [this]
        {
            const bool ok = onResetDefaults && onResetDefaults();
            say (ok ? "A new Scope opens with the factory settings" : "Couldn't reset the default settings");
        };
        for (auto* b : { &m_saveDefaults, &m_resetDefaults })
            addAndMakeVisible (b);

        // The update check (#172), for the machine: segments, as the palette's.
        for (int i = 0; i < 2; ++i)
        {
            auto& b = m_updateBtn[(size_t) i];
            b.setButtonText (i == 0 ? "Check for updates" : "Don't check");
            b.setClickingTogglesState (true);
            b.setRadioGroupId (0x7331, juce::dontSendNotification);
            b.setConnectedEdges (i == 0 ? juce::Button::ConnectedOnRight : juce::Button::ConnectedOnLeft);
            b.setDescription ("Update check");
            b.onClick = [this, i]
            {
                if (! m_updateBtn[(size_t) i].getToggleState()) return;
                const bool on = i == 0;
                const bool ok = onUpdateCheckChosen && onUpdateCheckChosen (on);
                if (! ok) say ("Couldn't save the update setting");   // the frame shows the saved setting again
                else if (! on) say ("Scope won't check for updates");
            };
            addAndMakeVisible (b);
        }
        setUpdateCheckOn (true);

        // A newer version: beside the version, opens the Scope page.
        m_newVersionBtn.onClick = [this] { launch (juce::URL (kScopePageUrl)); };
        addChildComponent (m_newVersionBtn);
    }

    //==========================================================================
    // The update check (#172).
    // Shows the setting, without telling anyone.
    void setUpdateCheckOn (bool on)
    {
        m_updateBtn[0].setToggleState (on,   juce::dontSendNotification);
        m_updateBtn[1].setToggleState (! on, juce::dontSendNotification);
    }
    // A choice made; says whether it was saved.
    std::function<bool (bool on)> onUpdateCheckChosen;
    juce::TextButton& updateCheckButton (int i) { return m_updateBtn[(size_t) i]; }
    // The newer version to offer ("2.0.1"), or empty for none.
    void setNewVersion (const juce::String& v)
    {
        if (v == m_newVersion) return;
        m_newVersion = v;
        m_newVersionBtn.setButtonText (v.isEmpty() ? juce::String() : v + " available");
        m_newVersionBtn.setTooltip (v.isEmpty() ? juce::String() : "Biltroy Scope " + v + " is out: open the Scope page");
        m_newVersionBtn.setVisible (v.isNotEmpty());
        resized();
    }
    const juce::String& newVersion() const { return m_newVersion; }
    juce::Button& newVersionButtonForTest() { return m_newVersionBtn; }

    // The palettes About offers: the theme's name and the button's label.
    struct PaletteChoice { const char* name; const char* label; };
    static std::array<PaletteChoice, 2> paletteChoices()
    {
        return { { { "standard", "Standard colors" }, { "colourBlindSafe", "Color-blind safe" } } };
    }
    // Shows the palette in use, without telling anyone.
    void setPaletteName (const juce::String& name)
    {
        for (size_t i = 0; i < m_paletteBtn.size(); ++i)
            m_paletteBtn[i].setToggleState (name == paletteChoices()[i].name, juce::dontSendNotification);
    }
    // A palette picked; says whether it was saved.
    std::function<bool (const juce::String& name)> onPaletteChosen;
    juce::TextButton& paletteButton (int i) { return m_paletteBtn[(size_t) i]; }

    // Keeps this window's settings as the user's defaults, or forgets them;
    // each says whether it worked.
    std::function<bool()> onSaveDefaults, onResetDefaults;
    juce::TextButton& saveDefaultsButton()  { return m_saveDefaults; }
    juce::TextButton& resetDefaultsButton() { return m_resetDefaults; }
    const juce::String& noteForTest() const { return m_note; }

    // The settings rows: under the version rows, over the links.
    static constexpr int kPaletteRowTop = 260, kDefaultsRowTop = 300, kUpdatesRowTop = 340, kSegmentPad = 14;
    // The Version row's top, from the card's: the padding, the mark, the
    // title and the maker line over it (as paint() lays them out).
    static int versionRowTop() { return 28 + ::biltroy::theme::size::aboutMark + 14 + 44 + 16 + 22; }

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

    void setInfo (Info i) { m_info = std::move (i); resized(); repaint(); }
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
    // How text goes on the clipboard (a seam: the system clipboard is the
    // whole machine's, which a test run beside this one also writes, #150).
    std::function<void (const juce::String&)> copyText = [] (const juce::String& t) { juce::SystemClipboard::copyTextToClipboard (t); };

    // What a screen reader hears after the title.
    juce::String accessibleDescription() const
    {
        return "Scope by Biltroy Audio. Version " + m_info.version + ". Format " + m_info.format
             + ". " + m_info.os + ". " + copyrightLine() + ". Support: " + kSupportAddress + "."
             + (m_newVersion.isNotEmpty() ? " Biltroy Scope " + m_newVersion + " is available." : juce::String())
             + " Settings: curve colors, the defaults a new Scope opens with, and the update check.";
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

        // The palette's segments, each as wide as its label, centred together.
        std::array<int, 2> pw {};
        for (size_t i = 0; i < pw.size(); ++i)
        {
            juce::GlyphArrangement ga;
            ga.addLineOfText (theme::font (::biltroy::theme::font::control), m_paletteBtn[i].getButtonText(), 0.0f, 0.0f);
            pw[i] = (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth()) + 2 * kSegmentPad;
        }
        x = card.getCentreX() - (pw[0] + pw[1]) / 2;
        for (size_t i = 0; i < pw.size(); ++i)
        {
            m_paletteBtn[i].setBounds (x, card.getY() + kPaletteRowTop, pw[i], ::biltroy::theme::size::segmentHeight);
            x += pw[i];
        }

        // The defaults' two buttons, apart, centred together.
        std::array<juce::TextButton*, 2> db { &m_saveDefaults, &m_resetDefaults };
        std::array<int, 2> dw {};
        for (size_t i = 0; i < db.size(); ++i)
        {
            juce::GlyphArrangement ga;
            ga.addLineOfText (theme::font (::biltroy::theme::font::control), db[i]->getButtonText(), 0.0f, 0.0f);
            dw[i] = (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth()) + 2 * kSegmentPad;
        }
        x = card.getCentreX() - (dw[0] + kLinkGap + dw[1]) / 2;
        for (size_t i = 0; i < db.size(); ++i)
        {
            db[i]->setBounds (x, card.getY() + kDefaultsRowTop, dw[i], ::biltroy::theme::size::segmentHeight);
            x += dw[i] + kLinkGap;
        }

        // The update check's segments, joined and centred, as the palette's.
        std::array<int, 2> uw {};
        for (size_t i = 0; i < uw.size(); ++i)
            uw[i] = textWidth (::biltroy::theme::font::control, m_updateBtn[i].getButtonText()) + 2 * kSegmentPad;
        x = card.getCentreX() - (uw[0] + uw[1]) / 2;
        for (size_t i = 0; i < uw.size(); ++i)
        {
            m_updateBtn[i].setBounds (x, card.getY() + kUpdatesRowTop, uw[i], ::biltroy::theme::size::segmentHeight);
            x += uw[i];
        }

        // "2.0.1 available": after the version's value, in its row.
        const int valueX = card.getX() + 32 + (card.getWidth() - 64) / 2 + 8;
        const int nw = textWidth (::biltroy::theme::font::body, m_newVersionBtn.getButtonText()) + 8;
        const int vx = valueX + textWidth (::biltroy::theme::font::body, m_info.version) + 10;
        m_newVersionBtn.setBounds (juce::jmin (vx, card.getRight() - 16 - nw), card.getY() + versionRowTop(), nw, 24);
    }

    // A note in the footer, read out to a screen reader too.
    void say (const juce::String& note)
    {
        m_note = note;
        repaint();
        juce::AccessibilityHandler::postAnnouncement (note, juce::AccessibilityHandler::AnnouncementPriority::medium);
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

    static int textWidth (const ::biltroy::theme::FontStyle& f, const juce::String& text)
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (theme::font (f), text, 0.0f, 0.0f);
        return (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
    }

    // "2.0.1 available": brand text, underlined when hovered or focused.
    class NewVersionButton : public juce::Button
    {
    public:
        NewVersionButton() : juce::Button ("New version") { setWantsKeyboardFocus (true); }
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            namespace tk = ::biltroy::theme;
            g.setColour (theme::colour (tk::colour::accent::brand));
            g.setFont (theme::font (tk::font::body));
            const auto b = getLocalBounds().reduced (4, 0);
            g.drawText (getButtonText(), b, juce::Justification::centredLeft, false);
            if (over || down || hasKeyboardFocus (false))
                g.fillRect (b.getX(), b.getCentreY() + 8, juce::jmin (b.getWidth(), textWidth (tk::font::body, getButtonText())), 1);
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
    std::array<juce::TextButton, 2> m_paletteBtn;
    std::array<juce::TextButton, 2> m_updateBtn;
    juce::String m_newVersion;
    NewVersionButton m_newVersionBtn;
    juce::TextButton m_saveDefaults, m_resetDefaults;
    CloseButton m_close;
    juce::OwnedArray<LinkButton> m_linkBtns;
};
} // namespace scope
