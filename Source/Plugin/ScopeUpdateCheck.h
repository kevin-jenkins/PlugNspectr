/*
  ==============================================================================
    Biltroy Scope  -  ScopeUpdateCheck.h

    Is a newer Scope out?

    Scope reads https://download.biltroyaudio.com/scope/latest.json, the feed
    PlugNspectr's "Publish downloads" workflow writes for each release
    (packaging/scope_feed.py), and About offers "2.0.x available" with a link
    to the Scope page when it names a newer version than this build.

      - A plain GET of that one address: no ID, no version, no query. Scope adds
        nothing else. JUCE's platform layer sets the User-Agent: "juce" on
        Windows (WinINet); on macOS, NSURLSession's default, which names the
        host app and its version, CFNetwork and Darwin.
      - At most once a day for the whole machine: the time of the last check
        and the newest version seen are kept in the user's settings file
        (ScopeUserSettings.h), which every Scope shares. A window that opens
        inside the day reads them from there; only one, whichever claims the
        check first, asks the server.
      - The request runs off the audio and message threads: one background
        thread per process, while a Scope window is open. The settings file
        is only touched on the message thread (juce::InterProcessLock counts
        per process, not per thread, so it can't keep two threads apart). A request that fails, is slow (5 s) or
        answers with anything but a feed does nothing visible, and the next
        try is a day later.
      - About's "Check for updates" / "Don't check" turns it off for the
        machine (the settings file), not for one project.

    The link opens the Scope page (ScopeAbout::kScopePageUrl), never an
    address from the feed.
    The parsing and comparing are plain functions with tests
    (tools/tests/test_update_check.cpp); the network sits behind Fetch, which
    the tests replace, so they never go online.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "ScopeUserSettings.h"

#include <atomic>
#include <functional>
#include <limits>
#include <optional>

namespace scope::update
{
inline constexpr const char* kFeedUrl = "https://download.biltroyaudio.com/scope/latest.json";
inline constexpr juce::int64 kCheckEveryMs = 24 * 60 * 60 * 1000;   // once a day
inline constexpr int kTimeoutMs = 5000;
inline constexpr int kMaxFeedBytes = 64 * 1024;   // the site's Worker reads no bigger a feed either
inline constexpr int kMaxFeedDepth = 8;           // the feed nests 3 deep; JUCE's parser recurses without a limit

//==============================================================================
// A release version: three numbers, as the feed and the build write it.
struct Version
{
    int major = 0, minor = 0, patch = 0;

    // "2.0.1" and nothing else: three parts of at most four digits, no
    // leading zeros, no "v", no suffix (the site Worker's rule, so the
    // feed and Scope agree on what a version is).
    static std::optional<Version> parse (const juce::String& s)
    {
        const auto parts = juce::StringArray::fromTokens (s, ".", {});
        if (parts.size() != 3) return std::nullopt;
        int n[3] {};
        for (int i = 0; i < 3; ++i)
        {
            const auto& p = parts[i];
            if (p.isEmpty() || p.length() > 4) return std::nullopt;
            for (auto c : p)
                if (! juce::CharacterFunctions::isDigit (c)) return std::nullopt;
            if (p.length() > 1 && p[0] == '0') return std::nullopt;
            n[i] = p.getIntValue();
        }
        return Version { n[0], n[1], n[2] };
    }

    juce::String toString() const { return juce::String (major) + "." + juce::String (minor) + "." + juce::String (patch); }

    bool operator<  (const Version& o) const
    {
        if (major != o.major) return major < o.major;
        if (minor != o.minor) return minor < o.minor;
        return patch < o.patch;
    }
    bool operator== (const Version& o) const { return major == o.major && minor == o.minor && patch == o.patch; }
};

// The version latest.json names, or none for anything that isn't a feed:
// not JSON, not an object, no "version", or one that isn't three numbers.
inline std::optional<Version> parseFeed (const juce::String& text)
{
    if (text.isEmpty() || text.getNumBytesAsUTF8() > (size_t) kMaxFeedBytes) return std::nullopt;
    // Nested past any feed, it isn't one: refused before the parser's
    // recursion can run the thread out of stack. Strings are read as JUCE's
    // parser reads them (either quote, backslash escapes), and a close with
    // nothing open is refused, so no string can hide brackets from the count.
    int depth = 0;
    juce::juce_wchar quote = 0;
    bool escaped = false;
    for (const auto c : text)
    {
        if (quote != 0)
        {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == quote) quote = 0;
        }
        else if (c == '"' || c == '\'') quote = c;
        else if (c == '[' || c == '{') { if (++depth > kMaxFeedDepth) return std::nullopt; }
        else if (c == ']' || c == '}') { if (--depth < 0) return std::nullopt; }
    }
    juce::var feed;
    if (juce::JSON::parse (text, feed).failed() || ! feed.isObject()) return std::nullopt;
    const auto v = feed.getProperty ("version", {});
    if (! v.isString()) return std::nullopt;
    return Version::parse (v.toString());
}

// The newer version to offer, as text, or empty: only when both are
// versions and the latest is above this build (a dev build offers nothing).
inline juce::String newerThan (const juce::String& latest, const juce::String& running)
{
    const auto l = Version::parse (latest), r = Version::parse (running);
    return l && r && *r < *l ? l->toString() : juce::String();
}

//==============================================================================
// Gets the feed's text, or nothing. shouldStop says to give up now.
using Fetch = std::function<std::optional<juce::String> (const std::function<bool()>& shouldStop)>;

// The settings side of a check, message thread only. claimCheck: when the
// check is on and a day has passed since the last (any Scope's), claims it
// for the machine. keepAnswer: keeps what a good answer names (and nothing
// with the check turned off meanwhile), and returns the newest version
// known, fetched or kept, or empty with the check off. A failed fetch keeps
// the last version seen.
inline bool claimCheck (juce::int64 nowMs)
{
    return UserSettings::updateCheckOn() && UserSettings::claimUpdateCheck (nowMs, kCheckEveryMs);
}
inline juce::String keepAnswer (const std::optional<juce::String>& text)
{
    if (! UserSettings::updateCheckOn()) return {};
    if (text)
        if (const auto v = parseFeed (*text))
            UserSettings::setLatestVersion (v->toString());
    return UserSettings::latestVersion();
}

// One whole check on the calling thread (the tests' fake network).
inline juce::String checkOnce (const Fetch& fetch, juce::int64 nowMs, const std::function<bool()>& shouldStop = [] { return false; })
{
    std::optional<juce::String> text;
    if (claimCheck (nowMs) && fetch != nullptr) text = fetch (shouldStop);
    return keepAnswer (text);
}

// The real fetch: a plain GET of `url` (kFeedUrl), with nothing added to it.
// `track` is handed the request before it connects (then nullptr), so another
// thread can cancel it: a cancelled request won't connect, and one under way
// stops at once (WinINet closes its handles; macOS cancels the task).
inline std::optional<juce::String> fetchFeed (const juce::URL& url,
                                              std::function<void (juce::WebInputStream*)> track,
                                              const std::function<bool()>& shouldStop,
                                              int timeoutMs = kTimeoutMs)
{
    juce::WebInputStream in (url, false);
    in.withConnectionTimeout (timeoutMs).withNumRedirectsToFollow (0);
    track (&in);
    const bool ok = ! shouldStop() && in.connect (nullptr) && in.getStatusCode() == 200;
    std::optional<juce::String> text;
    if (ok)
    {
        juce::MemoryOutputStream out;
        char buf[4096];
        while (! in.isExhausted() && ! shouldStop() && (int) out.getDataSize() <= kMaxFeedBytes)
        {
            const int n = in.read (buf, (int) sizeof (buf));
            if (n <= 0) break;
            out.write (buf, (size_t) n);
        }
        if (! shouldStop() && in.isExhausted() && (int) out.getDataSize() <= kMaxFeedBytes)
            text = out.toUTF8();
    }
    track (nullptr);
    return text;
}

//==============================================================================
// The process's checker: one background check while any Scope window is
// open (a juce::SharedResourcePointer<Checker> in each), and the answer for
// every window. Message thread, apart from its own thread.
class Checker : private juce::Thread, private juce::AsyncUpdater
{
public:
    Checker() : juce::Thread ("Biltroy Scope update check") {}
    ~Checker() override
    {
        cancelPendingUpdate();
        signalThreadShouldExit();
        {
            const juce::ScopedLock sl (m_streamLock);
            if (m_stream != nullptr) m_stream->cancel();
        }
        // Untimed: the cancel above ends the request at once, and every
        // other wait is bounded by kTimeoutMs. A timed stopThread kills the
        // thread when it runs out (TerminateThread on Windows), and a thread
        // killed holding the loader lock freezes the host.
        stopThread (-1);
    }

    struct Listener
    {
        virtual ~Listener() = default;
        virtual void updateCheckFinished() = 0;   // newestVersion() may have changed
    };
    void addListener    (Listener* l) { m_listeners.add (l); }
    void removeListener (Listener* l) { m_listeners.remove (l); }

    // Starts the check once per process, the first time a window asks. The
    // claim and the answer are kept here, on the message thread; the thread
    // only asks the server.
    void start()
    {
        if (m_started.exchange (true)) return;
        const auto now = juce::Time::currentTimeMillis();
        if (fetchForTest() != nullptr) { finish (checkOnce (fetchForTest(), now)); return; }
        if (! claimCheck (now)) { finish (keepAnswer ({})); return; }
        // Normal priority, not low: closing the last window waits for this
        // thread (~Checker), and a low-priority thread on a busy machine can
        // go seconds without running, holding the window's close up that
        // long. It spends its time waiting on the network, not on the CPU.
        startThread (kThreadPriority);
    }
    // The check turned back on: check again (inside the day, the kept answer).
    void restart()
    {
        if (isThreadRunning()) return;
        m_started = false;
        start();
    }
    // The setting changed in one window: every window shows it now.
    void settingChanged()
    {
        { const juce::ScopedLock sl (m_resultLock); m_newest = keepAnswer ({}); }
        notify();
    }
    // The newest version known (empty until the check ends, or with it off).
    juce::String newestVersion() const { const juce::ScopedLock sl (m_resultLock); return m_newest; }

    // Tests: a fetch to use in place of the network, on the calling thread.
    // Set it before the first window opens (test_main_ui.cpp sets one that
    // never goes online).
    static Fetch& fetchForTest() { static Fetch f; return f; }
    // Tests: the address the background check asks, in place of kFeedUrl.
    static juce::String& feedUrlForTest() { static juce::String u; return u; }
    // Tests: the request's timeout, in place of kTimeoutMs (0: kTimeoutMs).
    static int& timeoutMsForTest() { static int ms = 0; return ms; }
    // Tests: the priority the check's thread ran at, as it read it itself
    // (JUCE reads the calling thread's on macOS), once it has started.
    std::optional<juce::Thread::Priority> ranAtForTest() const
    {
        const int p = m_ranAtForTest.load();
        if (p == kNotRun) return std::nullopt;
        return static_cast<juce::Thread::Priority> (p);
    }
    // Tests: forget that this process checked, so the next start() checks again.
    void resetForTest() { m_started = false; const juce::ScopedLock sl (m_resultLock); m_newest = {}; }

private:
    static constexpr auto kThreadPriority = juce::Thread::Priority::normal;   // see start()

    void run() override
    {
        m_ranAtForTest = static_cast<int> (getPriority());
        const auto& testUrl = feedUrlForTest();
        auto text = fetchFeed (juce::URL (testUrl.isNotEmpty() ? testUrl : juce::String (kFeedUrl)),
                               [this] (juce::WebInputStream* s) { const juce::ScopedLock sl (m_streamLock); m_stream = s; },
                               [this] { return threadShouldExit(); },
                               timeoutMsForTest() > 0 ? timeoutMsForTest() : kTimeoutMs);
        if (threadShouldExit()) return;
        { const juce::ScopedLock sl (m_resultLock); m_answer = std::move (text); m_answered = true; }
        triggerAsyncUpdate();
    }
    void finish (const juce::String& newest)
    {
        { const juce::ScopedLock sl (m_resultLock); m_newest = newest; }
        triggerAsyncUpdate();
    }
    void handleAsyncUpdate() override
    {
        std::optional<juce::String> answer;
        bool answered = false;
        {
            const juce::ScopedLock sl (m_resultLock);
            std::swap (answered, m_answered);
            answer = std::move (m_answer);
            m_answer.reset();
        }
        if (answered)
        {
            const auto newest = keepAnswer (answer);
            const juce::ScopedLock sl (m_resultLock);
            m_newest = newest;
        }
        notify();
    }
    void notify() { m_listeners.call ([] (Listener& l) { l.updateCheckFinished(); }); }

    std::atomic<bool> m_started { false };
    static constexpr int kNotRun = std::numeric_limits<int>::min();
    std::atomic<int> m_ranAtForTest { kNotRun };
    mutable juce::CriticalSection m_resultLock;
    juce::CriticalSection m_streamLock;
    juce::String m_newest;
    std::optional<juce::String> m_answer;   // the thread's fetch, for handleAsyncUpdate
    bool m_answered = false;
    juce::WebInputStream* m_stream = nullptr;
    juce::ListenerList<Listener> m_listeners;
};
} // namespace scope::update
