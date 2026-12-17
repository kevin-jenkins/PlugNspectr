// The Post tabs and views as Scope shows them: Scope's frame over a Post
// processor, with the seams the shared UI tests drive (state, Null, THD+N,
// the THD sweep), and the render harness. These tests used PlugNspectr 1.x's Post editor until the
// 1.x plugins were retired (kevin-jenkins/biltroy-bench-backlog#118); the
// views, tabs and processor they cover are the ones Scope runs.
#pragma once

#include "PluginProcessor.h"
#include "Frame/ScopeFrame.h"

#include <memory>

class PostUi : public scope::ScopeFrame
{
public:
    explicit PostUi (PlugNspectrPostProcessor& p) : ScopeFrame (p)
    {
        onSavedSize = [this] (int w, int h) { setSize (w, h); };
        setSize (1280, 800);
        tickForTest();   // as a window opens: the project's saved tab, tone and curves
    }

    PostTabs&       content()       { return contentForTest(); }
    const PostTabs& content() const { return const_cast<PostUi*> (this)->contentForTest(); }

    void   selectTabForTest (int index)  { content().switchTab (index); }
    int    activeTabForTest() const      { return content().activeTab(); }
    bool   isStimulusActiveForTest() const { return content().isStimulusActive(); }
    void   pushStateForTest()            { content().pushState (getWidth(), getHeight()); }

    void   setToneFreqForTest (double hz)  { content().setToneFreq (hz); }
    void   setToneLevelForTest (double db) { content().setToneLevel (db); }
    double toneFreqForTest() const         { return content().toneFreq(); }
    void   setToneActiveForTest (bool on)  { content().setToneActive (on); }

    void   updateLinearForTest()           { content().linearView().update(); }
    void   freezeLinearForTest()           { content().linearView().freezeForTest(); }
    void   armMeasureForTest()             { content().linearView().setMeasureForTest (true); content().writeCmdBlock(); repaint(); }
    void   setLinearCurvesForTest (int c)  { content().linearView().setCurvesForTest (c); }
    void   setLinearFftSizeForTest (int n) { content().linearView().setFftSizeForTest (n); }
    int    linearCurvesForTest() const     { return content().linearView().curvesMode(); }
    bool   linearFrozenForTest() const     { return content().linearView().hasFrozen(); }

    // A plain 1:1 curve, -60..0 dB, stored: Store keeps only a measurement.
    void   freezeTransferForTest()
    {
        using E = pns::TransferEngine;
        PlugNspectrPostProcessor::TransferResult t {};
        for (int b = 0; b < E::kBins; ++b)
            if (const float in = E::kMinDb + (float) b * E::kBinW; in >= -60.0f)
            {
                t.outDb[E::AllWindows][(size_t) b] = in;
                t.valid[E::AllWindows][(size_t) b] = true;
            }
        content().transferView().setTransferForTest (t);
        content().transferView().freezeForTest();
    }
    bool   transferFrozenForTest()         { return content().transferView().hasFrozen(); }

    ThdSweepView& thdViewForTest()         { return content().thdView(); }
    void   freezeThdForTest()              { content().thdView().freezeForTest(); }
    bool   thdFrozenForTest()              { return content().thdView().hasFrozen(); }
    void   setThdCursorForTest (int x)     { auto& v = content().thdView(); v.setCursorForTest (x); v.repaint(); }

    void   setNullListenForTest (bool on)  { content().nullView().setListenForTest (on); }
    void   setNullLagLockedForTest (bool l) { content().setNullLagLockedForTest (l); }
    void   setNullResultForTest (const pns::NullEngine::Result& r) { content().nullView().setResultForTest (r); }

    PnsTheme::Summary summaryForTest() const { return content().currentSummary(); }
    juce::String delayNoteForTest() const    { return content().delayNote(); }
};

// A window over `p`, as a host opens one.
inline std::unique_ptr<PostUi> openPostUi (PlugNspectrPostProcessor& p)
{
    return std::make_unique<PostUi> (p);
}
