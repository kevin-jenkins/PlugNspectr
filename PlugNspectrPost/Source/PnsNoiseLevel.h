/*
  ==============================================================================
    PnsNoiseLevel.h
    Which blocks the EQ Curve may average while Pre plays its noise.

    The noise level is selectable (kevin-jenkins/biltroy-bench-backlog#56), and
    a dynamic or saturating EQ changes shape with level, so one curve must not
    mix two levels. After Post asks for a new level, Pre keeps playing the old
    one until it reads the command; the aligned Pre trails Pre by the
    alignment lag, and Post by whatever delay is left after it (up to a frame,
    which the EQ measures itself). So once Pre reports a level other than the
    one asked for, blocks are averaged again only after Pre reports the level
    asked for and `settle` more samples have passed at it. A new level asked
    for starts the wait too, in case Pre took it in time for the first block.
    The caller passes the alignment lag plus a frame as `settle`, and may
    change it from block to block.
    Blocks with no noise (the stimulus off, or another one playing) pass, as
    before, and do not restart the wait.

    Audio thread only. No allocation, no locks.
  ==============================================================================
*/

#pragma once
#include <cstdint>
#include <limits>

namespace pns
{

class NoiseLevelMatch
{
public:
    // One block of `n` samples. `noisePlaying` and `playingDb`: what Pre
    // reports it played; `wantedDb`: the level Post asked for. `changed`:
    // Post has asked for a new level since the last block, so the wait
    // starts even if Pre already plays it (the aligned Pre still holds the
    // old one).
    bool accept (bool noisePlaying, double playingDb, double wantedDb, int settle, int n, bool changed = false)
    {
        if (changed) m_heard = -1;
        if (! noisePlaying) return true;
        if (playingDb != wantedDb) { m_heard = -1; return false; }
        if (m_heard < 0) m_heard = 0;
        if (m_heard >= (int64_t) settle) return true;
        m_heard += n;
        return false;
    }

private:
    // Samples heard at the wanted level since another one (-1: at another
    // level now). Until a level differs, nothing waits.
    int64_t m_heard = std::numeric_limits<int64_t>::max() / 2;
};

} // namespace pns
