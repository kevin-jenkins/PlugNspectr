/*
  ==============================================================================
    Biltroy Scope  -  Frame/CpuReadout.h

    The plugin's processing cost in the toolbar row, on every tab
    (kevin-jenkins/biltroy-bench-backlog#72): typical, worst and peak, as a
    share of each buffer's time, with Reset. Where the host doesn't run the
    chain back to back there is nothing to measure, and the readout hides,
    Reset with it: a reason there would read as a fault. It comes back with
    numbers once the host does (the meter judges from its recent blocks).

    It only draws what pns::cpu::Meter reads; the meter decides.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Theme/ScopeTheme.h"
#include "../../../PlugNspectrPost/Source/PnsCpuMeter.h"

namespace scope
{

namespace cpuText
{
    inline constexpr const char* kTitle       = "Plugin CPU";
    inline constexpr const char* kUnit        = "% of buffer";
    inline constexpr const char* kWaiting     = "measuring...";
    inline constexpr const char* kNoAudio     = "waiting for audio";
    inline constexpr const char* kNoPre       = "waiting for the first Scope";
    inline constexpr const char* kTooltip     =
        "How long your plugin takes per buffer, as a share of the time each buffer has: the time from the end "
        "of the Scope before it to the start of the Scope after it. Anything else your host runs between the two "
        "Scopes counts too (other plugins between them, other tracks if they sit on different tracks, a little "
        "of the host's own work), and work your plugin does on its own background threads isn't counted. "
        "Typical is the median and worst the 99th percentile, over the last 1024 buffers; peak is the longest "
        "since Reset, including any moment the host's thread was held up.";
}

class CpuReadout : public juce::Component,
                   public juce::SettableTooltipClient
{
public:
    // Two lines: what it is, then the reading (or what it waits for).
    // `shown` false: the host can't be measured, and nothing shows.
    struct Text
    {
        juce::String title, value;
        bool resettable = false;
        bool shown = true;
        bool operator== (const Text& o) const
        {
            return title == o.title && value == o.value && resettable == o.resettable && shown == o.shown;
        }
        bool operator!= (const Text& o) const { return ! (*this == o); }
    };

    // `flowing`: blocks have reached the meter lately.
    static Text textFor (const pns::cpu::Meter::Reading& r, bool preActive, bool flowing)
    {
        using State = pns::cpu::Meter::State;
        const juce::String title (cpuText::kTitle);
        if (! preActive) return { title, cpuText::kNoPre };
        if (! flowing)   return { title, cpuText::kNoAudio };
        switch (r.state)
        {
            case State::Waiting:     return { title, cpuText::kWaiting };
            case State::Parallel:
            case State::Separate:
            case State::OtherTracks:
            case State::Unconfirmed: return { {}, {}, false, false };
            case State::Measuring:   break;
        }
        const auto& dot = theme::separatorDot();
        return { title + ", " + cpuText::kUnit,
                 percent (r.typical) + " typical" + dot + percent (r.worst) + " worst" + dot + percent (r.peak) + " peak",
                 true };
    }

    // A share of the budget (1 = all of it) as a percentage: to 0.1 below
    // 100, whole above, so the line stays short.
    static juce::String percent (float share)
    {
        const double p = 100.0 * (double) share;
        return p < 99.95 ? juce::String (p, 1) : juce::String (juce::roundToInt (p));
    }

    // Updates in a row with no new block judged before the reading counts as stopped.
    static constexpr int kStaleUpdates = 10;   // a second at the frame's 10 Hz

    explicit CpuReadout (pns::cpu::Meter& m) : m_meter (m)
    {
        setTooltip (cpuText::kTooltip);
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

    void paint (juce::Graphics& g) override
    {
        namespace tk = biltroy::theme;
        auto area = getLocalBounds().withTrimmedRight (m_reset.isVisible() ? kResetW + tk::size::gapSmall : 0);
        const int lineH = area.getHeight() / 2;
        g.setFont (theme::font (tk::font::legend));
        g.setColour (theme::colour (tk::colour::text::secondary));
        g.drawFittedText (m_text.title, area.removeFromTop (lineH), juce::Justification::centredLeft, 1, 0.85f);
        g.setColour (theme::colour (tk::colour::text::primary));
        g.drawFittedText (m_text.value, area, juce::Justification::centredLeft, 1, 0.85f);
    }

    void resized() override
    {
        m_reset.setBounds (getLocalBounds().removeFromRight (kResetW)
                                           .withSizeKeepingCentre (kResetW, juce::jmin (getHeight(), kResetH)));
    }

    static constexpr int kResetW = 52, kResetH = 26;

private:
    void refresh() { show (textFor (m_meter.read(), m_preActive, m_quietUpdates < kStaleUpdates)); }
    void show (const Text& t)
    {
        if (t == m_text) return;
        m_text = t;
        setVisible (t.shown);   // hidden, it takes no clicks and shows no tooltip
        m_reset.setVisible (t.resettable);
        repaint();
    }

    pns::cpu::Meter& m_meter;
    juce::TextButton m_reset { "Reset" };
    Text m_text;
    bool m_preActive = false;
    uint32_t m_lastJudged = 0;
    int  m_quietUpdates = 0;
};

} // namespace scope
