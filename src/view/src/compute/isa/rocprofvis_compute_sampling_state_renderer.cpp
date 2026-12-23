// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_compute_sampling_state_renderer.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <utility>

#include "imgui_internal.h"

#include "widgets/rocprofvis_gui_helpers.h"

namespace RocProfVis
{
namespace View
{

constexpr float       SAMPLING_BAR_HEIGHT_FRACTION           = 0.9f;
constexpr const char* SAMPLING_STATE_COLUMN_LABEL            = "Sampling State";
constexpr const char* ISSUE_STATE_COLUMN_LABEL                        = "Execution State";
constexpr float       STALL_REASON_TOOLTIP_REASON_WIDTH_IN_CHARACTERS = 42.0f;
constexpr float       STALL_REASON_TOOLTIP_MAX_HEIGHT_FRACTION        = 0.5f;
constexpr float       STALL_REASON_TOOLTIP_SCROLL_LINES               = 3.0f;
constexpr float       SAMPLING_BAR_TEXT_PADDING_IN_CHARACTERS         = 0.35f;
constexpr double      SAMPLING_BAR_PERCENT_SCALE                      = 100.0;
constexpr float       SAMPLE_METRIC_TOOLTIP_WIDTH_IN_CHARACTERS       = 64.0f;
constexpr float       ISSUE_STATE_BACKGROUND_ALPHA                    = 0.35f;
constexpr float       ISSUE_STATE_SINGLE_COLOR_ALPHA                  = 0.2f;

static float
get_issue_state_label_width()
{
    float width = 0.0f;
    for(const IsaDataBuilder::IssueStateInfo& state : IsaDataBuilder::ISSUE_STATES)
    {
        width = std::max(width, ImGui::CalcTextSize(state.GetLabel()).x);
    }
    return width + ImGui::CalcTextSize(" >99.9%").x;
}

struct SampleMetricPresentation
{
    const char* label;
    const char* title;
    const char* isa_description;
    const char* source_description;
    // Source lines showing the trace's stored whole-workload states.
    const char* source_workload_description;
    const char* developer_information;
};

static const SampleMetricPresentation&
get_sample_metric_presentation(SamplingStateRenderer::Metric metric)
{
    static constexpr SampleMetricPresentation OCCUPANCY{
        "Wave occupancy %", "Wave occupancy",
        "Wave occupancy (%) reported by the profiler at sampled PCs.\n"
        "Average of this instruction's sampling records,\n"
        "weighted by each record's sample count.\n"
        "Bar scale: 0-100%, independent of the hottest instruction.",
        "Wave occupancy (%) reported by the profiler at sampled PCs.\n"
        "Average across instructions mapped to this source line,\n"
        "weighted by sample count.\n"
        "Bar scale: 0-100%, independent of the hottest source line.",
        "Wave occupancy (%) the profiler stored for this source line\n"
        "across the whole workload.\n"
        "Bar scale: 0-100%, independent of the hottest source line.",
        "DB: compute_pc_sample_state.wave_occupancy_percent\n"
        "Whole-workload source lines: the stored value of the state owned by the line.\n"
        "ISA: group by instruction_uuid. Source: first primary mapping per instruction\n"
        "in the selected file; duplicate mappings and inline frames do not add weight.\n"
        "SUM(total_count * percent) / SUM(total_count), ignoring zero-sample states.\n"
        "Missing measurements propagate; invalid values or weight overflow are "
        "unavailable.\n"
        "Bar scale: 0-100%, independent of sample hotness."
    };
    static constexpr SampleMetricPresentation ACTIVE_THREADS{
        "Active threads %", "Active threads",
        "Active-thread percentage reported by the profiler at sampled PCs.\n"
        "Average of this instruction's sampling records,\n"
        "weighted by each record's sample count.\n"
        "Separate from issued/stalled sample shares; bar scale: 0-100%.",
        "Active-thread percentage reported by the profiler at sampled PCs.\n"
        "Average across instructions mapped to this source line,\n"
        "weighted by sample count.\n"
        "Separate from issued/stalled sample shares; bar scale: 0-100%.",
        "Active-thread percentage the profiler stored for this source line\n"
        "across the whole workload.\n"
        "Separate from issued/stalled sample shares; bar scale: 0-100%.",
        "DB: compute_pc_sample_state.active_thread_percent\n"
        "Whole-workload source lines: the stored value of the state owned by the line.\n"
        "ISA: group by instruction_uuid. Source: first primary mapping per instruction\n"
        "in the selected file; duplicate mappings and inline frames do not add weight.\n"
        "SUM(total_count * percent) / SUM(total_count), ignoring zero-sample states.\n"
        "Missing measurements propagate; invalid values or weight overflow are "
        "unavailable.\n"
        "Bar scale: 0-100%, independent of sample hotness."
    };
    return metric == SamplingStateRenderer::Metric::kWaveOccupancy ? OCCUPANCY
                                                                   : ACTIVE_THREADS;
}

constexpr SamplingStateRenderer::Metric SAMPLING_COLUMN_METRICS[] = {
    SamplingStateRenderer::Metric::kSamplingState,
    SamplingStateRenderer::Metric::kWaveOccupancy,
    SamplingStateRenderer::Metric::kActiveThreads,
    SamplingStateRenderer::Metric::kIssueStateCounts
};
static_assert(std::size(SAMPLING_COLUMN_METRICS) ==
              static_cast<size_t>(SamplingStateRenderer::Metric::kCount));
static_assert(
    [] {
        for(size_t i = 0; i < std::size(SAMPLING_COLUMN_METRICS); ++i)
        {
            if(static_cast<size_t>(SAMPLING_COLUMN_METRICS[i]) != i)
            {
                return false;
            }
        }
        return true;
    }(),
    "Sampling columns must follow the Metric enum order.");

static const char*
get_sampling_column_label(SamplingStateRenderer::Metric metric)
{
    if(metric == SamplingStateRenderer::Metric::kIssueStateCounts)
    {
        return ISSUE_STATE_COLUMN_LABEL;
    }
    return metric == SamplingStateRenderer::Metric::kSamplingState
               ? SAMPLING_STATE_COLUMN_LABEL
               : get_sample_metric_presentation(metric).label;
}

static const IsaDataBuilder::PercentageSummary&
get_sample_metric_summary(const IsaDataBuilder::SamplingRow& row,
                          SamplingStateRenderer::Metric      metric)
{
    return metric == SamplingStateRenderer::Metric::kWaveOccupancy ? row.wave_occupancy
                                                                   : row.active_threads;
}

static void
push_sample_metric_tooltip_wrap()
{
    const float width =
        std::min(ImGui::CalcTextSize("0").x * SAMPLE_METRIC_TOOLTIP_WIDTH_IN_CHARACTERS,
                 ImGui::GetWindowViewport()->WorkSize.x -
                     ImGui::GetStyle().WindowPadding.x * 2.0f);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() +
                           std::max(width, ImGui::GetTextLineHeight()));
}

struct StallReasonPresentation
{
    IsaDataBuilder::StallReasonKind kind;
    Colors                          color;
};

struct IssueStatePresentation
{
    IsaDataBuilder::IssueStateKind kind;
    Colors                         color;
};

constexpr IssueStatePresentation ISSUE_STATE_PRESENTATIONS[] = {
    { IsaDataBuilder::IssueStateKind::kNoInstruction, Colors::kTextDim },
    { IsaDataBuilder::IssueStateKind::kValu, Colors::kIsaValu },
    { IsaDataBuilder::IssueStateKind::kDualValu, Colors::kIsaValu },
    { IsaDataBuilder::IssueStateKind::kMatrix, Colors::kIsaMatrix },
    { IsaDataBuilder::IssueStateKind::kScalar, Colors::kIsaScalar },
    { IsaDataBuilder::IssueStateKind::kTex, Colors::kIsaFlat },
    { IsaDataBuilder::IssueStateKind::kFlat, Colors::kIsaFlat },
    { IsaDataBuilder::IssueStateKind::kLds, Colors::kIsaLds },
    { IsaDataBuilder::IssueStateKind::kLdsDirect, Colors::kIsaLds },
    { IsaDataBuilder::IssueStateKind::kExport, Colors::kIsaInternal },
    { IsaDataBuilder::IssueStateKind::kMessage, Colors::kIsaInternal },
    { IsaDataBuilder::IssueStateKind::kBarrier, Colors::kIsaBarrier },
    { IsaDataBuilder::IssueStateKind::kBranchTaken, Colors::kIsaBranch },
    { IsaDataBuilder::IssueStateKind::kBranchNotTaken, Colors::kPcSamplingBranchNotTaken },
    { IsaDataBuilder::IssueStateKind::kJump, Colors::kIsaBranch },
    { IsaDataBuilder::IssueStateKind::kOther, Colors::kTextDim }
};
static_assert(std::size(ISSUE_STATE_PRESENTATIONS) ==
              static_cast<size_t>(IsaDataBuilder::IssueStateKind::kUnknown));
static_assert([] {
    for(size_t i = 0; i < std::size(ISSUE_STATE_PRESENTATIONS); ++i)
    {
        if(static_cast<size_t>(ISSUE_STATE_PRESENTATIONS[i].kind) != i ||
           IsaDataBuilder::ISSUE_STATES[i].kind != ISSUE_STATE_PRESENTATIONS[i].kind)
        {
            return false;
        }
    }
    return true;
}());

static Colors
get_issue_state_color(IsaDataBuilder::IssueStateKind kind)
{
    const size_t index = static_cast<size_t>(kind);
    return index < std::size(ISSUE_STATE_PRESENTATIONS)
               ? ISSUE_STATE_PRESENTATIONS[index].color
               : Colors::kTextDim;
}

static void
render_issue_state_color_legend()
{
    std::array<ColorLegendEntry, std::size(ISSUE_STATE_PRESENTATIONS) + 1> entries;
    for(size_t i = 0; i < std::size(ISSUE_STATE_PRESENTATIONS); ++i)
    {
        const IsaDataBuilder::IssueStateInfo& state = IsaDataBuilder::ISSUE_STATES[i];
        entries[i] = { state.name, ISSUE_STATE_PRESENTATIONS[i].color, state.description };
    }
    entries.back() = { "Unknown", Colors::kTextDim, "Unrecognized or missing state label" };
    SamplingStateRenderer::RenderColorLegend("##IssueStateLegend", entries.data(),
                                             entries.size(), true);
}

constexpr StallReasonPresentation STALL_REASON_PRESENTATIONS[] = {
    { IsaDataBuilder::StallReasonKind::kInstructionFetch,
      Colors::kPcSamplingInstructionFetch },
    { IsaDataBuilder::StallReasonKind::kAluDependency, Colors::kPcSamplingAluDependency },
    { IsaDataBuilder::StallReasonKind::kWaitcnt, Colors::kPcSamplingWaitcnt },
    { IsaDataBuilder::StallReasonKind::kInternalInstruction,
      Colors::kPcSamplingInternalInstruction },
    { IsaDataBuilder::StallReasonKind::kBarrier, Colors::kPcSamplingBarrier },
    { IsaDataBuilder::StallReasonKind::kArbiter, Colors::kPcSamplingArbiter },
    { IsaDataBuilder::StallReasonKind::kPipelineStall, Colors::kPcSamplingPipelineStall },
    { IsaDataBuilder::StallReasonKind::kOtherWait, Colors::kPcSamplingOtherWait },
    { IsaDataBuilder::StallReasonKind::kSleeping, Colors::kPcSamplingSleeping }
};
constexpr StallReasonPresentation UNKNOWN_STALL_REASON_PRESENTATION{
    IsaDataBuilder::StallReasonKind::kUnknown, Colors::kTextDim
};

// get_stall_reason_presentation indexes STALL_REASON_PRESENTATIONS by enum value, so the
// array must stay in StallReasonKind order and cover every reason before kUnknown.
static_assert(std::size(STALL_REASON_PRESENTATIONS) ==
              static_cast<size_t>(IsaDataBuilder::StallReasonKind::kUnknown));

constexpr bool
stall_reason_presentations_in_enum_order()
{
    for(size_t i = 0; i < std::size(STALL_REASON_PRESENTATIONS); ++i)
    {
        if(static_cast<size_t>(STALL_REASON_PRESENTATIONS[i].kind) != i)
        {
            return false;
        }
    }
    return true;
}
static_assert(stall_reason_presentations_in_enum_order());

constexpr HeaderTooltipText SAMPLING_STATE_HEADER_TOOLTIP{
    "Samples for each ISA instruction in the selected kernel.",
    "DB: compute_pc_sample_state; group by instruction_uuid.\n"
    "T = SUM(total_count), I = SUM(issue_count), S = SUM(stall_count).\n"
    "H = MAX(T) across displayed instructions excluding invalid counts.\n"
    "R = SUM(normalized reason counts).\n"
    "Reason DB: compute_pc_sample_stall_reason, joined by pc_sample_state_uuid;\n"
    "names: compute_pc_sample_stall_reason_lookup.text via lookup UUID.\n"
    "Valid: every state has non-NULL progress counts; I <= T and S <= T - I.\n"
    "Cell-width fractions: total = T/H, issued = I/H, stalled = S/H.\n"
    "Each reason = (S/H) * reason_count / max(S, R); no fill for zero denominator.\n"
    "Order: issued first, then reasons by count descending, name ascending.\n"
    "Gray fractions: missing stall reasons = max(S - R, 0)/H; progress = (T - I - S)/H.\n"
    "Per state, OTHER_WAIT/OTHER includes SDK-prefixed aliases. Subtract issued only if\n"
    "raw reasons = total_count, issue_count + stall_count = total_count, and OTHER "
    "suffices.\n"
    "Cell tooltip: 100 * count/T, including Issued; zero T gives 0%.\n"
    "Missing progress gives a gray total bar; invalid counts or zero H give no bar.\n"
    "Failed stall details retain total-only bars; failed sample loading disables the "
    "column."
};

constexpr HeaderTooltipText SOURCE_SAMPLING_STATE_HEADER_TOOLTIP{
    "Samples from the selected kernel mapped to each source line.",
    "DB: compute_pc_sample_state + compute_pc_sample_stall_reason and reason lookup.\n"
    "Map instruction_uuid through compute_instruction_source_line (highest "
    "frame_index).\n"
    "Equal indices keep the first mapping; include only the selected file's lines.\n"
    "A highest frame with an unknown line number maps to no line.\n"
    "Sum total/issued/stalled counts and normalized reasons across mapped instructions.\n"
    "Normalize issued samples out of OTHER_WAIT per sample state before summing.\n"
    "T/I/S = line total/issued/stalled counts.\n"
    "H = hottest displayed source line excluding invalid counts.\n"
    "R = line normalized reason total. Bar fractions: total T/H, issued I/H.\n"
    "Each stall reason: (S/H) * reason_count / max(S, R).\n"
    "Order: issued first; reasons by descending count, then ascending name.\n"
    "Gray: unclassified stalls and progress; missing progress is neutral.\n"
    "Invalid counts do not set the scale or draw a bar.\n"
    "Missing counts propagate; any invalid contributing sample state invalidates the "
    "line.\n"
    "Cell tooltip: count/T * 100 for Issued and each reason; zero denominator gives 0%.\n"
    "Failed stall details retain total-only bars; failed sample loading disables the "
    "column."
};

constexpr HeaderTooltipText SOURCE_WORKLOAD_SAMPLING_STATE_HEADER_TOOLTIP{
    "Samples across the whole workload for each source line.",
    "Turn on \"Aggregated mode\" to see samples from the selected kernel.\n"
    "DB: compute_pc_sample_state rows owned by a source line (source_line_uuid),\n"
    "with compute_pc_sample_stall_reason and the reason lookup.\n"
    "The profiler stores one state per line, covering every kernel and every inline\n"
    "frame on that line. Nothing is summed here; include only the selected file's "
    "lines.\n"
    "T/I/S = line total/issued/stalled counts.\n"
    "H = hottest displayed source line excluding invalid counts.\n"
    "R = line normalized reason total. Bar fractions: total T/H, issued I/H.\n"
    "Each stall reason: (S/H) * reason_count / max(S, R).\n"
    "Order: issued first; reasons by descending count, then ascending name.\n"
    "Gray: unclassified stalls and progress; missing progress is neutral.\n"
    "Invalid counts do not set the scale or draw a bar.\n"
    "Cell tooltip: count/T * 100 for Issued and each reason; zero denominator gives 0%.\n"
    "Failed stall details retain total-only bars; failed sample loading disables the "
    "column."
};

constexpr const char* SAMPLING_STATE_NO_SAMPLES_TOOLTIP =
    "No PC samples recorded for this line.";
constexpr const char* SAMPLING_STATE_MISSING_ISSUED_COUNTS_TOOLTIP =
    "Issued sample counts unavailable.";
constexpr const char* SAMPLING_STATE_MISSING_STALLED_COUNTS_TOOLTIP =
    "Stalled sample counts unavailable.";
constexpr const char* SAMPLING_STATE_MISSING_PROGRESS_COUNTS_TOOLTIP =
    "No issued/stalled data recorded.\n"
    "Host-trap sampling does not collect stall data (expected).";
constexpr const char* SAMPLING_STATE_INVALID_COUNTS_TOOLTIP =
    "Issued/stalled counts are inconsistent with total samples.";
constexpr const char* SAMPLING_STATE_SAMPLE_COUNT_TOOLTIP = "Samples: %s";
constexpr const char* SAMPLING_STATE_BAR_PERCENT_TOOLTIP =
    "Bar: %.1f%% of maximum samples.";
constexpr const char* SAMPLING_STATE_LOADING_TOOLTIP = "Loading sampling data...";
constexpr const char* SAMPLING_STATE_FAILED_TOOLTIP =
    "Sampling data could not be loaded.\nRight-click a column header to retry.";
constexpr const char* SAMPLING_STATE_TOTALS_ONLY_TOOLTIP =
    "Stall details could not be loaded. The bar shows total samples.";
constexpr const char* SAMPLING_STATE_LOADING_DETAILS_TOOLTIP =
    "Loading stall details. The bar shows total samples.";

constexpr const char* SAMPLING_STATE_ISSUED_TEXT                = "Issued";
constexpr const char* SAMPLING_STATE_UNCLASSIFIED_STALLS_TEXT   = "Unclassified stalls";
constexpr const char* SAMPLING_STATE_UNCLASSIFIED_PROGRESS_TEXT = "Unclassified progress";
constexpr const char* STALL_REASON_TOOLTIP_SUMMARY = "Stalled: %s/%s (%.1f%%)";
constexpr const char* STALL_REASON_TOOLTIP_NO_STALLS =
    "No stalled samples were recorded for this line.";
constexpr const char* STALL_REASON_TOOLTIP_UNAVAILABLE =
    "No stall-reason details were recorded for this line.";
constexpr const char* STALL_REASON_TOOLTIP_OVERFLOW =
    "Stall-reason counts exceed the supported range; the reason breakdown is "
    "unavailable.";
constexpr const char* STALL_REASON_TOOLTIP_COUNT_MISMATCH =
    "Reason data classifies %s samples; expected %s stalled samples.";
constexpr const char* STALL_REASON_BAR_NORMALIZED_TOOLTIP =
    "Colors are scaled to fit the stalled portion because the recorded reason total "
    "exceeds the stalled count.";
constexpr const char* SAMPLING_STATE_TOOLTIP_COLUMN_HEADERS[] = {
    "Color", SAMPLING_STATE_COLUMN_LABEL, "Samples", "% of Samples"
};
constexpr ImGuiTableFlags STALL_REASON_TOOLTIP_TABLE_FLAGS =
    ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg |
    ImGuiTableFlags_BordersInnerV;

struct CodeCellBounds
{
    ImVec2 start;
    ImVec2 size;

    ImVec2 End() const { return ImVec2(start.x + size.x, start.y + size.y); }
};

struct CodeCellInteraction
{
    bool clicked;
    bool hovered;
};

static CodeCellBounds
get_code_cell_bounds()
{
    return { ImGui::GetCursorScreenPos(),
             ImVec2(std::max(0.0f, ImGui::GetContentRegionAvail().x),
                    ImGui::GetTextLineHeight()) };
}

static CodeCellInteraction
finish_code_cell(const CodeCellBounds& cell, const char* interaction_id,
                 bool disabled = false)
{
    ImGui::SetCursorScreenPos(cell.start);
    ImGui::BeginDisabled(disabled);
    const bool clicked = ImGui::InvisibleButton(interaction_id, cell.size);
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    ImGui::EndDisabled();
    return { clicked, hovered };
}

static const StallReasonPresentation&
get_stall_reason_presentation(IsaDataBuilder::StallReasonKind kind)
{
    const uint32_t index = static_cast<uint32_t>(kind);
    if(index < std::size(STALL_REASON_PRESENTATIONS))
    {
        return STALL_REASON_PRESENTATIONS[index];
    }
    return UNKNOWN_STALL_REASON_PRESENTATION;
}

static void
render_sampling_color_swatch(const char* text, ImU32 color, float size_fraction = 1.0f)
{
    ImGui::PushID(text);
    const float line_height = ImGui::GetTextLineHeight();
    const float swatch_size = line_height * size_fraction;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (line_height - swatch_size) * 0.5f);
    ImGui::ColorButton("##reason_color", ImGui::ColorConvertU32ToFloat4(color),
                       ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoInputs |
                           ImGuiColorEditFlags_NoDragDrop,
                       ImVec2(swatch_size, swatch_size));
    ImGui::PopID();
}

static void
render_sampling_state_color_legend()
{
    std::array<ColorLegendEntry, std::size(STALL_REASON_PRESENTATIONS) + 2> entries{};
    entries.front() = { SAMPLING_STATE_ISSUED_TEXT, Colors::kTextSuccess };
    for(size_t i = 0; i < std::size(STALL_REASON_PRESENTATIONS); ++i)
    {
        const StallReasonPresentation& presentation = STALL_REASON_PRESENTATIONS[i];
        entries[i + 1] = { IsaDataBuilder::GetStallReasonName(presentation.kind),
                           presentation.color };
    }
    entries.back() = { "Unknown / unclassified / N/A", Colors::kTextDim };
    SamplingStateRenderer::RenderColorLegend("##SamplingStateColorLegend", entries.data(),
                                             entries.size());
}

void
SamplingStateRenderer::RenderColorLegend(const char* id, const ColorLegendEntry* entries,
                                         size_t count, bool show_descriptions)
{
    SettingsManager& settings                   = SettingsManager::GetInstance();
    constexpr float  SWATCH_SIZE_FRACTION       = 0.7f;
    constexpr float  CELL_PADDING_IN_CHARACTERS = 0.25f;
    ImGui::PushStyleVar(
        ImGuiStyleVar_CellPadding,
        ImVec2(ImGui::CalcTextSize(" ").x * CELL_PADDING_IN_CHARACTERS, 0.0f));
    const ImGuiTableFlags flags =
        ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoHostExtendX |
        ImGuiTableFlags_NoPadOuterX | ImGuiTableFlags_NoSavedSettings;
    if(ImGui::BeginTable(id, show_descriptions ? 3 : 2, flags))
    {
        for(size_t i = 0; i < count; ++i)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            render_sampling_color_swatch(entries[i].name,
                                         settings.GetColor(entries[i].color),
                                         SWATCH_SIZE_FRACTION);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(entries[i].name);
            if(show_descriptions)
            {
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(entries[i].description);
            }
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
}

SamplingStateRenderer::SamplingStateRenderer(SettingsManager& settings)
: m_settings(settings)
{}

void
SamplingStateRenderer::RenderHeaderWithTooltip(int column, const char* label,
                                               const HeaderTooltipText& tooltip,
                                               void (*render_user_content)())
{
    if(!ImGui::TableSetColumnIndex(column))
    {
        return;
    }
    ImGui::TableHeader(label);
    RenderHeaderTooltip(tooltip, render_user_content);
}

void
SamplingStateRenderer::RenderHeaderTooltip(const HeaderTooltipText& tooltip,
                                           void (*render_user_content)())
{
    if(!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
    {
        return;
    }

    BeginTooltipStyled();
    if(tooltip.user_description)
    {
        ImGui::TextUnformatted(tooltip.user_description);
    }
    if(render_user_content)
    {
        render_user_content();
    }
#ifdef ROCPROFVIS_DEVELOPER_MODE
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextDisabled("Developer information");
    ImGui::TextUnformatted(tooltip.developer_information);
#endif
    EndTooltipStyled();
}

bool
SamplingStateRenderer::IsDisabled(Metric metric) const
{
    const SamplingLoadState state = metric == Metric::kIssueStateCounts
                                        ? m_load_states.issue_states
                                        : m_load_states.sampling;
    return state == SamplingLoadState::kLoading || state == SamplingLoadState::kFailed;
}

void
SamplingStateRenderer::DrawBarValue(const BarPresentation& bar, const ImVec2& cell_start,
                                    const ImVec2& cell_size, float bar_width)
{
    const std::string text = IsaDataBuilder::FormatSamplePercentage(
        { bar.available ? SamplingAvailability::kValid : SamplingAvailability::kMissing,
          bar.percent });
    const ImVec2 cell_end(cell_start.x + cell_size.x, cell_start.y + cell_size.y);
    ImDrawList*  draw_list = ImGui::GetWindowDrawList();
    const float  text_padding =
        ImGui::CalcTextSize("0").x * SAMPLING_BAR_TEXT_PADDING_IN_CHARACTERS;
    ImVec2 text_start(cell_start.x + text_padding, cell_start.y);
    ImU32  text_color      = m_settings.GetColor(Colors::kTextDim);
    float  filled_text_end = cell_start.x;
    if(bar.available)
    {
        const float text_width     = ImGui::CalcTextSize(text.c_str()).x;
        const bool  text_fits_fill = bar_width >= text_width + text_padding * 2.0f;
        text_color = m_settings.GetColor(text_fits_fill ? Colors::kTextOnAccent
                                                        : Colors::kTextMain);
        if(!text_fits_fill)
        {
            if(cell_size.x - bar_width >= text_width + text_padding * 2.0f)
            {
                // Keep short-fill values fully outside the bar, including zero.
                text_start.x += bar_width;
            }
            else
            {
                // Narrow columns may split the value across filled and empty space.
                filled_text_end = cell_start.x + bar_width;
            }
        }
    }
    if(filled_text_end > cell_start.x)
    {
        draw_list->PushClipRect(ImVec2(filled_text_end, cell_start.y), cell_end, true);
        draw_list->AddText(text_start, text_color, text.c_str());
        draw_list->PopClipRect();
        draw_list->PushClipRect(cell_start, ImVec2(filled_text_end, cell_end.y), true);
        draw_list->AddText(text_start, m_settings.GetColor(Colors::kTextOnAccent),
                           text.c_str());
        draw_list->PopClipRect();
    }
    else
    {
        draw_list->AddText(text_start, text_color, text.c_str());
    }
}

void
SamplingStateRenderer::DrawBar(const BarPresentation& bar, const ImVec2& cell_start,
                               const ImVec2& cell_size)
{
    const ImVec2 cell_end(cell_start.x + cell_size.x, cell_start.y + cell_size.y);
    const float  bar_height = cell_size.y * SAMPLING_BAR_HEIGHT_FRACTION;
    const float  bar_width =
        bar.available
             ? cell_size.x * static_cast<float>(bar.percent / SAMPLING_BAR_PERCENT_SCALE)
             : 0.0f;
    const ImVec2 start(cell_start.x, cell_start.y + (cell_size.y - bar_height) * 0.5f);
    const ImVec2 end(start.x + bar_width, start.y + bar_height);
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    draw_list->PushClipRect(cell_start, cell_end, true);
    if(bar_width > 0.0f)
    {
        if(bar.issue_breakdown)
        {
            DrawIssueStateSegments(*bar.issue_breakdown, start, end);
        }
        else
        {
            draw_list->AddRectFilled(start, end, m_settings.GetColor(bar.color));
        }
        if(bar.breakdown)
        {
            const float issue_width =
                bar_width * static_cast<float>(bar.breakdown->sampling.issue_percent /
                                               SAMPLING_BAR_PERCENT_SCALE);
            const float stall_width =
                bar_width * static_cast<float>(bar.breakdown->sampling.stall_percent /
                                               SAMPLING_BAR_PERCENT_SCALE);
            const ImVec2 issue_end(start.x + issue_width, end.y);
            if(issue_width > 0.0f)
            {
                draw_list->AddRectFilled(start, issue_end,
                                         m_settings.GetColor(Colors::kTextSuccess));
            }
            DrawStallReasonSegments(*bar.breakdown, ImVec2(issue_end.x, start.y),
                                    ImVec2(issue_end.x + stall_width, end.y));
        }
        if(!bar.issue_breakdown)
        {
            draw_list->AddRect(start, end, m_settings.GetColor(Colors::kBorderGray));
        }
    }
    if(bar.show_value)
    {
        DrawBarValue(bar, cell_start, cell_size, bar_width);
    }
    draw_list->PopClipRect();
}

const char*
SamplingStateRenderer::GetMetricStatusText(const SamplingRow& row, Metric metric) const
{
    if(IsDisabled(metric))
    {
        const SamplingLoadState state = metric == Metric::kIssueStateCounts
                                            ? m_load_states.issue_states
                                            : m_load_states.sampling;
        return state == SamplingLoadState::kLoading ? "loading" : "load failed";
    }
    const bool                 issue_states = metric == Metric::kIssueStateCounts;
    const SamplingAvailability availability =
        issue_states ? row.issue_states.availability
                     : get_sample_metric_summary(row, metric).availability;
    if(availability == SamplingAvailability::kValid)
    {
        return nullptr;
    }
    if(availability == SamplingAvailability::kInvalid)
    {
        return "invalid";
    }
    if(row.sample_counts.total_count == 0)
    {
        return "no samples";
    }
    return "not recorded";
}

void
SamplingStateRenderer::RenderMetricValue(const SamplingRow& row, Metric metric)
{
    const SampleMetricPresentation& presentation = get_sample_metric_presentation(metric);
    const IsaDataBuilder::PercentageSummary& summary =
        get_sample_metric_summary(row, metric);
    const std::string value = IsaDataBuilder::FormatSamplePercentage(
        IsDisabled() ? IsaDataBuilder::PercentageSummary{} : summary);
    const char* status = GetMetricStatusText(row, metric);
    if(status)
    {
        ImGui::Text("%s: %s (%s)", presentation.title, value.c_str(), status);
    }
    else
    {
        ImGui::Text("%s: %s", presentation.title, value.c_str());
    }
}

void
SamplingStateRenderer::RenderMetricTooltip(const SamplingRow& row, Metric metric)
{
    BeginTooltipStyled();
    RenderMetricValue(row, metric);
    const std::string samples =
        IsaDataBuilder::FormatSampleCount(row.sample_counts.total_count);
    ImGui::Text(SAMPLING_STATE_SAMPLE_COUNT_TOOLTIP, samples.c_str());
    EndTooltipStyled();
}

void
SamplingStateRenderer::RenderMetricsSummary(const SamplingRow& row)
{
    ImGui::Separator();
    RenderMetricValue(row, Metric::kWaveOccupancy);
    RenderMetricValue(row, Metric::kActiveThreads);
}

bool
SamplingStateRenderer::RenderCell(const SamplingRow& row, uint64_t hottest_samples,
                                  Metric metric)
{
    if(metric == Metric::kIssueStateCounts)
    {
        return RenderIssueStateCell(row);
    }
    const bool      state_metric = metric == Metric::kSamplingState;
    BarPresentation bar;
    bar.show_value = !state_metric;
    if(state_metric)
    {
        bar.available =
            !IsDisabled() && row.sampling.availability != SamplingAvailability::kInvalid;
        bar.percent = row.sampling.availability == SamplingAvailability::kInvalid
                          ? 0.0
                          : IsaDataBuilder::CalculatePercentage(
                                row.sample_counts.total_count, hottest_samples);
        if(m_load_states.sampling == SamplingLoadState::kReady &&
           row.sampling.availability == SamplingAvailability::kValid)
        {
            bar.breakdown = &row;
        }
    }
    else
    {
        const IsaDataBuilder::PercentageSummary& summary =
            get_sample_metric_summary(row, metric);
        bar.available =
            !IsDisabled() && summary.availability == SamplingAvailability::kValid;
        bar.percent = summary.percent;
        bar.color   = Colors::kPcSamplingMetricBar;
    }
    const CodeCellBounds cell = get_code_cell_bounds();
    DrawBar(bar, cell.start, cell.size);
    const CodeCellInteraction interaction =
        finish_code_cell(cell, "##sampling_bar_cell", state_metric && IsDisabled());
    if(interaction.hovered)
    {
        if(state_metric)
        {
            RenderTooltip(row, bar.percent);
        }
        else
        {
            RenderMetricTooltip(row, metric);
        }
    }
    return interaction.clicked;
}

bool
SamplingStateRenderer::RenderIssueStateCell(const SamplingRow& row)
{
    const CodeCellBounds cell = get_code_cell_bounds();
    BarPresentation      bar;
    bar.available = !IsDisabled(Metric::kIssueStateCounts) &&
                    row.issue_states.availability == SamplingAvailability::kValid;
    bar.percent         = SAMPLING_BAR_PERCENT_SCALE;
    bar.issue_breakdown = &row.issue_states;
    const float text_padding =
        ImGui::CalcTextSize("0").x * SAMPLING_BAR_TEXT_PADDING_IN_CHARACTERS;
    ImGui::SetCursorScreenPos(ImVec2(cell.start.x + text_padding, cell.start.y));
    if(!bar.available)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextDim));
        ImGui::TextUnformatted(u8"\u2014");
        ImGui::PopStyleColor();
    }
    else if(row.issue_states.total_count == 0)
    {
        ImGui::TextUnformatted("0");
    }
    else
    {
        DrawBar(bar, cell.start, cell.size);
        const float        text_width = std::max(0.0f, cell.size.x - text_padding * 2.0f);
        const std::string& label      = row.issue_states.dominant_label;
        const std::string  text       = ImGui::CalcTextSize(label.c_str()).x <= text_width
                                            ? label
                                            : ElideWithEllipsis(label, text_width);
        ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextMain));
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopStyleColor();
    }
    const CodeCellInteraction interaction = finish_code_cell(cell, "##issue_state_cell");
    if(interaction.hovered)
    {
        RenderIssueStateTooltip(row);
    }
    return interaction.clicked;
}

void
SamplingStateRenderer::RenderIssueStateTooltip(const SamplingRow& row)
{
    const char* status = GetMetricStatusText(row, Metric::kIssueStateCounts);
    TooltipRows rows;
    if(!status)
    {
        rows.reserve(row.issue_states.states.size());
        for(const IsaDataBuilder::IssueState& state : row.issue_states.states)
        {
            TooltipRow tooltip_row{ state.text.c_str(),
                                    get_issue_state_color(state.kind),
                                    state.count_text,
                                    {} };
            std::snprintf(tooltip_row.share_text, sizeof(tooltip_row.share_text),
                          "%.1f%%", state.percent);
            rows.push_back(std::move(tooltip_row));
        }
    }
    const TooltipTableLayout layout =
        CalculateTooltipLayout(rows, Metric::kIssueStateCounts);
    const float mouse_wheel = layout.size.y > 0.0f && !ImGui::GetIO().KeyCtrl &&
                                      ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY)
                                  ? ImGui::GetIO().MouseWheel
                                  : 0.0f;
    BeginTooltipStyled();
    ImGui::PushID(this);
    ImGui::PushID(static_cast<int>(row.id));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + layout.size.x);
    if(status)
    {
        ImGui::Text("%s: %s (%s)", ISSUE_STATE_COLUMN_LABEL, u8"\u2014", status);
    }
    else
    {
        ImGui::TextUnformatted(ISSUE_STATE_COLUMN_LABEL);
    }
    const std::string samples =
        IsaDataBuilder::FormatSampleCount(row.sample_counts.total_count);
    ImGui::Text(SAMPLING_STATE_SAMPLE_COUNT_TOOLTIP, samples.c_str());
    if(!rows.empty())
    {
        if(layout.size.y > 0.0f)
        {
            ImGui::TextUnformatted("Scroll to see all issue states");
        }
        RenderTooltipTable(rows, layout, mouse_wheel, Metric::kIssueStateCounts);
    }
    if(!status)
    {
        ImGui::Separator();
        if(row.sampling.availability == SamplingAvailability::kValid)
        {
            const std::string issued =
                IsaDataBuilder::FormatSampleCount(*row.sample_counts.issue_count);
            const std::string stalled =
                IsaDataBuilder::FormatSampleCount(*row.sample_counts.stall_count);
            ImGui::Text("Issued: %s (%.1f%%)", issued.c_str(),
                        row.sampling.issue_percent);
            ImGui::Text("Stalled: %s (%.1f%%)", stalled.c_str(),
                        row.sampling.stall_percent);
            if(m_load_states.sampling == SamplingLoadState::kReady &&
               !row.stall_reason_counts_overflow && !row.stall_reasons.empty() &&
               row.stall_reasons.front().count > 0)
            {
                ImGui::Text("Main stall: %s", row.stall_reasons.front().text.c_str());
            }
        }
        else
        {
            ImGui::Text("Issue activity: %s (%s)", u8"\u2014",
                        GetUnavailableSamplingTooltip(row));
        }
    }
    ImGui::PopTextWrapPos();
    ImGui::PopID();
    ImGui::PopID();
    EndTooltipStyled();
}

bool
SamplingStateRenderer::RenderCells(const SamplingRow& row, uint64_t hottest_samples,
                                   int first_column)
{
    bool clicked = false;
    for(size_t i = 0; i < std::size(SAMPLING_COLUMN_METRICS); ++i)
    {
        const int column = first_column + static_cast<int>(i);
        if(ImGui::TableSetColumnIndex(column))
        {
            ImGui::PushID(column);
            clicked |= RenderCell(row, hottest_samples, SAMPLING_COLUMN_METRICS[i]);
            ImGui::PopID();
        }
    }
    return clicked;
}

const char*
SamplingStateRenderer::GetUnavailableSamplingTooltip(const SamplingRow& row)
{
    if(row.sampling.availability == SamplingAvailability::kInvalid)
    {
        return SAMPLING_STATE_INVALID_COUNTS_TOOLTIP;
    }
    if(row.sample_counts.total_count == 0)
    {
        return SAMPLING_STATE_NO_SAMPLES_TOOLTIP;
    }
    if(!row.sample_counts.issue_count && row.sample_counts.stall_count)
    {
        return SAMPLING_STATE_MISSING_ISSUED_COUNTS_TOOLTIP;
    }
    if(row.sample_counts.issue_count && !row.sample_counts.stall_count)
    {
        return SAMPLING_STATE_MISSING_STALLED_COUNTS_TOOLTIP;
    }
    return SAMPLING_STATE_MISSING_PROGRESS_COUNTS_TOOLTIP;
}

void
SamplingStateRenderer::DrawIssueStateSegments(
    const IsaDataBuilder::IssueStateSummary& summary, const ImVec2& start,
    const ImVec2& end)
{
    ImDrawList* draw_list        = ImGui::GetWindowDrawList();
    uint64_t    cumulative_count = 0;
    float       segment_start    = start.x;
    const bool  single_state = std::count_if(summary.states.begin(), summary.states.end(),
                                             [](const IsaDataBuilder::IssueState& state) {
                                                return state.count > 0;
                                            }) == 1;
    for(const size_t index : summary.bar_order)
    {
        const IsaDataBuilder::IssueState& state = summary.states[index];
        cumulative_count += state.count;
        const double share =
            IsaDataBuilder::CalculatePercentage(cumulative_count, summary.total_count);
        const float segment_end =
            start.x + (end.x - start.x) * static_cast<float>(std::min(
                                              share / SAMPLING_BAR_PERCENT_SCALE, 1.0));
        if(segment_end > segment_start)
        {
            const ImU32 color = m_settings.GetColor(get_issue_state_color(state.kind));
            draw_list->AddRectFilled(
                ImVec2(segment_start, start.y), ImVec2(segment_end, end.y),
                ApplyAlpha(color, single_state ? ISSUE_STATE_SINGLE_COLOR_ALPHA
                                               : ISSUE_STATE_BACKGROUND_ALPHA));
        }
        segment_start = segment_end;
    }
}

void
SamplingStateRenderer::DrawStallReasonSegments(const SamplingRow& row,
                                               const ImVec2& start, const ImVec2& end)
{
    const float width = end.x - start.x;
    if(width <= 0.0f)
    {
        return;
    }
    ImDrawList* draw_list         = ImGui::GetWindowDrawList();
    double      accumulated_share = 0.0;
    for(const StallReason& reason : row.stall_reasons)
    {
        const float segment_start =
            start.x + width * static_cast<float>(accumulated_share);
        accumulated_share += reason.bar_share;
        const float segment_end =
            start.x + width * static_cast<float>(std::min(accumulated_share, 1.0));
        draw_list->AddRectFilled(
            ImVec2(segment_start, start.y), ImVec2(segment_end, end.y),
            m_settings.GetColor(get_stall_reason_presentation(reason.kind).color));
    }
}

void
SamplingStateRenderer::RenderTooltip(const SamplingRow& row, double bar_percent)
{
    if(IsDisabled())
    {
        BeginTooltipStyled();
        push_sample_metric_tooltip_wrap();
        ImGui::TextUnformatted(m_load_states.sampling == SamplingLoadState::kLoading
                                   ? SAMPLING_STATE_LOADING_TOOLTIP
                                   : SAMPLING_STATE_FAILED_TOOLTIP);
        RenderMetricsSummary(row);
        ImGui::PopTextWrapPos();
        EndTooltipStyled();
        return;
    }
    if(m_load_states.sampling != SamplingLoadState::kReady ||
       row.sampling.availability != SamplingAvailability::kValid)
    {
        const std::string total_count =
            IsaDataBuilder::FormatSampleCount(row.sample_counts.total_count);
        BeginTooltipStyled();
        push_sample_metric_tooltip_wrap();
        const char* description =
            m_load_states.sampling == SamplingLoadState::kTotalsOnly
                ? SAMPLING_STATE_TOTALS_ONLY_TOOLTIP
            : m_load_states.sampling == SamplingLoadState::kLoadingDetails
                ? SAMPLING_STATE_LOADING_DETAILS_TOOLTIP
                : GetUnavailableSamplingTooltip(row);
        ImGui::TextUnformatted(description);
        if(row.sampling.availability == SamplingAvailability::kInvalid &&
           m_load_states.sampling != SamplingLoadState::kReady)
        {
            ImGui::TextUnformatted(GetUnavailableSamplingTooltip(row));
        }
        ImGui::Text(SAMPLING_STATE_SAMPLE_COUNT_TOOLTIP, total_count.c_str());
        if(row.sample_counts.total_count > 0 &&
           row.sampling.availability != SamplingAvailability::kInvalid)
        {
            ImGui::Text(SAMPLING_STATE_BAR_PERCENT_TOOLTIP, bar_percent);
        }
        RenderMetricsSummary(row);
        ImGui::PopTextWrapPos();
        EndTooltipStyled();
        return;
    }

    const TooltipRows        rows   = BuildTooltipRows(row);
    const TooltipTableLayout layout = CalculateTooltipLayout(rows);
    const float mouse_wheel         = layout.size.y > 0.0f && !ImGui::GetIO().KeyCtrl &&
                                      ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY)
                                          ? ImGui::GetIO().MouseWheel
                                          : 0.0f;
    BeginTooltipStyled();
    ImGui::PushID(this);
    ImGui::PushID(static_cast<int>(row.id));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + layout.size.x);
    RenderSummary(row);
    ImGui::Text(SAMPLING_STATE_BAR_PERCENT_TOOLTIP, bar_percent);
    if(layout.size.y > 0.0f)
    {
        ImGui::TextDisabled("Hover the cell and scroll to see all sampling states.");
    }
    RenderTooltipTable(rows, layout, mouse_wheel);
    RenderFooter(row);
    RenderMetricsSummary(row);
    ImGui::PopTextWrapPos();
    ImGui::PopID();
    ImGui::PopID();
    EndTooltipStyled();
}

void
SamplingStateRenderer::RenderSummary(const SamplingRow& row)
{
    const uint64_t    stall_count_value = *row.sample_counts.stall_count;
    const double      stall_percent     = row.sampling.stall_percent;
    const std::string stall_count = IsaDataBuilder::FormatSampleCount(stall_count_value);
    const std::string total_count =
        IsaDataBuilder::FormatSampleCount(row.sample_counts.total_count);

    ImGui::Text(STALL_REASON_TOOLTIP_SUMMARY, stall_count.c_str(), total_count.c_str(),
                stall_percent);

    if(row.stall_reasons.empty() && !row.stall_reason_counts_overflow)
    {
        ImGui::TextDisabled(stall_count_value == 0 ? STALL_REASON_TOOLTIP_NO_STALLS
                                                   : STALL_REASON_TOOLTIP_UNAVAILABLE);
    }
}

void
SamplingStateRenderer::RenderFooter(const SamplingRow& row)
{
    if(row.stall_reason_counts_overflow)
    {
        ImGui::TextDisabled("%s", STALL_REASON_TOOLTIP_OVERFLOW);
        return;
    }
    const uint64_t stall_count_value = *row.sample_counts.stall_count;
    if(row.stall_reason_sample_count != stall_count_value)
    {
        const std::string stall_count =
            IsaDataBuilder::FormatSampleCount(stall_count_value);
        const std::string classified_count =
            IsaDataBuilder::FormatSampleCount(row.stall_reason_sample_count);
        ImGui::TextDisabled(STALL_REASON_TOOLTIP_COUNT_MISMATCH, classified_count.c_str(),
                            stall_count.c_str());
    }
    if(row.stall_reason_sample_count > stall_count_value)
    {
        ImGui::TextDisabled("%s", STALL_REASON_BAR_NORMALIZED_TOOLTIP);
    }
}

SamplingStateRenderer::TooltipRows
SamplingStateRenderer::BuildTooltipRows(const SamplingRow& row)
{
    TooltipRows rows;
    if(row.sampling.availability != SamplingAvailability::kValid)
    {
        return rows;
    }

    // In addition to reasons: issued, unclassified stalls, and unclassified progress.
    constexpr size_t ADDITIONAL_STATE_ROW_COUNT = 3;
    rows.reserve(row.stall_reasons.size() + ADDITIONAL_STATE_ROW_COUNT);
    const auto append = [&rows](const char* label, Colors color, std::string count_text,
                                double share) {
        TooltipRow tooltip_row{ label, color, std::move(count_text), {} };
        std::snprintf(tooltip_row.share_text, sizeof(tooltip_row.share_text), "%.1f%%",
                      share);
        rows.push_back(std::move(tooltip_row));
    };
    append(SAMPLING_STATE_ISSUED_TEXT, Colors::kTextSuccess,
           IsaDataBuilder::FormatSampleCount(*row.sample_counts.issue_count),
           row.sampling.issue_percent);
    const uint64_t total = row.sample_counts.total_count;
    for(const StallReason& reason : row.stall_reasons)
    {
        append(reason.text.c_str(), get_stall_reason_presentation(reason.kind).color,
               reason.count_text,
               IsaDataBuilder::CalculatePercentage(reason.count, total));
    }
    if(row.unclassified_stall_count > 0)
    {
        append(SAMPLING_STATE_UNCLASSIFIED_STALLS_TEXT, Colors::kTextDim,
               row.unclassified_stall_count_text,
               IsaDataBuilder::CalculatePercentage(row.unclassified_stall_count, total));
    }
    if(row.sampling.unclassified_count > 0)
    {
        append(
            SAMPLING_STATE_UNCLASSIFIED_PROGRESS_TEXT, Colors::kTextDim,
            IsaDataBuilder::FormatSampleCount(row.sampling.unclassified_count),
            IsaDataBuilder::CalculatePercentage(row.sampling.unclassified_count, total));
    }
    return rows;
}

SamplingStateRenderer::TooltipTableLayout
SamplingStateRenderer::CalculateTooltipLayout(const TooltipRows& rows, Metric metric)
{
    const bool        issue_states  = metric == Metric::kIssueStateCounts;
    const ImGuiStyle& style         = ImGui::GetStyle();
    const ImVec2      viewport_size = ImGui::GetWindowViewport()->WorkSize;
    float count_width = ImGui::CalcTextSize(SAMPLING_STATE_TOOLTIP_COLUMN_HEADERS[2]).x;
    float state_text_width =
        ImGui::CalcTextSize(issue_states ? "SDK state"
                                         : SAMPLING_STATE_TOOLTIP_COLUMN_HEADERS[1])
            .x;
    float share_width =
        std::max(ImGui::CalcTextSize(SAMPLING_STATE_TOOLTIP_COLUMN_HEADERS[3]).x,
                 ImGui::CalcTextSize("100.0%").x);
    for(const TooltipRow& row : rows)
    {
        count_width =
            std::max(count_width, ImGui::CalcTextSize(row.count_text.c_str()).x);
        state_text_width = std::max(state_text_width, ImGui::CalcTextSize(row.label).x);
        share_width      = std::max(share_width, ImGui::CalcTextSize(row.share_text).x);
    }
    const float color_width =
        std::max(ImGui::CalcTextSize(SAMPLING_STATE_TOOLTIP_COLUMN_HEADERS[0]).x,
                 ImGui::GetTextLineHeight());
    const float other_columns_width =
        color_width + count_width + share_width + style.CellPadding.x * 8.0f;
    const float state_width = std::min(
        { state_text_width,
          ImGui::CalcTextSize("0").x * STALL_REASON_TOOLTIP_REASON_WIDTH_IN_CHARACTERS,
          std::max(ImGui::GetTextLineHeight(),
                   viewport_size.x - style.WindowPadding.x * 2.0f -
                       style.DisplaySafeAreaPadding.x * 2.0f - other_columns_width -
                       style.ScrollbarSize) });
    float height = ImGui::GetTextLineHeight() + style.CellPadding.y * 2.0f;
    for(const TooltipRow& row : rows)
    {
        height +=
            std::max(ImGui::GetTextLineHeight(),
                     ImGui::CalcTextSize(row.label, nullptr, false, state_width).y) +
            style.CellPadding.y * 2.0f;
    }
    const float max_height = viewport_size.y * STALL_REASON_TOOLTIP_MAX_HEIGHT_FRACTION;
    const bool  scrollable = height > max_height;
    return { ImVec2(state_width + other_columns_width +
                        (scrollable ? style.ScrollbarSize : 0.0f),
                    scrollable ? max_height : 0.0f),
             state_width, color_width, count_width, share_width };
}

void
SamplingStateRenderer::RenderTooltipTable(const TooltipRows&        rows,
                                          const TooltipTableLayout& layout,
                                          float mouse_wheel, Metric metric)
{
    const bool issue_states = metric == Metric::kIssueStateCounts;
    ImGui::Spacing();
    const ImGuiTableFlags flags =
        STALL_REASON_TOOLTIP_TABLE_FLAGS |
        (layout.size.y > 0.0f ? ImGuiTableFlags_ScrollY : ImGuiTableFlags_NoHostExtendX);
    if(ImGui::BeginTable(issue_states ? "##IssueStateDistribution"
                                      : "##StallReasonDistribution",
                         4, flags, layout.size))
    {
        if(layout.size.y > 0.0f)
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            if(mouse_wheel != 0.0f)
            {
                ImGui::SetScrollY(ImGui::GetScrollY() -
                                  mouse_wheel * ImGui::GetTextLineHeightWithSpacing() *
                                      STALL_REASON_TOOLTIP_SCROLL_LINES);
            }
        }
        // Reapply content widths so no column retains spare space from an earlier layout.
        const ImGuiTableColumnFlags column_flags =
            ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize;
        ImGui::TableSetupColumn(SAMPLING_STATE_TOOLTIP_COLUMN_HEADERS[0], column_flags,
                                layout.color_width);
        ImGui::TableSetupColumn(issue_states ? "SDK state"
                                             : SAMPLING_STATE_TOOLTIP_COLUMN_HEADERS[1],
                                column_flags, layout.state_width);
        ImGui::TableSetupColumn(SAMPLING_STATE_TOOLTIP_COLUMN_HEADERS[2], column_flags,
                                layout.count_width);
        ImGui::TableSetupColumn(SAMPLING_STATE_TOOLTIP_COLUMN_HEADERS[3], column_flags,
                                layout.share_width);
        ImGui::TableHeadersRow();
        for(const TooltipRow& row : rows)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            render_sampling_color_swatch(row.label, m_settings.GetColor(row.color));
            ImGui::TableSetColumnIndex(1);
            ImGui::TextWrapped("%s", row.label);
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(row.count_text.c_str());
            ImGui::TableSetColumnIndex(3);
            ImGui::TextUnformatted(row.share_text);
        }
        ImGui::EndTable();
    }
}

void
SamplingStateRenderer::SetupColumns()
{
    // Reuse ImGui's column menu and append the layer retry action after the headers.
    ImGui::GetCurrentTable()->DisableDefaultContextMenu = true;
    for(const Metric metric : SAMPLING_COLUMN_METRICS)
    {
        if(metric == Metric::kIssueStateCounts &&
           !PcSamplingData::INSTRUCTION_SAMPLES_ENABLED)
        {
            // Keep saved column indices stable across developer and normal builds.
            ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_Disabled);
            continue;
        }
        const char* label = get_sampling_column_label(metric);
        float       width =
            std::max(ImGui::CalcTextSize(label).x, ImGui::CalcTextSize("100.0%").x);
        if(metric == Metric::kIssueStateCounts)
        {
            width =
                std::max(width, get_issue_state_label_width() +
                                    ImGui::CalcTextSize("0").x *
                                        SAMPLING_BAR_TEXT_PADDING_IN_CHARACTERS * 2.0f);
        }
        const ImGuiTableColumnFlags flags =
            ImGuiTableColumnFlags_WidthFixed |
            (metric == Metric::kSamplingState ? ImGuiTableColumnFlags_None
                                              : ImGuiTableColumnFlags_DefaultHide);
        ImGui::TableSetupColumn(label, flags, width);
    }
}

bool
SamplingStateRenderer::RenderTableContextMenu()
{
    bool        retry = false;
    ImGuiTable* table = ImGui::GetCurrentTable();
    if(ImGui::TableBeginContextMenuPopup(table))
    {
        ImGui::TableDrawDefaultContextMenu(table, table->Flags);
        if(m_can_retry)
        {
            ImGui::Separator();
            retry = ImGui::MenuItem("Refetch sampling data");
        }
        ImGui::EndPopup();
    }
    return retry;
}

void
SamplingStateRenderer::RenderHeaders(int first_column, CodePane pane)
{
    for(size_t i = 0; i < std::size(SAMPLING_COLUMN_METRICS); ++i)
    {
        RenderHeader(first_column + static_cast<int>(i), SAMPLING_COLUMN_METRICS[i],
                     pane);
    }
}

void
SamplingStateRenderer::RenderHeader(int column, Metric metric, CodePane pane)
{
    const bool        disabled = IsDisabled(metric);
    HeaderTooltipText tooltip = SAMPLING_STATE_HEADER_TOOLTIP;
    if(pane == CodePane::kSource)
    {
        tooltip = SOURCE_SAMPLING_STATE_HEADER_TOOLTIP;
    }
    else if(pane == CodePane::kSourceWorkload)
    {
        tooltip = SOURCE_WORKLOAD_SAMPLING_STATE_HEADER_TOOLTIP;
    }
    if(metric == Metric::kIssueStateCounts)
    {
        tooltip = {
            pane == CodePane::kSource
                ? "SDK execution states sampled across instructions mapped to this "
                  "source line.\n"
                  "The label shows the most frequent state and its share of this "
                  "line's samples.\n"
                  "Each bar shows a 100% distribution; colors keep the same order.\n"
                  "Hover for exact counts and issued/stalled activity. Sample hotness "
                  "is in Sampling State."
                : "SDK execution state recorded at each sample of this instruction.\n"
                  "The label shows the most frequent state and its share of this "
                  "instruction's samples.\n"
                  "Each bar shows a 100% distribution; colors keep the same order.\n"
                  "Hover for exact counts and issued/stalled activity. Sample hotness "
                  "is in Sampling State.",
            "DB: compute_instruction_sample, joined by pc_sample_state_uuid;\n"
            "Labels: compute_instruction_sample_lookup.text via lookup UUID.\n"
            "The legend lists the SDK execution-state types across captures.\n"
            "Sum by instruction_uuid; source uses the highest frame_index per "
            "instruction.\n"
            "SDK state is independent of static instruction type, issued/stalled "
            "activity and stall reasons.\n"
            "Percentages use all PC samples in this row. Missing/NULL/incomplete data "
            "is unavailable;\n"
            "excess counts and overflow are invalid. Recorded zero remains available.\n"
            "Bar width is constant; segments = state count / row samples, in legend "
            "order.\n"
            "Single-state bars are subdued. Tooltip rows remain sorted by count."
        };
        if(pane == CodePane::kSourceWorkload)
        {
            tooltip.user_description =
                "Execution states are available in the kernel scope.";
        }
    }
    else if(metric != Metric::kSamplingState)
    {
        const SampleMetricPresentation& presentation =
            get_sample_metric_presentation(metric);
        const char* description = presentation.isa_description;
        if(pane == CodePane::kSource)
        {
            description = presentation.source_description;
        }
        else if(pane == CodePane::kSourceWorkload)
        {
            description = presentation.source_workload_description;
        }
        tooltip = { description, presentation.developer_information };
    }
    if(disabled)
    {
        const SamplingLoadState state = metric == Metric::kIssueStateCounts
                                            ? m_load_states.issue_states
                                            : m_load_states.sampling;
        tooltip.user_description      = state == SamplingLoadState::kLoading
                                            ? SAMPLING_STATE_LOADING_TOOLTIP
                                            : SAMPLING_STATE_FAILED_TOOLTIP;
        ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextDim));
    }
    void (*render_legend)() = nullptr;
    if(metric == Metric::kIssueStateCounts)
    {
        render_legend = render_issue_state_color_legend;
    }
    else if(!disabled && metric == Metric::kSamplingState)
    {
        render_legend = render_sampling_state_color_legend;
    }
    RenderHeaderWithTooltip(column, get_sampling_column_label(metric), tooltip,
                            render_legend);
    if(disabled)
    {
        ImGui::PopStyleColor();
    }
}

}  // namespace View
}  // namespace RocProfVis
