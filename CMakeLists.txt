# =============================================================================
# SYNWAVE - CMakeLists.txt
# Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
# GPL-3.0-or-later - see LICENSE
# =============================================================================
cmake_minimum_required(VERSION 3.22)
project(synwave_encoder VERSION 0.0.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  add_compile_options(/W4 /WX)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

enable_testing()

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
synwave_test(test_dabplus_superframe)
synwave_test(test_dab_pad)
target_compile_definitions(test_dab_pad PRIVATE SYNWAVE_ENCODER_EXAMPLE_PAD="${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/pad.conf")
