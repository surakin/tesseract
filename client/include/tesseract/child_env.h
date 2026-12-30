#pragma once

// The environment for programs Tesseract starts. A manual or disabled proxy is
// applied by editing this process's proxy variables (call signalling reads
// them), and a manual one carries its password, so launched programs get the
// values Tesseract was started with instead.

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tesseract
{

/// Records the proxy variables as they are now. Call before the first change;
/// later calls do nothing.
void remember_launch_proxy_env();

/// True once the proxy variables differ from the recorded ones.
bool proxy_env_overridden();

#if defined(_WIN32)
// Windows never restores this process's variables to launch something: call
// signalling could connect in that moment and go out without the proxy.

/// The CreateProcessW environment block (pass CREATE_UNICODE_ENVIRONMENT) for a
/// child, or empty when it can simply inherit this process's environment.
std::wstring child_environment_block();

/// Opens a URL or file with its default program. While the proxy variables are
/// overridden, Explorer is asked to do it, so the program gets the desktop's
/// environment; false if that isn't possible.
bool shell_open(const std::wstring& target);
#else
/// This process's environment as "NAME=value" entries, with the recorded proxy
/// variables in place of the current ones.
std::vector<std::string> child_environment();
#endif

namespace detail
{
/// A double-null-terminated environment block of `entries` ("NAME=value"), with
/// each named variable replaced by its value, or removed when it has none.
std::wstring environment_block(
    const std::vector<std::wstring>& entries,
    const std::vector<std::pair<std::wstring, std::optional<std::wstring>>>& replacements);
} // namespace detail

} // namespace tesseract
