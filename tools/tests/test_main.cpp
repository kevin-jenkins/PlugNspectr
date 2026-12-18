// doctest entry point for the engine tests.
#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"
#include <JuceHeader.h>
#include "Plugin/ScopeUserSettings.h"
#include "case_segments.h"

REGISTER_LISTENER ("case-segments", 1, scopetest::CaseSegments);

int main (int argc, char** argv)
{
    // The user's settings go to a file of the run's own, deleted after: a new
    // Scope in a test opens with the factory settings, whatever the user
    // saved as their defaults.
    const juce::TemporaryFile settings ("settings");
    scope::UserSettings::setFileForTest (settings.getFile());
    doctest::Context ctx (argc, argv);
    return ctx.run();
}
