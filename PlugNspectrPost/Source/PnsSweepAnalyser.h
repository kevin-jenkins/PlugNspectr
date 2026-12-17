/*
  ==============================================================================
    PnsSweepAnalyser.h - analyses each new sweep capture off the message
    thread and keeps the latest distortion result for a reader
    (kevin-jenkins/biltroy-bench-backlog#61).

    An analysis is a few large FFTs (about a second and 50 MB for the 4 s
    sweep at 192 kHz), too slow for a host's message thread. With start(),
    a worker thread looks for a new capture every kPollMs (one atomic load)
    and runs analysePending(); a reader copies what it published when
    generation() moves. Without it (tests), analysePending() runs where it
    is called. A capture that gives nothing (Pre or Post silent) moves the
    generation but leaves the last good result published, so a reader that
    comes later (an editor reopened) still finds it.

    Threads: start(), stop(), read() and analysePending() from any thread but
    the audio thread. The engine's own lock guards the capture; ours guards
    the published result only, so a reader never waits on an FFT.
  ==============================================================================
*/
#pragma once

#include <JuceHeader.h>
#include "PnsSweep.h"
#include "PnsSweepDistortion.h"
#include "PnsDriveFamily.h"

#include <atomic>
#include <memory>

namespace pns
{
class SweepAnalyser
{
public:
    explicit SweepAnalyser (SweepEngine& engine) : m_engine (engine) {}
    ~SweepAnalyser() { stop(); }

    void start()
    {
        const juce::ScopedLock sl (m_workerLock);
        if (m_worker != nullptr) return;
        m_worker = std::make_unique<Worker> (*this);
        m_worker->startThread (juce::Thread::Priority::normal);   // low can starve on a busy host, and stop() waits for it
    }
    void stop()
    {
        const juce::ScopedLock sl (m_workerLock);
        if (m_worker == nullptr) return;
        m_worker->stopThread (-1);   // let the analysis in hand finish: killing it could leave the heap locked
        m_worker.reset();
    }
    bool running() const
    {
        const juce::ScopedLock sl (m_workerLock);
        return m_worker != nullptr;
    }

    // Analyses the engine's latest capture if it is new and publishes it
    // (an unreadable one moves the generation only). True if it published.
    bool analysePending()
    {
        const juce::ScopedLock busy (m_analyseLock);   // one analysis at a time
        const uint32_t latest = m_engine.captures();
        if (latest == m_analysed) return false;
        SweepResult r;
        const bool ok = m_engine.analyse (r);
        // The capture analysed, which a newer one may have replaced since
        // `latest` was read; none at all (forgotten by prepare): `latest`.
        m_analysed = r.capture != 0 ? r.capture : latest;
        auto d = distortionFrom (r);
        if (! ok) d.status = SweepStatus::PreSilent;
        const juce::ScopedLock sl (m_resultLock);
        if (m_familyOn)
        {
            // The sweep is stepping through the drive levels: the THD result
            // and its status stay what the user's own level gave. A cycle
            // begun before the family started over is not filed.
            if (ok && r.epoch >= m_familyEpoch && m_family.add (r, d.status == SweepStatus::Read))
                m_familyGen.fetch_add (1);
        }
        else if (r.epoch >= m_thdEpoch)   // not a cycle begun at a family level
        {
            m_status.store ((int) d.status);
            if (d.valid) m_result = std::move (d);
        }
        m_gen.fetch_add (1);
        return true;
    }

    // Moves whenever a capture is analysed.
    uint32_t generation() const { return m_gen.load(); }
    // What the last capture analysed gave (a reading, or why none); None
    // again after clearStatus() (a new measurement, a new rate).
    SweepStatus status() const { return (SweepStatus) m_status.load(); }
    void clearStatus() { m_status.store ((int) SweepStatus::None); }
    void read (SweepDistortion& out) const
    {
        const juce::ScopedLock sl (m_resultLock);
        out = m_result;
    }

    // The response at several drive levels (backlog #62). While on, every
    // capture is filed under the level Pre played it at (PnsDriveFamily.h)
    // and the THD result is left alone. Turning it on, clearing it or a new
    // set of levels starts the curves over, and a cycle begun before that
    // (still recording, recorded, or being analysed) isn't filed. Turned
    // off, a cycle begun while it was on isn't published as THD either.
    void setDriveFamilyOn (bool on)
    {
        const juce::ScopedLock sl (m_resultLock);
        if (on == m_familyOn) return;
        m_familyOn = on;
        if (on) startFamilyOver();
        else    m_thdEpoch = m_engine.newEpoch();
    }
    bool driveFamilyOn() const
    {
        const juce::ScopedLock sl (m_resultLock);
        return m_familyOn;
    }
    // False, nothing changed, for a set DriveFamily refuses.
    bool setDriveLevels (const std::vector<float>& levels)
    {
        const juce::ScopedLock sl (m_resultLock);
        if (! m_family.setLevels (levels)) return false;
        startFamilyOver();
        return true;
    }
    std::vector<float> driveLevels() const
    {
        const juce::ScopedLock sl (m_resultLock);
        return m_family.levels();
    }
    float nextDriveLevelDb() const
    {
        const juce::ScopedLock sl (m_resultLock);
        return m_family.nextLevelDb();
    }
    void clearDriveFamily()
    {
        const juce::ScopedLock sl (m_resultLock);
        startFamilyOver();
    }
    // Moves whenever a curve is filed or the curves are forgotten.
    uint32_t driveGeneration() const { return m_familyGen.load(); }
    void readDriveFamily (DriveFamilyResult& out) const
    {
        const juce::ScopedLock sl (m_resultLock);
        out = m_family.result();
    }

private:
    void startFamilyOver()   // m_resultLock
    {
        m_family.clear();
        if (m_familyOn) m_familyEpoch = m_engine.newEpoch();   // off, nothing is filed; on again starts over
        m_familyGen.fetch_add (1);
    }

    class Worker : public juce::Thread
    {
    public:
        explicit Worker (SweepAnalyser& a) : juce::Thread ("PnsSweep"), m_analyser (a) {}
        void run() override
        {
            while (! threadShouldExit())
            {
                m_analyser.analysePending();
                wait (kPollMs);
            }
        }
    private:
        static constexpr int kPollMs = 100;
        SweepAnalyser& m_analyser;
    };

    SweepEngine&                  m_engine;
    juce::CriticalSection         m_analyseLock;
    uint32_t                      m_analysed = 0;    // m_analyseLock: the capture last analysed
    mutable juce::CriticalSection m_resultLock;
    SweepDistortion               m_result;          // m_resultLock
    DriveFamily                   m_family;          // m_resultLock
    bool                          m_familyOn = false;   // m_resultLock
    uint32_t                      m_familyEpoch = 0; // m_resultLock: cycles begun before it are not filed
    uint32_t                      m_thdEpoch = 0;    // m_resultLock: nor published as THD (begun with the family on)
    std::atomic<uint32_t>         m_familyGen { 0 };
    std::atomic<uint32_t>         m_gen { 0 };
    std::atomic<int>              m_status { (int) SweepStatus::None };
    std::unique_ptr<Worker>       m_worker;
    mutable juce::CriticalSection m_workerLock;
};
} // namespace pns
