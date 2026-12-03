#!/bin/sh
# Build without CMake (needs only a C++17 compiler):  ./build.sh   then   ./build/pedal_tests && ./build/pedal_sim
set -e
cd "$(dirname "$0")"
CXX="${CXX:-c++}"
mkdir -p build
SRC="src/core/types.cpp src/core/json.cpp src/audio/wav.cpp src/audio/offline.cpp src/audio/live_io.cpp src/audio/device_sim.cpp src/audio/device_none.cpp src/audio/device_coreaudio.cpp src/dsp/pitch.cpp src/control/tuner.cpp src/dsp/node.cpp src/dsp/nodes.cpp src/dsp/graph.cpp src/plugin/clap_node.cpp
     src/neural/wavenet.cpp src/neural/nam.cpp src/host/host_link.cpp src/engine/engine.cpp src/engine/budget.cpp src/engine/benchmark.cpp src/engine/thermal.cpp src/preset/preset.cpp
     src/control/state_bus.cpp src/control/host_bridge.cpp src/control/pedal.cpp src/ui/canvas.cpp src/ui/font_data.cpp src/ui/screen.cpp src/ui/http_ui.cpp src/ui/http_server.cpp src/ui/display.cpp src/ui/gesture.cpp src/hw/surface_protocol.cpp src/hw/expression.cpp src/hw/encoder.cpp src/hw/midi.cpp src/hw/midi_out.cpp src/hw/surface.cpp src/persist/atomic_file.cpp src/persist/settings.cpp src/persist/library.cpp src/ui/editor_api.cpp src/ui/editor_page.cpp src/host/host_server.cpp src/host/agent.cpp"
FLAGS="-std=c++17 -O3 -Wall -Wextra -Wpedantic -Isrc -Ithird_party/clap/include -pthread"
LIBS=""
[ "$(uname)" = "Linux" ] && LIBS="-ldl"
PLUGIN_FLAGS="-shared -fPIC"
[ "$(uname)" = "Darwin" ] && PLUGIN_FLAGS="-bundle -fPIC"
[ "$(uname)" = "Darwin" ] && LIBS="-framework CoreAudio -framework AudioToolbox -framework CoreFoundation"
if [ "$(uname)" = "Linux" ] && [ -f /usr/include/alsa/asoundlib.h -o -f /usr/local/include/alsa/asoundlib.h ] && [ -z "$NO_ALSA" ]; then
  SRC="$SRC src/audio/device_alsa.cpp"; FLAGS="$FLAGS -DPEDAL_HAVE_ALSA"; LIBS="$LIBS -lasound"; echo "ALSA backend: on"
else
  [ "$(uname)" = "Linux" ] && echo "ALSA backend: off (install libasound2-dev to enable)"
fi
# test plugin for the CLAP host tests (only the tests load it)
$CXX -std=c++17 -O2 -Wall -Wextra -Ithird_party/clap/include $PLUGIN_FLAGS tests/plugins/test_plugin.cpp -o build/test_plugin.clap || echo "note: test plugin did not build (only the CLAP host tests need it)"
$CXX $FLAGS $SRC tools/pedal_sim.cpp -o build/pedal_sim $LIBS
$CXX $FLAGS $SRC tools/pedal_render.cpp -o build/pedal_render $LIBS
$CXX $FLAGS $SRC tools/pedal_ui.cpp -o build/pedal_ui $LIBS
$CXX $FLAGS $SRC tools/pedal_edit.cpp -o build/pedal_edit $LIBS
$CXX $FLAGS $SRC tools/pedal_live.cpp -o build/pedal_live $LIBS
$CXX $FLAGS $SRC tools/pedal_agent.cpp -o build/pedal_agent $LIBS
$CXX $FLAGS -DPEDAL_SOURCE_DIR="\"$(pwd)\"" $SRC tests/test_main.cpp -o build/pedal_tests $LIBS
echo "built: build/pedal_sim build/pedal_render build/pedal_live build/pedal_agent build/pedal_ui build/pedal_edit build/pedal_tests"
