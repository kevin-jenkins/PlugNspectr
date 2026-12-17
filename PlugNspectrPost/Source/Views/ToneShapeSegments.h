#pragma once

#include <JuceHeader.h>
#include <array>
#include <functional>
#include "../SharedMemoryBlock.h"   // pns::ToneShape

//==============================================================================
// The Harmonics tab's test signal, as segments at the left of its title row:
// the pure tone (harmonics) or a twin tone for intermodulation (SMPTE, CCIF;
// backlog #65). The Harmonics and IMD views each show one; PostTabs keeps them
// in step. Draws and forwards input only.
//==============================================================================
class ToneShapeSegments : public juce::Component
{
public:
    static constexpr int kNumShapes = 3;
    static constexpr int kSegmentW = 80, kSegmentH = 28, kGapAfter = 12;

    ToneShapeSegments()
    {
        static constexpr const char* kLabels[kNumShapes]   = { "Harmonics", "SMPTE", "CCIF" };
        static constexpr const char* kTooltips[kNumShapes] = {
            "A pure tone: the harmonics your plugin adds",
            "Intermodulation, SMPTE: 60 Hz and 7 kHz at 4:1",
            "Intermodulation, CCIF: 19 kHz and 20 kHz, equal" };
        for (int i = 0; i < kNumShapes; ++i)
        {
            auto& b = m_btn[(size_t) i];
            b.setButtonText (kLabels[i]);
            b.setTooltip (kTooltips[i]);
            b.setClickingTogglesState (true);
            b.setRadioGroupId (7365);
            b.setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0)
                               | (i + 1 < kNumShapes ? juce::Button::ConnectedOnRight : 0));
            b.onClick = [this, i]
            {
                if (m_btn[(size_t) i].getToggleState() && onChange) onChange ((uint32_t) i);
            };
            addAndMakeVisible (b);
        }
        m_btn[0].setToggleState (true, juce::dontSendNotification);
    }

    // The shape shown (pns::ToneShape), without calling onChange.
    void setShape (uint32_t shape)
    {
        m_btn[(size_t) juce::jlimit (0, kNumShapes - 1, (int) shape)].setToggleState (true, juce::dontSendNotification);
    }
    uint32_t shape() const
    {
        for (int i = 0; i < kNumShapes; ++i)
            if (m_btn[(size_t) i].getToggleState()) return (uint32_t) i;
        return pns::ToneSine;
    }
    std::function<void (uint32_t)> onChange;   // a segment clicked: the shape asked for

    static constexpr int preferredWidth() { return kNumShapes * kSegmentW; }
    juce::TextButton& buttonForTest (int i) { return m_btn[(size_t) i]; }

    void resized() override
    {
        auto r = getLocalBounds();
        for (auto& b : m_btn)
            b.setBounds (r.removeFromLeft (kSegmentW).withSizeKeepingCentre (kSegmentW, kSegmentH));
    }

private:
    static_assert (pns::ToneSine == 0 && pns::ToneSmpte == 1 && pns::ToneCcif == 2,
                   "a segment per shape, in ToneShape's order");
    std::array<juce::TextButton, kNumShapes> m_btn;
};
