/*
  ==============================================================================
    ToneAverager.h
    The Tone tab's curves from the processor's raw spectra: the display
    curves, an exponential average whose speed the Smoothing option sets, and
    the long-term averages (a ~300-frame time constant) the headline and the
    markers read.

    Pre's L+R long-term average is kept too while the channel is Side, L or
    R: it lets the headline say "content added" where Pre had nothing to
    compare.
  ==============================================================================
*/

#pragma once
#include <array>

namespace scope
{

template <int Bins>
struct ToneAverager
{
    using Spectrum = std::array<float, (size_t) Bins>;
    static constexpr float kAvgDecay = 299.0f / 300.0f;   // per frame
    static constexpr float kFastDecay = 0.60f, kMediumDecay = 0.85f, kSlowDecay = 0.95f;

    Spectrum pre {}, post {};                    // the display curves
    Spectrum avgPre {}, avgPost {}, avgPreRef {};   // the long-term averages
    float decay = kMediumDecay;                  // the display curves', per frame

    // One frame. rawPreRef is read only when hasPreRef.
    void add (const Spectrum& rawPre, const Spectrum& rawPost, const Spectrum& rawPreRef, bool hasPreRef)
    {
        const float attack = 1.0f - decay;
        const float avgAtt = 1.0f - kAvgDecay;
        for (int k = 0; k < Bins; ++k)
        {
            const auto i = (size_t) k;
            pre [i] = pre [i] * decay + rawPre [i] * attack;
            post[i] = post[i] * decay + rawPost[i] * attack;
            avgPre [i] = avgPre [i] * kAvgDecay + rawPre [i] * avgAtt;
            avgPost[i] = avgPost[i] * kAvgDecay + rawPost[i] * avgAtt;
            if (hasPreRef)
                avgPreRef[i] = avgPreRef[i] * kAvgDecay + rawPreRef[i] * avgAtt;
        }
    }

    // Every curve from one frame, so it reads right at once rather than
    // climbing from silence.
    void seed (const Spectrum& rawPre, const Spectrum& rawPost, const Spectrum& rawPreRef)
    {
        pre = rawPre;     post = rawPost;
        avgPre = rawPre;  avgPost = rawPost;
        avgPreRef = rawPreRef;
    }

    // The long-term averages from zero: Pre and Post then build up together,
    // so their ratio is right from the first frame.
    void clearAverages()
    {
        avgPre.fill (0.0f);
        avgPost.fill (0.0f);
        avgPreRef.fill (0.0f);
    }
};

} // namespace scope
