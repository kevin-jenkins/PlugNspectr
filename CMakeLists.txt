cmake_minimum_required(VERSION 3.22)

# The oldest macOS the plugins run on (Apple Silicon needs 11). Set before
# project(): without it the compiler targets the build machine's SDK, and
# older Macs refuse the binary. packaging/make-release-macos.sh checks it.
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest macOS the plugins support")

project(BiltroyScope VERSION 2.0.2 LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Cross-platform plugin build (Windows + macOS) for Biltroy Scope. The only
# build: CI, the releases and local work all use it. The PlugNspectr 1.x Pre
# and Post plugins are retired; 1.3.0
# stays on the GitHub releases page for old projects.
#
#   cmake -B build -DJUCE_DIR=<path-to-JUCE>
#   cmake --build build --config Release
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(APPLE)
    # Universal binary: runs on both Apple Silicon and Intel Macs.
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS architectures" FORCE)
endif()

# JUCE lives outside the repo; override with -DJUCE_DIR=... (CI passes a checkout).
set(JUCE_DIR "C:/Program Files/JUCE" CACHE PATH "Path to the JUCE checkout")
add_subdirectory("${JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE")

# VST3 everywhere; AU additionally on macOS (required by Logic, expected on Mac);
# AAX on both (Pro Tools loads nothing else). The AAX is built from JUCE's bundled
# AAX SDK. Unsigned, it loads only in Pro Tools Developer; retail Pro Tools needs
# it PACE-signed (packaging/aax/, docs/aax-signing.md).
set(SCOPE_FORMATS VST3 AAX)
if(APPLE)
    list(APPEND SCOPE_FORMATS AU)
endif()

# ---------------------------------------------------------------------------
# Biltroy Scope: one plugin that takes the Pre or Post role from
# its place in the chain. It compiles the Pre and Post processors, the
# engines and the tabs and views (all under Source/), plus a thin wrapper
# (Source/Plugin) that picks the role and Scope's own window. Plugin code
# BScp: its VST3 class ID never changes.
# ---------------------------------------------------------------------------
juce_add_plugin(BiltroyScope
    PRODUCT_NAME           "Biltroy Scope"
    COMPANY_NAME           "Biltroy Audio"
    COMPANY_WEBSITE        "www.BiltroyAudio.com"
    BUNDLE_ID              "com.biltroyaudio.BiltroyScope"
    PLUGIN_MANUFACTURER_CODE Bilt
    PLUGIN_CODE            BScp
    FORMATS                ${SCOPE_FORMATS}
    IS_SYNTH               FALSE
    NEEDS_MIDI_INPUT       FALSE
    NEEDS_MIDI_OUTPUT      FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES        Analyzer
    AU_MAIN_TYPE           kAudioUnitType_Effect
    # Pro Tools has no analyzer category. One instance measures the whole track,
    # never one instance per channel (multi-mono would split a stereo pair).
    AAX_CATEGORY           None
    DISABLE_AAX_MULTI_MONO TRUE)

juce_generate_juce_header(BiltroyScope)

set(SCOPE_SRC "${CMAKE_CURRENT_SOURCE_DIR}/Source")
file(GLOB scope_views CONFIGURE_DEPENDS "${SCOPE_SRC}/Views/*.cpp")
target_sources(BiltroyScope PRIVATE
    "${SCOPE_SRC}/Plugin/ScopeProcessor.cpp"
    "${SCOPE_SRC}/Plugin/ScopeEditor.cpp"
    "${SCOPE_SRC}/Frame/ScopeFrame.cpp"
    "${SCOPE_SRC}/Frame/FrameTab.cpp"
    "${SCOPE_SRC}/Frame/MeasureButton.cpp"
    "${SCOPE_SRC}/Frame/SoloButton.cpp"
    "${SCOPE_SRC}/Frame/ScopeSnapshot.cpp"
    "${SCOPE_SRC}/Pre/PreProcessor.cpp"
    "${SCOPE_SRC}/Post/PostProcessor.cpp"
    "${SCOPE_SRC}/Post/PostTabs.cpp"
    ${scope_views})
target_include_directories(BiltroyScope PRIVATE "${SCOPE_SRC}")
if(APPLE)   # the image clipboard (NSPasteboard)
    target_sources(BiltroyScope PRIVATE "${SCOPE_SRC}/Frame/ScopePasteboardMac.mm")
endif()

# The Biltroy theme tokens (theme/biltroy-theme.json -> BiltroyThemeTokens.h).
include("${CMAKE_CURRENT_SOURCE_DIR}/theme/BiltroyTheme.cmake")
biltroy_theme_tokens(BiltroyScope)
include("${CMAKE_CURRENT_SOURCE_DIR}/Resources/BiltroyScopeArt.cmake")
biltroy_scope_art(BiltroyScope)

target_compile_definitions(BiltroyScope PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0              # never shipped as VST2: a plain VST3 class ID
    JUCE_DISPLAY_SPLASH_SCREEN=0
    # AAX only (no effect on the other formats). Always process: Pro Tools'
    # Dynamic Plug-In Processing stops calling a plugin once its input goes
    # silent, and a Scope that stops processing loses its role and its partner.
    # No AudioSuite: an offline clip render has no Pre and Post to pair.
    JucePlugin_AAXDisableDynamicProcessing=1
    JucePlugin_AAXDisableAudioSuite=1
    # Pro Tools applies a plugin's default settings the moment it is inserted;
    # Scope would take them as a project load.
    JucePlugin_AAXDisableDefaultSettingsChunks=1)

target_link_libraries(BiltroyScope PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)
