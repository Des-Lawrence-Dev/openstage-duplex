#!/bin/sh
# Exercises the ALSA backend against a fake libasound (no sound card needed).
set -e
cd "$(dirname "$0")/.."
mkdir -p build
c++ -std=c++17 -O1 -g -pthread -DPEDAL_HAVE_ALSA -Itests/mock -Isrc tests/alsa_smoke.cpp tests/mock/alsa/fake_alsa.cpp src/audio/device_alsa.cpp -o build/alsa_smoke
./build/alsa_smoke
