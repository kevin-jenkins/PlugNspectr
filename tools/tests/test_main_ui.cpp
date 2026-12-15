// doctest entry point for the editor tests: they build the real Post editor,
// so JUCE's GUI side (message manager, fonts) must be up first.
#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"
#include <JuceHeader.h>

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    doctest::Context ctx (argc, argv);
    return ctx.run();
}
