#pragma once

// Which files of the crash directory to delete. Every launch leaves a file
// holding only the metadata header, so those are counted apart from real
// reports: launching must not push a report out.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace tesseract::detail
{

inline bool is_empty_crash_file(const std::filesystem::path& path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
    {
        return false;
    }
    const std::streamoff size = f.tellg();
    const std::streamoff n = std::min<std::streamoff>(size, 5);
    std::string tail(static_cast<std::size_t>(n), '\0');
    f.seekg(size - n);
    f.read(tail.data(), n);
    return tail.ends_with("---\n") || tail.ends_with("---\r\n");
}

inline std::vector<std::filesystem::path> crash_files_to_prune(const std::filesystem::path& dir,
                                                               std::size_t keep)
{
    std::error_code ec;
    std::vector<std::filesystem::directory_entry> reports;
    std::vector<std::filesystem::directory_entry> empties;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (entry.is_regular_file())
        {
            (is_empty_crash_file(entry.path()) ? empties : reports).push_back(entry);
        }
    }
    std::vector<std::filesystem::path> out;
    for (auto* group : {&reports, &empties})
    {
        std::sort(group->begin(), group->end(),
                  [](const auto& a, const auto& b)
                  {
                      return a.last_write_time() > b.last_write_time();
                  });
        for (std::size_t i = keep; i < group->size(); ++i)
        {
            out.push_back((*group)[i].path());
        }
    }
    return out;
}

} // namespace tesseract::detail
