// Is a newer Scope out?: the feed's parse, the version compare, and the
// once-a-day check with its cache in the user's settings file. The network is a
// fake: nothing here goes online. The About side is in
// test_update_check_ui.cpp.

#include "doctest.h"
#include "helpers.h"
#include "real_update_check.h"
#include "Plugin/ScopeUpdateCheck.h"

using scope::UserSettings;
namespace update = scope::update;
using update::Version;

namespace
{
// latest.json as "Publish downloads" wrote it for 2.0.0
// (download.biltroyaudio.com/scope/latest.json, packaging/scope_feed.py).
const char* const kRealFeed = R"({
  "version": "2.0.0",
  "notes": "https://github.com/kevin-jenkins/biltroy-scope/releases/tag/v2.0.0",
  "page": "https://biltroyaudio.com/scope",
  "files": [
    {
      "platform": "macos",
      "name": "BiltroyScope-2.0.0-macOS.pkg",
      "url": "https://download.biltroyaudio.com/scope/2.0.0/BiltroyScope-2.0.0-macOS.pkg",
      "sha256": "e623d513238d917412879f6679fd0e70bc2ad186ceee7dcfc5beb4c9b1c8e5db",
      "size": 29205311
    },
    {
      "platform": "macos-zip",
      "name": "BiltroyScope-2.0.0-macOS.zip",
      "url": "https://download.biltroyaudio.com/scope/2.0.0/BiltroyScope-2.0.0-macOS.zip",
      "sha256": "66ee5fcc195755102cd30c6355b79e032bf3f937670537ada12eaf56a8a7547d",
      "size": 29193752
    },
    {
      "platform": "windows-x64",
      "name": "BiltroyScope-2.0.0-Windows-x64.zip",
      "url": "https://download.biltroyaudio.com/scope/2.0.0/BiltroyScope-2.0.0-Windows-x64.zip",
      "sha256": "7b3b2676fe053b6d3ca54a61f7486c72db5030deb9c8c1b6ae5656698f662534",
      "size": 8520659
    }
  ]
}
)";

juce::String feedFor (const juce::String& v)
{
    return juce::String (kRealFeed).replace ("2.0.0", v);
}

// Each test on a settings file of its own, gone after.
struct OwnFile
{
    juce::File before = UserSettings::file();
    juce::TemporaryFile temp { "settings" };
    OwnFile()  { UserSettings::setFileForTest (temp.getFile()); }
    ~OwnFile() { UserSettings::setFileForTest (before); }
};

// A fake network: counts the requests, answers with `answer`.
struct FakeNet
{
    int calls = 0;
    std::optional<juce::String> answer;
    update::Fetch fetch()
    {
        return [this] (const std::function<bool()>&) { ++calls; return answer; };
    }
};

constexpr juce::int64 kDay = update::kCheckEveryMs;
constexpr juce::int64 kT0  = 1766000000000;   // a December 2025 time, in ms
} // namespace

TEST_CASE ("Update check: a version is three plain numbers, as the feed writes them")
{
    for (const char* ok : { "2.0.0", "2.0.1", "10.20.30", "0.0.0", "9999.0.1" })
    {
        CAPTURE (ok);
        CHECK (Version::parse (ok).has_value());
    }
    for (const char* bad : { "", "2", "2.0", "2.0.0.1", "v2.0.0", "02.0.0", "2.00.0", "2.0.0-beta",
                             "2.0.0 ", " 2.0.0", "2..0", "2.0.", "10000.0.0", "-1.0.0", "2.0.x", "dev" })
    {
        CAPTURE (bad);
        CHECK_FALSE (Version::parse (bad).has_value());
    }
    CHECK (Version::parse ("2.10.3")->toString() == "2.10.3");
}

TEST_CASE ("Update check: versions compare by number, not by text")
{
    auto v = [] (const char* s) { return *Version::parse (s); };
    CHECK (v ("2.0.0") < v ("2.0.1"));
    CHECK (v ("2.0.9") < v ("2.0.10"));
    CHECK (v ("2.9.9") < v ("2.10.0"));
    CHECK (v ("9.9.9") < v ("10.0.0"));
    CHECK (v ("1.99.99") < v ("2.0.0"));
    CHECK_FALSE (v ("2.0.1") < v ("2.0.0"));
    CHECK_FALSE (v ("2.0.0") < v ("2.0.0"));
    CHECK (v ("2.0.0") == v ("2.0.0"));
}

TEST_CASE ("Update check: the real latest.json gives its version")
{
    const auto v = update::parseFeed (kRealFeed);
    REQUIRE (v.has_value());
    CHECK (v->toString() == "2.0.0");
    CHECK (update::parseFeed (feedFor ("2.0.1"))->toString() == "2.0.1");
    // The smallest feed: a version alone.
    CHECK (update::parseFeed (R"({"version":"3.1.4"})")->toString() == "3.1.4");
}

TEST_CASE ("Update check: anything that isn't a feed gives nothing")
{
    for (const char* bad : { "", "not json", "<html><body>502 Bad Gateway</body></html>", "[]", "\"2.0.1\"", "2.0.1",
                             "{}", R"({"version":2})", R"({"version":null})", R"({"version":"v2.0.1"})",
                             R"({"version":"2.0.1-rc1"})", R"({"Version":"2.0.1"})", R"({"version":"2.0.1")" })
    {
        CAPTURE (bad);
        CHECK_FALSE (update::parseFeed (bad).has_value());
    }
    // Bigger than any feed: not read at all.
    CHECK_FALSE (update::parseFeed (feedFor ("2.0.1") + juce::String::repeatedString (" ", update::kMaxFeedBytes)).has_value());

    // Nested past any feed: refused before JUCE's parser recurses into it
    // (65,536 brackets would run the check's thread out of stack).
    CHECK_FALSE (update::parseFeed (juce::String::repeatedString ("[", update::kMaxFeedBytes)).has_value());
    CHECK_FALSE (update::parseFeed (R"({"version":"2.0.1","x":)" + juce::String::repeatedString ("[", update::kMaxFeedDepth)
                                    + juce::String::repeatedString ("]", update::kMaxFeedDepth) + "}").has_value());
    // JUCE's parser also takes single-quoted strings: no quote hides
    // brackets from the count, and a close with nothing open is refused.
    const auto deep = juce::String::repeatedString ("[", 60000);
    CHECK_FALSE (update::parseFeed ("['\"'," + deep).has_value());
    CHECK_FALSE (update::parseFeed ("[\"'\"," + deep).has_value());
    CHECK_FALSE (update::parseFeed ("['" + juce::String::repeatedString ("]", 100) + "',"
                                    + juce::String::repeatedString ("[", 107)).has_value());
    CHECK_FALSE (update::parseFeed (R"({"version":"2.0.1"}]]]]][[[[[)").has_value());
    CHECK (update::parseFeed (R"({"notes":'[[[[[[[[[[ \' ]]]]',"version":'2.0.1'})") == Version { 2, 0, 1 });
    // Brackets inside text are text.
    CHECK (update::parseFeed (R"({"notes":"[[[[[[[[[[{{{{{{{{{{ \"[[[[[[[[[[","version":"2.0.1"})") == Version { 2, 0, 1 });
}

TEST_CASE ("Update check: only a newer release is offered")
{
    CHECK (update::newerThan ("2.0.1", "2.0.0") == "2.0.1");
    CHECK (update::newerThan ("2.1.0", "2.0.9") == "2.1.0");
    CHECK (update::newerThan ("2.0.0", "2.0.0").isEmpty());   // this one
    CHECK (update::newerThan ("2.0.0", "2.0.1").isEmpty());   // older than this build
    CHECK (update::newerThan ("", "2.0.0").isEmpty());        // no answer yet
    CHECK (update::newerThan ("2.0.1", "dev").isEmpty());     // a test or dev build
    CHECK (update::newerThan ("junk", "2.0.0").isEmpty());
}

TEST_CASE ("Update check: on by default, and the setting is the machine's file")
{
    OwnFile own;
    CHECK (UserSettings::updateCheckOn());
    REQUIRE (UserSettings::setUpdateCheckOn (false));
    CHECK_FALSE (UserSettings::updateCheckOn());
    // Another process reads it from the same file.
    juce::PropertiesFile::Options o;
    juce::PropertiesFile f (UserSettings::file(), o);
    CHECK_FALSE (f.getBoolValue (UserSettings::kUpdateCheckKey, true));
    REQUIRE (UserSettings::setUpdateCheckOn (true));
    CHECK (UserSettings::updateCheckOn());
}

TEST_CASE ("Update check: one request a day for the machine, the answer kept for every window")
{
    OwnFile own;
    FakeNet net;
    net.answer = feedFor ("2.0.1");
    CHECK (update::checkOnce (net.fetch(), kT0) == "2.0.1");
    CHECK (net.calls == 1);
    CHECK (UserSettings::latestVersion() == "2.0.1");

    // More windows (or processes) inside the day: the kept answer, no request.
    net.answer = feedFor ("2.0.2");
    CHECK (update::checkOnce (net.fetch(), kT0 + 1) == "2.0.1");
    CHECK (update::checkOnce (net.fetch(), kT0 + kDay - 1) == "2.0.1");
    CHECK (net.calls == 1);

    // A day on: asked again.
    CHECK (update::checkOnce (net.fetch(), kT0 + kDay) == "2.0.2");
    CHECK (net.calls == 2);
}

TEST_CASE ("Update check: a failed or bad answer changes nothing, and waits a day")
{
    OwnFile own;
    FakeNet net;
    net.answer = feedFor ("2.0.1");
    REQUIRE (update::checkOnce (net.fetch(), kT0) == "2.0.1");

    net.answer.reset();   // offline, timed out, an error status
    CHECK (update::checkOnce (net.fetch(), kT0 + kDay) == "2.0.1");
    CHECK (net.calls == 2);
    CHECK (update::checkOnce (net.fetch(), kT0 + kDay + 60 * 1000) == "2.0.1");
    CHECK (net.calls == 2);   // no retry storm: the next try is a day later

    net.answer = juce::String ("<html>captive portal</html>");
    CHECK (update::checkOnce (net.fetch(), kT0 + 2 * kDay) == "2.0.1");
    CHECK (net.calls == 3);
    CHECK (UserSettings::latestVersion() == "2.0.1");
}

TEST_CASE ("Update check: with the check off, no request and nothing offered")
{
    OwnFile own;
    FakeNet net;
    net.answer = feedFor ("2.0.1");
    REQUIRE (update::checkOnce (net.fetch(), kT0) == "2.0.1");
    REQUIRE (UserSettings::setUpdateCheckOn (false));
    CHECK (update::checkOnce (net.fetch(), kT0 + 5 * kDay).isEmpty());
    CHECK (net.calls == 1);
    CHECK_FALSE (UserSettings::claimUpdateCheck (kT0 + 5 * kDay, kDay));
}

TEST_CASE ("Update check: a clock set back doesn't stop the checks for good")
{
    OwnFile own;
    FakeNet net;
    net.answer = feedFor ("2.0.1");
    REQUIRE (update::checkOnce (net.fetch(), kT0) == "2.0.1");
    // The last check is "in the future" now: checked again, and dated now.
    CHECK (update::checkOnce (net.fetch(), kT0 - 3 * kDay) == "2.0.1");
    CHECK (net.calls == 2);
    CHECK (update::checkOnce (net.fetch(), kT0 - 3 * kDay + 1) == "2.0.1");
    CHECK (net.calls == 2);
}

TEST_CASE ("Update check: only one of two Scopes opening together claims the check")
{
    OwnFile own;
    CHECK (UserSettings::claimUpdateCheck (kT0, kDay));
    CHECK_FALSE (UserSettings::claimUpdateCheck (kT0, kDay));
    CHECK_FALSE (UserSettings::claimUpdateCheck (kT0 + 10, kDay));
}

TEST_CASE ("Update check: the feed address is the one the release writes, with nothing added")
{
    const juce::URL u (update::kFeedUrl);
    CHECK (u.getScheme() == "https");
    CHECK (u.getDomain() == "download.biltroyaudio.com");
    CHECK (u.getSubPath() == "scope/latest.json");
    CHECK (u.getParameterNames().isEmpty());
    CHECK_FALSE (juce::String (update::kFeedUrl).containsAnyOf ("?#"));
}

TEST_CASE ("Update check: closing the last Scope window mid-request cancels it at once")
{
    // The real request, to a local server that takes the connection, reads
    // the GET and never answers. Closing must end it at once, well inside the
    // 5 s timeout, and wait for the thread rather than kill it (a killed
    // thread can freeze the host). On a busy machine the request can be slow
    // to start: the test waits for the connection and the request themselves,
    // as long as any test waits for a worker, not for a guess at how soon they
    // come. The request's own timeout is longer than any of those waits, so
    // only the cancel can end it, and the close itself must still be quick.
    OwnFile own;
    juce::StreamingSocket server;
    REQUIRE (server.createListener (0, "127.0.0.1"));
    const scopetest::RealUpdateCheck real (server.getBoundPort());

    auto checker = std::make_unique<update::Checker>();
    checker->start();
    REQUIRE (server.waitUntilReady (true, scopetest::kWorkerWaitMs) == 1);
    std::unique_ptr<juce::StreamingSocket> client (server.waitForNextConnection());
    REQUIRE (client != nullptr);
    // The request line, however it arrives: a busy sender can split it.
    juce::String request;
    while (! request.contains ("\r\n") && client->waitUntilReady (true, scopetest::kWorkerWaitMs) == 1)
    {
        char part[512] = {};
        const int got = client->read (part, (int) sizeof (part) - 1, false);
        if (got <= 0) break;
        request += juce::String (part, (size_t) got);
    }
    CHECK (request.startsWith ("GET /scope/latest.json "));
    // Not low: the close waits for this thread, which a busy machine can
    // leave seconds without running at low priority. (It ran: it connected.)
    CHECK (checker->ranAtForTest() == juce::Thread::Priority::normal);

    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    checker.reset();   // as the last window closes
    const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
    CAPTURE (ms);
    CHECK (ms < 2000.0);
}
