// doctest entry point for the editor tests: they build the real Post editor,
// so JUCE's GUI side (message manager, fonts) must be up first.
#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"
#include <JuceHeader.h>
#include "Plugin/ScopeUserSettings.h"
#include "Plugin/ScopeUpdateCheck.h"
#include "case_segments.h"

REGISTER_LISTENER ("case-segments", 1, scopetest::CaseSegments);

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    // The user's defaults go to a file of the run's own, deleted after: the
    // tests never read or change the user's real choices.
    const juce::TemporaryFile settings ("settings");
    scope::UserSettings::setFileForTest (settings.getFile());
    // The update check never goes online here: no answer, unless a
    // test gives one.
    scope::update::Checker::fetchForTest() = [] (const std::function<bool()>&) { return std::optional<juce::String>(); };
    doctest::Context ctx (argc, argv);
    return ctx.run();
}
