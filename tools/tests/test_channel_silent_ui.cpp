// The waiting tabs say the chosen channel is silent (kevin-jenkins/biltroy-bench-backlog#164),
// through the real editor, instead of asking for audio that is playing.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "post_ui.h"

#include <memory>

using P = PlugNspectrPostProcessor;
using E = PostUi;

namespace
{
constexpr int kBlk = 4800;

// Mono noise (L = R) into Pre and Post, scaled per side.
void feedNoise (P& p, double seconds, float left, float right)
{
    juce::AudioBuffer<float> pre (2, kBlk), post (2, kBlk);
    juce::Random rng (7);
    for (int b = 0; b < (int) (seconds * 10.0); ++b)
    {
        for (int i = 0; i < kBlk; ++i)
        {
            const float x = 0.5f * (rng.nextFloat() - 0.5f);
            pre.setSample  (0, i, left * x); pre.setSample  (1, i, right * x);
            post.setSample (0, i, left * x); post.setSample (1, i, right * x);
        }
        p.injectProgramBlock (pre, post);
    }
}

juce::String headlineOn (int tab, int mode, float left, float right)
{
    P p;
    p.setRateAndBufferSizeDetails (pnst::kSR, kBlk);
    p.prepareToPlay (pnst::kSR, kBlk);
    p.setTestPreActive (true);
    auto e = openPostUi (p);
    e->selectTabForTest (tab);
    p.setChannelMode (mode);
    feedNoise (p, 2.0, left, right);
    return e->summaryForTest().text;
}
} // namespace

TEST_CASE ("Channel silent UI: Null, Dynamics and Waveform say Side is silent on a mono track, not 'Play some audio'")
{
    for (int tab : { (int) E::TabNull, (int) E::TabDynamics, (int) E::TabOscilloscope })
    {
        const auto text = headlineOn (tab, P::ChanSide, 1.0f, 1.0f);
        INFO ("tab " << tab << ": " << text);
        CHECK (text.startsWith ("Side is silent on this track"));
        CHECK_FALSE (text.contains ("Play some audio"));
    }
}

TEST_CASE ("Channel silent UI: Right on a left-panned track says Right is silent")
{
    for (int tab : { (int) E::TabNull, (int) E::TabDynamics })
    {
        const auto text = headlineOn (tab, P::ChanR, 1.0f, 0.0f);
        INFO ("tab " << tab << ": " << text);
        CHECK (text.startsWith ("Right is silent on this track"));
    }
}

TEST_CASE ("Channel silent UI: with real silence the tabs still ask for audio")
{
    const auto text = headlineOn (E::TabDynamics, P::ChanSide, 0.0f, 0.0f);
    INFO (text);
    CHECK (text.startsWith ("Play some audio"));
}

TEST_CASE ("Channel silent UI: Waveform's plot and its curve say Side is silent too, not 'Play some audio'")
{
    P p;
    p.setRateAndBufferSizeDetails (pnst::kSR, kBlk);
    p.prepareToPlay (pnst::kSR, kBlk);
    p.setTestPreActive (true);
    auto e = openPostUi (p);
    e->selectTabForTest (E::TabOscilloscope);
    p.setChannelMode (P::ChanSide);
    feedNoise (p, 2.0, 1.0f, 1.0f);
    auto& v = e->content().oscilloscopeView();
    CHECK (v.idleMessage().startsWith ("Side is silent on this track"));
    CHECK (v.curveMessage().startsWith ("Side is silent on this track"));

    p.setChannelMode (P::ChanLR);   // and back to asking for audio once the channel changes
    CHECK (v.idleMessage() == "Play some audio");
}
