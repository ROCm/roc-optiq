// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

// Default name of the manifest, the one `rocpd package` writes.
inline constexpr const char* MULTINODE_MANIFEST_NAME = "index.yaml";

struct multinode_trace_file_t
{
    std::string path;       // absolute, lexically normalized
    std::string file_name;
    uint64_t    size_bytes;
    bool        selected;
};

// Files that share a parent folder. rocprofv3 writes one folder per host
// (%hostname%), so a group is usually one node of the run.
struct multinode_trace_group_t
{
    std::string         label;      // folder relative to the common folder
    std::string         directory;  // absolute
    std::vector<size_t> files;      // indices into MultiNodeTraceSet::Files()
};

struct multinode_add_result_t
{
    uint32_t added       = 0;
    uint32_t duplicates  = 0;
    uint32_t unsupported = 0;  // not a .db file
    uint32_t missing     = 0;
    bool     truncated   = false;  // a folder scan hit its depth or entry limit
};

/**
 * @brief The traces picked for one multi-node manifest. Works on file system
 * paths only: trace contents are checked by the loader when the manifest opens.
 */
class MultiNodeTraceSet
{
public:
    /**
     * @brief Adds a .db file, or every .db file under a folder and its subfolders.
     * Manifests found at the top of an added folder are remembered, see Manifests().
     */
    multinode_add_result_t AddPath(const std::string& path);
    void                   Remove(size_t index);
    void                   RemoveGroup(size_t group_index);
    void                   Clear();

    void SetSelected(size_t index, bool selected);
    void SetGroupSelected(size_t group_index, bool selected);

    const std::vector<multinode_trace_file_t>&  Files() const { return m_files; }
    const std::vector<multinode_trace_group_t>& Groups() const { return m_groups; }
    // Existing .yaml/.yml files at the top of the added folders.
    const std::vector<std::string>& Manifests() const { return m_manifests; }
    // Deepest folder holding every file, the natural place for the manifest.
    const std::string& CommonDirectory() const { return m_common_directory; }

    /**
     * @brief Spots selections that span separate runs: the same node/rank file
     * name under two different top-level folders, as when two capture folders
     * of one job are added together.
     * @return A message naming the clash, or empty when none is found.
     */
    std::string MixedRunsWarning() const;

    std::vector<std::string> SelectedPaths() const;
    size_t                   SelectedCount() const;
    size_t                   SelectedGroupCount() const;
    uint64_t                 SelectedBytes() const;
    bool                     Empty() const { return m_files.empty(); }

private:
    void AddFile(const std::string& path, uint64_t size_bytes,
                 multinode_add_result_t& result);
    void Rebuild();

    std::vector<multinode_trace_file_t>  m_files;
    std::vector<multinode_trace_group_t> m_groups;
    std::vector<std::string>             m_manifests;
    std::string                          m_common_directory;
};

/**
 * @brief Compares strings so embedded numbers sort by value (rank_2 before rank_10).
 */
bool
multinode_natural_less(const std::string& a, const std::string& b);

/**
 * @brief Builds manifest text in the `rocpd package` format, with each file
 * relative to output_directory, since Optiq resolves entries against the
 * manifest's own folder.
 * @return false with error set when a file has no relative path from
 * output_directory (on Windows, a different drive).
 */
bool
build_multinode_manifest(const std::vector<std::string>& files,
                         const std::string& output_directory, std::string& yaml,
                         std::string& error);

/**
 * @brief Writes the manifest through a temporary file so a failed write never
 * leaves a truncated manifest behind.
 */
bool
write_multinode_manifest(const std::string& output_path, const std::string& yaml,
                         std::string& error);

}  // namespace View
}  // namespace RocProfVis
