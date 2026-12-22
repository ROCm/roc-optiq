// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_compute_code_widgets.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>

#include "imgui_internal.h"

#include "icons/rocprovfis_icon_defines.h"
#include "widgets/rocprofvis_gui_helpers.h"

namespace RocProfVis
{
namespace View
{

constexpr const char* CODE_OBJECT_OFFSET_FORMAT           = "0x%llX";
constexpr size_t      CODE_OBJECT_OFFSET_TEXT_CAPACITY    = 19;
constexpr float       CODE_COLUMN_MIN_WIDTH_IN_CHARACTERS = 40.0f;

static constexpr bool
sampling_columns_match_renderer(int sampling_state, int wave_occupancy,
                                int active_threads, int next_column)
{
    using Metric = SamplingStateRenderer::Metric;
    return wave_occupancy == sampling_state + static_cast<int>(Metric::kWaveOccupancy) &&
           active_threads == sampling_state + static_cast<int>(Metric::kActiveThreads) &&
           next_column == sampling_state + static_cast<int>(Metric::kCount);
}

struct InstructionPresentation
{
    IsaDataBuilder::InstructionKind kind;
    Colors                          color;
};

constexpr InstructionPresentation INSTRUCTION_PRESENTATIONS[] = {
    { IsaDataBuilder::InstructionKind::kInternal, Colors::kIsaInternal },
    { IsaDataBuilder::InstructionKind::kMatrix, Colors::kIsaMatrix },
    { IsaDataBuilder::InstructionKind::kScalar, Colors::kIsaScalar },
    { IsaDataBuilder::InstructionKind::kBranch, Colors::kIsaBranch },
    { IsaDataBuilder::InstructionKind::kValu, Colors::kIsaValu },
    { IsaDataBuilder::InstructionKind::kFlat, Colors::kIsaFlat },
    { IsaDataBuilder::InstructionKind::kLds, Colors::kIsaLds },
    { IsaDataBuilder::InstructionKind::kBarrier, Colors::kIsaBarrier },
    { IsaDataBuilder::InstructionKind::kUnknown, Colors::kTextMain }
};
static_assert(std::size(INSTRUCTION_PRESENTATIONS) ==
              std::size(IsaDataBuilder::INSTRUCTION_TYPES) + 1);
static_assert([] {
    for(size_t i = 0; i < std::size(INSTRUCTION_PRESENTATIONS); ++i)
    {
        if(static_cast<size_t>(INSTRUCTION_PRESENTATIONS[i].kind) != i)
        {
            return false;
        }
    }
    return true;
}());

static Colors
instruction_color(IsaDataBuilder::InstructionKind kind)
{
    const size_t index = static_cast<size_t>(kind);
    return index < std::size(INSTRUCTION_PRESENTATIONS)
               ? INSTRUCTION_PRESENTATIONS[index].color
               : Colors::kTextMain;
}

static void
render_instruction_color_legend()
{
    std::array<ColorLegendEntry, std::size(INSTRUCTION_PRESENTATIONS)> entries{};
    for(size_t i = 0; i < entries.size(); ++i)
    {
        const InstructionPresentation& presentation = INSTRUCTION_PRESENTATIONS[i];
        entries[i] = { IsaDataBuilder::GetInstructionTypeName(presentation.kind),
                       presentation.color };
    }
    SamplingStateRenderer::RenderColorLegend("##InstructionTypeColorLegend",
                                             entries.data(), entries.size());
}

constexpr HeaderTooltipText SOURCE_CODE_HEADER_TOOLTIP{
    "Source text for this line from the selected source file.",
    "DB field: compute_source_line.content\n"
    "Row key: compute_source_line.source_line_uuid\n"
    "Filter: source_file_uuid = selected source file"
};

constexpr HeaderTooltipText ISA_INSTRUCTION_HEADER_TOOLTIP{
    nullptr, "DB field: compute_instruction_line.instruction\n"
             "Type: compute_instruction_line.instruction_type_uuid -> "
             "compute_instruction_type_lookup.text\n"
             "Only the instruction mnemonic uses the recorded type's colour.\n"
             "Row key: compute_instruction_line.instruction_uuid\n"
             "DB filter: compute_kernel_symbol.kernel_uuid = selected kernel\n"
             "View filter: selected code object UUID"
};

constexpr HeaderTooltipText CODE_OBJECT_OFFSET_HEADER_TOOLTIP{
    "Instruction's byte offset within the GPU code object, in hexadecimal.",
    "DB field: compute_instruction_line.code_object_offset\n"
    "Row key: compute_instruction_line.instruction_uuid\n"
    "Display: 0x followed by the uppercase hexadecimal offset\n"
    "Missing DB values are returned as 0 by the instruction-line query."
};

BaseCodeWidget::BaseCodeWidget(LineSelection& selection)
: m_line_selection(selection)
, m_settings(SettingsManager::GetInstance())
, m_sampling_renderer(m_settings)
{
    m_line_num_color = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);

    m_table_flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable |
                    ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_BordersInnerV |
                    ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;
}

void
BaseCodeWidget::SetLoadState(CodeLoadState state)
{
    m_load_state = state;
    if(state != CodeLoadState::kFailed)
    {
        m_retry_code = false;
    }
}

void
BaseCodeWidget::SetSamplingLoadState(SamplingStateRenderer::LoadState state, bool can_retry)
{
    m_sampling_renderer.SetLoadState(state, can_retry);
    if(!can_retry)
    {
        m_retry_sampling = false;
    }
}

bool
BaseCodeWidget::TakeCodeRetryRequest()
{
    return std::exchange(m_retry_code, false);
}

bool
BaseCodeWidget::TakeSamplingRetryRequest()
{
    return std::exchange(m_retry_sampling, false);
}

void
BaseCodeWidget::RenderEmptyState(const char* data_name, const char* empty_message)
{
    if(m_load_state == CodeLoadState::kLoading)
    {
        ImGui::TextDisabled("Loading %s...", data_name);
    }
    else if(m_load_state == CodeLoadState::kFailed)
    {
        ImGui::TextDisabled("Could not load %s.", data_name);
        m_retry_code |= ImGui::Button("Retry");
    }
    else
    {
        ImGui::TextDisabled("%s", empty_message);
    }
}

void
BaseCodeWidget::RenderTableContextMenu()
{
    m_retry_sampling |= m_sampling_renderer.RenderTableContextMenu();
}

void
BaseCodeWidget::CalculateLineNumberWidth(size_t count)
{
    m_line_num_digits = 1;
    for(size_t number = count; number >= 10; number /= 10)
    {
        m_line_num_digits++;
    }

    m_line_num_width =
        ImGui::CalcTextSize("0").x * static_cast<float>(m_line_num_digits + 1);
}

float
BaseCodeWidget::CalculateTableInnerWidth() const
{
    return std::max(ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize,
                    ImGui::CalcTextSize("0").x * m_minimum_table_width_in_characters);
}

void
BaseCodeWidget::UpdateTableInnerWidth(int code_column)
{
    const ImGuiTable* table           = ImGui::GetCurrentTable();
    const float       character_width = ImGui::CalcTextSize("0").x;
    // Use the resolved visible column widths on the next frame, including saved
    // resize/hide choices. Store font-relative units so font changes also scale it.
    m_minimum_table_width_in_characters =
        (table->ColumnsGivenWidth - table->Columns[code_column].WidthGiven) /
            character_width +
        CODE_COLUMN_MIN_WIDTH_IN_CHARACTERS;
}

bool
BaseCodeWidget::BeginCodeRow(uint64_t row_id, uint64_t source_line_id)
{
    const bool row_selected =
        source_line_id != 0 && source_line_id == m_line_selection.selected_line;
    const bool row_hovered =
        source_line_id != 0 && source_line_id == m_line_selection.hovered_line;

    ImGui::TableNextRow();

    ImGui::TableSetColumnIndex(0);
    ImGui::PushID(static_cast<int>(row_id));
    const bool row_clicked = ImGui::Selectable("##row", row_selected,
                                               ImGuiSelectableFlags_SpanAllColumns |
                                                   ImGuiSelectableFlags_AllowOverlap,
                                               ImVec2(0.0f, ImGui::GetTextLineHeight()));
    const bool item_hovered =
        ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem |
                             ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    if(item_hovered)
    {
        m_line_selection.hovered_line       = source_line_id;
        m_line_selection.hovered_this_frame = true;
    }

    if(row_selected)
    {
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                               m_settings.GetColor(Colors::kSelection));
    }
    else if(item_hovered || row_hovered)
    {
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                               m_settings.GetColor(Colors::kHighlightChart));
    }

    ImGui::SameLine(0.0f, 0.0f);
    ImGui::PopID();

    return row_clicked;
}

void
BaseCodeWidget::RebuildRowIndex(size_t                                   row_count,
                                const std::function<uint64_t(uint32_t)>& source_line_of)
{
    m_row_index_by_source_line.clear();
    for(uint32_t i = 0; i < row_count; ++i)
    {
        const uint64_t source_line_id = source_line_of(i);
        if(source_line_id != LineSelection::UNSELECTED)
        {
            m_row_index_by_source_line.emplace(source_line_id, i);
        }
    }
}

std::optional<uint32_t>
BaseCodeWidget::TakeScrollTarget(uint64_t& scroll_line) const
{
    std::optional<uint32_t> scroll_target;
    if(scroll_line != LineSelection::UNSELECTED)
    {
        const auto target = m_row_index_by_source_line.find(scroll_line);
        if(target != m_row_index_by_source_line.end())
        {
            scroll_target = target->second;
        }
        scroll_line = LineSelection::UNSELECTED;
    }
    return scroll_target;
}

void
BaseCodeWidget::RenderClippedRows(size_t row_count, std::optional<uint32_t> scroll_target,
                                  const std::function<void(uint32_t)>& render_line)
{
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(row_count));
    if(scroll_target)
    {
        clipper.IncludeItemByIndex(static_cast<int>(*scroll_target));
    }

    while(clipper.Step())
    {
        for(int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++)
        {
            render_line(static_cast<uint32_t>(i));
            if(scroll_target && static_cast<uint32_t>(i) == *scroll_target)
            {
                ImGui::SetScrollHereY(0.0f);
            }
        }
    }
}

constexpr const char* UNATTRIBUTED_WORKLOAD_LABEL =
    "%s samples had an unknown inline frame";
constexpr const char* UNATTRIBUTED_KERNEL_LABEL = "%s samples not attributed";

SourceCodeWidget::SourceCodeWidget(LineSelection&        selection,
                                   std::function<void()> retry_workload_sampling)
: BaseCodeWidget(selection)
, m_retry_workload_sampling(std::move(retry_workload_sampling))
{}

void
SourceCodeWidget::Load(const PcSamplingData& data, const std::vector<SourceFile>& source_files,
                       uint64_t source_file_uuid,
                       const IsaDataBuilder::PreparedSamplingData& sampling)
{
    m_source_file_uuid = source_file_uuid;
    m_lines            = IsaDataBuilder::BuildSourceLines(source_files, source_file_uuid);
    RebuildRowIndex(m_lines.size(), [this](uint32_t i) { return m_lines[i].id; });
    m_largest_line_number = 0;
    for(const SourceRow& row : m_lines)
    {
        m_largest_line_number = std::max(m_largest_line_number, row.line_number);
    }
    UpdateSampling(data, source_files, sampling);
}

void
SourceCodeWidget::UpdateSampling(const PcSamplingData& data,
                                 const std::vector<SourceFile>& source_files,
                                 const IsaDataBuilder::PreparedSamplingData& sampling)
{
    m_shown_scope     = IsaDataBuilder::ResolveSourceScope(sampling, m_sampling_scope);
    m_hottest_samples = IsaDataBuilder::UpdateSourceSampling(
        m_lines, data, m_source_file_uuid, sampling, m_shown_scope);
    m_unattributed_samples = IsaDataBuilder::SumUnattributedSourceSamples(
        data, source_files, m_source_file_uuid, sampling, m_shown_scope);
}

void
SourceCodeWidget::RenderUnattributedNotice()
{
    const uint64_t unattributed = m_unattributed_samples.total_count;
    if(unattributed == 0)
    {
        return;
    }
    const std::string count          = IsaDataBuilder::FormatSampleCount(unattributed);
    const bool        whole_workload = m_shown_scope == SourceSamplingScope::kWorkload;
    const ImGuiStyle& style          = ImGui::GetStyle();
    const ImU32       warn_color     = m_settings.GetColor(Colors::kTextWarning);

    ImGui::BeginGroup();
    PanelIcon(ICON_INFORMATION, Colors::kTextWarning, &m_settings, style.FontSizeBase);
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(warn_color),
                       whole_workload ? UNATTRIBUTED_WORKLOAD_LABEL : UNATTRIBUTED_KERNEL_LABEL,
                       count.c_str());
    ImGui::EndGroup();
    if(m_unattributed_samples.issue_count && m_unattributed_samples.stall_count &&
       !m_unattributed_samples.invalid_counts &&
       ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
    {
        BeginTooltipStyled();
        ImGui::Text("Issued: %s, stalled: %s",
                    IsaDataBuilder::FormatSampleCount(*m_unattributed_samples.issue_count)
                        .c_str(),
                    IsaDataBuilder::FormatSampleCount(*m_unattributed_samples.stall_count)
                        .c_str());
        EndTooltipStyled();
    }
}

#ifdef ROCPROFVIS_DEVELOPER_MODE
void
SourceCodeWidget::SetSamplingScope(IsaDataBuilder::SourceSamplingScope scope)
{
    m_sampling_scope = scope;
}
#endif

void
SourceCodeWidget::SetSourceMappingMissing(bool missing)
{
    m_mapping_missing = missing;
}

void
SourceCodeWidget::RenderMappingWarning()
{
    const ImGuiStyle& style = ImGui::GetStyle();
    PanelIcon(ICON_INFORMATION, Colors::kTextWarning, &m_settings, style.FontSizeBase);
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextWarning));
    ImGui::TextUnformatted(MAPPING_MISSING_TITLE);
    ImGui::PopStyleColor();
    ImGui::TextUnformatted(MAPPING_MISSING_ADVICE);
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
}

void
SourceCodeWidget::RenderWorkloadSamplingRetry()
{
    constexpr const char* RETRY_PREFIX = "Try to";
    constexpr const char* RETRY_LINK   = "refetch";
    constexpr const char* RETRY_SUFFIX = "source data again.";

    const float spacing = ImGui::CalcTextSize(" ").x;
    const float right_edge =
        ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const auto same_line_if_fits = [spacing, right_edge](float width) {
        if(ImGui::GetItemRectMax().x + spacing + width <= right_edge)
        {
            ImGui::SameLine(0.0f, spacing);
        }
    };
    const float link_width   = ImGui::CalcTextSize(RETRY_LINK).x;
    const float suffix_width = ImGui::CalcTextSize(RETRY_SUFFIX).x;
    same_line_if_fits(ImGui::CalcTextSize(RETRY_PREFIX).x + link_width + suffix_width +
                      spacing * 2.0f);
    ImGui::TextDisabled("%s", RETRY_PREFIX);
    same_line_if_fits(link_width);
    if(ImGui::TextLink(RETRY_LINK))
    {
        m_retry_workload_sampling();
    }
    same_line_if_fits(suffix_width);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", RETRY_SUFFIX);
    ImGui::PopTextWrapPos();
}

void
SourceCodeWidget::Render()
{
    if(m_lines.empty())
    {
        if(m_mapping_missing)
        {
            RenderMappingWarning();
        }
        else
        {
            RenderEmptyState("source code", m_source_file_uuid != 0
                                                ? "No source lines."
                                                : "No file loaded");
        }
        if(m_can_retry_workload_sampling)
        {
            RenderWorkloadSamplingRetry();
        }
        return;
    }

    constexpr int columns_count = ColumnIndex(SourceColumn::kCount);
    static_assert(columns_count == 5);
    static_assert(
        sampling_columns_match_renderer(ColumnIndex(SourceColumn::kSamplingState),
                                        ColumnIndex(SourceColumn::kWaveOccupancy),
                                        ColumnIndex(SourceColumn::kActiveThreads),
                                        ColumnIndex(SourceColumn::kSourceText)),
        "Source sampling columns must match the renderer's column layout.");
    CalculateLineNumberWidth(static_cast<size_t>(m_largest_line_number));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        m_settings.GetDefaultStyle().WindowPadding);
    if(!ImGui::BeginTable("SourceCodeSamplingColumns", columns_count,
                          m_table_flags | ImGuiTableFlags_Reorderable, ImVec2(0.0f, 0.0f),
                          CalculateTableInnerWidth()))
    {
        ImGui::PopStyleVar();
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    SetupColumns();
    RenderHeaders();
    UpdateTableInnerWidth(ColumnIndex(SourceColumn::kSourceText));
    RenderTableContextMenu();

    const ImU32 background_color = m_settings.GetColor(Colors::kTransparent);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,
                        ImVec2(ImGui::GetStyle().CellPadding.x, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Header, background_color);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, background_color);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, background_color);

    std::optional<uint32_t> scroll_target;
    // The ISA pane can request another file before the view processes the switch.
    if(m_line_selection.source_scroll_file == LineSelection::UNSELECTED ||
       m_line_selection.source_scroll_file == m_source_file_uuid)
    {
        scroll_target = TakeScrollTarget(m_line_selection.source_scroll_line);
    }
    RenderClippedRows(m_lines.size(), scroll_target,
                      [this](uint32_t i) { RenderLine(i); });

    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    ImGui::EndTable();
    ImGui::PopStyleVar();
}

void
SourceCodeWidget::SetupColumns()
{
    ImGui::TableSetupColumn(
        "#",
        ImGuiTableColumnFlags_NoResize | ImGuiTableColumnFlags_NoHide |
            ImGuiTableColumnFlags_NoReorder | ImGuiTableColumnFlags_WidthFixed,
        m_line_num_width);

    m_sampling_renderer.SetupColumns();
    ImGui::TableSetupColumn("Source code", ImGuiTableColumnFlags_NoHide |
                                               ImGuiTableColumnFlags_WidthStretch);
}

void
SourceCodeWidget::RenderHeaders()
{
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    if(ImGui::TableSetColumnIndex(ColumnIndex(SourceColumn::kLineNumber)))
    {
        CenterNextTextItem("#");
        ImGui::TableHeader("#");
    }
    m_sampling_renderer.RenderHeaders(
        ColumnIndex(SourceColumn::kSamplingState),
        m_shown_scope == SourceSamplingScope::kWorkload
            ? SamplingStateRenderer::CodePane::kSourceWorkload
            : SamplingStateRenderer::CodePane::kSource);
    SamplingStateRenderer::RenderHeaderWithTooltip(ColumnIndex(SourceColumn::kSourceText),
                                                   "Source code",
                                                   SOURCE_CODE_HEADER_TOOLTIP);
}

void
SourceCodeWidget::RenderLine(uint32_t index)
{
    const SourceRow& source_row  = m_lines[index];
    const uint64_t   display_num = source_row.line_number;
    bool             row_clicked = BeginCodeRow(source_row.id, source_row.id);

    ImGui::TextColored(m_line_num_color, "%*llu", static_cast<int>(m_line_num_digits),
                       static_cast<unsigned long long>(display_num));

    ImGui::PushID(static_cast<int>(index));
    row_clicked |= m_sampling_renderer.RenderCells(
        source_row, m_hottest_samples, ColumnIndex(SourceColumn::kSamplingState));
    if(ImGui::TableSetColumnIndex(ColumnIndex(SourceColumn::kSourceText)))
    {
        m_line_colors.clear();
        for(const SyntaxSpan& span : source_row.syntax_spans)
        {
            m_line_colors.push_back(
                { span.begin, span.end, m_settings.GetSyntaxColor(span.token) });
        }
        row_clicked |= CopyableTextUnformatted(
            source_row.content.c_str(), "source", COPY_DATA_NOTIFICATION, false, true,
            nullptr, m_line_colors.data(), m_line_colors.size());
    }
    ImGui::PopID();

    if(row_clicked)
    {
        m_line_selection.selected_line   = source_row.id;
        m_line_selection.isa_scroll_line = source_row.id;
    }
}

IsaCodeWidget::IsaCodeWidget(LineSelection& selection)
: BaseCodeWidget(selection)
{}

void
IsaCodeWidget::Load(const PcSamplingData& data, uint64_t code_object_uuid,
                    const IsaDataBuilder::PreparedSamplingData& sampling)
{
    m_entries = IsaDataBuilder::BuildInstructions(data, code_object_uuid);
    m_largest_code_object_offset = 0;
    for(const IsaRow& row : m_entries)
    {
        m_largest_code_object_offset =
            std::max(m_largest_code_object_offset, row.code_object_offset);
    }
    UpdateSourceLocations(data);
    UpdateSampling(sampling);
}

void
IsaCodeWidget::UpdateSourceLocations(const PcSamplingData& data)
{
    IsaDataBuilder::UpdateSourceLocations(m_entries, data);
    RebuildRowIndex(m_entries.size(), [this](uint32_t i) {
        const InstructionSourceLine* frame =
            IsaDataBuilder::HighestSourceFrame(m_entries[i].source_frames);
        return frame != nullptr ? frame->source_line_uuid : LineSelection::UNSELECTED;
    });
}

void
IsaCodeWidget::UpdateSampling(const IsaDataBuilder::PreparedSamplingData& sampling)
{
    m_hottest_samples = IsaDataBuilder::UpdateSampling(m_entries, sampling);
}

void
IsaCodeWidget::Render()
{
    if(m_entries.empty())
    {
        RenderEmptyState("ISA instructions", "No ISA loaded");
        return;
    }

    constexpr int columns_count = ColumnIndex(IsaColumn::kCount);
    static_assert(columns_count == 6);
    static_assert(sampling_columns_match_renderer(ColumnIndex(IsaColumn::kSamplingState),
                                                  ColumnIndex(IsaColumn::kWaveOccupancy),
                                                  ColumnIndex(IsaColumn::kActiveThreads),
                                                  ColumnIndex(IsaColumn::kOffset)),
                  "ISA sampling columns must match the renderer's column layout.");
    CalculateLineNumberWidth(m_entries.size());

    // A new layout ID prevents saved dropdown layouts from restoring column settings.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        m_settings.GetDefaultStyle().WindowPadding);
    if(!ImGui::BeginTable("IsaCodeSamplingColumns", columns_count,
                          m_table_flags | ImGuiTableFlags_Reorderable, ImVec2(0.0f, 0.0f),
                          CalculateTableInnerWidth()))
    {
        ImGui::PopStyleVar();
        return;
    }

    ImGui::TableSetupScrollFreeze(0, 1);
    SetupColumns();
    RenderHeaders();
    UpdateTableInnerWidth(ColumnIndex(IsaColumn::kInstruction));
    RenderTableContextMenu();

    const ImU32 background_color = m_settings.GetColor(Colors::kTransparent);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,
                        ImVec2(ImGui::GetStyle().CellPadding.x, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Header, background_color);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, background_color);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, background_color);

    RenderClippedRows(m_entries.size(),
                      TakeScrollTarget(m_line_selection.isa_scroll_line),
                      [this](uint32_t i) { RenderLine(i); });

    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    ImGui::EndTable();
    ImGui::PopStyleVar();
}

void
IsaCodeWidget::SetupColumns()
{
    // NoResize makes ImGui reapply the calculated widths after data or font changes.
    const ImGuiTableColumnFlags numeric_column_flags =
        ImGuiTableColumnFlags_NoResize | ImGuiTableColumnFlags_WidthFixed;
    ImGui::TableSetupColumn("#",
                            ImGuiTableColumnFlags_NoHide |
                                ImGuiTableColumnFlags_NoReorder | numeric_column_flags,
                            m_line_num_width);

    m_sampling_renderer.SetupColumns();
    char largest_offset_text[CODE_OBJECT_OFFSET_TEXT_CAPACITY] = {};
    std::snprintf(largest_offset_text, sizeof(largest_offset_text),
                  CODE_OBJECT_OFFSET_FORMAT,
                  static_cast<unsigned long long>(m_largest_code_object_offset));
    const float offset_column_width = std::max(
        ImGui::CalcTextSize("Offset").x, ImGui::CalcTextSize(largest_offset_text).x);
    ImGui::TableSetupColumn("Offset", numeric_column_flags, offset_column_width);
    ImGui::TableSetupColumn("ISA", ImGuiTableColumnFlags_NoHide |
                                       ImGuiTableColumnFlags_WidthStretch);
}

void
IsaCodeWidget::RenderHeaders()
{
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    if(ImGui::TableSetColumnIndex(ColumnIndex(IsaColumn::kLineNumber)))
    {
        CenterNextTextItem("#");
        ImGui::TableHeader("#");
    }
    m_sampling_renderer.RenderHeaders(ColumnIndex(IsaColumn::kSamplingState));
    SamplingStateRenderer::RenderHeaderWithTooltip(
        ColumnIndex(IsaColumn::kOffset), "Offset", CODE_OBJECT_OFFSET_HEADER_TOOLTIP);
    SamplingStateRenderer::RenderHeaderWithTooltip(ColumnIndex(IsaColumn::kInstruction),
                                                   "ISA", ISA_INSTRUCTION_HEADER_TOOLTIP,
                                                   render_instruction_color_legend);
}

void
IsaCodeWidget::RenderLine(uint32_t index)
{
    const IsaRow&                isa_row = m_entries[index];
    const InstructionSourceLine* frame =
        IsaDataBuilder::HighestSourceFrame(isa_row.source_frames);
    bool row_clicked =
        BeginCodeRow(isa_row.id, frame != nullptr ? frame->source_line_uuid
                                                  : LineSelection::UNSELECTED);

    ImGui::TextColored(m_line_num_color, "%*u", static_cast<int>(m_line_num_digits),
                       index + 1);

    ImGui::PushID(static_cast<int>(index));
    row_clicked |= m_sampling_renderer.RenderCells(
        isa_row, m_hottest_samples, ColumnIndex(IsaColumn::kSamplingState));
    ImGui::PopID();

    if(ImGui::TableSetColumnIndex(ColumnIndex(IsaColumn::kOffset)))
    {
        char offset_text[CODE_OBJECT_OFFSET_TEXT_CAPACITY] = {};
        std::snprintf(offset_text, sizeof(offset_text), CODE_OBJECT_OFFSET_FORMAT,
                      static_cast<unsigned long long>(isa_row.code_object_offset));
        ImGui::PushID(static_cast<int>(index));
        row_clicked |= CopyableTextUnformatted(offset_text, "offset",
                                               COPY_DATA_NOTIFICATION, false, true);
        ImGui::PopID();
    }

    if(ImGui::TableSetColumnIndex(ColumnIndex(IsaColumn::kInstruction)))
    {
        ImGui::PushID(static_cast<int>(index));
        const TextColorRange mnemonic_color{ isa_row.mnemonic_begin, isa_row.mnemonic_end,
                                             m_settings.GetColor(instruction_color(
                                                 isa_row.instruction_kind)) };
        const size_t         color_count =
            isa_row.instruction_kind == IsaDataBuilder::InstructionKind::kUnknown ? 0 : 1;
        row_clicked |= CopyableTextUnformatted(isa_row.instruction.c_str(), "instruction",
                                               COPY_DATA_NOTIFICATION, false, true,
                                               nullptr, &mnemonic_color, color_count);
        if(BeginItemTooltipStyled())
        {
            ImGui::Text("Instruction type: %s", isa_row.instruction_type_name.c_str());
            EndTooltipStyled();
        }
        ImGui::PopID();
    }

    if(row_clicked && frame != nullptr &&
       frame->source_line_uuid != LineSelection::UNSELECTED)
    {
        m_line_selection.selected_line      = frame->source_line_uuid;
        m_line_selection.source_scroll_line = frame->source_line_uuid;
        m_line_selection.source_scroll_file = frame->source_file_uuid;
    }
}

}  // namespace View
}  // namespace RocProfVis
