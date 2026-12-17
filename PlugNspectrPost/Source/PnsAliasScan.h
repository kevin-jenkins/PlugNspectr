/*
  ==============================================================================
    PnsAliasScan.h

    Where aliasing starts (kevin-jenkins/biltroy-bench-backlog#63): the
    Harmonics tab's test tone played at a series of fixed frequencies, each
    read as the Alias column reads one (analysis::measureAliasing, #66), so
    the scan and the column are one definition.

    A sweep can't say where aliasing starts: near Nyquist each fold smears
    into the harmonic beside it. A steady on-bin tone has no smear: every
    fold lands on its own bin.

    The scan steps 1/3 octave from 500 Hz to the top of the tone's range.
    A step is read once the Harmonics average holds kStepFrames frames of its
    tone; a tone change restarts that average, so nothing of the last step
    is in it. A step is:
      - read: Post's tone stands clear of its floor and its folds can be
        told from its harmonics; its aliasing is the column's figure;
      - n/a: most of the folds land on harmonics (the column's "n/a");
      - not read: the plugin muted or buried the tone, or no reading of
        it came in time (kTimeoutFrames: a plugin putting out NaN, or Pre's
        blocks going missing, drops every frame), and the scan moves on.
    Aliasing starts at the first read step whose aliasing reaches kOnsetDb
    below the tone, and is over what the tone itself carried by the margin
    the column uses (kOverPreDb).
  ==============================================================================
*/

#pragma once

#include "PnsAnalysis.h"
#include "PnsHarmonics.h"
#include <JuceHeader.h>
#include <cmath>
#include <cstdio>
#include <vector>

namespace pns::aliasscan
{
    inline constexpr double kStartHz        = 500.0;
    inline constexpr double kTopHz          = 20000.0;   // Pre's tone goes no higher
    inline constexpr int    kStepsPerOctave = 3;
    inline constexpr int    kStepFrames     = 2;         // frames averaged before a step is read
    inline constexpr double kOnsetDb        = -60.0;     // aliasing this far under the tone, or louder, counts
    inline constexpr double kOverPreDb      = 3.0;       // and over the tone's own, as the Alias column asks
    inline constexpr double kToneClearDb    = 20.0;      // the tone over its floor to be read (the view's rule)
    inline constexpr int    kTimeoutFrames  = 10;        // a step not read in this many of its frames is skipped

    // The tones asked for: 1/3 octave from kStartHz, and the top of the range.
    inline std::vector<double> planHz()
    {
        std::vector<double> hz;
        for (int i = 0;; ++i)
        {
            const double f = kStartHz * std::pow (2.0, (double) i / kStepsPerOctave);
            if (f > kTopHz * 0.98) break;
            hz.push_back (f);
        }
        hz.push_back (kTopHz);
        return hz;
    }

    // NoTone: the tone came in, but not clear of the plugin's floor. NoReading:
    // no reading of it came in time (frames dropped, or Pre not playing it).
    enum class StepState : int { Pending = 0, Read = 1, Blind = 2, NoTone = 3, NoReading = 4 };

    struct Step
    {
        double    hz = 0.0;             // the tone asked for
        double    playedHz = 0.0;       // on its bin, as played (0 until read)
        StepState state = StepState::Pending;
        double    aliasDb = -300.0;     // Post's folds, root-sum-square, dB under its tone (-300: none)
        double    preAliasDb = -300.0;  // the tone's own, the same way

        bool aliases() const
        {
            return state == StepState::Read && aliasDb >= kOnsetDb && aliasDb > preAliasDb + kOverPreDb;
        }
        bool operator== (const Step& o) const
        {
            return hz == o.hz && playedHz == o.playedHz && state == o.state && aliasDb == o.aliasDb && preAliasDb == o.preAliasDb;
        }
    };

    inline bool toneClear (const analysis::Harmonics& h)
    {
        return h.amp[0] > 0.0 && 20.0 * std::log10 (h.amp[0]) > h.floorDb + kToneClearDb;
    }

    // One step from a Harmonics reading of its tone.
    inline Step readStep (double hz, const HarmonicsEngine::Result& r)
    {
        Step s;
        s.hz = hz;
        s.playedHz = r.toneHz;
        const bool postTone = r.frames > 0 && toneClear (r.post);
        if (! postTone)             { s.state = StepState::NoTone; return s; }
        if (r.post.aliasBlind)      { s.state = StepState::Blind;  return s; }
        s.state = StepState::Read;
        s.aliasDb = r.post.numAlias > 0 ? r.post.aliasDb() : -300.0;
        const bool preTone = r.preFrames > 0 && toneClear (r.pre);
        s.preAliasDb = preTone && r.pre.numAlias > 0 && ! r.pre.aliasBlind ? r.pre.aliasDb() : -300.0;
        return s;
    }

    inline juce::String hzText (double hz)
    {
        if (hz < 1000.0)  return juce::String (juce::roundToInt (hz)) + " Hz";
        if (hz < 10000.0) return juce::String (hz / 1000.0, 1) + " kHz";
        return juce::String (juce::roundToInt (hz / 1000.0)) + " kHz";
    }

    struct Verdict
    {
        bool   complete = false;   // every step taken
        int    onset = -1;         // the first step that aliases; -1 none
        int    lastClean = -1;     // the last step read before it (or, with none, the last read)
        bool   gapBefore = false;  // a step before the onset couldn't be read: it may start there
        int    numRead = 0;
        juce::String text;         // what the tab says
    };

    // What the steps taken say. Before the scan is complete, only an onset
    // already found is said.
    inline Verdict verdictOf (const std::vector<Step>& steps)
    {
        Verdict v;
        v.complete = ! steps.empty();
        for (const auto& s : steps) v.complete = v.complete && s.state != StepState::Pending;
        for (int i = 0; i < (int) steps.size(); ++i)
        {
            const auto& s = steps[(size_t) i];
            if (s.state == StepState::Pending) break;
            if (s.state != StepState::Read) { if (v.onset < 0) v.gapBefore = true; continue; }
            ++v.numRead;
            if (v.onset >= 0) continue;
            if (s.aliases()) { v.onset = i; continue; }
            v.lastClean = i;
            v.gapBefore = false;   // read clean since any gap
        }
        if (v.onset >= 0)
        {
            // No step under it read clean: it may start lower than the scan goes.
            const auto at = hzText (steps[(size_t) v.onset].hz);
            if (v.lastClean < 0)      v.text = "Aliasing starts at or below " + at;
            else if (! v.gapBefore)   v.text = "Aliasing starts at " + at;
            else                      v.text = "Aliasing starts between " + hzText (steps[(size_t) v.lastClean].hz) + " and " + at;
            return v;
        }
        if (! v.complete) return v;
        if (v.numRead == 0) { v.text = "No step could be read"; return v; }
        v.text = "No aliasing found up to " + hzText (steps[(size_t) v.lastClean].hz);
        return v;
    }

    // The scan in progress: which tone to play, and each step as it is read.
    class Scan
    {
    public:
        // From the first step, at the tone level the steps are played at.
        void start (double levelDb, double nowSec)
        {
            m_steps.clear();
            for (double hz : planHz()) { Step s; s.hz = hz; m_steps.push_back (s); }
            m_next = 0;
            m_levelDb = levelDb;
            m_stepStart = nowSec;
        }
        void stop() { m_next = -1; }
        double levelDb() const { return m_levelDb; }
        bool running() const { return m_next >= 0 && m_next < (int) m_steps.size(); }
        double wantHz() const { return running() ? m_steps[(size_t) m_next].hz : 0.0; }
        int stepIndex() const { return m_next; }

        // A Harmonics reading. Taken as the step's once it is of the step's
        // tone (snapped as the engine snaps it) with kStepFrames frames of
        // both sides averaged. True when the scan moved on.
        bool offer (const HarmonicsEngine::Result& r, double nowSec)
        {
            if (! running() || r.sampleRate <= 0.0) return false;
            const double want = HarmonicsEngine::toneHz (wantHz(), r.sampleRate);
            if (std::abs (r.toneHz - want) > 1.0e-6 || r.frames < kStepFrames || r.preFrames < kStepFrames)
                return false;
            m_steps[(size_t) m_next] = readStep (wantHz(), r);
            advance (nowSec);
            return true;
        }

        // A step with no reading after kTimeoutFrames of its frames is
        // skipped, not read. True when the scan moved on.
        bool expire (double nowSec, double sampleRate)
        {
            if (! running() || sampleRate <= 0.0) return false;
            const double frameSec = analysis::harmonicsFftSize (sampleRate, wantHz()) / sampleRate;
            if (nowSec - m_stepStart < kTimeoutFrames * frameSec) return false;
            Step s; s.hz = wantHz(); s.state = StepState::NoReading;
            m_steps[(size_t) m_next] = s;
            advance (nowSec);
            return true;
        }

        const std::vector<Step>& steps() const { return m_steps; }
        void setSteps (std::vector<Step> s, double levelDb) { m_steps = std::move (s); m_next = -1; m_levelDb = levelDb; }

    private:
        void advance (double nowSec) { ++m_next; m_stepStart = nowSec; }
        std::vector<Step> m_steps;
        int    m_next = -1;
        double m_levelDb = 0.0;     // the tone level the steps were played at
        double m_stepStart = 0.0;   // when the step being read was asked for
    };

    // A double exactly as it is, so a value read back gives the same verdict.
    inline juce::String exact (double v)
    {
        char buf[40];
        std::snprintf (buf, sizeof (buf), "%.17g", v);
        return buf;
    }

    // Saved with the project: "hz,playedHz,state,aliasDb,preAliasDb;..."
    inline juce::String toString (const std::vector<Step>& steps)
    {
        juce::StringArray parts;
        for (const auto& s : steps)
            parts.add (exact (s.hz) + "," + exact (s.playedHz) + "," + juce::String ((int) s.state)
                       + "," + exact (s.aliasDb) + "," + exact (s.preAliasDb));
        return parts.joinIntoString (";");
    }

    // Anything malformed reads as no scan.
    inline std::vector<Step> fromString (const juce::String& text)
    {
        std::vector<Step> steps;
        if (text.isEmpty()) return steps;
        for (const auto& part : juce::StringArray::fromTokens (text, ";", ""))
        {
            const auto f = juce::StringArray::fromTokens (part, ",", "");
            if (f.size() != 5) return {};
            Step s;
            s.hz = f[0].getDoubleValue();
            s.playedHz = f[1].getDoubleValue();
            const int st = f[2].getIntValue();
            s.aliasDb = f[3].getDoubleValue();
            s.preAliasDb = f[4].getDoubleValue();
            if (! (s.hz > 0.0 && s.hz <= kTopHz) || st < 0 || st > 4
                || ! std::isfinite (s.aliasDb) || ! std::isfinite (s.preAliasDb) || ! std::isfinite (s.playedHz))
                return {};
            s.state = (StepState) st;
            steps.push_back (s);
        }
        if (steps.size() > 64) return {};
        return steps;
    }
} // namespace pns::aliasscan
