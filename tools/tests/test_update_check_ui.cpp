// Is a newer Scope out?, in About: "2.0.x available" beside the version,
// opening the Scope page, a dot on the About button, and the setting that turns
// the check off for the machine. The network is a fake (test_main_ui.cpp keeps
// every window offline); the parse, compare and once-a-day cache are in
// test_update_check.cpp.

#include "doctest.h"
#include "helpers.h"
#include "post_ui.h"
#include "Plugin/ScopeUserSettings.h"
#include "Plugin/ScopeUpdateCheck.h"
#include "Frame/ScopeAbout.h"

#include <thread>
#include "waits.h"
#include "real_update_check.h"

using scope::ScopeAbout;
using scope::UserSettings;
namespace update = scope::update;

namespace
{
// A settings file of the test's own (no check yet, the check on), and a fake
// server answering with `version`'s feed, put back after.
struct Server
{
    juce::File before = UserSettings::file();
    juce::TemporaryFile temp { "settings" };
    update::Fetch beforeFetch = update::Checker::fetchForTest();
    int calls = 0;
    std::optional<juce::String> answer;

    explicit Server (std::optional<juce::String> version)
    {
        UserSettings::setFileForTest (temp.getFile());
        if (version) answer = juce::String (R"({"version":")") + *version + R"(","page":"https://biltroyaudio.com/scope","files":[]})";
        update::Checker::fetchForTest() = [this] (const std::function<bool()>&) { ++calls; return answer; };
    }
    ~Server()
    {
        update::Checker::fetchForTest() = beforeFetch;
        UserSettings::setFileForTest (before);
    }
};

struct Window
{
    std::unique_ptr<PostProcessor> p = std::make_unique<PostProcessor>();
    std::unique_ptr<PostUi> ui;
    juce::StringArray opened;
    // A window that says it is `version` (a test build says "dev").
    explicit Window (const juce::String& version = "2.0.0")
    {
        p->prepareToPlay (scopetest::kSR, 512);
        ui = openPostUi (*p);
        ui->setSize (1100, 720);
        auto info = about().info();
        info.version = version;
        about().setInfo (info);
        about().launch = [this] (const juce::URL& u) { opened.add (u.toString (true)); return true; };
        ui->refreshUpdateForTest();
    }
    ScopeAbout& about() { return ui->aboutForTest(); }
    scope::AboutButton& button() { return ui->aboutButtonForTest(); }
    juce::Button& notice() { return about().newVersionButtonForTest(); }
};
} // namespace

TEST_CASE ("Update check: a newer release shows \"2.0.1 available\" in About, and a dot on its button")
{
    Server server ("2.0.1");
    Window w;
    CHECK (server.calls == 1);
    CHECK (w.about().newVersion() == "2.0.1");
    CHECK (w.button().hasDot());
    CHECK (w.button().getTooltip().contains ("newer version"));

    w.ui->aboutButtonForTest().onClick();
    REQUIRE (w.about().isVisible());
    auto& n = w.notice();
    CHECK (n.isVisible());
    CHECK (n.getButtonText() == "2.0.1 available");
    // In the card, on the Version row, right of the version, clear of the links.
    const auto card = w.about().cardBounds();
    CHECK (card.contains (n.getBounds()));
    CHECK (n.getY() == card.getY() + ScopeAbout::versionRowTop());
    CHECK (n.getX() > card.getCentreX());
    CHECK (n.getBottom() < w.about().paletteButton (0).getY());
    // A screen reader hears it with the rest of About.
    const auto h = w.about().createAccessibilityHandler();
    REQUIRE (h != nullptr);
    CHECK (h->getDescription().contains ("2.0.1 is available"));

    // It opens the Scope page: the site's, never an address from the feed.
    n.triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    REQUIRE (w.opened.size() == 1);
    CHECK (w.opened[0] == ScopeAbout::kScopePageUrl);
}

TEST_CASE ("Update check: the same or an older release, or no answer, shows nothing")
{
    for (const auto& [served, running] : { std::pair<const char*, const char*> { "2.0.0", "2.0.0" },
                                           { "1.9.9", "2.0.0" },
                                           { "2.0.1", "dev" } })
    {
        CAPTURE (served);
        CAPTURE (running);
        Server server { juce::String (served) };
        Window w (running);
        CHECK (w.about().newVersion().isEmpty());
        CHECK_FALSE (w.notice().isVisible());
        CHECK_FALSE (w.button().hasDot());
    }
    Server offline (std::nullopt);
    Window w;
    CHECK (offline.calls == 1);
    CHECK_FALSE (w.notice().isVisible());
    CHECK_FALSE (w.button().hasDot());
    CHECK (w.about().noteForTest().isEmpty());   // a failed check says nothing
}

TEST_CASE ("Update check: a second window inside the day asks no one, and shows the kept answer")
{
    Server server ("2.0.1");
    Window one;
    Window two;   // same process: one check
    CHECK (server.calls == 1);
    CHECK (two.button().hasDot());
    two.ui->updateCheckerForTest().resetForTest();   // as a second process would start
    two.ui->updateCheckerForTest().start();
    two.ui->refreshUpdateForTest();
    CHECK (server.calls == 1);                       // the day's check is taken
    CHECK (two.about().newVersion() == "2.0.1");
}

TEST_CASE ("Update check: About offers the setting, on by default, joined segments under the defaults")
{
    Server server ("2.0.1");
    Window w;
    w.ui->aboutButtonForTest().onClick();
    auto& on  = w.about().updateCheckButton (0);
    auto& off = w.about().updateCheckButton (1);
    CHECK (on.getButtonText() == "Check for updates");
    CHECK (off.getButtonText() == "Don't check");
    CHECK (on.getToggleState());
    CHECK_FALSE (off.getToggleState());
    CHECK (&on.getLookAndFeel() == &w.ui->controlsLookForTest());
    CHECK (on.getRight() == off.getX());
    const auto card = w.about().cardBounds();
    CHECK (card.contains (on.getBounds().getUnion (off.getBounds())));
    CHECK (on.getY() >= w.about().saveDefaultsButton().getBottom() + 8);
    CHECK (on.getBottom() <= w.about().linkButtonForTest (0).getY() - 12);
    CHECK (on.getDescription() == "Update check");
}

TEST_CASE ("Update check: \"Don't check\" turns it off for the machine: no notice, no dot, no request")
{
    Server server ("2.0.1");
    {
        Window w;
        REQUIRE (w.button().hasDot());
        w.ui->aboutButtonForTest().onClick();
        w.about().updateCheckButton (1).triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        CHECK_FALSE (UserSettings::updateCheckOn());
        CHECK_FALSE (w.notice().isVisible());
        CHECK_FALSE (w.button().hasDot());
        CHECK (w.about().noteForTest() == "Scope won't check for updates");
    }
    // Every new window, a day later or not: the setting shown, nothing asked.
    UserSettings::setFileForTest (server.temp.getFile());
    Window later;
    CHECK (server.calls == 1);
    CHECK_FALSE (later.about().updateCheckButton (0).getToggleState());
    CHECK (later.about().updateCheckButton (1).getToggleState());
    CHECK_FALSE (later.button().hasDot());

    // Back on: the kept answer shows again.
    later.ui->aboutButtonForTest().onClick();
    later.about().updateCheckButton (0).triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    CHECK (UserSettings::updateCheckOn());
    CHECK (later.about().newVersion() == "2.0.1");
    CHECK (later.button().hasDot());
}

TEST_CASE ("Update check: \"Don't check\" in one window clears every window")
{
    Server server ("2.0.1");
    Window one;
    Window two;
    REQUIRE (two.button().hasDot());
    one.ui->aboutButtonForTest().onClick();
    one.about().updateCheckButton (1).triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    CHECK_FALSE (two.button().hasDot());
    CHECK_FALSE (two.about().updateCheckButton (0).getToggleState());
    CHECK (two.about().updateCheckButton (1).getToggleState());
}

TEST_CASE ("Update check: a setting that couldn't be saved isn't shown as chosen")
{
    Server server ("2.0.1");
    Window w;
    juce::TemporaryFile dir { "settings-dir" };
    REQUIRE (dir.getFile().createDirectory());
    UserSettings::setFileForTest (dir.getFile());   // a folder: nothing saves
    w.ui->aboutButtonForTest().onClick();
    w.about().updateCheckButton (1).triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    CHECK (w.about().noteForTest() == "Couldn't save the update setting");
    CHECK (w.about().updateCheckButton (0).getToggleState());
    CHECK_FALSE (w.about().updateCheckButton (1).getToggleState());
    UserSettings::setFileForTest (server.temp.getFile());
    dir.getFile().deleteRecursively();
}

TEST_CASE ("Update check: the real check, on its own thread, reaches About through the message thread")
{
    // The real fetch, from a local server that serves a 2.0.1 feed once.
    Server settings (std::nullopt);
    juce::StreamingSocket listener;
    REQUIRE (listener.createListener (0, "127.0.0.1"));
    const scopetest::RealUpdateCheck real (listener.getBoundPort());
    // Waits on the connection and the request, not a fixed time: on a busy
    // machine either can be seconds coming.
    std::thread serve ([&listener]
    {
        if (listener.waitUntilReady (true, scopetest::kWorkerWaitMs) != 1) return;
        std::unique_ptr<juce::StreamingSocket> c (listener.waitForNextConnection());
        if (c == nullptr) return;
        juce::String req;   // the whole request, however it arrives
        while (! req.contains ("\r\n\r\n") && c->waitUntilReady (true, scopetest::kWorkerWaitMs) == 1)
        {
            char part[1024] = {};
            const int got = c->read (part, (int) sizeof (part) - 1, false);
            if (got <= 0) return;
            req += juce::String (part, (size_t) got);
        }
        const juce::String body = R"({"version":"2.0.1","files":[]})";
        const auto reply = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + juce::String (body.length())
                         + "\r\nConnection: close\r\n\r\n" + body;
        c->write (reply.toRawUTF8(), (int) reply.getNumBytesAsUTF8());
        c->waitUntilReady (true, 2000);   // until the client has read it and closed
    });
    struct Join { std::thread& t; ~Join() { if (t.joinable()) t.join(); } } joinServe { serve };   // however the case ends

    {
        Window w;
        CHECK (scopetest::waitUntil ([&] { return w.button().hasDot(); }, [] { scopetest::pumpMessages (20); }));
        CHECK (w.about().newVersion() == "2.0.1");
        CHECK (UserSettings::latestVersion() == "2.0.1");   // kept, on the message thread
    }
}
