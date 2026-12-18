/*
  ==============================================================================
    PnsStimulusRequests.h  —  what Post has asked Pre to play: the EQ Curve's
    noise level, the Dynamics ramp and the Attack/Release step, and the
    stimulus id Pre echoes back so Post knows when Pre plays them.

    Each ask* says whether the request is new; the processor then empties
    the curves that measured the old one. Asked on the message thread; the
    audio thread reads the atomics.
  ==============================================================================
*/

#pragma once

#include "Transport/SharedMemoryBlock.h"
#include "Engines/PnsStepShape.h"

#include <atomic>
#include <cstdint>

namespace pns
{
    class StimulusRequests
    {
    public:
        // The EQ Curve's noise level, as Pre will play it (clamped the same
        // way). True if it is new: blocks at another level are then not
        // averaged (pns::NoiseLevelMatch).
        bool askNoiseLevel (double db)
        {
            db = clampNoiseLevelDb (db);
            if (m_noiseLevelDb.exchange (db) == db) return false;
            ++m_noiseLevelGen;   // the audio thread waits again, whatever Pre reports next
            return true;
        }

        // The ramp (the command's ramp fields). New settings get a new
        // stimulus id, which Pre echoes. True if they are new.
        bool askRamp (const PNS_CmdBlock& c)
        {
            const bool same = c.rampStartDb == m_rampAsked.rampStartDb && c.rampEndDb == m_rampAsked.rampEndDb
                           && c.rampToneHz  == m_rampAsked.rampToneHz  && c.rampSeconds == m_rampAsked.rampSeconds
                           && c.rampBack    == m_rampAsked.rampBack;
            if (same) return false;
            m_rampAsked = c;
            m_rampBack  = c.rampBack != 0;
            ++m_stimulusId;
            return true;
        }

        // The same for the Attack/Release step (the command's step fields), as
        // Pre will play them at `sr`, so settings that play the same (a NaN, or
        // two values past a limit) are no change.
        bool askStep (const PNS_CmdBlock& c, double sr)
        {
            const auto asked = StepShape::of (c.stepLevelDb, c.stepSeconds, c.stepToneHz, sr);
            const auto now   = StepShape::of (m_stepAsked.stepLevelDb, m_stepAsked.stepSeconds, m_stepAsked.stepToneHz, sr);
            if (asked == now) return false;
            m_stepAsked = c;
            m_stepToneHz = asked.toneHz;
            ++m_stimulusId;
            return true;
        }

        // Message thread.
        const PNS_CmdBlock& rampAsked() const { return m_rampAsked; }
        const PNS_CmdBlock& stepAsked() const { return m_stepAsked; }

        // Any thread.
        uint32_t stimulusId() const    { return m_stimulusId.load(); }
        double   stepToneHz() const    { return m_stepToneHz.load(); }
        bool     rampBack() const      { return m_rampBack.load(); }
        double   noiseLevelDb() const  { return m_noiseLevelDb.load(); }
        uint32_t noiseLevelGen() const { return m_noiseLevelGen.load(); }

    private:
        PNS_CmdBlock          m_rampAsked;   // message thread
        PNS_CmdBlock          m_stepAsked;   // message thread
        std::atomic<uint32_t> m_stimulusId { 0 };   // bumped on new ramp or step settings
        std::atomic<double>   m_stepToneHz { StepShape {}.toneHz };   // the step's tone, for the audio thread
        std::atomic<bool>     m_rampBack { false };   // the ramp comes back down (else it holds at the bottom)
        std::atomic<double>   m_noiseLevelDb { kNoiseLevelDefaultDb };   // asked for
        std::atomic<uint32_t> m_noiseLevelGen { 0 };   // bumped on a new level
    };
}
