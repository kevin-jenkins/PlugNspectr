/*
  ==============================================================================
    PnsLevelRamp.h
    Pre's level ramp for the Compression tab: a sine whose level ramps from a
    start level up to an end level (peak dBFS) and repeats, either jumping
    back to the start or coming back down at the same speed. Slow enough for
    a compressor to settle, so Post can plot the static transfer curve
    (output level against input level), and with the way back down, the two
    thresholds of a gate or expander with hysteresis.

    After jumping back, the ramp holds at the start level for kSettleSeconds
    before it rises again: a compressor is still releasing from the top
    then, and on the rise that reads as expansion at the low end (#168).
    Post leaves the hold out. Such a ramp also starts in its hold, whenever
    it starts again (armed, or new settings): the compressor may come to it
    from anything loud. Coming back down needs no hold: the level falls as
    slowly as it rose.

    The default: 1 kHz, -60 -> 0 dBFS over 6 s, jumping back.

    Audio thread: no allocation, no locks.
  ==============================================================================
*/

#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pns
{

class LevelRamp
{
public:
    struct Settings
    {
        double startDb = -60.0;    // peak dBFS
        double endDb   =   0.0;    // peak dBFS, above startDb
        double toneHz  = 1000.0;
        double seconds = 6.0;      // from start to end (and as long back)
        bool   back    = false;    // come back down rather than jump back

        bool operator== (const Settings& o) const
        {
            return startDb == o.startDb && endDb == o.endDb && toneHz == o.toneHz
                && seconds == o.seconds && back == o.back;
        }
        bool operator!= (const Settings& o) const { return ! (*this == o); }
    };

    static constexpr double kMinDb      = -100.0, kMaxDb = 0.0;
    static constexpr double kMinSpanDb  = 1.0;
    static constexpr double kMinToneHz  = 100.0, kMaxToneHz = 10000.0;
    static constexpr double kMinSeconds = 1.0,   kMaxSeconds = 60.0;
    // The hold at the start level after the jump back: time for a
    // compressor to release from the top before the next rise. Two seconds
    // lets a release time constant of up to about half a second recover
    // from 30 dB of gain reduction.
    static constexpr double kSettleSeconds = 2.0;

    // `asked` kept to what Pre can play at `sampleRate`: levels to
    // -100..0 dBFS (a range under 1 dB, upside down or not a number plays
    // the default range), the tone to 100 Hz..10 kHz and below Nyquist, the
    // length to 1..60 s. Anything not a number takes its default.
    static Settings sanitize (Settings asked, double sampleRate)
    {
        const Settings d;
        Settings s = asked;
        auto ok = [] (double x) { return std::isfinite (x); };
        if (ok (s.startDb) && ok (s.endDb))
        {
            s.startDb = std::clamp (s.startDb, kMinDb, kMaxDb);
            s.endDb   = std::clamp (s.endDb,   kMinDb, kMaxDb);
        }
        if (! ok (s.startDb) || ! ok (s.endDb) || s.endDb - s.startDb < kMinSpanDb)
        {
            s.startDb = d.startDb;
            s.endDb   = d.endDb;
        }
        const double maxTone = std::min (kMaxToneHz, 0.45 * sampleRate);
        s.toneHz  = ok (s.toneHz)  ? std::clamp (s.toneHz, std::min (kMinToneHz, maxTone), maxTone) : d.toneHz;
        s.seconds = ok (s.seconds) ? std::clamp (s.seconds, kMinSeconds, kMaxSeconds) : d.seconds;
        return s;
    }

    // Back to the start of the ramp, so a new run begins there (in the hold,
    // for a ramp that jumps back).
    void park() { m_restart = true; }

    // For the block last rendered: where it started in the cycle, the
    // cycle's length and the rising part's (samples). Pre publishes them, so
    // Post knows which way the level went in each of its windows. After the
    // rise comes the way down, or for a ramp that jumps back, the hold.
    uint32_t blockStart()  const { return m_blockStart; }
    uint32_t cycleLength() const { return m_cycleLength; }
    uint32_t riseLength()  const { return m_riseLength; }

    // `n` samples at `sampleRate` into `out`, with the `asked` settings
    // (sanitized here). New settings start the ramp again from its start.
    // `tonePhase` is the sine's running phase, shared with the other tone
    // stimuli.
    void render (float* out, int n, double sampleRate, double& tonePhase, const Settings& asked)
    {
        const Settings s = sanitize (asked, sampleRate);
        constexpr double kTwoPi   = 6.283185307179586476925286766559;
        const double     phaseInc = (kTwoPi * s.toneHz) / sampleRate;
        const double     rampLen  = s.seconds * sampleRate;           // samples one way
        const double     cycle    = s.back ? 2.0 * rampLen : rampLen + kSettleSeconds * sampleRate;
        // New settings, or a cycle shorter than where it was (a lower sample
        // rate), start the ramp again: from the bottom, or for a ramp that
        // jumps back, from the hold, its first whole sample past the rise.
        if (s != m_playing || m_pos >= cycle || m_restart)
        {
            m_playing = s;
            m_pos     = s.back ? 0.0 : std::ceil (rampLen);
            m_restart = false;
        }
        // m_pos counts whole samples, so a part ends at the first whole
        // sample at or past its (fractional) end.
        m_blockStart  = (uint32_t) m_pos;
        m_cycleLength = (uint32_t) std::ceil (cycle);
        m_riseLength  = (uint32_t) std::ceil (rampLen);

        for (int i = 0; i < n; ++i)
        {
            tonePhase += phaseInc;
            if (tonePhase > kTwoPi) tonePhase -= kTwoPi;

            const double tt      = m_pos < rampLen ? m_pos / rampLen               // 0..1 up
                                 : s.back          ? 2.0 - m_pos / rampLen         // 1..0 down
                                                   : 0.0;                          // the hold
            const double levelDb = s.startDb + (s.endDb - s.startDb) * tt;
            const double amp     = std::pow (10.0, levelDb / 20.0);
            out[i] = (float) (amp * std::sin (tonePhase));

            m_pos += 1.0;
            if (m_pos >= cycle) m_pos = 0.0;
        }
    }

private:
    double   m_pos = 0.0;   // samples into the cycle
    bool     m_restart = true;   // park()ed: start again on the next render
    uint32_t m_blockStart = 0, m_cycleLength = 0, m_riseLength = 0;
    Settings m_playing;
};

} // namespace pns
