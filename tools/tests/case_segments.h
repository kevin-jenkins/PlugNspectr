// Each test case opens its own IPC segments (kevin-jenkins/biltroy-bench-backlog#150):
// a doctest listener moves the segment names on at every case's start, so no
// case meets the commands, heartbeats or audio another left behind, and on
// POSIX it unlinks the names earlier cases created.
#pragma once

#include "doctest.h"
#include "SharedMemoryBlock.h"

namespace pnst
{
struct CaseSegments : doctest::IReporter
{
    explicit CaseSegments (const doctest::ContextOptions&) {}
    void report_query (const doctest::QueryData&) override {}
    void test_run_start() override {}
    void test_run_end (const doctest::TestRunStats&) override {}
    void test_case_start (const doctest::TestCaseData&) override
    {
        nextCase();
    }
    // A subcase runs its case again from the top: new segments for it too.
    void test_case_reenter (const doctest::TestCaseData&) override
    {
        nextCase();
    }
    // Unlinks the names earlier cases created (POSIX), then moves on.
    static void nextCase()
    {
        pns::SharedRegion::unlinkEarlierCases();
        pns::SharedRegion::testCase().fetch_add (1, std::memory_order_relaxed);
    }

    void test_case_exception (const doctest::TestCaseException&) override {}
    void test_case_end (const doctest::CurrentTestCaseStats&) override {}
    void subcase_start (const doctest::SubcaseSignature&) override {}
    void subcase_end() override {}
    void log_assert (const doctest::AssertData&) override {}
    void log_message (const doctest::MessageData&) override {}
    void test_case_skipped (const doctest::TestCaseData&) override {}
};
} // namespace pnst
