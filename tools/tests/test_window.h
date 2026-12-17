// A window for keyboard and mouse tests that needs no real desktop
// (kevin-jenkins/biltroy-bench-backlog#150). Its peer is the test's own:
// always focused, never covered, so a developer typing in another window
// during a run can't take the keyboard from a test, and a test never
// steals it from them.
#pragma once

#include <JuceHeader.h>

namespace pnst
{
class TestWindow : public juce::Component
{
public:
    // Puts `content` in the window at its current size and shows it.
    explicit TestWindow (juce::Component& content) : m_content (content)
    {
        setBounds (content.getLocalBounds());
        content.setTopLeftPosition (0, 0);
        addAndMakeVisible (content);
        setVisible (true);
        addToDesktop (0);
    }
    ~TestWindow() override
    {
        removeFromDesktop();
        removeChildComponent (&m_content);
    }

    juce::ComponentPeer& peer() { jassert (getPeer() != nullptr); return *getPeer(); }

private:
    struct Peer : juce::ComponentPeer
    {
        Peer (juce::Component& c, int styleFlags) : ComponentPeer (c, styleFlags), m_bounds (c.getBounds()) {}
        void* getNativeHandle() const override { return nullptr; }
        void setVisible (bool) override {}
        void setTitle (const juce::String&) override {}
        void setBounds (const juce::Rectangle<int>& b, bool) override { m_bounds = b; }
        juce::Rectangle<int> getBounds() const override { return m_bounds; }
        juce::Point<float> localToGlobal (juce::Point<float> p) override { return p + m_bounds.getPosition().toFloat(); }
        juce::Point<float> globalToLocal (juce::Point<float> p) override { return p - m_bounds.getPosition().toFloat(); }
        void setMinimised (bool) override {}
        bool isMinimised() const override { return false; }
        bool isShowing() const override { return true; }
        void setFullScreen (bool) override {}
        bool isFullScreen() const override { return false; }
        void setIcon (const juce::Image&) override {}
        bool contains (juce::Point<int> p, bool) const override { return m_bounds.withZeroOrigin().contains (p); }
        OptionalBorderSize getFrameSizeIfPresent() const override { return {}; }
        juce::BorderSize<int> getFrameSize() const override { return {}; }
        bool setAlwaysOnTop (bool) override { return true; }
        void toFront (bool) override {}
        void toBehind (juce::ComponentPeer*) override {}
        bool isFocused() const override { return true; }
        void grabFocus() override {}
        void repaint (const juce::Rectangle<int>&) override {}
        void performAnyPendingRepaintsNow() override {}
        void setAlpha (float) override {}
        juce::StringArray getAvailableRenderingEngines() override { return { "Software Renderer" }; }
        void textInputRequired (juce::Point<int>, juce::TextInputTarget&) override {}

        juce::Rectangle<int> m_bounds;
    };

    juce::ComponentPeer* createNewPeer (int styleFlags, void*) override { return new Peer (*this, styleFlags); }

    juce::Component& m_content;
};
} // namespace pnst
