/*
  ==============================================================================
    PnsNoiseLevel.h
    Which blocks the EQ Curve may average while Pre plays its noise.

    The noise level is selectable (kevin-jenkins/biltroy-bench-backlog#56), and
    a dynamic or saturating EQ changes shape with level, so one curve must not
    mix two levels. After Post asks for a new level, Pre keeps playing the old
    one until it reads the command, and the aligned Pre trails Pre by the
    alignment lag. So a block is averaged only once Pre reports the level
    Post asked for, and then only after that much more audio has passed.
    Blocks with no noise (the stimulus is off or another one plays) pass, as
    before.

    Audio thread only. No allocation, no locks.
  ==============================================================================
*/

#pragma once
#include <algorithm>

namespace pns
{

class NoiseLevelMatch
{
public:
    // One block of `n` samples. `noisePlaying` and `playingDb`: what Pre
    // reports it played; `wantedDb`: the level Post asked for; `alignLag`:
    // how many samples the aligned Pre trails Pre by.
    bool accept (bool noisePlaying, double playingDb, double wantedDb, int alignLag, int n)
    {
        if (! noisePlaying || playingDb != wantedDb)
        {
            m_settle = -1;             // count again from the next block at the level asked for
            return ! noisePlaying;
        }
        if (m_settle < 0) m_settle = std::max (0, alignLag);
        if (m_settle == 0) return true;
        m_settle = std::max (0, m_settle - n);
        return false;
    }

private:
    int m_settle = -1;   // samples still to pass at the wanted level; -1: not counting
};

} // namespace pns
