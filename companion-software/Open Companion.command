#!/bin/bash
# Starts the pedal editor server (if built) and opens the Companion editor in your browser.
cd "$(dirname "$0")"
BIN=$(ls cbuild/pedal_edit build/pedal_edit 2>/dev/null | head -1)
if [ -n "$BIN" ]; then
  (curl -s http://127.0.0.1:8090/api/presets >/dev/null 2>&1) || ("$BIN" --dir presets --assets . --port 8090 >/tmp/pedal_edit.log 2>&1 &)
  sleep 1; open "http://127.0.0.1:8090/companion/index.html"
else
  echo "pedal_edit not built yet - opening Companion in standalone mode."; open companion/index.html
fi
