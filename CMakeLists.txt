cmake_minimum_required(VERSION 3.16)

project(voicechanger LANGUAGES CXX)

# VS Code's C/C++ extension can use this for the native test sources. The firmware
# template uses the Teensy fallback configuration in .vscode/c_cpp_properties.json.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)

option(VOICECHANGER_ENABLE_SANITIZERS
       "Build host targets with AddressSanitizer and UndefinedBehaviorSanitizer"
       OFF)

option(VOICECHANGER_BUILD_BENCHMARKS
       "Build host-side DSP microbenchmarks"
       OFF)

option(VOICECHANGER_BUILD_AUDIO_RENDERER
       "Build the host tool that renders the checked-in audio examples"
       ON)

add_library(voicechanger_common_headers INTERFACE)
target_include_directories(
  voicechanger_common_headers
  INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/libraries/VoiceChangerCommon/src)

function(voicechanger_configure_native_target target)
  target_include_directories(
    ${target}
    PRIVATE
      tests/support
      src
      ${ARGN})

  target_compile_features(${target} PRIVATE cxx_std_17)
  target_link_libraries(${target} PRIVATE voicechanger_common_headers)

  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(
      ${target}
      PRIVATE -Wall -Wextra -Wpedantic -Werror)

    if(VOICECHANGER_ENABLE_SANITIZERS)
      target_compile_options(
        ${target}
        PRIVATE
          -fno-omit-frame-pointer
          -fsanitize=address,undefined,float-cast-overflow)
      target_link_options(
        ${target}
        PRIVATE
          -fno-omit-frame-pointer
          -fsanitize=address,undefined,float-cast-overflow)
    endif()
  endif()
endfunction()

# Match WebAssembly rounding in the pitch shifter and its FFT. Fused
# multiply-adds can cause the phase to drift between the two previews.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  set_property(
    SOURCE src/PitchShiftFFT.cpp tests/support/cmsis_fft_stub.cpp
    APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)
endif()

if(VOICECHANGER_BUILD_AUDIO_RENDERER)
  find_program(UV_EXECUTABLE uv)
  if(NOT UV_EXECUTABLE)
    message(FATAL_ERROR
      "Install uv to build the audio renderer or set -DVOICECHANGER_BUILD_AUDIO_RENDERER=OFF")
  endif()
  set(uv_run "${UV_EXECUTABLE}" run --locked)
  set(preset_header "${CMAKE_CURRENT_BINARY_DIR}/VoicePresets.h")
  set(demo_header "${CMAKE_CURRENT_BINARY_DIR}/DemoPresets.h")
  # Scan on each build so removed presets cannot survive in the renderer.
  # The generator only rewrites the header if the contents change.
  add_custom_target(
    voice_presets
    COMMAND ${uv_run} -m voicechanger.presets ${preset_header}
    COMMAND ${uv_run} -m voicechanger.presets --demos ${demo_header}
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    BYPRODUCTS ${preset_header} ${demo_header} "${CMAKE_CURRENT_BINARY_DIR}/PreverbTables.h"
    VERBATIM)
  add_library(voice_processors STATIC
    src/PitchShiftFFT.cpp
    src/StereoChorus.cpp
    src/Vocoder.cpp
    tests/support/cmsis_fft_stub.cpp)
  voicechanger_configure_native_target(voice_processors)

  function(voicechanger_generated_target target)
    add_executable(${target} ${ARGN})
    add_dependencies(${target} voice_presets)
    target_link_libraries(${target} PRIVATE voice_processors)
    voicechanger_configure_native_target(
      ${target} tools ${CMAKE_CURRENT_BINARY_DIR})
  endfunction()

  voicechanger_generated_target(audio_example_renderer
    tools/WavFile.cpp tools/render_audio_examples.cpp)
endif()

if(BUILD_TESTING)
  add_executable(
    common_tests
    tests/test_common.cpp)

  voicechanger_configure_native_target(common_tests)

  add_test(NAME common_tests COMMAND common_tests)
  set_tests_properties(
    common_tests
    PROPERTIES
      TIMEOUT 60)

  add_executable(
    pitch_shift_tests
    src/PitchShiftFFT.cpp
    tests/support/cmsis_fft_stub.cpp
    tests/test_pitch_shift.cpp)

  # The support directory supplies host implementations of the Teensy APIs.
  # Keeping PitchShiftFFT.cpp in this target means the tests exercise the same
  # implementation that is compiled into the Arduino sketch.
  voicechanger_configure_native_target(pitch_shift_tests)

  add_test(NAME pitch_shift_tests COMMAND pitch_shift_tests)
  set_tests_properties(
    pitch_shift_tests
    PROPERTIES
      TIMEOUT 60)

  add_executable(
    chorus_tests
    src/StereoChorus.cpp
    tests/support/cmsis_fft_stub.cpp
    tests/test_chorus.cpp)

  # Exercise the production chorus through the same AudioStream update method
  # used on the Teensy, including its second-block allocation path.
  voicechanger_configure_native_target(chorus_tests)

  add_test(NAME chorus_tests COMMAND chorus_tests)
  set_tests_properties(
    chorus_tests
    PROPERTIES
      TIMEOUT 60)

  add_executable(
    vocoder_tests
    src/Vocoder.cpp
    tests/support/cmsis_fft_stub.cpp
    tests/test_vocoder.cpp)

  # Exercise the production vocoder, including its internally generated
  # carrier and block-to-STFT buffering, through AudioStream::update().
  voicechanger_configure_native_target(vocoder_tests)
  target_compile_definitions(vocoder_tests PRIVATE VOICECHANGER_COUNT_FFT)

  add_test(NAME vocoder_tests COMMAND vocoder_tests)
  set_tests_properties(
    vocoder_tests
    PROPERTIES
      TIMEOUT 60)

  foreach(test IN ITEMS voice_control microphone_gate speech_analysis
                        voice_effects voice_pipeline tone_effects
                        delay_effects pitch_effects spectral_effects)
    add_executable(${test}_tests tests/test_${test}.cpp)
    voicechanger_configure_native_target(${test}_tests)
    add_test(NAME ${test}_tests COMMAND ${test}_tests)
  endforeach()
  target_sources(pitch_effects_tests PRIVATE
    src/PitchShiftFFT.cpp tests/support/cmsis_fft_stub.cpp)
  target_sources(spectral_effects_tests PRIVATE tests/support/cmsis_fft_stub.cpp)
  target_sources(voice_pipeline_tests PRIVATE tests/support/cmsis_fft_stub.cpp)

  if(VOICECHANGER_BUILD_AUDIO_RENDERER)
    voicechanger_generated_target(preverb_tests tests/test_preverb.cpp)
    add_test(NAME preverb_tests COMMAND preverb_tests)
    set_tests_properties(preverb_tests PROPERTIES TIMEOUT 60)

    voicechanger_generated_target(stock_audio_tests tests/test_stock_audio.cpp)
    add_test(NAME stock_audio_tests COMMAND stock_audio_tests)
    set_tests_properties(stock_audio_tests PROPERTIES TIMEOUT 180)

    add_test(
      NAME stock_voices
      COMMAND
        ${CMAKE_COMMAND} -E env
        "VOICECHANGER_RENDERER=$<TARGET_FILE:audio_example_renderer>"
        ${uv_run} -m unittest tests.test_voices tests.test_pipeline
        tests.test_pitch tests.test_tone tests.test_delay
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(stock_voices PROPERTIES TIMEOUT 180)

    add_test(
      NAME audio_examples_current
      COMMAND
        ${uv_run} python ci/check-audio-examples.py
        --renderer $<TARGET_FILE:audio_example_renderer>
        --audio-dir docs/audio
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(
      audio_examples_current
      PROPERTIES
        TIMEOUT 180)
  endif()
endif()

if(VOICECHANGER_BUILD_BENCHMARKS)
  add_executable(
    pitch_shift_benchmark
    src/PitchShiftFFT.cpp
    tests/support/cmsis_fft_stub.cpp
    benchmarks/benchmark_pitch_shift.cpp)

  voicechanger_configure_native_target(pitch_shift_benchmark)

  if(BUILD_TESTING)
    foreach(path IN ITEMS voice layer)
      add_test(
        NAME pitch_benchmark_${path}
        COMMAND pitch_shift_benchmark --path ${path} --blocks 64 --repetitions 1 --warmups 1)
    endforeach()
  endif()

  if(VOICECHANGER_BUILD_AUDIO_RENDERER)
    voicechanger_generated_target(stock_voice_benchmark
      benchmarks/benchmark_stock_voices.cpp tools/WavFile.cpp)

    if(BUILD_TESTING)
      add_test(
        NAME stock_voice_benchmark_smoke
        COMMAND stock_voice_benchmark ${CMAKE_CURRENT_SOURCE_DIR}/docs/audio/source.wav foundry chorus)
      set_tests_properties(stock_voice_benchmark_smoke PROPERTIES TIMEOUT 60)
    endif()
  endif()
endif()
