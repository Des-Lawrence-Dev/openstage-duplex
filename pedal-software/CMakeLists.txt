cmake_minimum_required(VERSION 3.16)
project(experimental_pedal VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(pedal_core STATIC
  src/core/types.cpp
  src/core/json.cpp
  src/audio/wav.cpp
  src/audio/offline.cpp
  src/audio/live_io.cpp
  src/audio/device_sim.cpp
  src/audio/device_none.cpp
  src/audio/device_coreaudio.cpp
  src/dsp/pitch.cpp
  src/plugin/clap_node.cpp
  src/control/tuner.cpp
  src/dsp/node.cpp
  src/dsp/nodes.cpp
  src/dsp/graph.cpp
  src/neural/wavenet.cpp
  src/neural/nam.cpp
  src/host/host_link.cpp
  src/engine/engine.cpp
  src/engine/budget.cpp
  src/engine/benchmark.cpp
  src/engine/thermal.cpp
  src/preset/preset.cpp
  src/control/state_bus.cpp
  src/control/host_bridge.cpp
  src/control/pedal.cpp
  src/ui/canvas.cpp
  src/ui/font_data.cpp
  src/ui/screen.cpp
  src/ui/http_ui.cpp
  src/ui/http_server.cpp
  src/ui/display.cpp
  src/ui/gesture.cpp
  src/hw/surface_protocol.cpp
  src/hw/expression.cpp
  src/hw/encoder.cpp
  src/hw/midi.cpp
  src/hw/midi_out.cpp
  src/hw/surface.cpp
  src/persist/atomic_file.cpp
  src/persist/settings.cpp
  src/persist/library.cpp
  src/ui/editor_api.cpp
  src/ui/editor_page.cpp
  src/host/host_server.cpp
  src/host/agent.cpp)
if(UNIX AND NOT APPLE)
  find_package(ALSA)
  if(ALSA_FOUND)
    target_sources(pedal_core PRIVATE src/audio/device_alsa.cpp)
    target_compile_definitions(pedal_core PUBLIC PEDAL_HAVE_ALSA)
    target_link_libraries(pedal_core PUBLIC ALSA::ALSA)
  endif()
endif()
target_include_directories(pedal_core PUBLIC src third_party/clap/include)
target_link_libraries(pedal_core PUBLIC ${CMAKE_DL_LIBS})
add_library(test_plugin MODULE tests/plugins/test_plugin.cpp)
set_target_properties(test_plugin PROPERTIES PREFIX "" SUFFIX ".clap")
target_include_directories(test_plugin PRIVATE third_party/clap/include)
target_compile_options(pedal_core PRIVATE -Wall -Wextra -Wpedantic)
find_package(Threads REQUIRED)
target_link_libraries(pedal_core PUBLIC Threads::Threads)
if(APPLE)
  target_link_libraries(pedal_core PUBLIC "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreFoundation")
endif()

add_executable(pedal_sim tools/pedal_sim.cpp)
target_link_libraries(pedal_sim PRIVATE pedal_core)

add_executable(pedal_render tools/pedal_render.cpp)
target_link_libraries(pedal_render PRIVATE pedal_core)

add_executable(pedal_ui tools/pedal_ui.cpp)
target_link_libraries(pedal_ui PRIVATE pedal_core)

add_executable(pedal_edit tools/pedal_edit.cpp)
target_link_libraries(pedal_edit PRIVATE pedal_core)

add_executable(pedal_live tools/pedal_live.cpp)
target_link_libraries(pedal_live PRIVATE pedal_core)

add_executable(pedal_agent tools/pedal_agent.cpp)
target_link_libraries(pedal_agent PRIVATE pedal_core)

add_executable(pedal_tests tests/test_main.cpp)
target_link_libraries(pedal_tests PRIVATE pedal_core)
target_compile_definitions(pedal_tests PRIVATE PEDAL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

enable_testing()
add_test(NAME pedal_tests COMMAND pedal_tests)

# Modular Pedal Library ("lib" node): every model in the library as a node
add_executable(lib_node_test tests/lib_node_test.cpp)
target_link_libraries(lib_node_test PRIVATE pedal_core)
target_include_directories(lib_node_test PRIVATE src/dsp/lib)
add_executable(preset_check tests/preset_check.cpp)
target_link_libraries(preset_check PRIVATE pedal_core)
target_include_directories(preset_check PRIVATE src/dsp/lib)
target_compile_definitions(preset_check PRIVATE PEDAL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME lib_node_test COMMAND lib_node_test)
add_test(NAME preset_check COMMAND preset_check WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME rig_presets COMMAND preset_check presets/clean_combo_rig.json presets/high_gain_rig.json presets/multi_fx_rack_i.json presets/studio_guitar_rack.json WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
