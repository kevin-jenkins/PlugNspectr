cmake_minimum_required(VERSION 3.22)
project(BiltroyScopeTools VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE lives outside the repo; override with -DJUCE_DIR=... if needed.
set(JUCE_DIR "C:/Program Files/JUCE" CACHE PATH "Path to the JUCE checkout")
add_subdirectory("${JUCE_DIR}" "${CMAKE_BINARY_DIR}/JUCE")

set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../Source")

# The Biltroy theme tokens (theme/biltroy-theme.json -> BiltroyThemeTokens.h).
include("${CMAKE_CURRENT_SOURCE_DIR}/../../theme/BiltroyTheme.cmake")
set(TESTS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../tests")

# ---------------------------------------------------------------------------
# The test suites (doctest). The PlugNspectr 1.x plugins are retired:
# every case runs in the Scope
# build below, which is the only build that ships.
# ---------------------------------------------------------------------------
file(GLOB POST_VIEW_SOURCES CONFIGURE_DEPENDS "${SRC_DIR}/Views/*.cpp")
set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")

# Post's engines, processor and shared-memory ABI.
set(SCOPE_POST_TESTS
    "${TESTS_DIR}/test_linear.cpp"
    "${TESTS_DIR}/test_dynamics.cpp"
    "${TESTS_DIR}/test_transfer_fit.cpp"
    "${TESTS_DIR}/test_envelope.cpp"
    "${TESTS_DIR}/test_channel_rms.cpp"
    "${TESTS_DIR}/test_shared_abi.cpp"
    "${TESTS_DIR}/test_cpu_meter.cpp"
    "${TESTS_DIR}/test_waveshaper.cpp"
    "${TESTS_DIR}/test_loudest_moment.cpp"
    "${TESTS_DIR}/test_moment_ring.cpp"
    "${TESTS_DIR}/test_segment_name.cpp"
    "${TESTS_DIR}/test_seqlock.cpp"
    "${TESTS_DIR}/test_transport.cpp"
    "${TESTS_DIR}/test_stereo.cpp"
    "${TESTS_DIR}/test_capture_ring.cpp"
    "${TESTS_DIR}/test_analysis.cpp"
    "${TESTS_DIR}/test_tone_bands.cpp"
    "${TESTS_DIR}/test_channel_silence.cpp"
    "${TESTS_DIR}/test_null_listen.cpp"
    "${TESTS_DIR}/test_harmonics.cpp"
    "${TESTS_DIR}/test_aliasing.cpp"
    "${TESTS_DIR}/test_alias_scan.cpp"
    "${TESTS_DIR}/test_thdn.cpp"
    "${TESTS_DIR}/test_imd.cpp"
    "${TESTS_DIR}/test_stereo_measure.cpp"
    "${TESTS_DIR}/test_eq_resolution.cpp"
    "${TESTS_DIR}/test_plot_axis.cpp"
    "${TESTS_DIR}/test_state.cpp"
    "${TESTS_DIR}/test_references.cpp"
    "${TESTS_DIR}/test_null.cpp"
    "${TESTS_DIR}/test_fft_spread.cpp"
    "${TESTS_DIR}/test_sweep.cpp"
    "${TESTS_DIR}/test_sweep_distortion.cpp"
    "${TESTS_DIR}/test_drive_family.cpp"
    "${TESTS_DIR}/test_before_after.cpp"
    "${TESTS_DIR}/test_plugin_invalid.cpp"
    "${TESTS_DIR}/test_lag_tracker.cpp"
    "${TESTS_DIR}/test_phase_delay.cpp"
    "${TESTS_DIR}/test_coherence_trust.cpp"
    "${TESTS_DIR}/test_octave_smooth.cpp"
    "${TESTS_DIR}/test_gonio_trail.cpp"
    "${TESTS_DIR}/test_power_columns.cpp"
    "${TESTS_DIR}/test_wave_history.cpp"
    "${TESTS_DIR}/test_wave_scale.cpp"
    "${TESTS_DIR}/test_gr_stats.cpp"
    "${TESTS_DIR}/test_cut_window.cpp"
    "${TESTS_DIR}/test_tone_averager.cpp"
    "${TESTS_DIR}/test_tone_activity.cpp"
    "${TESTS_DIR}/test_peak_markers.cpp"
)

# Pre's stimulus generators and state.
set(SCOPE_PRE_TESTS
    "${TESTS_DIR}/test_pre_generators.cpp"
    "${TESTS_DIR}/test_pre_state.cpp"
    "${TESTS_DIR}/test_test_waves.cpp")

# Post's tabs and views, through Scope's frame.
set(SCOPE_UI_TESTS
    "${TESTS_DIR}/test_state_ui.cpp"
    "${TESTS_DIR}/test_tone_view_ui.cpp"
    "${TESTS_DIR}/test_null_view_ui.cpp"
    "${TESTS_DIR}/test_channel_silent_ui.cpp"
    "${TESTS_DIR}/test_null_lag_ui.cpp"
    "${TESTS_DIR}/test_waveshaper_lag_ui.cpp"
    "${TESTS_DIR}/test_thdn_ui.cpp"
    "${TESTS_DIR}/test_sweep_ui.cpp"
    "${TESTS_DIR}/test_drive_family_ui.cpp"
    "${TESTS_DIR}/test_before_after_ui.cpp"
    "${TESTS_DIR}/test_plugin_invalid_ui.cpp"
    "${TESTS_DIR}/test_dynamics_holds_ui.cpp"
)

# ---------------------------------------------------------------------------
# Biltroy Scope: the suites. The Post and Pre cases above, built
# the way the Scope plugin builds those sources (its own IPC segment, entry
# points off, Pre and Post in one binary), plus the role detection and the
# wrapper. The UI target also builds Scope's editor and frame, which the
# shared view tests drive (tools/tests/post_ui.h).
# ---------------------------------------------------------------------------
# Scope's window frame and the controls it is built from.
set(SCOPE_FRAME_SOURCES "${SRC_DIR}/Frame/ScopeFrame.cpp" "${SRC_DIR}/Frame/FrameTab.cpp" "${SRC_DIR}/Frame/MeasureButton.cpp" "${SRC_DIR}/Frame/SoloButton.cpp")
# The image clipboard on macOS (NSPasteboard), beside ScopeSnapshot.cpp where it is built.
set(SCOPE_SNAPSHOT_SOURCES "${SRC_DIR}/Frame/ScopeSnapshot.cpp")
if(APPLE)
    list(APPEND SCOPE_SNAPSHOT_SOURCES "${SRC_DIR}/Frame/ScopePasteboardMac.mm")
endif()
set(SCOPE_DEFS
    JucePlugin_Name="Biltroy Scope"
    SCOPE_REPO_ROOT="${REPO_ROOT}"
    JUCE_STANDALONE_APPLICATION=1
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)

juce_add_console_app(ScopeTests PRODUCT_NAME "ScopeTests")
juce_generate_juce_header(ScopeTests)
target_sources(ScopeTests PRIVATE
    "${TESTS_DIR}/test_main.cpp"
    ${SCOPE_POST_TESTS}
    ${SCOPE_PRE_TESTS}
    "${TESTS_DIR}/test_scope_role.cpp"
    "${TESTS_DIR}/test_scope_processor.cpp"
    "${TESTS_DIR}/test_scope_theme.cpp"
    "${TESTS_DIR}/test_user_defaults.cpp"
    "${TESTS_DIR}/test_update_check.cpp"
    "${TESTS_DIR}/test_scope_frame.cpp"
    "${TESTS_DIR}/test_scope_frame_text.cpp"
    "${TESTS_DIR}/test_scope_panel_text.cpp"
    "${SRC_DIR}/Plugin/ScopeProcessor.cpp"
    "${SRC_DIR}/Pre/PreProcessor.cpp"
    "${SRC_DIR}/Post/PostProcessor.cpp")
# Source/ is the one include directory: a test includes "Post/PostProcessor.h" by its path.
target_include_directories(ScopeTests PRIVATE "${SRC_DIR}" "${TESTS_DIR}")
target_compile_definitions(ScopeTests PRIVATE ${SCOPE_DEFS} SCOPE_HEADLESS_TESTS=1 SCOPE_TEST_PRIVATE_SEGMENTS=1)
biltroy_theme_tokens(ScopeTests)
target_link_libraries(ScopeTests PRIVATE
    juce::juce_audio_utils juce::juce_dsp
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# Scope's editor and Post's views, as the UI tests and the view dump build them.
set(SCOPE_UI_APP_SOURCES
    "${SRC_DIR}/Plugin/ScopeProcessor.cpp"
    "${SRC_DIR}/Plugin/ScopeEditor.cpp"
    ${SCOPE_FRAME_SOURCES}
    ${SCOPE_SNAPSHOT_SOURCES}
    "${SRC_DIR}/Pre/PreProcessor.cpp"
    "${SRC_DIR}/Post/PostProcessor.cpp"
    "${SRC_DIR}/Post/PostTabs.cpp"
    ${POST_VIEW_SOURCES})
include("${CMAKE_CURRENT_SOURCE_DIR}/../../Resources/BiltroyScopeArt.cmake")
# The settings, theme, art and libraries a target driving Scope's window needs.
function(scope_ui_target target)
    target_include_directories(${target} PRIVATE "${SRC_DIR}" "${TESTS_DIR}")
    target_compile_definitions(${target} PRIVATE ${SCOPE_DEFS} JUCE_MODAL_LOOPS_PERMITTED=1 SCOPE_TEST_PRIVATE_SEGMENTS=1)
    biltroy_theme_tokens(${target})
    biltroy_scope_art(${target})
    target_link_libraries(${target} PRIVATE
        juce::juce_audio_utils juce::juce_dsp juce::juce_gui_extra
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
endfunction()

juce_add_console_app(ScopeUiTests PRODUCT_NAME "ScopeUiTests")
juce_generate_juce_header(ScopeUiTests)
target_sources(ScopeUiTests PRIVATE
    "${TESTS_DIR}/test_main_ui.cpp"
    ${SCOPE_UI_TESTS}
    "${TESTS_DIR}/test_scope_editor_ui.cpp"
    "${TESTS_DIR}/test_scope_window_ui.cpp"
    "${TESTS_DIR}/test_scope_amber_ui.cpp"
    "${TESTS_DIR}/test_scope_dock_ui.cpp"
    "${TESTS_DIR}/test_scope_channel_ui.cpp"
    "${TESTS_DIR}/test_scope_brand_ui.cpp"
    "${TESTS_DIR}/test_scope_controls_ui.cpp"
    "${TESTS_DIR}/test_scope_pre_panel_ui.cpp"
    "${TESTS_DIR}/test_scope_cpu_ui.cpp"
    "${TESTS_DIR}/test_palette_ui.cpp"
    "${TESTS_DIR}/test_update_check_ui.cpp"
    "${TESTS_DIR}/test_plot_ui.cpp"
    "${TESTS_DIR}/test_listen_views_ui.cpp"
    "${TESTS_DIR}/test_compression_view_ui.cpp"
    "${TESTS_DIR}/test_distortion_view_ui.cpp"
    "${TESTS_DIR}/test_harmonics_view_ui.cpp"
    "${TESTS_DIR}/test_alias_scan_ui.cpp"
    "${TESTS_DIR}/test_test_waves_ui.cpp"
    "${TESTS_DIR}/test_imd_view_ui.cpp"
    "${TESTS_DIR}/test_attack_release_view_ui.cpp"
    "${TESTS_DIR}/test_eq_curve_view_ui.cpp"
    "${TESTS_DIR}/test_waveform_view_ui.cpp"
    "${TESTS_DIR}/test_reference_slots_ui.cpp"
    "${TESTS_DIR}/test_snapshot_ui.cpp"
    "${TESTS_DIR}/test_plot_zoom_ui.cpp"
    "${TESTS_DIR}/test_project_changed_ui.cpp"
    "${TESTS_DIR}/test_plot_edges_ui.cpp"
    ${SCOPE_UI_APP_SOURCES})
scope_ui_target(ScopeUiTests)

# ---------------------------------------------------------------------------
# ScopeViewDump: deterministic pictures of the views, to prove a view
# refactor moved no pixel. Built and run by hand through
# tools/tests/view_dump.py (tools/tests/README.md), never by the suites.
# ---------------------------------------------------------------------------
juce_add_console_app(ScopeViewDump PRODUCT_NAME "ScopeViewDump")
juce_generate_juce_header(ScopeViewDump)
set_target_properties(ScopeViewDump PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_sources(ScopeViewDump PRIVATE
    "${TESTS_DIR}/test_main_ui.cpp"
    "${TESTS_DIR}/view_dump.cpp"
    ${SCOPE_UI_APP_SOURCES})
scope_ui_target(ScopeViewDump)

# ---------------------------------------------------------------------------
# RenderHarness: the end-to-end check with rendered audio. It drives Post's
# processor through its test seam, shows it in Scope's window (Scope's frame
# over the Post processor, as ScopeUiTests does) and writes PNG frames or
# prints the measured numbers. No DAW, no live Pre. Modes: tools/render-harness/
# README.md.
# ---------------------------------------------------------------------------
juce_add_console_app(RenderHarness PRODUCT_NAME "RenderHarness")
juce_generate_juce_header(RenderHarness)
target_sources(RenderHarness PRIVATE
    Main.cpp
    ${SCOPE_FRAME_SOURCES}
    ${SCOPE_SNAPSHOT_SOURCES}
    "${SRC_DIR}/Post/PostProcessor.cpp"
    "${SRC_DIR}/Post/PostTabs.cpp"
    ${POST_VIEW_SOURCES})
target_include_directories(RenderHarness PRIVATE "${SRC_DIR}" "${TESTS_DIR}")
target_compile_definitions(RenderHarness PRIVATE ${SCOPE_DEFS} JUCE_MODAL_LOOPS_PERMITTED=1)
biltroy_theme_tokens(RenderHarness)
biltroy_scope_art(RenderHarness)
target_link_libraries(RenderHarness PRIVATE
    juce::juce_audio_utils juce::juce_dsp juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------
# ScopeShots: the README's and the manual's screenshots. Two Scope instances
# around a small built-in plugin, through their real processBlock, with
# Scope's own editors. Its segment names are its own (SCOPE_TEST_PRIVATE_SEGMENTS),
# so it never meets a Scope a running host has open.
# ---------------------------------------------------------------------------
juce_add_console_app(ScopeShots PRODUCT_NAME "ScopeShots")
juce_generate_juce_header(ScopeShots)
target_sources(ScopeShots PRIVATE
    ScopeShots.cpp
    "${SRC_DIR}/Plugin/ScopeProcessor.cpp"
    "${SRC_DIR}/Plugin/ScopeEditor.cpp"
    ${SCOPE_FRAME_SOURCES}
    ${SCOPE_SNAPSHOT_SOURCES}
    "${SRC_DIR}/Pre/PreProcessor.cpp"
    "${SRC_DIR}/Post/PostProcessor.cpp"
    "${SRC_DIR}/Post/PostTabs.cpp"
    ${POST_VIEW_SOURCES})
target_include_directories(ScopeShots PRIVATE "${SRC_DIR}" "${TESTS_DIR}")
# About shows the release's version, from the top-level project().
file(STRINGS "${REPO_ROOT}/CMakeLists.txt" _scope_project REGEX "^project\\(BiltroyScope VERSION")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" SCOPE_VERSION "${_scope_project}")
target_compile_definitions(ScopeShots PRIVATE ${SCOPE_DEFS} JucePlugin_VersionString="${SCOPE_VERSION}"
                           JUCE_MODAL_LOOPS_PERMITTED=1 SCOPE_TEST_PRIVATE_SEGMENTS=1)
biltroy_theme_tokens(ScopeShots)
biltroy_scope_art(ScopeShots)
target_link_libraries(ScopeShots PRIVATE
    juce::juce_audio_utils juce::juce_dsp juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)
