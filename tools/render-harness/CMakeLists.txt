cmake_minimum_required(VERSION 3.22)
project(PlugNspectrTools VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE lives outside the repo; override with -DJUCE_DIR=... if needed.
set(JUCE_DIR "C:/Program Files/JUCE" CACHE PATH "Path to the JUCE checkout")
add_subdirectory("${JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE")

set(POST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../PlugNspectrPost")

# The Biltroy theme tokens (theme/biltroy-theme.json -> BiltroyThemeTokens.h).
include("${CMAKE_CURRENT_SOURCE_DIR}/../../theme/BiltroyTheme.cmake")
set(TESTS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../tests")

# ---------------------------------------------------------------------------
# Headless render harness: instantiates the PlugNspectrPost editor, injects
# synthetic audio via the processor's test seam, and dumps PNG frames — no DAW
# required. Compiles the plugin's UI/processor sources directly (no plugin
# wrapper), so it links against the same code that ships in the VST3.
#
# Needs nothing generated: the logo is embedded in PnsLogoData.h, so a fresh
# clone configures and builds as-is.
# ---------------------------------------------------------------------------
juce_add_console_app(RenderHarness PRODUCT_NAME "PnsRenderHarness")
juce_generate_juce_header(RenderHarness)

# Post's views, one file each (Source/Views).
file(GLOB POST_VIEW_SOURCES CONFIGURE_DEPENDS "${POST_DIR}/Source/Views/*.cpp")

target_sources(RenderHarness PRIVATE
    Main.cpp
    "${POST_DIR}/Source/PluginProcessor.cpp"
    "${POST_DIR}/Source/PluginEditor.cpp"
    "${POST_DIR}/Source/PostTabs.cpp"
    ${POST_VIEW_SOURCES})

target_include_directories(RenderHarness PRIVATE
    "${TESTS_DIR}"
    "${POST_DIR}/Source")

target_compile_definitions(RenderHarness PRIVATE
    JucePlugin_Name="PlugNspectrPost"
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1)

target_link_libraries(RenderHarness PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Standalone app: the full PlugNspectrPost UI as a launchable .exe with its own
# audio device — instant manual iteration without a DAW. Built from the same
# sources.
# ---------------------------------------------------------------------------
juce_add_plugin(PnsPostStandalone
    PRODUCT_NAME "PlugNspectrPost"
    COMPANY_NAME "Biltroy Audio"
    PLUGIN_MANUFACTURER_CODE Bilt
    PLUGIN_CODE BNSQ
    FORMATS Standalone
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE)
juce_generate_juce_header(PnsPostStandalone)

target_sources(PnsPostStandalone PRIVATE
    "${POST_DIR}/Source/PluginProcessor.cpp"
    "${POST_DIR}/Source/PluginEditor.cpp"
    "${POST_DIR}/Source/PostTabs.cpp"
    ${POST_VIEW_SOURCES})

target_include_directories(PnsPostStandalone PRIVATE
    "${POST_DIR}/Source")

target_compile_definitions(PnsPostStandalone PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)

target_link_libraries(PnsPostStandalone PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Unit tests (doctest). Two console exes — Post engines and Pre generators are
# split so the duplicate createPluginFilter() symbols don't clash. Both are
# EDITOR-FREE: they compile only the processor sources (PNS_HEADLESS_TESTS
# stubs out createEditor), so no PluginEditor is needed.
# ---------------------------------------------------------------------------
set(PRE_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/../../PlugNspectrPre")
set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")

# --- Post DSP engines + shared-memory ABI ---
juce_add_console_app(PnsTests PRODUCT_NAME "PnsTests")
juce_generate_juce_header(PnsTests)
set(PNS_POST_TESTS
    "${TESTS_DIR}/test_linear.cpp"
    "${TESTS_DIR}/test_dynamics.cpp"
    "${TESTS_DIR}/test_transfer_fit.cpp"
    "${TESTS_DIR}/test_envelope.cpp"
    "${TESTS_DIR}/test_channel_rms.cpp"
    "${TESTS_DIR}/test_shared_abi.cpp"
    "${TESTS_DIR}/test_segment_name.cpp"
    "${TESTS_DIR}/test_seqlock.cpp"
    "${TESTS_DIR}/test_transport.cpp"
    "${TESTS_DIR}/test_stereo.cpp"
    "${TESTS_DIR}/test_capture_ring.cpp"
    "${TESTS_DIR}/test_analysis.cpp"
    "${TESTS_DIR}/test_tone_bands.cpp"
    "${TESTS_DIR}/test_null_listen.cpp"
    "${TESTS_DIR}/test_harmonics.cpp"
    "${TESTS_DIR}/test_thdn.cpp"
    "${TESTS_DIR}/test_stereo_measure.cpp"
    "${TESTS_DIR}/test_eq_resolution.cpp"
    "${TESTS_DIR}/test_plot_axis.cpp"
    "${TESTS_DIR}/test_state.cpp"
    "${TESTS_DIR}/test_null.cpp"
    "${TESTS_DIR}/test_sweep.cpp"
    "${TESTS_DIR}/test_sweep_distortion.cpp"
)
target_sources(PnsTests PRIVATE
    "${TESTS_DIR}/test_main.cpp"
    ${PNS_POST_TESTS}
    "${POST_DIR}/Source/PluginProcessor.cpp")
target_include_directories(PnsTests PRIVATE "${POST_DIR}/Source" "${TESTS_DIR}")
target_compile_definitions(PnsTests PRIVATE
    JucePlugin_Name="PlugNspectrPost"
    PNS_HEADLESS_TESTS=1
    PNS_REPO_ROOT="${REPO_ROOT}"
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(PnsTests PRIVATE
    juce::juce_audio_utils juce::juce_dsp
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# --- Pre stimulus generators ---
juce_add_console_app(PnsTestsPre PRODUCT_NAME "PnsTestsPre")
juce_generate_juce_header(PnsTestsPre)
set(PNS_PRE_TESTS
    "${TESTS_DIR}/test_pre_generators.cpp"
    "${TESTS_DIR}/test_pre_state.cpp")
target_sources(PnsTestsPre PRIVATE
    "${TESTS_DIR}/test_main.cpp"
    ${PNS_PRE_TESTS}
    "${PRE_DIR}/Source/PluginProcessor.cpp")
target_include_directories(PnsTestsPre PRIVATE "${PRE_DIR}/Source" "${TESTS_DIR}")
target_compile_definitions(PnsTestsPre PRIVATE
    JucePlugin_Name="PlugNspectrPre"
    PNS_HEADLESS_TESTS=1
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(PnsTestsPre PRIVATE
    juce::juce_audio_utils
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# --- Post editor (saved state through the real editor) ---
# Unlike the two above this one builds the editor and its views, and starts
# JUCE's GUI side in its own main (test_main_ui.cpp).
juce_add_console_app(PnsTestsUi PRODUCT_NAME "PnsTestsUi")
juce_generate_juce_header(PnsTestsUi)
set(PNS_UI_TESTS
    "${TESTS_DIR}/test_state_ui.cpp"
    "${TESTS_DIR}/test_tone_view_ui.cpp"
    "${TESTS_DIR}/test_null_view_ui.cpp"
    "${TESTS_DIR}/test_null_lag_ui.cpp"
    "${TESTS_DIR}/test_thdn_ui.cpp"
    "${TESTS_DIR}/test_sweep_ui.cpp"
)
target_sources(PnsTestsUi PRIVATE
    "${TESTS_DIR}/test_main_ui.cpp"
    ${PNS_UI_TESTS}
    "${POST_DIR}/Source/PluginProcessor.cpp"
    "${POST_DIR}/Source/PluginEditor.cpp"
    "${POST_DIR}/Source/PostTabs.cpp"
    ${POST_VIEW_SOURCES})
target_include_directories(PnsTestsUi PRIVATE "${POST_DIR}/Source" "${TESTS_DIR}")
target_compile_definitions(PnsTestsUi PRIVATE
    JucePlugin_Name="PlugNspectrPost"
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(PnsTestsUi PRIVATE
    juce::juce_audio_utils juce::juce_dsp juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# Biltroy Scope (backlog #77). The same Post and Pre test cases as above, built
# the way the Scope plugin builds those sources (its own IPC segment, entry
# points off, Pre and Post in one binary), plus the role detection and the
# wrapper. The UI target also builds both editors and the Scope editor.
# ---------------------------------------------------------------------------
set(SCOPE_DIR "${REPO_ROOT}/BiltroyScope/Source")
set(SCOPE_DEFS
    JucePlugin_Name="Biltroy Scope"
    PNS_NO_PLUGIN_ENTRY=1
    PNS_SCOPE_BUILD=1
    PNS_SHM_KEEP_NAME=1
    PNS_REPO_ROOT="${REPO_ROOT}"
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)

juce_add_console_app(PnsTestsScope PRODUCT_NAME "PnsTestsScope")
juce_generate_juce_header(PnsTestsScope)
target_sources(PnsTestsScope PRIVATE
    "${TESTS_DIR}/test_main.cpp"
    ${PNS_POST_TESTS}
    ${PNS_PRE_TESTS}
    "${TESTS_DIR}/test_scope_role.cpp"
    "${TESTS_DIR}/test_scope_processor.cpp"
    "${TESTS_DIR}/test_scope_theme.cpp"
    "${TESTS_DIR}/test_scope_frame.cpp"
    "${SCOPE_DIR}/ScopeProcessor.cpp"
    "${PRE_DIR}/Source/PluginProcessor.cpp"
    "${POST_DIR}/Source/PluginProcessor.cpp")
# Post's folder first: the Post tests include "PluginProcessor.h" by name.
target_include_directories(PnsTestsScope PRIVATE "${POST_DIR}/Source" "${TESTS_DIR}" "${SCOPE_DIR}")
target_compile_definitions(PnsTestsScope PRIVATE ${SCOPE_DEFS} PNS_HEADLESS_TESTS=1)
biltroy_theme_tokens(PnsTestsScope)
target_link_libraries(PnsTestsScope PRIVATE
    juce::juce_audio_utils juce::juce_dsp
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

juce_add_console_app(PnsTestsScopeUi PRODUCT_NAME "PnsTestsScopeUi")
juce_generate_juce_header(PnsTestsScopeUi)
target_sources(PnsTestsScopeUi PRIVATE
    "${TESTS_DIR}/test_main_ui.cpp"
    ${PNS_UI_TESTS}
    "${TESTS_DIR}/test_scope_ui.cpp"
    "${TESTS_DIR}/test_plot_ui.cpp"
    "${TESTS_DIR}/test_listen_views_ui.cpp"
    "${TESTS_DIR}/test_compression_view_ui.cpp"
    "${TESTS_DIR}/test_distortion_view_ui.cpp"
    "${TESTS_DIR}/test_harmonics_view_ui.cpp"
    "${TESTS_DIR}/test_attack_release_view_ui.cpp"
    "${SCOPE_DIR}/ScopeProcessor.cpp"
    "${SCOPE_DIR}/ScopeEditor.cpp"
    "${SCOPE_DIR}/Frame/ScopeFrame.cpp"
    "${PRE_DIR}/Source/PluginProcessor.cpp"
    "${PRE_DIR}/Source/PluginEditor.cpp"
    "${POST_DIR}/Source/PluginProcessor.cpp"
    "${POST_DIR}/Source/PluginEditor.cpp"
    "${POST_DIR}/Source/PostTabs.cpp"
    ${POST_VIEW_SOURCES})
target_include_directories(PnsTestsScopeUi PRIVATE "${POST_DIR}/Source" "${TESTS_DIR}" "${SCOPE_DIR}")
target_compile_definitions(PnsTestsScopeUi PRIVATE ${SCOPE_DEFS} JUCE_MODAL_LOOPS_PERMITTED=1)
biltroy_theme_tokens(PnsTestsScopeUi)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../BiltroyScope/Resources/BiltroyScopeArt.cmake")
biltroy_scope_art(PnsTestsScopeUi)
target_link_libraries(PnsTestsScopeUi PRIVATE
    juce::juce_audio_utils juce::juce_dsp juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)
