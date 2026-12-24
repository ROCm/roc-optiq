// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_multinode_builder.h"

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

class SettingsManager;

/**
 * @brief File > New Multi-Node Trace. Collects the per-rank .db files of one
 * run, grouped by node folder, and writes an index.yaml manifest next to them
 * in the `rocpd package` format, which Optiq opens as one timeline. Nothing
 * outside the manifest is written, so the trace and project formats stay as
 * they are.
 */
class MultiNodeTraceDialog
{
public:
    using OpenFileCallback = std::function<void(const std::string& file_path)>;

    explicit MultiNodeTraceDialog(OpenFileCallback open_file);

    void Show();
    /**
     * @brief Opens the dialog holding the given files and folders. Used for a
     * multi-file drop: when every path is a file, the footer also offers to
     * open them as separate traces, which is what a drop did before.
     */
    void ShowWithPaths(const std::vector<std::string>& paths);
    // Adds dropped or picked files and folders while the dialog is showing.
    void AddPaths(const std::vector<std::string>& paths);
    bool IsOpen() const { return m_is_open; }
    void Render();

private:
    void RenderEmptyState(float height);
    void RenderTraceList(float height);
    void RenderTraceToolbar();
    void RenderTraceTable(float height);
    void RenderOutputPanel();
    void RenderFooter();

    void BrowseFolder();
    void BrowseFiles();
    void BrowseOutputFolder();

    // Re-derives the output folder, preview text and checks after any change.
    void Refresh();
    bool Save(bool open_after);
    void Close();

    std::string OutputPath() const;
    bool        MatchesFilter(const std::string& text) const;

    OpenFileCallback  m_open_file;
    MultiNodeTraceSet m_traces;

    bool m_should_open;
    bool m_is_open;
    bool m_manages_file_dialog;  // owns AppWindow's file dialog while open

    std::string m_output_directory;
    bool        m_output_directory_chosen;  // user picked it, stop following the files
    std::string m_output_name;
    std::string m_filter;
    // Folders the user collapsed in the list. Everything else shows expanded.
    std::set<std::string> m_collapsed_groups;

    // Derived by Refresh(), which runs on the next frame after m_dirty is set.
    std::string m_preview;
    std::string m_error;
    std::string m_warning;  // allowed, but probably not what the user meant
    bool        m_output_exists;
    bool        m_dirty;

    // Footer note about the last add, e.g. skipped files.
    std::string m_note;
    // Paths of a multi-file drop, kept for "Open Separately".
    std::vector<std::string> m_dropped_files;
};

}  // namespace View
}  // namespace RocProfVis
