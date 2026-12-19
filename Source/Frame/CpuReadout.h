/*
  ==============================================================================
    Biltroy Scope  -  Frame/CpuReadout.h

    The plugin's processing cost in the toolbar row, on every tab: the typical
    share of each buffer's time as one number and a small bar (its mark at the
    worst), then the worst and the peak in words, with Reset. Where the host doesn't run the
    chain back to back there is nothing to measure, and the readout hides,
    Reset with it: a reason there would read as a fault. It comes back with
    numbers once the host does (the meter judges from its recent blocks).

    It only draws what scope::cpu::Meter reads; the meter decides.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "Theme/ScopeTheme.h"
#include "Post/CpuMeter.h"

#include <cmath>
#include <optional>

namespace scope
{

namespace cpuText
{
    inline constexpr const char* kTitle       = "Plugin CPU";
    inline constexpr const char* kPercent     = "%";
    inline constexpr const char* kNoNumber    = "--";   // a share that isn't a number
    inline constexpr const char* kHighest     = "highest ";
    inline constexpr const char* kWaiting     = "measuring...";
    inline constexpr const char* kNoAudio     = "waiting for audio";
    inline constexpr const char* kNoPre       = "waiting for the first Scope";
    inline constexpr const char* kPercentUnder = "% under ";
}

// The meter's own numbers, in words: the readout says what the meter does.
namespace cpuWords
{
    using Meter = scope::cpu::Meter;

    // "99": the share of buffers the mark is above.
    inline juce::String worstPercent() { return juce::String (juce::roundToInt (100.0 * Meter::kWorstQuantile)); }

    inline juce::String mostUnder() { return worstPercent() + cpuText::kPercentUnder; }

    inline juce::String tooltip()
    {
        return "How long your plugin takes per buffer, as a share of the time each buffer has: the time from the end "
               "of the Scope before it to the start of the Scope after it. Anything else your host runs between the two "
               "Scopes counts too (other plugins between them, other tracks if they sit on different tracks, a little "
               "of the host's own work), and work your plugin does on its own background threads isn't counted. "
               "The big number is the typical share, the median of the recent buffers (the last "
             + juce::String (Meter::kWindow) + " once that many have run since Reset). The bar is full at the whole "
               "buffer, and its mark is where " + worstPercent() + "% of those buffers finished under. Highest is the "
               "longest since Reset; a buffer that takes over " + juce::String (juce::roundToInt (scope::cpu::kMaxShare))
             + " times its time counts as a break in the chain, not a reading.";
    }
}

// How loaded the plugin typically is: the bar's color.
enum class CpuLoad { normal, high, over };

// From these shares of the buffer the bar turns amber, then red: a first
// choice, still to be confirmed against real sessions.
inline constexpr float kCpuHighShare = 0.5f;
inline constexpr float kCpuOverShare = 0.8f;

inline CpuLoad cpuLoadFor (float share) noexcept
{
    return share >= kCpuOverShare ? CpuLoad::over : share >= kCpuHighShare ? CpuLoad::high : CpuLoad::normal;
}

class CpuReadout : public juce::Component,
                   public juce::SettableTooltipClient
{
public:
    // The bar: the typical and worst shares, each held to the whole buffer.
    struct Bar
    {
        float typical = 0.0f, worst = 0.0f;
        CpuLoad load = CpuLoad::normal;
        bool operator== (const Bar& o) const { return typical == o.typical && worst == o.worst && load == o.load; }
    };

    // Two lines. Measuring: the title, the typical share (`lead`) and the
    // bar, then the rest in words (`value`). Otherwise the title, then what
    // it waits for, with no bar. `shown` false: the host can't be measured,
    // and nothing shows.
    struct Text
    {
        juce::String title, lead, value;
        std::optional<Bar> bar;
        bool resettable = false;
        bool shown = true;
        bool operator== (const Text& o) const
        {
            return title == o.title && lead == o.lead && value == o.value && bar == o.bar
                && resettable == o.resettable && shown == o.shown;
        }
        bool operator!= (const Text& o) const { return ! (*this == o); }
    };

    // `flowing`: blocks have reached the meter lately.
    static Text textFor (const scope::cpu::Meter::Reading& r, bool preActive, bool flowing)
    {
        using State = scope::cpu::Meter::State;
        const juce::String title (cpuText::kTitle);
        if (! preActive) return { title, {}, cpuText::kNoPre };
        if (! flowing)   return { title, {}, cpuText::kNoAudio };
        switch (r.state)
        {
            case State::Waiting:     return { title, {}, cpuText::kWaiting };
            case State::Parallel:
            case State::Separate:
            case State::OtherTracks:
            case State::Unconfirmed: return { {}, {}, {}, std::nullopt, false, false };
            case State::Measuring:   break;
        }
        return { title, percent (r.typical) + cpuText::kPercent, detail (r), barFor (r), true };
    }

    // A share of the budget (1 = all of it) as a percentage: to 0.1 below
    // 100, whole above, so the line stays short.
    static juce::String percent (float share)
    {
        if (! std::isfinite (share)) return cpuText::kNoNumber;
        const double p = 100.0 * (double) share;
        return p < 99.95 ? juce::String (p, 1) : juce::String (juce::roundToInt (p));
    }

    // The bar's fill for a share, in whole pixels of a bar `width` wide.
    static int fillWidth (float share, int width) noexcept
    {
        return juce::roundToInt (juce::jlimit (0.0f, 1.0f, share) * (float) width);
    }

    static juce::Colour barColour (CpuLoad load)
    {
        namespace tk = biltroy::theme;
        switch (load)
        {
            case CpuLoad::high: return theme::colour (tk::colour::accent::warning);
            case CpuLoad::over: return theme::colour (tk::colour::status::over);
            case CpuLoad::normal: break;
        }
        return theme::colour (tk::colour::text::secondary);
    }

    // Updates in a row with no new block judged before the reading counts as stopped.
    static constexpr int kStaleUpdates = 10;   // a second at the frame's 10 Hz
    static constexpr int kResetW = 52, kResetH = 26;
    // The worst's mark, edged in the toolbar's dark so it shows on any fill.
    static constexpr int kBarH = 6, kMarkW = 2, kMarkEdge = 1, kMarkOverhang = 3;
    static constexpr int kMinBarW = 60;   // the least room the bar has, at the widest number

    explicit CpuReadout (scope::cpu::Meter& m) : m_meter (m)
    {
        setTooltip (cpuWords::tooltip());
        m_reset.setTooltip ("Start the reading again");
        m_reset.setMouseClickGrabsKeyboardFocus (false);   // a click leaves Space and Enter to the host
        m_reset.onClick = [this] { m_meter.reset(); refresh(); };
        addChildComponent (m_reset);
    }

    // From the frame's timer, ten times a second: the meter's reading now.
    void update (bool preActive)
    {
        m_preActive = preActive;
        const auto r = m_meter.read();
        m_quietUpdates = r.judgedTotal != m_lastJudged ? 0 : juce::jmin (m_quietUpdates + 1, kStaleUpdates);
        m_lastJudged = r.judgedTotal;
        show (textFor (r, preActive, m_quietUpdates < kStaleUpdates));
    }

    const Text&       text() const noexcept       { return m_text; }
    juce::TextButton& resetButton() noexcept      { return m_reset; }

    // Where the bar goes: the first line's room after the title and the lead.
    juce::Rectangle<int> barArea() const
    {
        auto line = firstLine();
        line.removeFromLeft (titleWidth() + leadWidth());
        return line.withSizeKeepingCentre (line.getWidth(), kBarH);
    }

    void paint (juce::Graphics& g) override
    {
        namespace tk = biltroy::theme;
        auto line = firstLine();
        g.setFont (theme::font (tk::font::legend));
        g.setColour (theme::colour (tk::colour::text::secondary));
        g.drawFittedText (m_text.title, line.removeFromLeft (titleWidth()), juce::Justification::centredLeft, 1, 0.85f);
        g.setFont (leadFont());
        g.setColour (theme::colour (tk::colour::text::primary));
        g.drawText (m_text.lead, line.removeFromLeft (leadWidth()), juce::Justification::centredLeft, false);
        if (m_text.bar) paintBar (g, *m_text.bar, barArea());
        paintValue (g);
    }

    void resized() override
    {
        m_reset.setBounds (getLocalBounds().removeFromRight (kResetW)
                                           .withSizeKeepingCentre (kResetW, juce::jmin (getHeight(), kResetH)));
    }

private:
    static juce::String detail (const scope::cpu::Meter::Reading& r)
    {
        return cpuWords::mostUnder() + percent (r.worst) + cpuText::kPercent + theme::separatorDot()
             + cpuText::kHighest + percent (r.peak) + cpuText::kPercent;
    }

    static Bar barFor (const scope::cpu::Meter::Reading& r)
    {
        return { heldToBuffer (r.typical), heldToBuffer (r.worst), cpuLoadFor (r.typical) };
    }

    // A share for the bar: within the whole buffer, and none when it isn't a number.
    static float heldToBuffer (float share) noexcept
    {
        return std::isfinite (share) ? juce::jlimit (0.0f, 1.0f, share) : 0.0f;
    }

    static juce::Font leadFont() { return theme::font (biltroy::theme::font::measure); }

    // The text's room: all but Reset, when it shows.
    juce::Rectangle<int> textArea() const
    {
        return getLocalBounds().withTrimmedRight (m_reset.isVisible() ? kResetW + biltroy::theme::size::gapSmall : 0);
    }
    juce::Rectangle<int> firstLine() const  { auto a = textArea(); return a.removeFromTop (a.getHeight() / 2); }
    juce::Rectangle<int> secondLine() const { auto a = textArea(); return a.withTrimmedTop (a.getHeight() / 2); }

    // The title's width, with a gap after it when the lead follows.
    int titleWidth() const
    {
        const int w = theme::textWidth (theme::font (biltroy::theme::font::legend), m_text.title);
        return m_text.lead.isEmpty() ? w : w + biltroy::theme::size::gapSmall;
    }
    // The number's column: as wide as its widest reading, so the bar holds
    // still while the number changes.
    int leadWidth() const
    {
        if (m_text.lead.isEmpty()) return 0;
        const int widest = theme::textWidth (leadFont(), percent (0.999f) + cpuText::kPercent);
        return juce::jmax (widest, theme::textWidth (leadFont(), m_text.lead)) + biltroy::theme::size::gapSmall;
    }

    // The track, the typical share filled in its load's color, and a mark at the worst.
    static void paintBar (juce::Graphics& g, const Bar& bar, juce::Rectangle<int> area)
    {
        namespace tk = biltroy::theme;
        g.setColour (theme::colour (tk::colour::surface::control));
        g.fillRect (area);
        g.setColour (barColour (bar.load));
        g.fillRect (area.withWidth (fillWidth (bar.typical, area.getWidth())));
        if (area.getWidth() < kMarkW) return;
        const int markX = juce::jlimit (area.getX(), area.getRight() - kMarkW,
                                        area.getX() + fillWidth (bar.worst, area.getWidth()) - kMarkW / 2);
        const auto mark = juce::Rectangle<int> (markX, area.getY(), kMarkW, area.getHeight()).expanded (0, kMarkOverhang);
        g.setColour (theme::colour (tk::colour::surface::bar));
        g.fillRect (mark.expanded (kMarkEdge, 0).getIntersection (area));
        g.setColour (theme::colour (tk::colour::text::primary));
        g.fillRect (mark);
    }

    // The second line: the rest in words when measuring (secondary), or
    // what the readout waits for (primary).
    void paintValue (juce::Graphics& g) const
    {
        namespace tk = biltroy::theme;
        g.setFont (theme::font (tk::font::legend));
        g.setColour (theme::colour (m_text.bar ? tk::colour::text::secondary : tk::colour::text::primary));
        g.drawFittedText (m_text.value, secondLine(), juce::Justification::centredLeft, 1, 0.85f);
    }

    void refresh() { show (textFor (m_meter.read(), m_preActive, m_quietUpdates < kStaleUpdates)); }
    void show (const Text& t)
    {
        if (t == m_text) return;
        m_text = t;
        setVisible (t.shown);   // hidden, it takes no clicks and shows no tooltip
        m_reset.setVisible (t.resettable);
        repaint();
    }

    scope::cpu::Meter& m_meter;
    juce::TextButton m_reset { "Reset" };
    Text m_text;
    bool m_preActive = false;
    uint32_t m_lastJudged = 0;
    int  m_quietUpdates = 0;
};

} // namespace scope
