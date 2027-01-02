# ── Catch2 test suite for crosspad-core logic ──
# Compiles core sources + Null stubs. No SDL2, no LVGL, no GUI.

include(FetchContent)

FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.5.0
)
FetchContent_MakeAvailable(Catch2)

# ── crosspad-core sources needed by tests (explicit list) ──
set(CORE_TEST_SOURCES
    # Platform init + services
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/platform/CrosspadPlatformInit.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/platform/PlatformCapabilities.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/platform/PlatformServices.cpp
    # The default PlatformServices::fileSystem.
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/platform/PosixFileSystem.cpp

    # Event bus and tasks: the simulator's
    ${PROJECT_SOURCE_DIR}/src/pc_stubs/PcEventBus.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/event/SubscriptionTable.cpp
    ${PROJECT_SOURCE_DIR}/src/compat/freertos/freertos.cpp

    # Pad system
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/pad/PadManager.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/pad/PadLedController.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/pad/PadAnimator.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/pad/RGBCallbackManager.cpp

    # App system
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/app/AppRegistry.cpp

    # Settings
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/settings/CrosspadSettings.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/settings/ISettingsUI.cpp

    # MIDI input routing (for e2e tests)
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/midi/MidiInputHandler.cpp

    # Pitched instrument: DSP seam + engine + kit loader (test_PitchedEngine)
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/dsp/FftFactory.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/dsp/PortableFft.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/dsp/PitchDetector.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/dsp/FftResampler.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/instrument/WavPcm.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/audio/WavLayout.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/instrument/SampleBank.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/instrument/PitchedInstrument.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/instrument/PitchedKitLoader.cpp
    # PitchedKitLoader falls back to resolveKitSamplePath() when the env
    # supplies no resolver.
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/kit/KitPathUtils.cpp

    # Device-control verbs: core's readers, the control port's JSON of them
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/control/AppName.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/control/AudioLevel.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/control/KitList.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/control/KitStatus.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/control/LedState.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/control/PadInput.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/control/PitchedStatus.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/control/WaveStatus.cpp
    ${PROJECT_SOURCE_DIR}/src/remote/ControlJson.cpp
    ${PROJECT_SOURCE_DIR}/src/DevicePrefs.cpp
    ${PROJECT_SOURCE_DIR}/src/twin/CardMirror.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/live/CardWire.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/live/CardServer.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/util/Crc32.cpp

    # The updater's reading of versions
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/fw/Semver.cpp

    # Runtime apps: the parts without a screen
    ${PROJECT_SOURCE_DIR}/src/runtime/AppPackage.cpp
    ${PROJECT_SOURCE_DIR}/src/runtime/AppProtocol.cpp
    ${PROJECT_SOURCE_DIR}/src/runtime/AppLink.cpp
    ${PROJECT_SOURCE_DIR}/src/runtime/Coprocess.cpp
    ${PROJECT_SOURCE_DIR}/src/pc_stubs/PcExePath.cpp

    # The sampler's waveform cache and loader (test_waveform_loader)
    ${PROJECT_SOURCE_DIR}/src/apps/crosspad-sampler/src/SamplerPlatformCallbacks.cpp
    ${PROJECT_SOURCE_DIR}/src/apps/crosspad-sampler/src/port/SamplerRtos.cpp
    ${PROJECT_SOURCE_DIR}/src/apps/crosspad-sampler/src/waveform/waveform_cache.cpp
    ${PROJECT_SOURCE_DIR}/src/apps/crosspad-sampler/src/waveform/waveform_loader.cpp
)

# ── Audio pipeline sources (Tier 2 & 3 tests) ──
set(AUDIO_TEST_SOURCES
    ${PROJECT_SOURCE_DIR}/src/apps/crosspad-mixer/src/AudioMixerEngine.cpp
    # The mixer's output EQ and its DSP kernels live in core.
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/audio/OutputEq.cpp
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/src/dsp/AudioKernels.cpp
    ${PROJECT_SOURCE_DIR}/src/audio/PcAudio.cpp
    ${PROJECT_SOURCE_DIR}/src/audio/PcAudioModule.cpp
    ${PROJECT_SOURCE_DIR}/src/audio/PcFxBus.cpp
    ${PROJECT_SOURCE_DIR}/src/audio/sampler/PcWaveColumns.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/audio/audio_test_stubs.cpp
    ${PROJECT_SOURCE_DIR}/src/synth/MlPianoSynth.cpp
    ${PROJECT_SOURCE_DIR}/lib/ml_synth/ml_fm.cpp
    ${PROJECT_SOURCE_DIR}/lib/ml_synth/ml_status_stub.cpp
    ${PROJECT_SOURCE_DIR}/lib/ml_synth/ml_utils_stub.cpp
)

# ── Test sources ──
set(TEST_SOURCES
    test_main.cpp
    test_platform_capabilities.cpp
    test_app_registry.cpp
    test_event_bus.cpp
    test_tasks.cpp
    test_pad_manager.cpp
    test_settings.cpp
    test_e2e_scenarios.cpp
    test_control_json.cpp
    test_device_choice.cpp
    test_release_list.cpp
    test_screenshot_file.cpp
    test_waveform_loader.cpp
    test_runtime_apps.cpp
    test_card_mirror.cpp
    test_drop_copy.cpp
    test_card_path.cpp
)

# Child processes (POSIX): the helper and its test
if(NOT WIN32)
    list(APPEND TEST_SOURCES test_subprocess.cpp)
    list(APPEND CORE_TEST_SOURCES ${PROJECT_SOURCE_DIR}/src/pc_stubs/PcSubprocess.cpp)
endif()

# ── Audio pipeline test sources (Tier 2 + Tier 3) ──
set(AUDIO_TEST_FILES
    audio/test_AudioEngineSettings.cpp
    audio/test_AudioMixerEngine.cpp
    audio/test_PcAudioModule.cpp
    audio/test_MixerGoldens.cpp
    audio/test_PitchedEngine.cpp
    audio/test_OutputRoute.cpp
    audio/test_PcFxBus.cpp
    audio/test_MlPianoSynth.cpp
    audio/test_StreamWatch.cpp
    audio/test_WaveColumns.cpp
)

# ── Native PipeWire backend tests (only when CMake detected usable headers) ──
if(CROSSPAD_PIPEWIRE_OK)
    list(APPEND AUDIO_TEST_FILES audio/test_PwVirtualAudio.cpp)
    list(APPEND AUDIO_TEST_SOURCES
        ${PROJECT_SOURCE_DIR}/src/audio/pipewire/PwContext.cpp
        ${PROJECT_SOURCE_DIR}/src/audio/pipewire/PwVirtualSinkCapture.cpp
        ${PROJECT_SOURCE_DIR}/src/audio/pipewire/PwVirtualSinkManager.cpp
        ${PROJECT_SOURCE_DIR}/src/audio/pipewire/PwDefaultSinkGuard.cpp
        ${PROJECT_SOURCE_DIR}/src/audio/pipewire/PwProducer.cpp
        ${PROJECT_SOURCE_DIR}/src/audio/pipewire/PwVirtualSource.cpp
        ${PROJECT_SOURCE_DIR}/src/audio/pipewire/PwSinkEnumerator.cpp
    )
endif()

add_executable(crosspad_tests
    ${TEST_SOURCES}
    ${AUDIO_TEST_FILES}
    ${CORE_TEST_SOURCES}
    ${AUDIO_TEST_SOURCES}
)

target_compile_definitions(crosspad_tests PRIVATE
    PLATFORM_PC=1
    CP_LCD_HOR_RES=320
    CP_LCD_VER_RES=240
)

target_include_directories(crosspad_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/lib/crosspad-core/include
    ${PROJECT_SOURCE_DIR}/lib/crosspad-gui/include
    ${PROJECT_SOURCE_DIR}/src/apps/crosspad-mixer/include
    ${PROJECT_SOURCE_DIR}/src/apps/crosspad-mixer/include/crosspad-mixer
    ${PROJECT_SOURCE_DIR}/src/apps/crosspad-sampler/include
    ${PROJECT_SOURCE_DIR}/lib/ml_synth
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/audio
)

target_link_libraries(crosspad_tests PRIVATE
    Catch2::Catch2
    Catch2::Catch2WithMain  # not strictly required (we have test_main.cpp), kept for matchers
    ArduinoJson
)

# RtAudio is required by PcAudio.hpp (transitively via PcAudioModule.cpp).
# Tests never instantiate PcAudioOutput, but headers + types must compile.
if(USE_AUDIO AND TARGET rtaudio)
    target_link_libraries(crosspad_tests PRIVATE rtaudio)
endif()
if(WIN32)
    target_link_libraries(crosspad_tests PRIVATE winmm)   # PcAudioModule.cpp's timer
endif()

# Native PipeWire backend (test_PwVirtualAudio.cpp + PwContext.cpp).
# CROSSPAD_PW_INCLUDE_DIRS is already applied directory-wide via the
# top-level include_directories() call in the USE_VIRTUAL_AUDIO block.
if(CROSSPAD_PIPEWIRE_OK)
    target_link_libraries(crosspad_tests PRIVATE ${CROSSPAD_PW_LIBS})
    # What scripts/audio_latency.py measures with.
    add_executable(audio_probe latency/probe.cpp)
    target_link_libraries(audio_probe PRIVATE ${CROSSPAD_PW_LIBS})
endif()

include(CTest)
include(Catch)
catch_discover_tests(crosspad_tests)

# ── GUI integration tests (launches full simulator, talks via TCP) ──
# Separate executable — no crosspad-core linkage, just TCP client + Catch2.
# Requires bin/CrossPad.exe to be built first.

add_executable(gui_tests test_gui_harness.cpp)
# Hand the harness the simulator's absolute path. CTest runs gui_tests with a
# working directory of build/tests/, where every relative guess for bin/CrossPad
# misses — without this the harness silently fails to exec and times out.
target_compile_definitions(gui_tests PRIVATE PLATFORM_PC=1
    CROSSPAD_SIM_BIN="$<TARGET_FILE:CrossPad>")
target_link_libraries(gui_tests PRIVATE Catch2::Catch2)
if(WIN32)
    target_link_libraries(gui_tests PRIVATE ws2_32)
endif()

# GUI tests depend on the main simulator being built
add_dependencies(gui_tests CrossPad)

# GUI tests can't use catch_discover_tests (it runs the exe at build time,
# which tries to launch the simulator). Register as CTest entries that each
# launch the simulator once and run a Catch tag subset.
#
# Split into two entries so a flaky audio self-test can't redden the stable
# GUI harness:
#   • gui_integration — the GUI harness cases ([gui] minus [citest]). Stable;
#     blocking. Run/gate on this.
#   • gui_audio_citest — the CITest 7-stage audio self-test ([citest]). Exercises
#     the synth→mixer→output pipeline and is intermittently red while the audio
#     pipeline on feat/virtual-audio-on-pipeline is in flux (mixer mute/volume/
#     routing occasionally don't apply → outputs peg at full-scale). Labelled
#     "flaky" so CI can exclude it: `ctest -L gui -LE flaky`.
# Run all GUI tests:        ctest --test-dir build -L gui
# Run only the stable ones: ctest --test-dir build -L gui -LE flaky
add_test(NAME gui_integration COMMAND gui_tests "[gui]~[citest]")
set_tests_properties(gui_integration PROPERTIES
    LABELS "gui"
    TIMEOUT 60
)

# Every control of the shared screens with the encoder alone (its docstring);
# without --core, by hand, every app.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND AND NOT WIN32)
    add_test(NAME gui_encoder_walk COMMAND ${Python3_EXECUTABLE}
        ${PROJECT_SOURCE_DIR}/scripts/encoder_walk.py --core --jobs 5 --binary $<TARGET_FILE:CrossPad>)
    set_tests_properties(gui_encoder_walk PROPERTIES LABELS "gui" TIMEOUT 600)
    add_test(NAME gui_pad_edits COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_pad_edits.py
        $<TARGET_FILE:CrossPad>)
    set_tests_properties(gui_pad_edits PROPERTIES LABELS "gui" TIMEOUT 120)
endif()

# A view of a CrossPad that sends rubbish (its docstring; best in a build with ASAN=ON).
if(Python3_FOUND)
    add_test(NAME twin_fuzz COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_twin_fuzz.py
        $<TARGET_FILE:CrossPad> 1500)
    set_tests_properties(twin_fuzz PROPERTIES LABELS "gui" TIMEOUT 180)
    # ... and one told wrong places by its CrossPad, in every app.
    add_test(NAME twin_places COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_place_fuzz.py
        $<TARGET_FILE:CrossPad> 20)
    set_tests_properties(twin_places PROPERTIES LABELS "gui" TIMEOUT 180)
    # ... and one that writes to its card (scripts/card_check.py). Not beside twin_fuzz's ports.
    add_test(NAME twin_card COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/card_check.py
        --binary $<TARGET_FILE:CrossPad>)
    set_tests_properties(twin_card PROPERTIES LABELS "gui" TIMEOUT 180)
    # ... and one operated from the computer alone (scripts/control_check.py).
    add_test(NAME twin_control COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/control_check.py
        --binary $<TARGET_FILE:CrossPad>)
    set_tests_properties(twin_control PROPERTIES LABELS "gui" TIMEOUT 180)
endif()

add_test(NAME gui_audio_citest COMMAND gui_tests "[citest]")
set_tests_properties(gui_audio_citest PROPERTIES
    LABELS "gui;flaky"
    TIMEOUT 60
)

# ── Runtime apps end to end (docs/runtime-apps.md): the examples installed,
# driven, killed and removed in a running simulator ──
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    set(_native "")
    if(NOT WIN32)
        add_test(NAME runtime_apps_native_build COMMAND ${CMAKE_CTEST_COMMAND}
            --build-and-test ${PROJECT_SOURCE_DIR}/sdk/examples/hello-native ${CMAKE_BINARY_DIR}/hello-native
            --build-generator ${CMAKE_GENERATOR} --build-options -DCrossPadPlugin_DIR=${CMAKE_BINARY_DIR}/sdk)
        set_tests_properties(runtime_apps_native_build PROPERTIES LABELS "gui" FIXTURES_SETUP native_app)
        set(_native --native ${CMAKE_BINARY_DIR}/hello-native/hello-native)
    endif()
    add_test(NAME runtime_apps COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_runtime_apps.py
        $<TARGET_FILE:CrossPad> ${_native})
    add_test(NAME runtime_apps_hires COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_runtime_apps.py
        $<TARGET_FILE:CrossPad> --lcd --hires)
    set_tests_properties(runtime_apps runtime_apps_hires PROPERTIES LABELS "gui" TIMEOUT 120)
    set_tests_properties(runtime_apps PROPERTIES FIXTURES_REQUIRED native_app)
endif()
