// doctest entry point for the editor tests: they build the real Post editor,
// so JUCE's GUI side (message manager, fonts) must be up first.
#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"
#include <JuceHeader.h>
#include "ScopeUserSettings.h"
#include "case_segments.h"

REGISTER_LISTENER ("case-segments", 1, pnst::CaseSegments);

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    // The user's defaults go to a file of the run's own, deleted after: the
    // tests never read or change the user's real choices (#73).
    const juce::TemporaryFile settings ("settings");
    scope::UserSettings::setFileForTest (settings.getFile());
    doctest::Context ctx (argc, argv);
    return ctx.run();
}
