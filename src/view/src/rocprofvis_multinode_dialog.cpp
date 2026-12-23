// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_multinode_dialog.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "icons/rocprovfis_icon_defines.h"
#include "rocprofvis_appwindow.h"
#include "rocprofvis_font_manager.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_utils.h"
#include "widgets/rocprofvis_gui_helpers.h"
#include "widgets/rocprofvis_notification_manager.h"
#include "widgets/rocprofvis_widget.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <filesystem>
#include <system_error>

namespace RocProfVis
{
namespace View
{

namespace fs = std::filesystem;

constexpr const char* MULTINODE_DIALOG_NAME = "New Multi-Node Trace##_multinode_dialog";
constexpr float       MULTINODE_DIALOG_WIDTH       = 1060.0f;
constexpr float       MULTINODE_DIALOG_HEIGHT      = 680.0f;
constexpr float       MULTINODE_DIALOG_MIN_WIDTH   = 760.0f;
constexpr float       MULTINODE_DIALOG_MIN_HEIGHT  = 500.0f;
constexpr float       MULTINODE_OUTPUT_WIDTH_EM    = 24.0f;
constexpr float       MULTINODE_EMPTY_ICON_SCALE   = 3.0f;
constexpr float       MULTINODE_EMPTY_TEXT_WIDTH_EM = 26.0f;
constexpr float       MULTINODE_PREVIEW_MIN_LINES  = 4.0f;
constexpr float       MULTINODE_FILTER_WIDTH_EM    = 13.0f;
constexpr size_t      MULTINODE_MIN_TRACES         = 2;
constexpr const char* MULTINODE_MANIFEST_EXTENSION = ".yaml";

static std::string
trimmed(const std::string& text)
{
    const size_t first = text.find_first_not_of(" \t");
    if(first == std::string::npos)
    {
        return std::string();
    }
    const size_t last = text.find_last_not_of(" \t");
    return text.substr(first, last - first + 1);
}

static bool
contains_ignore_case(const std::string& text, const std::string& needle)
{
    return std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                       [](char a, char b) {
                           return std::tolower(static_cast<unsigned char>(a)) ==
                                  std::tolower(static_cast<unsigned char>(b));
                       }) != text.end();
}

static std::string
count_label(size_t count, const char* singular, const char* plural)
{
    return std::to_string(count) + " " + (count == 1 ? singular : plural);
}

// The modal is sized by the dialog, so its cards need an explicit height, which
// BeginPanelCard (auto-height) can't give. Same look otherwise.
static void
begin_sized_card(const char* id, ImVec2 size, SettingsManager& settings)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, settings.GetColor(Colors::kBgPanel));
    ImGui::PushStyleColor(ImGuiCol_Border, settings.GetColor(Colors::kPanelBorderSubtle));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, PANEL_CARD_ROUNDING);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        settings.GetDefaultStyle().WindowPadding);
    ImGui::BeginChild(id, size, ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
}

static void
end_sized_card()
{
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

static void
dim_text_wrapped(SettingsManager& settings, const char* text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kTextDim));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

static void
card_title(SettingsManager& settings, const char* icon, const char* title)
{
    PanelIcon(icon, Colors::kAccent, &settings);
    ImGui::SameLine();
    ImGui::TextUnformatted(title);
}

// Icon plus wrapped message, for the checks under the output fields.
static void
status_line(SettingsManager& settings, const char* icon, Colors color, const char* text)
{
    PanelIcon(icon, color, &settings);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(color));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

MultiNodeTraceDialog::MultiNodeTraceDialog(OpenFileCallback open_file)
: m_open_file(std::move(open_file))
, m_should_open(false)
, m_is_open(false)
, m_manages_file_dialog(false)
, m_output_directory_chosen(false)
, m_output_name(MULTINODE_MANIFEST_NAME)
, m_output_exists(false)
, m_dirty(true)
{}

void
MultiNodeTraceDialog::Show()
{
    m_traces.Clear();
    m_output_directory.clear();
    m_output_directory_chosen = false;
    m_output_name             = MULTINODE_MANIFEST_NAME;
    m_filter.clear();
    m_collapsed_groups.clear();
    m_note.clear();
    m_dropped_files.clear();
    m_dirty       = true;
    m_should_open = true;
    m_is_open     = true;
}

void
MultiNodeTraceDialog::ShowWithPaths(const std::vector<std::string>& paths)
{
    Show();
    AddPaths(paths);
    const bool all_files = std::all_of(paths.begin(), paths.end(), [](const std::string& p) {
        std::error_code ec;
        return fs::is_regular_file(p, ec);
    });
    if(all_files)
    {
        m_dropped_files = paths;
    }
}

void
MultiNodeTraceDialog::AddPaths(const std::vector<std::string>& paths)
{
    multinode_add_result_t total;
    for(const std::string& path : paths)
    {
        const multinode_add_result_t result = m_traces.AddPath(path);
        total.added += result.added;
        total.duplicates += result.duplicates;
        total.unsupported += result.unsupported;
        total.missing += result.missing;
        total.truncated = total.truncated || result.truncated;
    }

    std::string note;
    if(total.added > 0)
    {
        note = "Added " + count_label(total.added, "trace.", "traces.");
    }
    else if(total.unsupported == 0 && total.missing == 0 && total.duplicates == 0)
    {
        note = "No .db traces found there.";
    }
    if(total.unsupported > 0)
    {
        note += (note.empty() ? "" : " ") + std::string("Skipped ") +
                count_label(total.unsupported, "file that isn't a .db trace.",
                            "files that aren't .db traces.");
    }
    if(total.duplicates > 0)
    {
        note += (note.empty() ? "" : " ") +
                count_label(total.duplicates, "trace was", "traces were") +
                " already listed.";
    }
    if(total.missing > 0)
    {
        note += (note.empty() ? "" : " ") +
                count_label(total.missing, "path doesn't", "paths don't") + " exist.";
    }
    if(total.truncated)
    {
        note += (note.empty() ? "" : " ") +
                std::string("Very deep or large folders were only partly scanned.");
    }
    m_note  = note;
    m_dirty = true;
}

std::string
MultiNodeTraceDialog::OutputPath() const
{
    std::string name = trimmed(m_output_name);
    if(name.empty())
    {
        return std::string();
    }
    fs::path    file(name);
    std::string extension = file.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // Optiq's loaders only recognize the .yaml spelling.
    if(extension == ".yml")
    {
        file.replace_extension(MULTINODE_MANIFEST_EXTENSION);
    }
    else if(extension != MULTINODE_MANIFEST_EXTENSION)
    {
        file += MULTINODE_MANIFEST_EXTENSION;
    }
    return (fs::path(trimmed(m_output_directory)) / file).string();
}

bool
MultiNodeTraceDialog::MatchesFilter(const std::string& text) const
{
    return m_filter.empty() || contains_ignore_case(text, m_filter);
}

void
MultiNodeTraceDialog::Refresh()
{
    m_dirty = false;
    if(!m_output_directory_chosen)
    {
        m_output_directory = m_traces.CommonDirectory();
    }

    m_error.clear();
    m_preview.clear();
    m_warning       = m_traces.MixedRunsWarning();
    m_output_exists = false;

    const std::vector<std::string> selected  = m_traces.SelectedPaths();
    const std::string              directory = trimmed(m_output_directory);
    const std::string              name      = trimmed(m_output_name);
    std::string                    manifest_error;
    if(!selected.empty() && !directory.empty())
    {
        build_multinode_manifest(selected, directory, m_preview, manifest_error);
    }

    std::error_code ec;
    if(selected.size() < MULTINODE_MIN_TRACES)
    {
        m_error = m_traces.Empty() ? "Add the traces of one run to get started."
                                   : "Select at least two traces to combine.";
    }
    else if(directory.empty() || !fs::is_directory(directory, ec))
    {
        m_error = "The save folder doesn't exist.";
    }
    else if(name.empty())
    {
        m_error = "Enter a file name for the manifest.";
    }
    else if(name.find_first_of("/\\") != std::string::npos)
    {
        m_error = "The file name can't contain a folder. Use the folder field instead.";
    }
    else if(!manifest_error.empty())
    {
        m_error = manifest_error;
    }
    else
    {
        m_output_exists = fs::exists(OutputPath(), ec);
    }
}

bool
MultiNodeTraceDialog::Save(bool open_after)
{
    Refresh();
    if(!m_error.empty())
    {
        return false;
    }
    const std::string output_path = OutputPath();
    std::string       error;
    if(!write_multinode_manifest(output_path, m_preview, error))
    {
        m_error = error;
        return false;
    }

    const std::string file_name = fs::path(output_path).filename().string();
    NotificationManager::GetInstance().Show(
        "Saved " + file_name + " with " +
            count_label(m_traces.SelectedCount(), "trace", "traces") + " from " +
            count_label(m_traces.SelectedGroupCount(), "node", "nodes") + ".",
        NotificationLevel::Success);

    Close();
    if(open_after)
    {
        m_open_file(output_path);
    }
    else
    {
        SettingsManager::GetInstance().AddRecentFile(output_path);
    }
    return true;
}

void
MultiNodeTraceDialog::Close()
{
    // Cleared first: AppWindow routes opened files into the dialog while it is open.
    m_is_open = false;
    ImGui::CloseCurrentPopup();
}

void
MultiNodeTraceDialog::BrowseFolder()
{
    AppWindow::GetInstance()->ShowPathPickerDialog(
        "Choose Run Folder", m_traces.CommonDirectory(),
        [this](std::string path) { AddPaths({ path }); });
}

void
MultiNodeTraceDialog::BrowseFiles()
{
    FileFilter trace_filter;
    trace_filter.m_name       = "rocprofv3 Traces";
    trace_filter.m_extensions = { "db" };
    AppWindow::GetInstance()->ShowOpenFilesDialog(
        "Choose Traces", { trace_filter }, m_traces.CommonDirectory(),
        [this](std::vector<std::string> paths) { AddPaths(paths); });
}

void
MultiNodeTraceDialog::BrowseOutputFolder()
{
    AppWindow::GetInstance()->ShowPathPickerDialog(
        "Choose Save Folder", trimmed(m_output_directory), [this](std::string path) {
            m_output_directory        = path;
            m_output_directory_chosen = true;
            m_dirty                   = true;
        });
}

void
MultiNodeTraceDialog::Render()
{
    AppWindow* app = AppWindow::GetInstance();
    if(app == nullptr)
    {
        return;
    }
    if(m_should_open)
    {
        ImGui::OpenPopup(MULTINODE_DIALOG_NAME);
        m_should_open = false;
    }
    if(!ImGui::IsPopupOpen(MULTINODE_DIALOG_NAME, ImGuiPopupFlags_None))
    {
        m_is_open = false;
        if(m_manages_file_dialog)
        {
            app->SetFileDialogSelfManaged(false);
            m_manages_file_dialog = false;
        }
        return;
    }
    // File pickers opened from here must draw inside this modal, or opening
    // them would close it.
    app->SetFileDialogSelfManaged(true);
    m_manages_file_dialog = true;

    if(m_dirty)
    {
        Refresh();
    }

    SettingsManager&  settings = SettingsManager::GetInstance();
    const ImGuiStyle& style    = settings.GetDefaultStyle();
    PopUpStyle        popup_style;
    popup_style.PushPopupStyles();
    popup_style.PushTitlebarColors();
    popup_style.CenterPopup();
    const ImVec2 min_size =
        GetResponsiveWindowSize(ImVec2(MULTINODE_DIALOG_MIN_WIDTH, MULTINODE_DIALOG_MIN_HEIGHT));
    ImGui::SetNextWindowSize(
        GetResponsiveWindowSize(ImVec2(MULTINODE_DIALOG_WIDTH, MULTINODE_DIALOG_HEIGHT),
                                min_size),
        ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(min_size, ImVec2(FLT_MAX, FLT_MAX));

    bool keep_open = true;
    if(ImGui::BeginPopupModal(MULTINODE_DIALOG_NAME, &keep_open,
                              ImGuiWindowFlags_NoSavedSettings |
                                  ImGuiWindowFlags_NoScrollbar |
                                  ImGuiWindowFlags_NoScrollWithMouse))
    {
        dim_text_wrapped(settings,
                         "Combine the per-rank .db files of one run into a single "
                         "timeline. Optiq saves an index.yaml manifest next to them, the "
                         "same file rocpd package writes, so the set reopens like any "
                         "other trace.");
        ImGui::Spacing();

        const float footer_height =
            ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
        const float body_height  = ImGui::GetContentRegionAvail().y - footer_height;
        const float output_width = ImGui::GetFontSize() * MULTINODE_OUTPUT_WIDTH_EM;
        const float list_width =
            ImGui::GetContentRegionAvail().x - output_width - style.ItemSpacing.x;

        ImGui::BeginChild("##multinode_list_area", ImVec2(list_width, body_height),
                          ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if(m_traces.Empty())
        {
            RenderEmptyState(body_height);
        }
        else
        {
            RenderTraceList(body_height);
        }
        ImGui::EndChild();

        ImGui::SameLine();
        ImGui::BeginChild("##multinode_output_area", ImVec2(0.0f, body_height),
                          ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        RenderOutputPanel();
        ImGui::EndChild();

        RenderFooter();

        if(!keep_open && m_is_open)
        {
            Close();
        }

        app->RenderFileDialog();
        ImGui::EndPopup();
    }
    popup_style.PopStyles();
}

void
MultiNodeTraceDialog::RenderEmptyState(float height)
{
    SettingsManager&  settings  = SettingsManager::GetInstance();
    const ImGuiStyle& style     = settings.GetDefaultStyle();
    const float       font_size = ImGui::GetFontSize();

    begin_sized_card("##multinode_empty", ImVec2(0.0f, height), settings);
    const ImVec2 area = ImGui::GetContentRegionAvail();

    const float text_width   = std::min(area.x, font_size * MULTINODE_EMPTY_TEXT_WIDTH_EM);
    const float icon_size    = font_size * MULTINODE_EMPTY_ICON_SCALE;
    const char* title        = "Drop a run folder or .db files here";
    const char* hint         = "Optiq finds the rocprofv3 .db files in a folder and its "
                               "subfolders, and groups them by node.";
    const float title_height = settings.GetFontManager().GetFontSize(FontSize::kMedLarge);
    const float hint_height =
        ImGui::CalcTextSize(hint, nullptr, false, text_width).y;
    const float block_height = icon_size + title_height + hint_height +
                               ImGui::GetFrameHeight() + style.ItemSpacing.y * 6.0f;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() +
                         std::max(0.0f, (area.y - block_height) * 0.5f));

    ImGui::PushFont(settings.GetFontManager().GetFont(FontType::kIcon), icon_size);
    CenterNextTextItem(ICON_FOLDER);
    ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kAccent));
    ImGui::TextUnformatted(ICON_FOLDER);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::Spacing();

    ImGui::PushFont(nullptr, title_height);
    CenterNextTextItem(title);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();

    const float start_x = ImGui::GetCursorPosX() + (area.x - text_width) * 0.5f;
    ImGui::SetCursorPosX(start_x);
    ImGui::PushTextWrapPos(start_x + text_width);
    ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kTextDim));
    ImGui::TextUnformatted(hint);
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::Spacing();

    const char* folder_label = "Add Folder...";
    const char* files_label  = "Add Files...";
    const float buttons_width =
        ImGui::CalcTextSize(folder_label).x + ImGui::CalcTextSize(files_label).x +
        style.FramePadding.x * 4.0f + style.ItemSpacing.x;
    CenterNextItem(buttons_width);
    if(AccentButton(folder_label, ImVec2(0.0f, 0.0f), &settings))
    {
        BrowseFolder();
    }
    ImGui::SameLine();
    if(ImGui::Button(files_label))
    {
        BrowseFiles();
    }
    end_sized_card();
}

void
MultiNodeTraceDialog::RenderTraceList(float height)
{
    SettingsManager& settings = SettingsManager::GetInstance();
    begin_sized_card("##multinode_traces", ImVec2(0.0f, height), settings);

    const ImGuiStyle& style        = settings.GetDefaultStyle();
    const float       filter_width = ImGui::GetFontSize() * MULTINODE_FILTER_WIDTH_EM;
    ImGui::AlignTextToFramePadding();
    card_title(settings, ICON_TREE, "Traces");
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kTextDim));
    ImGui::TextUnformatted(
        (count_label(m_traces.Files().size(), "file", "files") + " in " +
         count_label(m_traces.Groups().size(), "folder", "folders"))
            .c_str());
    ImGui::PopStyleColor();
    ImGui::SameLine(ImGui::GetContentRegionMax().x - filter_width);
    InputTextWithClear("##multinode_filter", "Filter by name", m_filter,
                       settings.GetFontManager().GetFont(FontType::kIcon),
                       settings.GetColor(Colors::kBgFrame), style, filter_width);

    // A manifest already sitting in the run folder is usually what the user
    // wants, so offer it before they build another one.
    for(const std::string& manifest : m_traces.Manifests())
    {
        ImGui::Spacing();
        PanelIcon(ICON_INFORMATION, Colors::kAccent, &settings);
        ImGui::SameLine();
        const std::string name = fs::path(manifest).filename().string();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(
            (fs::path(manifest).parent_path().filename().string() + " already has " + name +
             ".")
                .c_str());
        ImGui::SameLine();
        ImGui::PushID(manifest.c_str());
        if(ImGui::SmallButton("Open It"))
        {
            const std::string path = manifest;
            Close();
            m_open_file(path);
            ImGui::PopID();
            end_sized_card();
            return;
        }
        ImGui::PopID();
    }

    ImGui::Spacing();
    RenderTraceToolbar();
    ImGui::Spacing();
    RenderTraceTable(ImGui::GetContentRegionAvail().y);
    end_sized_card();
}

void
MultiNodeTraceDialog::RenderTraceToolbar()
{
    SettingsManager&  settings = SettingsManager::GetInstance();
    const ImGuiStyle& style    = settings.GetDefaultStyle();

    if(ImGui::Button("Add Folder..."))
    {
        BrowseFolder();
    }
    ImGui::SameLine();
    if(ImGui::Button("Add Files..."))
    {
        BrowseFiles();
    }
    ImGui::SameLine();
    VerticalSeparator(&settings);
    ImGui::SameLine();
    if(ImGui::Button("Select All"))
    {
        for(size_t i = 0; i < m_traces.Files().size(); i++)
        {
            if(MatchesFilter(m_traces.Files()[i].file_name))
            {
                m_traces.SetSelected(i, true);
            }
        }
        m_dirty = true;
    }
    ImGui::SameLine();
    if(ImGui::Button("Select None"))
    {
        for(size_t i = 0; i < m_traces.Files().size(); i++)
        {
            if(MatchesFilter(m_traces.Files()[i].file_name))
            {
                m_traces.SetSelected(i, false);
            }
        }
        m_dirty = true;
    }
    const char* clear_label = "Clear List";
    const float clear_width = ImGui::CalcTextSize(clear_label).x + style.FramePadding.x * 2.0f;
    ImGui::SameLine(ImGui::GetContentRegionMax().x - clear_width);
    if(ImGui::Button(clear_label))
    {
        m_traces.Clear();
        m_dropped_files.clear();
        m_note.clear();
        m_dirty = true;
    }
}

void
MultiNodeTraceDialog::RenderTraceTable(float height)
{
    SettingsManager& settings  = SettingsManager::GetInstance();
    const ImU32      text_dim  = settings.GetColor(Colors::kTextDim);
    const float      size_width = ImGui::CalcTextSize("0000.0 MiB").x;
    const float      button_width = ImGui::GetFrameHeight();

    size_t remove_file  = SIZE_MAX;
    size_t remove_group = SIZE_MAX;

    const ImGuiTableFlags table_flags = ImGuiTableFlags_RowBg |
                                        ImGuiTableFlags_BordersInnerH |
                                        ImGuiTableFlags_ScrollY | ImGuiTableFlags_PadOuterX;
    if(ImGui::BeginTable("##multinode_table", 3, table_flags, ImVec2(0.0f, height)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Trace", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, size_width);
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed, button_width);
        ImGui::TableHeadersRow();

        const std::vector<multinode_trace_file_t>&  files  = m_traces.Files();
        const std::vector<multinode_trace_group_t>& groups = m_traces.Groups();
        for(size_t g = 0; g < groups.size(); g++)
        {
            const multinode_trace_group_t& group         = groups[g];
            const bool                     group_matches = MatchesFilter(group.label);
            size_t   visible  = 0;
            size_t   selected = 0;
            uint64_t bytes    = 0;
            for(size_t index : group.files)
            {
                visible += (group_matches || MatchesFilter(files[index].file_name)) ? 1 : 0;
                selected += files[index].selected ? 1 : 0;
                bytes += files[index].size_bytes;
            }
            if(visible == 0)
            {
                continue;
            }

            // Keyed by folder, so a node's open state doesn't pass to whichever
            // folder takes its row after a removal.
            ImGui::PushID(group.directory.c_str());
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            const bool was_collapsed = m_collapsed_groups.count(group.directory) > 0;
            ImGui::SetNextItemOpen(!was_collapsed, ImGuiCond_Always);
            const bool node_open = ImGui::TreeNodeEx(
                "##node", ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_AllowOverlap |
                              ImGuiTreeNodeFlags_FramePadding);
            if(node_open)
            {
                m_collapsed_groups.erase(group.directory);
            }
            else
            {
                m_collapsed_groups.insert(group.directory);
            }
            ImGui::SameLine();
            bool all_selected = selected == group.files.size();
            ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, selected > 0 && !all_selected);
            if(ImGui::Checkbox("##node_selected", &all_selected))
            {
                m_traces.SetGroupSelected(g, all_selected);
                m_dirty = true;
            }
            ImGui::PopItemFlag();
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            PanelIcon(ICON_FOLDER, Colors::kAccent, &settings);
            ImGui::SameLine();
            ImGui::TextUnformatted(group.label.c_str());
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, text_dim);
            ImGui::TextUnformatted(
                (std::to_string(selected) + " of " +
                 count_label(group.files.size(), "trace", "traces"))
                    .c_str());
            ImGui::PopStyleColor();

            ImGui::TableSetColumnIndex(1);
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, text_dim);
            ImGui::TextUnformatted(format_byte_size(bytes).c_str());
            ImGui::PopStyleColor();

            ImGui::TableSetColumnIndex(2);
            if(XButton("##remove_node", "Remove this folder's traces", &settings))
            {
                remove_group = g;
            }

            if(node_open)
            {
                for(size_t index : group.files)
                {
                    const multinode_trace_file_t& file = files[index];
                    if(!group_matches && !MatchesFilter(file.file_name))
                    {
                        continue;
                    }
                    ImGui::PushID(static_cast<int>(index));
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    if(ImGui::Selectable("##row", false,
                                         ImGuiSelectableFlags_SpanAllColumns |
                                             ImGuiSelectableFlags_AllowOverlap,
                                         ImVec2(0.0f, ImGui::GetFrameHeight())))
                    {
                        m_traces.SetSelected(index, !file.selected);
                        m_dirty = true;
                    }
                    if(BeginItemTooltipStyled())
                    {
                        ImGui::TextUnformatted(file.path.c_str());
                        EndTooltipStyled();
                    }
                    if(ImGui::BeginPopupContextItem("##row_menu"))
                    {
                        if(IconMenuItem(ICON_COPY, "Copy Path"))
                        {
                            ImGui::SetClipboardText(file.path.c_str());
                        }
                        if(IconMenuItem(ICON_TRASH_CAN, "Remove"))
                        {
                            remove_file = index;
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::SameLine();
                    bool is_selected = file.selected;
                    if(ImGui::Checkbox("##file_selected", &is_selected))
                    {
                        m_traces.SetSelected(index, is_selected);
                        m_dirty = true;
                    }
                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    if(!file.selected)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, text_dim);
                    }
                    ImGui::TextUnformatted(file.file_name.c_str());
                    if(!file.selected)
                    {
                        ImGui::PopStyleColor();
                    }

                    ImGui::TableSetColumnIndex(1);
                    ImGui::AlignTextToFramePadding();
                    ImGui::PushStyleColor(ImGuiCol_Text, text_dim);
                    ImGui::TextUnformatted(format_byte_size(file.size_bytes).c_str());
                    ImGui::PopStyleColor();

                    ImGui::TableSetColumnIndex(2);
                    if(XButton("##remove_file", "Remove", &settings))
                    {
                        remove_file = index;
                    }
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    if(remove_file != SIZE_MAX)
    {
        m_traces.Remove(remove_file);
        m_dirty = true;
    }
    else if(remove_group != SIZE_MAX)
    {
        m_traces.RemoveGroup(remove_group);
        m_dirty = true;
    }
    if(m_traces.Empty())
    {
        m_dropped_files.clear();
    }
}

void
MultiNodeTraceDialog::RenderOutputPanel()
{
    SettingsManager&  settings  = SettingsManager::GetInstance();
    const ImGuiStyle& style     = settings.GetDefaultStyle();
    ImFont*           icon_font = settings.GetFontManager().GetFont(FontType::kIcon);

    // Summary: what will end up on the timeline.
    BeginPanelCard("##multinode_summary", PanelCardTone::kPanel, style.WindowPadding, true,
                   &settings);
    if(ImGui::BeginTable("##multinode_stats", 3, ImGuiTableFlags_SizingStretchSame))
    {
        const std::string traces = std::to_string(m_traces.SelectedCount());
        const std::string nodes  = std::to_string(m_traces.SelectedGroupCount());
        const std::string bytes  = format_byte_size(m_traces.SelectedBytes());
        const char*       values[] = { traces.c_str(), nodes.c_str(), bytes.c_str() };
        const char*       labels[] = { "Traces", "Nodes", "Total Size" };
        ImGui::TableNextRow();
        for(int i = 0; i < 3; i++)
        {
            ImGui::TableSetColumnIndex(i);
            ImGui::PushFont(nullptr,
                            settings.GetFontManager().GetFontSize(FontSize::kMedLarge));
            ImGui::TextUnformatted(values[i]);
            ImGui::PopFont();
            ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kTextDim));
            ImGui::TextUnformatted(labels[i]);
            ImGui::PopStyleColor();
        }
        ImGui::EndTable();
    }
    EndPanelCard();

    // Where the manifest goes.
    BeginPanelCard("##multinode_save", PanelCardTone::kPanel, style.WindowPadding, true,
                   &settings);
    card_title(settings, ICON_DOCUMENT, "Save As");
    ImGui::Spacing();
    PanelFieldLabel("Folder", false, &settings);
    const float browse_width = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(-(browse_width + style.ItemInnerSpacing.x));
    if(InputTextStringWithHint("##multinode_output_dir", "Folder for the manifest",
                               m_output_directory))
    {
        m_output_directory_chosen = true;
        m_dirty                   = true;
    }
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if(IconButton(ICON_FOLDER, icon_font, ImVec2(browse_width, browse_width),
                  "Choose folder", false, style.FramePadding))
    {
        BrowseOutputFolder();
    }
    if(m_output_directory_chosen && !m_traces.Empty() &&
       m_output_directory != m_traces.CommonDirectory())
    {
        if(ImGui::SmallButton("Use the traces' folder"))
        {
            m_output_directory_chosen = false;
            m_dirty                   = true;
        }
    }
    PanelFieldLabel("File name", false, &settings);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if(InputTextStringWithHint("##multinode_output_name", MULTINODE_MANIFEST_NAME,
                               m_output_name))
    {
        m_dirty = true;
    }
    ImGui::Spacing();
    if(!m_error.empty())
    {
        status_line(settings, m_traces.Empty() ? ICON_INFORMATION : ICON_X_CIRCLED,
                    m_traces.Empty() ? Colors::kTextDim : Colors::kTextError,
                    m_error.c_str());
    }
    else if(m_output_exists)
    {
        status_line(settings, ICON_INFORMATION, Colors::kTextWarning,
                    (fs::path(OutputPath()).filename().string() +
                     " already exists in this folder. Saving replaces it.")
                        .c_str());
    }
    else
    {
        status_line(settings, ICON_INFORMATION, Colors::kTextSuccess,
                    "Paths are saved relative to the manifest, so the run folder can be "
                    "moved or copied as a whole.");
    }
    if(!m_warning.empty())
    {
        status_line(settings, ICON_INFORMATION, Colors::kTextWarning, m_warning.c_str());
    }
    EndPanelCard();

    // The exact file that will be written.
    const float preview_height =
        std::max(ImGui::GetContentRegionAvail().y - style.WindowPadding.y * 2.0f -
                     ImGui::GetFrameHeightWithSpacing(),
                 ImGui::GetTextLineHeightWithSpacing() * MULTINODE_PREVIEW_MIN_LINES);
    BeginPanelCard("##multinode_preview", PanelCardTone::kPanel, style.WindowPadding, true,
                   &settings);
    card_title(settings, ICON_EYE, "Preview");
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
    ImGui::BeginDisabled(m_preview.empty());
    if(IconButton(ICON_COPY, icon_font, ImVec2(ImGui::GetFrameHeight(), 0.0f),
                  "Copy manifest text", true))
    {
        ImGui::SetClipboardText(m_preview.c_str());
        NotificationManager::GetInstance().Show("Manifest text copied",
                                                NotificationLevel::Info);
    }
    ImGui::EndDisabled();
    ImGui::PushFont(settings.GetFontManager().GetFont(FontType::kCode), 0.0f);
    if(m_preview.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kTextDim));
        ImGui::BeginChild("##multinode_preview_empty", ImVec2(0.0f, preview_height));
        ImGui::TextUnformatted("# The manifest appears here.");
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    else
    {
        InputTextMultilineString("##multinode_preview_text", m_preview,
                                 ImVec2(-FLT_MIN, preview_height),
                                 ImGuiInputTextFlags_ReadOnly |
                                     ImGuiInputTextFlags_WordWrap);
    }
    ImGui::PopFont();
    EndPanelCard();
}

void
MultiNodeTraceDialog::RenderFooter()
{
    SettingsManager&  settings = SettingsManager::GetInstance();
    const ImGuiStyle& style    = settings.GetDefaultStyle();

    ImGui::Separator();
    ImGui::Spacing();

    const bool        can_save    = m_error.empty();
    const char*       open_label  = m_output_exists ? "Replace and Open" : "Save and Open";
    const char*       save_label  = m_output_exists ? "Replace" : "Save";
    const char*       split_label = "Open Separately";
    const char*       cancel_label = "Cancel";
    auto button_width = [&](const char* label) {
        return ImGui::CalcTextSize(label).x + style.FramePadding.x * 2.0f;
    };
    float actions_width = button_width(open_label) + button_width(save_label) +
                          button_width(cancel_label) + style.ItemSpacing.x * 2.0f;
    if(!m_dropped_files.empty())
    {
        actions_width += button_width(split_label) + style.ItemSpacing.x;
    }

    const float note_width =
        ImGui::GetContentRegionAvail().x - actions_width - style.ItemSpacing.x;
    if(!m_note.empty() && note_width > 0.0f)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kTextDim));
        ElidedText(m_note.c_str(), note_width, note_width, Alignment_Left, true);
        ImGui::PopStyleColor();
        ImGui::SameLine();
    }

    ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - actions_width);
    if(!m_dropped_files.empty())
    {
        if(ImGui::Button(split_label))
        {
            const std::vector<std::string> files = m_dropped_files;
            Close();
            for(const std::string& file : files)
            {
                m_open_file(file);
            }
            return;
        }
        if(BeginItemTooltipStyled())
        {
            ImGui::TextUnformatted("Open each dropped file in its own tab instead.");
            EndTooltipStyled();
        }
        ImGui::SameLine();
    }
    if(ImGui::Button(cancel_label))
    {
        Close();
        return;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!can_save);
    if(ImGui::Button(save_label))
    {
        Save(false);
    }
    ImGui::SameLine();
    if(AccentButton(open_label, ImVec2(0.0f, 0.0f), &settings))
    {
        Save(true);
    }
    ImGui::EndDisabled();
}

}  // namespace View
}  // namespace RocProfVis
