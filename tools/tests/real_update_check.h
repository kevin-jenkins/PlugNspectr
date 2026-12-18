// The update check's real request, to a local server in a test: points the
// Checker at the server, with a timeout longer than any wait in the suites,
// and puts every seam back however the test ends.
#pragma once
#include "Plugin/ScopeUpdateCheck.h"
#include "helpers.h"

namespace scopetest
{
struct RealUpdateCheck
{
    scope::update::Fetch beforeFetch = scope::update::Checker::fetchForTest();

    explicit RealUpdateCheck (int port)
    {
        using scope::update::Checker;
        Checker::fetchForTest() = nullptr;   // the real fetch, on its thread
        Checker::feedUrlForTest() = "http://127.0.0.1:" + juce::String (port) + "/scope/latest.json";
        Checker::timeoutMsForTest() = 4 * kWorkerWaitMs;   // only a cancel ends it inside the test's waits
    }
    ~RealUpdateCheck()
    {
        using scope::update::Checker;
        Checker::timeoutMsForTest() = 0;
        Checker::feedUrlForTest() = {};
        Checker::fetchForTest() = beforeFetch;
    }
    RealUpdateCheck (const RealUpdateCheck&) = delete;
    RealUpdateCheck& operator= (const RealUpdateCheck&) = delete;
};
} // namespace scopetest
