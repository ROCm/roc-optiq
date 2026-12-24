// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_multinode_builder.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <system_error>

namespace RocProfVis
{
namespace View
{

namespace fs = std::filesystem;

// A run folder is a few levels deep (run/host/pid/file.db). The limits keep an
// accidental drop of a home folder from walking the whole disk.
constexpr int      MULTINODE_MAX_SCAN_DEPTH   = 4;
constexpr uint32_t MULTINODE_MAX_SCAN_ENTRIES = 20000;

constexpr const char* MULTINODE_TRACE_EXTENSION = ".db";
constexpr const char* MULTINODE_TEMP_SUFFIX     = ".tmp";

static std::string
lower_copy(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

static fs::path
normalized_absolute(const fs::path& path)
{
    std::error_code ec;
    fs::path        absolute = fs::absolute(path, ec);
    if(ec)
    {
        absolute = path;
    }
    absolute = absolute.lexically_normal();
    if(!absolute.has_filename() && absolute.has_parent_path() &&
       absolute != absolute.root_path())
    {
        absolute = absolute.parent_path();
    }
    return absolute;
}

static bool
has_extension(const fs::path& path, const char* extension)
{
    return lower_copy(path.extension().string()) == extension;
}

static bool
is_manifest(const fs::path& path)
{
    return has_extension(path, ".yaml") || has_extension(path, ".yml");
}

static fs::path
common_directory(const fs::path& a, const fs::path& b)
{
    fs::path               common;
    fs::path::const_iterator it_a = a.begin();
    fs::path::const_iterator it_b = b.begin();
    while(it_a != a.end() && it_b != b.end() && *it_a == *it_b)
    {
        common /= *it_a;
        ++it_a;
        ++it_b;
    }
    return common;
}

// Plain YAML scalars are kept for ordinary paths, so the file reads like the
// one `rocpd package` writes. Anything else is single-quoted.
static std::string
yaml_scalar(const std::string& value)
{
    bool plain = !value.empty() && value.front() != '-';
    for(char c : value)
    {
        const bool safe = std::isalnum(static_cast<unsigned char>(c)) || c == '.' ||
                          c == '_' || c == '/' || c == '-';
        if(!safe)
        {
            plain = false;
            break;
        }
    }
    if(plain)
    {
        return value;
    }
    std::string quoted = "'";
    for(char c : value)
    {
        quoted += c;
        if(c == '\'')
        {
            quoted += '\'';
        }
    }
    quoted += "'";
    return quoted;
}

bool
multinode_natural_less(const std::string& a, const std::string& b)
{
    size_t i = 0;
    size_t j = 0;
    while(i < a.size() && j < b.size())
    {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[j]);
        if(std::isdigit(ca) && std::isdigit(cb))
        {
            while(i < a.size() && a[i] == '0')
            {
                i++;
            }
            while(j < b.size() && b[j] == '0')
            {
                j++;
            }
            size_t end_a = i;
            size_t end_b = j;
            while(end_a < a.size() && std::isdigit(static_cast<unsigned char>(a[end_a])))
            {
                end_a++;
            }
            while(end_b < b.size() && std::isdigit(static_cast<unsigned char>(b[end_b])))
            {
                end_b++;
            }
            if(end_a - i != end_b - j)
            {
                return end_a - i < end_b - j;
            }
            const int order = a.compare(i, end_a - i, b, j, end_b - j);
            if(order != 0)
            {
                return order < 0;
            }
            i = end_a;
            j = end_b;
        }
        else
        {
            const int la = std::tolower(ca);
            const int lb = std::tolower(cb);
            if(la != lb)
            {
                return la < lb;
            }
            i++;
            j++;
        }
    }
    if(i < a.size() || j < b.size())
    {
        return j < b.size();
    }
    return a < b;
}

multinode_add_result_t
MultiNodeTraceSet::AddPath(const std::string& path)
{
    multinode_add_result_t result;
    const fs::path         target = normalized_absolute(fs::path(path));
    std::error_code        ec;
    const fs::file_status  status = fs::status(target, ec);
    if(ec || !fs::exists(status))
    {
        result.missing++;
    }
    else if(fs::is_directory(status))
    {
        uint32_t                      visited = 0;
        fs::recursive_directory_iterator it(
            target, fs::directory_options::skip_permission_denied, ec);
        const fs::recursive_directory_iterator end;
        while(!ec && it != end)
        {
            if(++visited > MULTINODE_MAX_SCAN_ENTRIES)
            {
                result.truncated = true;
                break;
            }
            const fs::path entry_path = it->path();
            const bool     is_dir     = it->is_directory(ec);
            if(is_dir)
            {
                const std::string name = entry_path.filename().string();
                if(!name.empty() && name.front() == '.')
                {
                    it.disable_recursion_pending();
                }
                else if(it.depth() >= MULTINODE_MAX_SCAN_DEPTH)
                {
                    it.disable_recursion_pending();
                    result.truncated = true;
                }
            }
            else if(it->is_regular_file(ec))
            {
                if(has_extension(entry_path, MULTINODE_TRACE_EXTENSION))
                {
                    std::error_code size_ec;
                    const uintmax_t size = it->file_size(size_ec);
                    AddFile(entry_path.lexically_normal().string(),
                            size_ec ? 0 : static_cast<uint64_t>(size), result);
                }
                else if(it.depth() == 0 && is_manifest(entry_path))
                {
                    const std::string manifest = entry_path.lexically_normal().string();
                    if(std::find(m_manifests.begin(), m_manifests.end(), manifest) ==
                       m_manifests.end())
                    {
                        m_manifests.push_back(manifest);
                    }
                }
            }
            ec.clear();
            it.increment(ec);
        }
    }
    else if(has_extension(target, MULTINODE_TRACE_EXTENSION))
    {
        const uintmax_t size = fs::file_size(target, ec);
        AddFile(target.string(), ec ? 0 : static_cast<uint64_t>(size), result);
    }
    else
    {
        result.unsupported++;
    }
    Rebuild();
    return result;
}

void
MultiNodeTraceSet::AddFile(const std::string& path, uint64_t size_bytes,
                           multinode_add_result_t& result)
{
    const bool duplicate =
        std::any_of(m_files.begin(), m_files.end(),
                    [&](const multinode_trace_file_t& file) { return file.path == path; });
    if(duplicate)
    {
        result.duplicates++;
        return;
    }
    multinode_trace_file_t file;
    file.path       = path;
    file.file_name  = fs::path(path).filename().string();
    file.size_bytes = size_bytes;
    file.selected   = true;
    m_files.push_back(std::move(file));
    result.added++;
}

void
MultiNodeTraceSet::Remove(size_t index)
{
    if(index < m_files.size())
    {
        m_files.erase(m_files.begin() + static_cast<std::ptrdiff_t>(index));
        Rebuild();
    }
}

void
MultiNodeTraceSet::RemoveGroup(size_t group_index)
{
    if(group_index >= m_groups.size())
    {
        return;
    }
    const std::string directory = m_groups[group_index].directory;
    m_files.erase(std::remove_if(m_files.begin(), m_files.end(),
                                 [&](const multinode_trace_file_t& file) {
                                     return fs::path(file.path).parent_path().string() ==
                                            directory;
                                 }),
                  m_files.end());
    Rebuild();
}

void
MultiNodeTraceSet::Clear()
{
    m_files.clear();
    m_manifests.clear();
    Rebuild();
}

void
MultiNodeTraceSet::SetSelected(size_t index, bool selected)
{
    if(index < m_files.size())
    {
        m_files[index].selected = selected;
    }
}

void
MultiNodeTraceSet::SetGroupSelected(size_t group_index, bool selected)
{
    if(group_index < m_groups.size())
    {
        for(size_t index : m_groups[group_index].files)
        {
            m_files[index].selected = selected;
        }
    }
}

std::string
MultiNodeTraceSet::MixedRunsWarning() const
{
    const fs::path                     common(m_common_directory);
    std::map<std::string, std::string> run_by_tail;
    for(const multinode_trace_file_t& file : m_files)
    {
        if(!file.selected)
        {
            continue;
        }
        const fs::path relative = fs::path(file.path).lexically_relative(common);
        fs::path::const_iterator it = relative.begin();
        if(it == relative.end())
        {
            continue;
        }
        const std::string run = it->string();
        fs::path          tail;
        for(++it; it != relative.end(); ++it)
        {
            tail /= *it;
        }
        // A file directly inside the run folder has no node folder to compare.
        if(tail.empty() || !tail.has_parent_path())
        {
            continue;
        }
        const std::string key   = tail.generic_string();
        auto              found = run_by_tail.find(key);
        if(found != run_by_tail.end() && found->second != run)
        {
            return key + " is in both " + found->second + " and " + run +
                   ", which look like separate runs. A multi-node trace normally holds "
                   "one run.";
        }
        run_by_tail.emplace(key, run);
    }
    return std::string();
}

std::vector<std::string>
MultiNodeTraceSet::SelectedPaths() const
{
    std::vector<std::string> paths;
    for(const multinode_trace_file_t& file : m_files)
    {
        if(file.selected)
        {
            paths.push_back(file.path);
        }
    }
    return paths;
}

size_t
MultiNodeTraceSet::SelectedCount() const
{
    return static_cast<size_t>(
        std::count_if(m_files.begin(), m_files.end(),
                      [](const multinode_trace_file_t& file) { return file.selected; }));
}

size_t
MultiNodeTraceSet::SelectedGroupCount() const
{
    size_t count = 0;
    for(const multinode_trace_group_t& group : m_groups)
    {
        const bool any_selected =
            std::any_of(group.files.begin(), group.files.end(),
                        [&](size_t index) { return m_files[index].selected; });
        if(any_selected)
        {
            count++;
        }
    }
    return count;
}

uint64_t
MultiNodeTraceSet::SelectedBytes() const
{
    uint64_t total = 0;
    for(const multinode_trace_file_t& file : m_files)
    {
        if(file.selected)
        {
            total += file.size_bytes;
        }
    }
    return total;
}

void
MultiNodeTraceSet::Rebuild()
{
    std::sort(m_files.begin(), m_files.end(),
              [](const multinode_trace_file_t& a, const multinode_trace_file_t& b) {
                  const std::string dir_a = fs::path(a.path).parent_path().string();
                  const std::string dir_b = fs::path(b.path).parent_path().string();
                  if(dir_a != dir_b)
                  {
                      return multinode_natural_less(dir_a, dir_b);
                  }
                  return multinode_natural_less(a.file_name, b.file_name);
              });

    m_groups.clear();
    fs::path common;
    for(size_t i = 0; i < m_files.size(); i++)
    {
        const fs::path directory = fs::path(m_files[i].path).parent_path();
        common = (i == 0) ? directory : common_directory(common, directory);
        if(m_groups.empty() || m_groups.back().directory != directory.string())
        {
            multinode_trace_group_t group;
            group.directory = directory.string();
            m_groups.push_back(std::move(group));
        }
        m_groups.back().files.push_back(i);
    }
    m_common_directory = common.string();

    for(multinode_trace_group_t& group : m_groups)
    {
        const fs::path relative = fs::path(group.directory).lexically_relative(common);
        if(relative.empty() || relative == ".")
        {
            const std::string name = common.filename().string();
            group.label            = name.empty() ? common.string() : name;
        }
        else
        {
            group.label = relative.generic_string();
        }
    }
}

bool
build_multinode_manifest(const std::vector<std::string>& files,
                         const std::string& output_directory, std::string& yaml,
                         std::string& error)
{
    const fs::path base = normalized_absolute(fs::path(output_directory));
    std::string    entries;
    for(const std::string& file : files)
    {
        const fs::path relative = normalized_absolute(fs::path(file)).lexically_relative(base);
        if(relative.empty())
        {
            error = fs::path(file).filename().string() +
                    " can't be reached from the save folder with a relative path. "
                    "Save the manifest on the same drive as the traces.";
            return false;
        }
        entries += "    - " + yaml_scalar(relative.generic_string()) + "\n";
    }
    yaml = "# Written by ROCm Optiq. Opens the files below as one multi-node trace.\n"
           "# Paths are relative to this file.\n"
           "rocprofiler-sdk:\n"
           "  rocpd:\n"
           "    files:\n" +
           entries +
           "    path: .\n"
           "    rocpd_package_version: '1.0'\n";
    error.clear();
    return true;
}

bool
write_multinode_manifest(const std::string& output_path, const std::string& yaml,
                         std::string& error)
{
    const std::string temp_path = output_path + MULTINODE_TEMP_SUFFIX;
    {
        std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
        if(!out)
        {
            error = "Can't write to " + fs::path(output_path).parent_path().string() + ".";
            return false;
        }
        out << yaml;
        out.close();
        if(!out)
        {
            std::error_code ignored;
            fs::remove(temp_path, ignored);
            error = "Writing " + fs::path(output_path).filename().string() + " failed.";
            return false;
        }
    }
    std::error_code ec;
    fs::rename(temp_path, output_path, ec);
    if(ec)
    {
        std::error_code ignored;
        fs::remove(temp_path, ignored);
        error = "Couldn't save " + fs::path(output_path).filename().string() + ": " +
                ec.message() + ".";
        return false;
    }
    error.clear();
    return true;
}

}  // namespace View
}  // namespace RocProfVis
