cmake_minimum_required(VERSION 3.22)

# The oldest macOS the plugins run on (Apple Silicon needs 11). Set before
# project(): without it the compiler targets the build machine's SDK, and
# older Macs refuse the binary. packaging/make-release-macos.sh checks it.
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest macOS the plugins support")

project(PlugNspectr VERSION 1.3.0 LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Cross-platform plugin build (Windows + macOS) for both PlugNspectr plugins.
# The only build: CI, both releases and local work all use it. The editor is
# BinaryData-free (the logo lives in Source/PnsLogoData.h).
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

# VST3 everywhere; AU additionally on macOS (required by Logic, expected on Mac).
set(PNS_FORMATS VST3)
if(APPLE)
    list(APPEND PNS_FORMATS AU)
endif()

function(pns_add_plugin target product code dir)
    juce_add_plugin(${target}
        PRODUCT_NAME           "${product}"
        COMPANY_NAME           "Biltroy Audio"
        COMPANY_WEBSITE        "www.BiltroyAudio.com"
        BUNDLE_ID              "com.biltroyaudio.${target}"
        PLUGIN_MANUFACTURER_CODE Bilt
        PLUGIN_CODE            ${code}
        FORMATS                ${PNS_FORMATS}
        IS_SYNTH               FALSE
        NEEDS_MIDI_INPUT       FALSE
        NEEDS_MIDI_OUTPUT      FALSE
        COPY_PLUGIN_AFTER_BUILD FALSE
        VST3_CATEGORIES        Analyzer
        AU_MAIN_TYPE           kAudioUnitType_Effect)

    juce_generate_juce_header(${target})

    target_sources(${target} PRIVATE
        "${dir}/Source/PluginProcessor.cpp"
        "${dir}/Source/PluginEditor.cpp")

    # Post's tab host and views, one file each; Pre has neither.
    if(EXISTS "${dir}/Source/PostTabs.cpp")
        target_sources(${target} PRIVATE "${dir}/Source/PostTabs.cpp")
    endif()
    file(GLOB view_sources CONFIGURE_DEPENDS "${dir}/Source/Views/*.cpp")
    target_sources(${target} PRIVATE ${view_sources})

    target_include_directories(${target} PRIVATE "${dir}/Source")

    target_compile_definitions(${target} PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=1                    # keep the class IDs of the shipped 1.0-1.2 builds; 0 changes them and hosts lose existing instances
        JUCE_IGNORE_VST3_MISMATCHED_PARAMETER_ID_WARNING=1  # only VST3 was ever released, so keep its parameter IDs as they are (see JUCE VST3 client)
        JUCE_DISPLAY_SPLASH_SCREEN=0)

    target_link_libraries(${target} PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_gui_extra
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
endfunction()

pns_add_plugin(PlugNspectrPre  "PlugNspectrPre"  BNSP "${CMAKE_CURRENT_SOURCE_DIR}/PlugNspectrPre")
pns_add_plugin(PlugNspectrPost "PlugNspectrPost" BNSQ "${CMAKE_CURRENT_SOURCE_DIR}/PlugNspectrPost")

# ---------------------------------------------------------------------------
# Biltroy Scope (backlog #77): one plugin that takes the Pre or Post role from
# its place in the chain. It compiles PlugNspectr Pre's and Post's own
# processor and editor sources (not copies) with their entry points off, plus
# a thin wrapper that picks the role. New name, new plugin code (BScp), so a
# new VST3 class ID; the PlugNspectr 1.x targets above are unchanged.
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
    AU_MAIN_TYPE           kAudioUnitType_Effect)

juce_generate_juce_header(BiltroyScope)

set(SCOPE_PRE  "${CMAKE_CURRENT_SOURCE_DIR}/PlugNspectrPre/Source")
set(SCOPE_POST "${CMAKE_CURRENT_SOURCE_DIR}/PlugNspectrPost/Source")
file(GLOB scope_post_views CONFIGURE_DEPENDS "${SCOPE_POST}/Views/*.cpp")
target_sources(BiltroyScope PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/ScopeProcessor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/ScopeEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source/Frame/ScopeFrame.cpp"
    "${SCOPE_PRE}/PluginProcessor.cpp"
    "${SCOPE_PRE}/PluginEditor.cpp"
    "${SCOPE_POST}/PluginProcessor.cpp"
    "${SCOPE_POST}/PluginEditor.cpp"
    "${SCOPE_POST}/PostTabs.cpp"
    ${scope_post_views})
target_include_directories(BiltroyScope PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Source")

# The Biltroy theme tokens (theme/biltroy-theme.json -> BiltroyThemeTokens.h).
include("${CMAKE_CURRENT_SOURCE_DIR}/theme/BiltroyTheme.cmake")
biltroy_theme_tokens(BiltroyScope)
include("${CMAKE_CURRENT_SOURCE_DIR}/BiltroyScope/Resources/BiltroyScopeArt.cmake")
biltroy_scope_art(BiltroyScope)

target_compile_definitions(BiltroyScope PRIVATE
    PNS_NO_PLUGIN_ENTRY=1                     # the wrapped Pre and Post leave createPluginFilter to Scope
    PNS_SCOPE_BUILD=1                         # Scope's names in Post's interface (PnsNames.h) and its own IPC segment (SharedMemoryBlock.h)
    PNS_SHM_KEEP_NAME=1                       # macOS: never unlink the shared names (see SharedMemoryBlock.h)
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0              # never shipped as VST2: a plain VST3 class ID
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(BiltroyScope PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)
