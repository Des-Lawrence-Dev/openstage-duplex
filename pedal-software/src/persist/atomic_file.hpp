#pragma once
// Crash-safe file writes and tolerant reads, for settings, set-lists and anything else kept on the pedal's SSD.
//
// writeFileAtomic: the new content goes to "<path>.tmp" in the same directory, is flushed and fsync'd, the old
// file (if any) is copied to "<path>.bak", then the temp file is renamed over the target and the directory is
// fsync'd. A power cut leaves either the old file or the new one, never half of each.
#include <string>

namespace pedal {

bool writeFileAtomic(const std::string& path, const std::string& text, std::string* err = nullptr, bool keepBackup = true);
bool readWholeFile(const std::string& path, std::string& out);

}  // namespace pedal
