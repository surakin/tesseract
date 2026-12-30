#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace tesseract
{

/// Private scratch directory for attachments opened in an external app:
/// `<cache_dir()>/open-media`. Not created by this call.
std::filesystem::path open_media_dir();

/// A fresh path `<open_media_dir()>/<random>/<filename>` in a new private
/// directory, for a caller that writes the file itself. `filename` is checked
/// and fitted as for write_open_media_file.
std::optional<std::filesystem::path> new_open_media_path(const std::string& filename);

/// Writes `bytes` to `<open_media_dir()>/<random>/<filename>` (a fresh
/// subdirectory per call so the sender's exact file name survives without
/// collisions) and returns the path. The directories are created 0700 and the
/// file 0600 (POSIX). `filename` must already be sanitized — a name containing
/// a path separator is refused. Returns nullopt on any I/O error.
std::optional<std::filesystem::path> write_open_media_file(const std::string& filename,
                                                           const std::vector<std::uint8_t>& bytes);

/// Marks a file that came from someone else as downloaded (Mark-of-the-Web on
/// Windows, quarantine on macOS), so the OS warns before running it.
/// Best-effort; does nothing elsewhere.
void mark_as_downloaded(const std::filesystem::path& path);

/// Deletes everything under `open_media_dir()`. Best-effort: files an external
/// app still holds open (Windows) are skipped and swept on the next call.
void purge_open_media_dir();

/// Hands `path` to the OS default application (ShellExecute / `open` /
/// `xdg-open`). Refuses anything that is not a regular, non-symlink file
/// inside `open_media_dir()`. True only when the launch was dispatched.
bool open_local_file(const std::filesystem::path& path);

} // namespace tesseract
