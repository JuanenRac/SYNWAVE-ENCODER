# =============================================================================
# SYNWAVE - CMakeLists.txt
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
cmake_minimum_required(VERSION 3.22)
project(synwave_encoder VERSION 0.0.7 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  add_compile_options(/W4 /WX)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

enable_testing()

# The AAC LC encoder of SYNWAVE's own. AAC may be covered by patents (docs/CODEC_STAGES.md): switch it off to build without it.
option(SYNWAVE_AAC_ENCODER "Build the AAC encoder into the service" ON)
if(NOT SYNWAVE_AAC_ENCODER)
  add_compile_definitions(SYNWAVE_NO_AAC_ENCODER)
endif()

# Converting pictures for the slideshow (include/synwave/slide_fit.hpp) needs libjpeg and libpng. Without them, or with the
# option off, the programs build all the same and leave pictures as they are.
option(SYNWAVE_SLIDE_FIT "Convert slideshow pictures with libjpeg and libpng when they are installed" ON)
find_package(Threads REQUIRED)
link_libraries(Threads::Threads)
if(SYNWAVE_SLIDE_FIT)
  find_package(JPEG)
  find_package(PNG)
  if(JPEG_FOUND AND PNG_FOUND)
    add_compile_definitions(SYNWAVE_SLIDE_FIT)
    link_libraries(JPEG::JPEG PNG::PNG)
  endif()
endif()

function(synwave_test name)
  add_executable(${name} tests/${name}.cpp)
  target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  add_test(NAME ${name} COMMAND ${name})
endfunction()

synwave_test(test_codec_registry)
synwave_test(test_audio_input)
synwave_test(test_preemphasis)
synwave_test(test_encoder_config)
target_compile_definitions(test_encoder_config PRIVATE SYNWAVE_ENCODER_EXAMPLE_CONF="${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/encoder.conf")
synwave_test(test_dab_model)
target_compile_definitions(test_dab_model PRIVATE SYNWAVE_ENCODER_EXAMPLE_ENSEMBLE="${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/ensemble.conf")
synwave_test(test_codec_limits)
synwave_test(test_codec)
target_compile_definitions(test_codec PRIVATE SYNWAVE_ENCODER_EXAMPLE_CODEC="${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/codec.conf")
synwave_test(test_front_end_limits)
synwave_test(test_dab_limits)

# The inner loops of the codecs are written to be turned into vector instructions, which GCC and Clang do at -O3; the flag
# that lets square roots and the like be instructions changes no result (nothing here reads errno after them).
if(NOT MSVC)
  set(SYNWAVE_CODEC_OPTIMISE -O3 -fno-math-errno)
endif()

# The FM audio processor. Its tests run a good deal of audio, so they are optimised even in a Debug build.
synwave_test(test_processor_filters)
synwave_test(test_processor_settings)
target_compile_definitions(test_processor_settings PRIVATE SYNWAVE_ENCODER_EXAMPLES="${CMAKE_CURRENT_SOURCE_DIR}/docs/examples")
synwave_test(test_fm_processor)

add_executable(processor_sim tools/processor_sim.cpp)
target_include_directories(processor_sim PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
if(NOT MSVC)
  foreach(target test_processor_filters test_fm_processor processor_sim)
    target_compile_options(${target} PRIVATE -O2)
  endforeach()
endif()
add_test(NAME processor_sim
         COMMAND processor_sim --station "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/processor.conf"
                 --preset "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/presets/talk-music.preset" --signal bursts --seconds 2)
synwave_test(test_dabplus_superframe)
synwave_test(test_dab_pad)
target_compile_definitions(test_dab_pad PRIVATE SYNWAVE_ENCODER_EXAMPLE_PAD="${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/pad.conf")
synwave_test(test_aac_stages)
synwave_test(test_aac_encoder)
synwave_test(test_sbr_encoder)
synwave_test(test_ps_encoder)
synwave_test(test_coding_tools)
# Classic DAB audio: the Layer II encoder and its offline tool.
synwave_test(test_mp2_encoder)
add_executable(synwave-mp2enc tools/synwave_mp2enc.cpp)
target_include_directories(synwave-mp2enc PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
add_executable(synwave-aacenc tools/synwave_aacenc.cpp)
target_include_directories(synwave-aacenc PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
if(NOT MSVC)
  target_compile_options(synwave-aacenc PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
  target_compile_options(test_aac_encoder PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
  target_compile_options(test_sbr_encoder PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
  target_compile_options(test_ps_encoder PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
  target_compile_options(test_coding_tools PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
  target_compile_options(synwave-mp2enc PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
  target_compile_options(test_mp2_encoder PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
endif()
synwave_test(test_external_encoder)
target_compile_definitions(test_external_encoder PRIVATE
  SYNWAVE_ENCODER_EXAMPLE_EXTERNAL="${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/external_encoder.conf" SYNWAVE_CMAKE_COMMAND="${CMAKE_COMMAND}")

# The service (tools/synwave_encoderd.cpp) and its tests. The processor runs in it, so it is optimised too.
add_executable(synwave-encoderd tools/synwave_encoderd.cpp)
target_include_directories(synwave-encoderd PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
synwave_test(test_mot)
synwave_test(test_slide_fit)
synwave_test(test_service)
synwave_test(test_stream_input)
# Live inputs, drift compensation, levels, EDI outputs, label and picture handling.
synwave_test(test_live_inputs)
add_test(NAME encoderd_example
         COMMAND synwave-encoderd --config "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/encoderd.conf" --check)
if(NOT MSVC)
  target_compile_options(synwave-encoderd PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
  target_compile_options(test_service PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
  target_compile_options(test_live_inputs PRIVATE ${SYNWAVE_CODEC_OPTIMISE})
endif()
if(WIN32)
  target_link_libraries(synwave-encoderd PRIVATE ws2_32)
  target_link_libraries(test_service PRIVATE ws2_32)
  target_link_libraries(test_stream_input PRIVATE ws2_32)
  target_link_libraries(test_live_inputs PRIVATE ws2_32)
endif()

# Files of one sub-channel: DAB+ super frames from opaque access units and the frame layer of DAB audio.
synwave_test(test_dab_frames)
synwave_test(test_pad_source)
add_executable(synwave-dabframes tools/synwave_dabframes.cpp)
target_include_directories(synwave-dabframes PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
add_test(NAME dabframes_test_units COMMAND synwave-dabframes test-units --bitrate 64 --superframes 4 --out units.bin)
add_test(NAME dabframes_pack COMMAND synwave-dabframes pack --bitrate 64 --in units.bin --out units.dabp)
add_test(NAME dabframes_check COMMAND synwave-dabframes check --bitrate 64 --in units.dabp)
add_test(NAME dabframes_mp2_test COMMAND synwave-dabframes mp2-test --bitrate 48 --mono --frames 5 --out test.mp2)
add_test(NAME dabframes_mp2_check COMMAND synwave-dabframes mp2-check --bitrate 48 --in test.mp2)
set_tests_properties(dabframes_pack PROPERTIES DEPENDS dabframes_test_units)
set_tests_properties(dabframes_check PROPERTIES DEPENDS dabframes_pack)
set_tests_properties(dabframes_mp2_check PROPERTIES DEPENDS dabframes_mp2_test)
add_test(NAME dabframes_sbr_rule COMMAND synwave-dabframes silence --bitrate 48 --sbr off --superframes 1 --out rule.dabp)
set_tests_properties(dabframes_sbr_rule PROPERTIES WILL_FAIL TRUE)
# Super frames with the dynamic label of a metadata file, and coded units that leave room for it.
add_test(NAME dabframes_silence_pad
         COMMAND synwave-dabframes silence --bitrate 64 --superframes 20 --pad "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/pad.conf"
                 --metadata "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/now_playing.txt" --out silence.dabp)
add_test(NAME dabframes_room_units COMMAND synwave-dabframes test-units --bitrate 64 --superframes 4 --room 22 --out room.bin)
add_test(NAME dabframes_pack_pad
         COMMAND synwave-dabframes pack --bitrate 64 --in room.bin --metadata "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/now_playing.txt"
                 --out room.dabp)
set_tests_properties(dabframes_pack_pad PROPERTIES DEPENDS dabframes_room_units)
