#==============================================================================
# Practice Room — build configuration
#
# See docs/DESIGN.md section 5 "Build configuration" for the rationale behind
# every pinned value in this file. Nothing here is incidental.
#
# Verified against the actual JUCE 9.0.0 clone in ./JUCE
# (docs/CMake API.md + extras/Build/CMake/JUCEUtils.cmake).
#==============================================================================

cmake_minimum_required(VERSION 3.22)

project(PracticeRoom VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)          # JUCE 9 baseline is C++17; 20 costs nothing on MSVC 2022
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static MSVC runtime, so the app runs on a machine with no VC++ redistributable
# installed. Must be set BEFORE add_subdirectory(JUCE) so JUCE's own targets pick
# it up too. CMP0091 is NEW by default at cmake_minimum_required 3.22, so this is
# honoured.
if (WIN32)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

#------------------------------------------------------------------------------
# Options
#------------------------------------------------------------------------------

# ASIO is OFF by default so the very first build on a clean machine cannot fail
# on SDK problems. Turning it ON gives low-latency access to the Apollo Twin X.
#
# LICENSING: the ASIO SDK is GPLv3-or-Steinberg-proprietary. JUCE 9 bundles it
# (modules/juce_audio_devices/native/asio/iasiodrv.h), so no external download is
# needed, but it MUST stay OFF for any closed-source distribution. See LICENSING.md.
option(PR_ENABLE_ASIO "Compile ASIO support into the app (see LICENSING.md)" OFF)

option(PR_BUILD_TESTS "Build the pr_tests console test runner" ON)

#------------------------------------------------------------------------------
# JUCE — plain directory at ./JUCE, NOT a git submodule
#------------------------------------------------------------------------------

add_subdirectory(JUCE)

#------------------------------------------------------------------------------
# The app
#
# STANDALONE ONLY. juce_add_plugin with FORMATS Standalone is how JUCE builds a
# standalone audio application: the wrapper supplies the Audio/MIDI Settings
# dialog, remembers the chosen device between runs, and drives the engine's
# processBlock from the device callback. There is no plugin build — nothing here
# is ever loaded by a host.
#------------------------------------------------------------------------------

juce_add_plugin(PracticeRoom
    COMPANY_NAME                "SmashingGoodTime"

    # PIN THESE. PLUGIN_CODE otherwise defaults to a random value that changes on
    # EVERY configure, and the standalone wrapper derives the name of its saved
    # audio-device settings file from it — so a drifting code silently resets the
    # user's device choice on every reconfigure.
    PLUGIN_MANUFACTURER_CODE    Sgtm
    PLUGIN_CODE                 Prm1

    FORMATS                     Standalone
    IS_SYNTH                    FALSE
    NEEDS_MIDI_INPUT            FALSE
    NEEDS_MIDI_OUTPUT           FALSE
    IS_MIDI_EFFECT              FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE

    PRODUCT_NAME                "Practice Room")

target_sources(PracticeRoom PRIVATE
    src/AudioEngine.cpp
    src/MainComponent.cpp
    src/app/AppSettings.cpp
    src/app/Instrument.cpp
    src/app/NativeFullScreen.cpp
    src/app/StudentProfile.cpp
    src/app/VoiceType.cpp
    src/dsp/AnalysisChain.cpp
    src/audio/BackingPlayer.cpp
    src/audio/PracticeAudio.cpp
    src/audio/ReferenceTone.cpp
    src/audio/TakeRecorder.cpp
    src/chart/Chart.cpp
    src/chart/ChartWriter.cpp
    src/exercise/ExerciseLibrary.cpp
    src/exercise/ExerciseDiagram.cpp
    src/exercise/ExerciseAudio.cpp
    src/score/TakeScorer.cpp
    src/import/SongImporter.cpp
    src/ui/Theme.cpp
    src/ui/PracticeRoomLookAndFeel.cpp
    src/ui/ExerciseDiagramComponent.cpp
    src/ui/PitchLaneComponent.cpp
    src/ui/NoteHighwayComponent.cpp
    src/ui/PianoKeyboardComponent.cpp
    src/ui/TransportBarComponent.cpp
    src/ui/ImportOverlayComponent.cpp
    src/ui/LyricStripComponent.cpp
    src/ui/ReviewOverlayComponent.cpp
    src/ui/RangeResultOverlayComponent.cpp
    src/ui/StudentPickerOverlayComponent.cpp
    src/ui/ChartEditPanelComponent.cpp)

target_include_directories(PracticeRoom PRIVATE
    third_party/signalsmith-stretch
    third_party/linear/include
    src
    # JUCE's module root, so the shared code can reach
    # <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>.
    #
    # It is needed for exactly one thing: switching OFF the standalone wrapper's
    # "Mute audio input" checkbox. That control swaps an EMPTY BUFFER for the
    # microphone before the engine runs, which for an analyser kills the pitch
    # display along with the sound. juce_add_plugin puts this module on the
    # FORMAT target only, not on the shared-code target that compiles
    # MainComponent.cpp — so REMOVING THIS LINE BREAKS THE BUILD, which is
    # deliberate: the include there is hard rather than guarded precisely so this
    # cannot regress silently again.
    ${CMAKE_CURRENT_SOURCE_DIR}/JUCE/modules)

target_compile_definitions(PracticeRoom PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_ASIO=$<BOOL:${PR_ENABLE_ASIO}>)

# NOTE (deviation from the brief, deliberate):
#   JUCE_DISPLAY_SPLASH_SCREEN and JUCE_REPORT_APP_USAGE are NOT set.
#   JUCE 8 removed the splash screen entirely; JUCE 9's juce_gui_basics.cpp now
#   emits a compiler warning if JUCE_DISPLAY_SPLASH_SCREEN is defined at all
#   ("This version of JUCE does not use the splash screen, the flag ... is ignored").
#   JUCE_REPORT_APP_USAGE no longer exists anywhere in the JUCE 9 source tree.
#   Defining either would add build noise for zero effect. There is no splash
#   screen and no usage reporting in this build.

target_link_libraries(PracticeRoom
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

#------------------------------------------------------------------------------
# Tests — a plain console app, NOT a JUCE plugin target
#------------------------------------------------------------------------------

if (PR_BUILD_TESTS)
    # Register every runner with CTest, so `ctest` aggregates all five instead
    # of reporting "No tests were found!!!" while 190 passing checks sit unrun.
    # Each runner already exits non-zero on its first failing check, which is
    # all CTest needs. The pr_backing_tests crash-not-fail behaviour (see below)
    # surfaces as a failed test with exit code 0xC0000094.
    enable_testing()

    juce_add_console_app(pr_tests
        PRODUCT_NAME "pr_tests")

    # AnalysisChain.cpp is compiled into the test runner too — test_pitch.cpp
    # exercises the real front end (HPF -> anti-alias -> 16 kHz resample -> chunking),
    # not a reimplementation of it.
    target_sources(pr_tests PRIVATE
        tests/test_pitch.cpp
        src/dsp/AnalysisChain.cpp)

    target_include_directories(pr_tests PRIVATE src)

    # Chart tests are a SECOND executable rather than more files in pr_tests,
    # because each console app owns a main(). Chart.cpp needs only juce_core,
    # so this stays fast to build.
    juce_add_console_app(pr_chart_tests
        PRODUCT_NAME "pr_chart_tests")

    target_sources(pr_chart_tests PRIVATE
        tests/test_chart.cpp
        src/chart/Chart.cpp
        src/chart/ChartWriter.cpp)

    target_include_directories(pr_chart_tests PRIVATE src)

    target_compile_definitions(pr_chart_tests PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_STANDALONE_APPLICATION=1)

    target_link_libraries(pr_chart_tests
        PRIVATE
            juce::juce_core
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # No JuceHeader.h is generated. Test code must include module headers
    # directly, e.g. #include <juce_dsp/juce_dsp.h>.
    target_compile_definitions(pr_tests PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_STANDALONE_APPLICATION=1)

    target_link_libraries(pr_tests
        PRIVATE
            juce::juce_dsp
            juce::juce_core
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # Scoring and exercise generation. Both are pure juce_core code, so this is
    # the cheapest target in the project to build and the one that catches the
    # two most expensive-to-diagnose classes of bug: a scoring change that
    # punishes vibrato (which reads as "I sang badly", not as a bug), and a
    # generated exercise with a wrong interval in it (which looks like a
    # perfectly plausible scale on the highway).
    juce_add_console_app(pr_score_tests
        PRODUCT_NAME "pr_score_tests")

    target_sources(pr_score_tests PRIVATE
        tests/test_score.cpp
        src/app/Instrument.cpp
        src/chart/Chart.cpp
        src/exercise/ExerciseLibrary.cpp
        src/score/TakeScorer.cpp)

    target_include_directories(pr_score_tests PRIVATE src)
    target_compile_definitions(pr_score_tests PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_STANDALONE_APPLICATION=1)

    target_link_libraries(pr_score_tests
        PRIVATE
            juce::juce_core
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # Instrument profiles and the per-instrument exercises. Same pure-juce_core
    # reasoning as pr_score_tests: a profile whose range excludes its own default
    # root, or a drum chart written with a pitch reference, is exactly the kind
    # of plausible-looking wrongness only generated-output assertions catch.
    juce_add_console_app(pr_instrument_tests
        PRODUCT_NAME "pr_instrument_tests")

    target_sources(pr_instrument_tests PRIVATE
        tests/test_instruments.cpp
        src/app/Instrument.cpp
        src/app/StudentProfile.cpp
        src/app/VoiceType.cpp
        src/chart/Chart.cpp
        src/exercise/ExerciseDiagram.cpp
            src/exercise/ExerciseLibrary.cpp)

    target_include_directories(pr_instrument_tests PRIVATE src)

    target_compile_definitions(pr_instrument_tests PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_STANDALONE_APPLICATION=1)

    target_link_libraries(pr_instrument_tests
        PRIVATE
            juce::juce_core
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # BackingPlayer lifecycle. Drives the exact sequence that crashed the app
    # with 0xC0000094 on 2026-08-04: play, releaseResources(), then one more
    # audio callback. WITHOUT the fix this target does not fail, it CRASHES —
    # which is the correct signal for a divide-by-zero regression.
    juce_add_console_app(pr_backing_tests
        PRODUCT_NAME "pr_backing_tests")

    # The exercise renderers ride along here rather than in pr_score_tests
    # because they produce AUDIO, and juce_core alone cannot hold a buffer of it.
    # What is being tested is not the arithmetic but which DECK each sound lands
    # on — a decision that is silent when wrong.
    target_sources(pr_backing_tests PRIVATE
        tests/test_backing.cpp
        src/app/Instrument.cpp
        src/audio/BackingPlayer.cpp
        src/chart/Chart.cpp
        src/exercise/ExerciseAudio.cpp
        src/exercise/ExerciseLibrary.cpp)

    target_include_directories(pr_backing_tests PRIVATE src)

    target_compile_definitions(pr_backing_tests PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_STANDALONE_APPLICATION=1)

    target_link_libraries(pr_backing_tests
        PRIVATE
            juce::juce_audio_devices
            juce::juce_audio_formats
            juce::juce_graphics      # juce_audio_devices pulls in juce::Colours
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    # Offscreen render test. Renders the highway into a juce::Image and counts
    # pixels — the only automated check that catches "it computes correctly but
    # you cannot SEE it", which is exactly how the highway shipped blank: every
    # layer was tested and correct, and the child grid painted over all of it.
    juce_add_console_app(pr_render_tests
        PRODUCT_NAME "pr_render_tests")

    target_sources(pr_render_tests PRIVATE
        tests/test_render.cpp
        src/app/AppSettings.cpp         # library-root detection is tested here too
        src/app/Instrument.cpp          # AppSettings persists the instrument name
        src/app/VoiceType.cpp           # the range result screen names a voice type
        src/chart/Chart.cpp
        src/import/SongImporter.cpp
        src/score/TakeScorer.cpp        # the highway reads NoteScores to recolour notes
        src/ui/Theme.cpp
        src/ui/PracticeRoomLookAndFeel.cpp
        src/exercise/ExerciseDiagram.cpp
        src/exercise/ExerciseLibrary.cpp
        src/ui/ExerciseDiagramComponent.cpp
        src/ui/ImportOverlayComponent.cpp
        src/ui/NoteHighwayComponent.cpp
        src/ui/PianoKeyboardComponent.cpp
        src/ui/PitchLaneComponent.cpp
        src/ui/RangeResultOverlayComponent.cpp
        src/ui/TransportBarComponent.cpp)

    target_include_directories(pr_render_tests PRIVATE src)

    target_compile_definitions(pr_render_tests PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_STANDALONE_APPLICATION=1)

    target_link_libraries(pr_render_tests
        PRIVATE
            juce::juce_gui_basics
            juce::juce_audio_basics   # PitchLaneComponent names notes with MidiMessage
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags)

    juce_add_console_app(pr_integration_tests PRODUCT_NAME "pr_integration_tests")
    target_sources(pr_integration_tests PRIVATE tests/test_integration.cpp)
    target_include_directories(pr_integration_tests PRIVATE src)
    target_compile_definitions(pr_integration_tests PRIVATE
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
        JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(pr_integration_tests PRIVATE PracticeRoom
        juce::juce_audio_utils juce::juce_gui_extra juce::juce_dsp)

    # WORKING_DIRECTORY is the repo root: pr_chart_tests parses the real
    # songs/synth-demo/chart.json and pr_render_tests resolves the library root
    # by walking up from the executable, and both are happier started from here.
    foreach(runner pr_tests pr_chart_tests pr_score_tests pr_backing_tests pr_render_tests pr_instrument_tests pr_integration_tests)
        add_test(NAME ${runner}
                 COMMAND ${runner}
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(${runner} PROPERTIES
            ENVIRONMENT "PRACTICE_ROOM_DATA=${CMAKE_CURRENT_BINARY_DIR}/test-data/${runner}")
    endforeach()
endif()
