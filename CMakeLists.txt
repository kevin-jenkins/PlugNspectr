cmake_minimum_required(VERSION 3.22)

# The oldest macOS the plugins run on (Apple Silicon needs 11). Set before
# project(): without it the compiler targets the build machine's SDK, and
# older Macs refuse the binary. packaging/make-release-macos.sh checks it.
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest macOS the plugins support")

project(PlugNspectr VERSION 2.0.0 LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Cross-platform plugin build (Windows + macOS) for Biltroy Scope. The only
# build: CI, the releases and local work all use it. The PlugNspectr 1.x Pre
# and Post plugins are retired (kevin-jenkins/biltroy-bench-backlog#118); 1.3.0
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
set(PNS_FORMATS VST3 AAX)
if(APPLE)
    list(APPEND PNS_FORMATS AU)
endif()

# ---------------------------------------------------------------------------
# Biltroy Scope (backlog #77): one plugin that takes the Pre or Post role from
# its place in the chain. It compiles PlugNspectr Pre's and Post's processors
# and Post's tabs and views (the sources under PlugNspectrPre/ and
# PlugNspectrPost/), plus a thin wrapper that picks the role and Scope's own
# window. Plugin code BScp: its VST3 class ID never changes.
# ---------------------------------------------------------------------------
juce_add_plugin(BiltroyScope
    PRODUCT_NAME           "Biltroy Scope"
    COMPANY_NAME           "Biltroy Audio"
    COMPANY_WEBSITE        "www.BiltroyAudio.com"
    BUNDLE_ID              "com.biltroyaudio.BiltroyScope"
    PLUGIN_MANUFACTURER_CODE Bilt
    PLUGIN_CODE            BScp
    FORMATS                ${PNS_FORMATS}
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

set(SCOPE_PRE  "${CMAKE_CURRENT_SOURCE_DIR}/PlugNspectrPre/Source")
set(SCOPE_POST "${CMAKE_CURRENT_SOURCE_DIR}/PlugNspectrPost/Source")
file(GLOB scope_post_views CONFIGURE_DEPENDS "${SCOPE_POST}/Views/*.cpp")
target_sources(BiltroyScope PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/ScopeProcessor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/ScopeEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/Frame/ScopeFrame.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/Frame/FrameTab.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/Frame/MeasureButton.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/Frame/SoloButton.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/Frame/ScopeSnapshot.cpp"
    "${SCOPE_PRE}/PluginProcessor.cpp"
    "${SCOPE_POST}/PluginProcessor.cpp"
    "${SCOPE_POST}/PostTabs.cpp"
    ${scope_post_views})
target_include_directories(BiltroyScope PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source")
if(APPLE)   # the image clipboard (NSPasteboard)
    target_sources(BiltroyScope PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/Frame/ScopePasteboardMac.mm")
endif()

# The Biltroy theme tokens (theme/biltroy-theme.json -> BiltroyThemeTokens.h).
include("${CMAKE_CURRENT_SOURCE_DIR}/theme/BiltroyTheme.cmake")
biltroy_theme_tokens(BiltroyScope)
include("${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Resources/BiltroyScopeArt.cmake")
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
