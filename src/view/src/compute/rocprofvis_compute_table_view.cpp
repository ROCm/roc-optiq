// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_compute_table_view.h"
#include "icons/rocprovfis_icon_defines.h"
#include "model/compute/rocprofvis_compute_data_model.h"
#include "rocprofvis_compute_saved_metric.h"
#include "rocprofvis_compute_selection.h"
#include "rocprofvis_requests.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_utils.h"
#include "widgets/rocprofvis_gui_helpers.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <utility>

namespace RocProfVis
{
namespace View
{

constexpr const char* JSON_KEY_PINNED_METRICS    = "pins";
constexpr const char* JSON_KEY_SHOWN_TABLES      = "tables";
constexpr const char* JSON_KEY_COMPARE_COLUMNS   = "compare_columns";
constexpr const char* JSON_KEY_COMPARE_UNMATCHED = "compare_unmatched";
constexpr const char* JSON_KEY_COMPARE_HIGHLIGHT = "compare_highlight";

constexpr const char* PINNED_PANE_EMPTY_MESSAGE =
    "Pin a metric in Metric Tables to see it here.";

// Width of the Tables picker, in frame heights (matches the toolbar combos).
constexpr float TABLE_PICKER_WIDTH_FRAMES = 12.0f;
// Tallest the picker popup grows, as a fraction of the main viewport height.
constexpr float TABLE_PICKER_MAX_HEIGHT_RATIO = 0.6f;
// Width of the Compare options combo, in frame heights.
constexpr float COMPARE_OPTIONS_WIDTH_FRAMES = 6.0f;
constexpr float COMPARE_HIGHLIGHT_MAX_PCT    = 100.0f;
// Share of the pane below the toolbar the pinned metrics may take; the listed
// tables keep the rest.
constexpr float PINNED_MAX_HEIGHT_RATIO = 0.5f;
// Shortest a table whose rows scroll gets, in frame heights, however small the
// pane.
constexpr float MIN_TABLE_HEIGHT_FRAMES = 5.0f;
// The Kernel Details panel's toolbar row: the table picker and expand /
// collapse, and while comparing the Compare options too.
constexpr float METRIC_TABLES_PANE_MIN_WIDTH_FRAMES         = 18.0f;
constexpr float METRIC_TABLES_PANE_COMPARE_MIN_WIDTH_FRAMES = 25.0f;

static float
MinTableHeight()
{
    return ImGui::GetFrameHeight() * MIN_TABLE_HEIGHT_FRAMES;
}

ComputeTableView::ComputeTableView(DataProvider&                     data_provider,
                                   std::shared_ptr<ComputeSelection> compute_selection,
                                   bool has_available_metrics)
: RocWidget()
, m_data_provider(data_provider)
, m_compute_selection(compute_selection)
, m_client_id(IdGenerator::GetInstance().GenerateId())
, m_has_available_metrics(has_available_metrics)
, m_pinned_metric_table(data_provider, compute_selection, m_client_id)
, m_compare_workload_id(ComputeSelection::INVALID_SELECTION_ID)
, m_compare_kernel_id(ComputeSelection::INVALID_SELECTION_ID)
, m_compare_client_id(IdGenerator::GetInstance().GenerateId())
{
    m_default_table = m_data_provider.ComputeModel().GetSpeedOfLightTableKey();
    m_enabled_tables.insert(m_default_table);
    m_pinned_metric_table.SetEmbedded(true);
    m_pinned_metric_table.SetPinMetricCallback([this](MetricId metric_id) {
        m_pinned_metrics.erase(metric_id);
        auto table_it = m_table_widgets.find(metric_id.GetTableKey());
        if(table_it != m_table_widgets.end())
        {
            table_it->second.ChangePinState(metric_id);
        }
        m_pinned_metric_table.RefillTable(m_pinned_metrics);
    });

    m_widget_name = GenUniqueName("ComputeTableView");
    m_preset = std::make_unique<Preset>(*this);
}

ComputeTableView::~ComputeTableView() {}

void
ComputeTableView::OnWorkloadSelected()
{
    ResetWorkloadData();
}

void
ComputeTableView::OnKernelSelected()
{
    FetchAllMetrics();
}

void
ComputeTableView::OnMetricsFetched(uint64_t client_id)
{
    // A fetch refused while another ran is retried once one lands.
    if(m_fetch_pending)
    {
        FetchAllMetrics();
    }
    if(m_compare_fetch_pending)
    {
        FetchCompareMetrics();
    }
    if(client_id == m_client_id)
    {
        m_metrics_loading = false;
        RebuildTableDataCache();
        m_pinned_metric_table.RefillTable(m_pinned_metrics);
    }
    else if(m_compare_active && client_id == m_compare_client_id)
    {
        m_compare_loading = false;
        RebuildTableDataCache();
        m_pinned_metric_table.RefillTable(m_pinned_metrics);
    }
}

void
ComputeTableView::SetCompareTarget(uint32_t workload_id, uint32_t kernel_id)
{
    if(m_compare_active && workload_id == m_compare_workload_id &&
       kernel_id == m_compare_kernel_id)
    {
        return;
    }
    m_compare_active      = true;
    m_compare_workload_id = workload_id;
    m_compare_kernel_id   = kernel_id;
    FetchCompareMetrics();
    RebuildTableDataCache();
    RefreshPins();
}

void
ComputeTableView::ClearCompareTarget()
{
    if(!m_compare_active)
    {
        return;
    }
    m_compare_active        = false;
    m_compare_fetch_pending = false;
    m_compare_loading       = false;
    m_data_provider.ComputeModel().ClearKernelMetricValues(m_compare_client_id);
    RebuildTableDataCache();
    RefreshPins();
}

void
ComputeTableView::SwapComparePins(uint32_t a_workload_id, uint32_t b_workload_id)
{
    if(!m_compare_active)
    {
        return;
    }
    ComputeDataModel&   model      = m_data_provider.ComputeModel();
    const WorkloadInfo* a_workload = model.GetWorkload(a_workload_id);
    const WorkloadInfo* b_workload = model.GetWorkload(b_workload_id);
    std::set<MetricId>  swapped;
    for(const MetricId& key : m_pinned_metrics)
    {
        swapped.insert(SwappedComparePinKey(key, a_workload, b_workload));
    }
    m_pinned_metrics.swap(swapped);
}

void
ComputeTableView::RefreshPins()
{
    if(m_compare_active)
    {
        m_pinned_metric_table.SetCompareSource(m_compare_client_id, m_compare_workload_id,
                                               m_compare_kernel_id, m_compare_options);
    }
    else
    {
        m_pinned_metric_table.ClearCompareSource();
    }
    m_pinned_metric_table.RefillTable(m_pinned_metrics);
}

void
ComputeTableView::FetchCompareMetrics()
{
    m_data_provider.ComputeModel().ClearKernelMetricValues(m_compare_client_id);
    m_compare_fetch_pending = false;
    m_compare_loading       = false;
    const WorkloadInfo* workload =
        m_data_provider.ComputeModel().GetWorkload(m_compare_workload_id);
    if(m_compare_active && workload &&
       m_compare_kernel_id != ComputeSelection::INVALID_SELECTION_ID)
    {
        RequestAllTables(*workload, m_compare_kernel_id, m_compare_client_id,
                         m_compare_loading, m_compare_fetch_pending);
    }
}

void
ComputeTableView::RequestAllTables(const WorkloadInfo& workload, uint32_t kernel_id,
                                   uint64_t client_id, bool& loading, bool& pending)
{
    // Every table is fetched, not just the shown ones, so turning a table on
    // (or showing a pin from a hidden table) needs no extra round trip.
    std::vector<MetricsRequestParams::MetricID> metric_ids;
    for(const AvailableMetrics::Category* category :
        workload.available_metrics.ordered_categories)
    {
        for(const AvailableMetrics::Table* table : category->ordered_tables)
        {
            metric_ids.push_back({ category->id, table->id, std::nullopt });
        }
    }
    if(metric_ids.empty())
    {
        return;
    }
    loading = true;
    if(!m_data_provider.FetchMetrics(
           MetricsRequestParams(workload.id, { kernel_id }, metric_ids, client_id)))
    {
        pending = true;
    }
}

void
ComputeTableView::ListTables(const WorkloadInfo&       workload,
                             std::vector<ListedTable>& listed) const
{
    listed.clear();
    const WorkloadInfo* b_workload =
        m_compare_active ? m_data_provider.ComputeModel().GetWorkload(m_compare_workload_id)
                         : nullptr;
    for(const AvailableMetrics::Category* category :
        workload.available_metrics.ordered_categories)
    {
        for(const AvailableMetrics::Table* table : category->ordered_tables)
        {
            listed.push_back({ category->id, &category->name, table,
                               FindMetricTable(b_workload, category->id, table->id) });
        }
    }
    // Tables only B's workload has (e.g. another GPU architecture) come last.
    if(b_workload && b_workload != &workload)
    {
        for(const AvailableMetrics::Category* category :
            b_workload->available_metrics.ordered_categories)
        {
            for(const AvailableMetrics::Table* table : category->ordered_tables)
            {
                if(!FindMetricTable(&workload, category->id, table->id))
                {
                    listed.push_back({ category->id, &category->name, nullptr, table });
                }
            }
        }
    }
}

void
ComputeTableView::ResetWorkloadData()
{
    m_table_widgets.clear();
    m_data_provider.ComputeModel().ClearKernelMetricValues(m_client_id);
}

void
ComputeTableView::FetchAllMetrics()
{
    ResetWorkloadData();
    m_fetch_pending   = false;
    m_metrics_loading = false;

    uint32_t workload_id = m_compute_selection->GetSelectedWorkload();
    uint32_t kernel_id   = m_compute_selection->GetSelectedKernel();
    if(workload_id == ComputeSelection::INVALID_SELECTION_ID ||
       kernel_id == ComputeSelection::INVALID_SELECTION_ID)
    {
        return;
    }

    const WorkloadInfo* workload =
        m_data_provider.ComputeModel().GetWorkload(workload_id);
    if(!workload)
        return;

    RequestAllTables(*workload, kernel_id, m_client_id, m_metrics_loading,
                     m_fetch_pending);
}

void
ComputeTableView::Update()
{
    m_pinned_metric_table.Update();
}

void
ComputeTableView::Render()
{
    SettingsManager&  settings = SettingsManager::GetInstance();
    const ImGuiStyle& style    = settings.GetDefaultStyle();
    ImGui::PushStyleColor(ImGuiCol_ChildBg,
                          settings.GetColor(m_chromeless ? Colors::kTransparent
                                                         : Colors::kBgPanel));
    ImGui::PushStyleColor(ImGuiCol_Border, settings.GetColor(Colors::kBorderColor));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, style.ChildRounding);
    ImGui::BeginChild("metric_tables_card", ImVec2(0, 0),
                      m_chromeless ? ImGuiChildFlags_None
                                   : ImGuiChildFlags_Borders |
                                         ImGuiChildFlags_AlwaysUseWindowPadding);
    if(!m_chromeless)
    {
        SectionTitle("Metric Tables");
    }

    const uint32_t workload_id = m_compute_selection
                                     ? m_compute_selection->GetSelectedWorkload()
                                     : ComputeSelection::INVALID_SELECTION_ID;
    const WorkloadInfo* workload =
        m_data_provider.ComputeModel().GetWorkload(workload_id);
    if(!m_has_available_metrics)
    {
        ImGui::TextDisabled("%s", NO_METRICS_MESSAGE);
    }
    else if(!workload)
    {
        ImGui::TextDisabled("Select a workload from the toolbar.");
    }
    else if(m_compute_selection->GetSelectedKernel() ==
            ComputeSelection::INVALID_SELECTION_ID)
    {
        ImGui::TextDisabled("Select a kernel to see its metric tables.");
    }
    else
    {
        ListTables(*workload, m_listed_tables);
        RenderToolbar(m_listed_tables);
        if(!m_pinned_pane_shown)
        {
            RenderPinnedMetrics();
        }
        ImGui::BeginChild("metric_tables_scroll", ImVec2(0, 0));
        RenderTables(m_listed_tables);
        ImGui::EndChild();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

void
ComputeTableView::RenderToolbar(const std::vector<ListedTable>& listed)
{
    SettingsManager&  settings  = SettingsManager::GetInstance();
    const ImGuiStyle& style     = settings.GetDefaultStyle();
    ImFont*           icon_font = settings.GetFontManager().GetFont(FontType::kIcon);

    RenderTablePicker(listed);
    if(m_compare_active)
    {
        ImGui::SameLine();
        RenderCompareOptions();
        if(m_compare_loading)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("Loading B...");
        }
    }

    // Expand / collapse every shown table, right-aligned on the picker's row.
    ImGui::PushFont(icon_font, 0.0f);
    const float icon_w = std::max(ImGui::CalcTextSize(ICON_ARROWS_EXPAND).x,
                                  ImGui::CalcTextSize(ICON_ARROWS_SHRINK).x) +
                         style.FramePadding.x * 2.0f;
    ImGui::PopFont();
    const float buttons_w = icon_w * 2.0f + style.ItemSpacing.x;
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                  ImGui::GetCursorPosX() +
                                      ImGui::GetContentRegionAvail().x - buttons_w));
    const ImU32 transparent = settings.GetColor(Colors::kTransparent);
    const ImU32 hovered     = settings.GetColor(Colors::kButtonHovered);

    auto header_button = [&](const char* icon, const char* tooltip,
                             HeaderRequest request) {
        if(IconButton(icon, icon_font, ImVec2(0, 0), tooltip, false, style.FramePadding,
                      transparent, hovered, transparent))
        {
            m_header_request = request;
        }
    };
    const bool nothing_listed = m_enabled_tables.empty() && m_pinned_metrics.empty();
    ImGui::BeginDisabled(nothing_listed);
    header_button(ICON_ARROWS_EXPAND, "Expand all tables", HeaderRequest::kExpandAll);
    ImGui::SameLine();
    header_button(ICON_ARROWS_SHRINK, "Collapse all tables", HeaderRequest::kCollapseAll);
    ImGui::EndDisabled();
    ImGui::Spacing();
}

void
ComputeTableView::RenderTablePicker(const std::vector<ListedTable>& listed)
{
    size_t shown = 0;
    for(const ListedTable& table : listed)
    {
        if(m_enabled_tables.count(table.Key()) > 0)
        {
            shown++;
        }
    }
    const std::string preview =
        std::to_string(shown) + " of " + std::to_string(listed.size()) + " shown";

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Tables:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFrameHeight() * TABLE_PICKER_WIDTH_FRAMES);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(0.0f, 0.0f),
        ImVec2(FLT_MAX, ImGui::GetMainViewport()->WorkSize.y * TABLE_PICKER_MAX_HEIGHT_RATIO));
    PushComboStyles();
    if(ImGui::BeginCombo("##metric_table_picker", preview.c_str(),
                         ImGuiComboFlags_HeightLargest))
    {
        if(ImGui::IsWindowAppearing())
        {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        InputTextStringWithHint("##metric_table_filter", "Search tables", m_picker_filter);

        // Bulk toggles apply to the tables the search currently lists.
        const bool show_listed = ImGui::SmallButton("Show all");
        ImGui::SameLine();
        const bool hide_listed = ImGui::SmallButton("Hide all");

        std::vector<const ListedTable*> matches;
        for(const ListedTable& table : listed)
        {
            if(contains_ignore_case(*table.category_name, m_picker_filter) ||
               contains_ignore_case(table.Named().name, m_picker_filter))
            {
                matches.push_back(&table);
            }
        }
        for(const ListedTable* table : matches)
        {
            if(show_listed)
            {
                m_enabled_tables.insert(table->Key());
            }
            else if(hide_listed)
            {
                m_enabled_tables.erase(table->Key());
            }
        }

        // Each category's tables under a checkbox that turns them all on or off,
        // shown mixed when only some are on.
        constexpr int ALL_ON = 3;
        constexpr int SOME_ON = 1;
        for(size_t first = 0; first < matches.size();)
        {
            const std::string* category = matches[first]->category_name;
            size_t             end      = first;
            size_t             on_count = 0;
            for(; end < matches.size() && matches[end]->category_name == category; ++end)
            {
                on_count += m_enabled_tables.count(matches[end]->Key());
            }
            int state = on_count == 0 ? 0 : (on_count == end - first ? ALL_ON : SOME_ON);
            if(first > 0)
            {
                ImGui::Spacing();
            }
            ImGui::PushID(static_cast<int>(first));
            if(ImGui::CheckboxFlags(category->c_str(), &state, ALL_ON))
            {
                for(size_t i = first; i < end; ++i)
                {
                    if(state == ALL_ON)
                    {
                        m_enabled_tables.insert(matches[i]->Key());
                    }
                    else
                    {
                        m_enabled_tables.erase(matches[i]->Key());
                    }
                }
            }
            ImGui::PopID();

            ImGui::Indent();
            for(size_t i = first; i < end; ++i)
            {
                const ListedTable& table = *matches[i];
                const uint64_t     key   = table.Key();
                bool               on    = m_enabled_tables.count(key) > 0;
                // Tables of different categories may share a name.
                ImGui::PushID(static_cast<int>(i));
                const bool toggled = ImGui::Checkbox(table.Named().name.c_str(), &on);
                ImGui::PopID();
                if(toggled)
                {
                    if(on)
                    {
                        m_enabled_tables.insert(key);
                    }
                    else
                    {
                        m_enabled_tables.erase(key);
                    }
                }
                if(m_compare_active && (!table.a || !table.b))
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", table.a ? "A only" : "B only");
                }
            }
            ImGui::Unindent();
            first = end;
        }
        if(matches.empty())
        {
            ImGui::TextDisabled("No tables match \"%s\".", m_picker_filter.c_str());
        }
        ImGui::EndCombo();
    }
    PopComboStyles();
}

void
ComputeTableView::RenderCompareOptions()
{
    constexpr const char* COLUMN_LABELS[] = { "A (baseline)", "B (target)",
                                              "\xCE\x94 (B - A)", "\xCE\x94% (of A)" };
    static_assert(sizeof(COLUMN_LABELS) / sizeof(COLUMN_LABELS[0]) ==
                      METRIC_COMPARE_COLUMN_COUNT,
                  "one label per MetricCompareColumn");
    constexpr float HIGHLIGHT_DRAG_SPEED = 0.5f;

    bool changed = false;
    ImGui::SetNextItemWidth(ImGui::GetFrameHeight() * COMPARE_OPTIONS_WIDTH_FRAMES);
    PushComboStyles();
    if(ImGui::BeginCombo("##metric_compare_options", "Compare"))
    {
        ImGui::TextDisabled("Columns per value");
        for(size_t column = 0; column < METRIC_COMPARE_COLUMN_COUNT; ++column)
        {
            bool on = m_compare_options.columns.test(column);
            // At least one column stays on.
            ImGui::BeginDisabled(on && m_compare_options.columns.count() == 1);
            if(ImGui::Checkbox(COLUMN_LABELS[column], &on))
            {
                m_compare_options.columns.set(column, on);
                changed = true;
            }
            ImGui::EndDisabled();
        }
        ImGui::Separator();
        changed |= ImGui::Checkbox("Metrics only one side has",
                                   &m_compare_options.show_unmatched);
        if(ImGui::IsItemHovered())
        {
            SetTooltipStyled("Listed dimmed, e.g. architecture-specific metrics when A and B\n"
                             "ran on different GPUs.");
        }
        ImGui::TextUnformatted("Shade changes of at least");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::DragFloat("##compare_highlight", &m_compare_options.highlight_pct,
                         HIGHLIGHT_DRAG_SPEED, 0.0f, COMPARE_HIGHLIGHT_MAX_PCT, "%.1f%%",
                         ImGuiSliderFlags_AlwaysClamp);
        // Every table is rebuilt, so apply once the drag or edit ends.
        changed |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::EndCombo();
    }
    PopComboStyles();
    if(ImGui::IsItemHovered())
    {
        SetTooltipStyled("Columns and shading of the A / B comparison.");
    }
    if(changed)
    {
        RebuildTableDataCache();
        RefreshPins();
    }
}

void
ComputeTableView::ApplyHeaderRequest()
{
    if(m_header_request != HeaderRequest::kNone)
    {
        ImGui::SetNextItemOpen(m_header_request == HeaderRequest::kExpandAll);
    }
}

void
ComputeTableView::RenderPinnedMetricsPane()
{
    if(!m_has_available_metrics)
    {
        ImGui::TextDisabled("%s", NO_METRICS_MESSAGE);
        return;
    }
    if(m_pinned_metrics.empty())
    {
        ImGui::TextDisabled("%s", PINNED_PANE_EMPTY_MESSAGE);
        return;
    }
    m_pinned_metric_table.SetMaxHeight(ImGui::GetContentRegionAvail().y);
    m_pinned_metric_table.Render();
}

void
ComputeTableView::RenderPinnedMetrics()
{
    if(!m_pinned_metrics.empty())
    {
        const float max_h = ImGui::GetContentRegionAvail().y * PINNED_MAX_HEIGHT_RATIO -
                            ImGui::GetFrameHeightWithSpacing();
        ApplyHeaderRequest();
        if(ImGui::CollapsingHeader("Pinned Metrics###pinned_metrics",
                                   ImGuiTreeNodeFlags_DefaultOpen))
        {
            m_pinned_metric_table.SetMaxHeight(std::max(max_h, MinTableHeight()));
            m_pinned_metric_table.Render();
            ImGui::Spacing();
        }
    }
}

void
ComputeTableView::RenderTables(const std::vector<ListedTable>& listed)
{
    // Tables are drawn at full height so the list is the only thing that scrolls
    // vertically.
    bool any_shown = !m_pinned_metrics.empty();
    for(const ListedTable& table : listed)
    {
        const uint64_t key = table.Key();
        if(m_enabled_tables.count(key) == 0)
        {
            continue;
        }
        any_shown = true;

        // "###" keeps the header's open state keyed by table, not by label.
        std::string label = table.Named().name;
        if(m_compare_active && (!table.a || !table.b))
        {
            label += table.a ? "  (A only)" : "  (B only)";
        }
        label += "###table_" + std::to_string(key);
        bool keep_shown = true;
        ApplyHeaderRequest();
        if(ImGui::CollapsingHeader(label.c_str(), &keep_shown, ImGuiTreeNodeFlags_DefaultOpen))
        {
            std::unordered_map<uint64_t, MetricTable>::iterator it = m_table_widgets.find(key);
            if(it != m_table_widgets.end())
            {
                it->second.SetMaxHeight(0.0f);
                it->second.Render();
            }
            else
            {
                ImGui::TextDisabled("%s", m_metrics_loading ? "Loading..."
                                                            : "No data for this table.");
            }
            ImGui::Spacing();
        }
        if(!keep_shown)
        {
            m_enabled_tables.erase(key);
        }
    }
    m_header_request = HeaderRequest::kNone;

    if(!any_shown)
    {
        RenderEmptyState();
    }
}

void
ComputeTableView::RenderEmptyState()
{
    constexpr const char* TITLE = "No metric tables shown.";
    constexpr const char* HINT  = "Turn tables on from the Tables list above.";
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));
    CenterNextTextItem(TITLE);
    ImGui::TextDisabled("%s", TITLE);
    CenterNextTextItem(HINT);
    ImGui::TextDisabled("%s", HINT);
}

void
ComputeTableView::RebuildTableDataCache()
{
    auto&    model       = m_data_provider.ComputeModel();
    uint32_t workload_id = m_compute_selection->GetSelectedWorkload();
    const WorkloadInfo* workload = workload_id == ComputeSelection::INVALID_SELECTION_ID
                                       ? nullptr
                                       : model.GetWorkload(workload_id);
    if(!workload)
    {
        m_table_widgets.clear();
        return;
    }

    // Tables are refilled in place: a table's ImGui id comes from its widget's
    // address, so keeping the widget keeps its scroll position.
    std::vector<ListedTable> listed;
    ListTables(*workload, listed);
    std::set<uint64_t> listed_keys;
    for(const ListedTable& table : listed)
    {
        listed_keys.insert(table.Key());
        AddTable(table);
    }
    for(auto it = m_table_widgets.begin(); it != m_table_widgets.end();)
    {
        if(listed_keys.count(it->first) == 0)
        {
            it = m_table_widgets.erase(it);
        }
        else
        {
            ++it;
        }
    }

    RestoreMetricPining();
}

void
ComputeTableView::AddTable(const ListedTable& listed)
{
    const uint64_t key = listed.Key();
    auto         [it, inserted]  =
        m_table_widgets.try_emplace(key, m_data_provider.GetTraceFilePath());
    MetricTable& widget          = it->second;
    widget.SetEmbedded(true);
    auto pin_metric_func = [this, &widget](MetricId metric_id) {
        if (widget.IsMetricPinned(metric_id))
        {
            m_pinned_metrics.insert(metric_id);
        }
        else
        {
            m_pinned_metrics.erase(metric_id);
        }
        m_pinned_metric_table.RefillTable(m_pinned_metrics);
    };
    widget.SetPinMetricCallback(pin_metric_func);

    auto& model = m_data_provider.ComputeModel();
    uint32_t kernel_id = m_compute_selection->GetSelectedKernel();
    if(kernel_id == ComputeSelection::INVALID_SELECTION_ID)
    {
        widget.Clear();
        return;
    }

    const uint32_t category_id = listed.category_id;
    auto get_a = [&](uint32_t eid) {
        return listed.a ? model.GetKernelMetricValue(m_client_id, kernel_id, category_id,
                                                     listed.a->id, eid)
                        : nullptr;
    };
    if(!m_compare_active)
    {
        widget.Populate(*listed.a, get_a);
        return;
    }
    auto get_b = [&](uint32_t eid) {
        return listed.b ? model.GetKernelMetricValue(m_compare_client_id, m_compare_kernel_id,
                                                     category_id, listed.b->id, eid)
                        : nullptr;
    };
    widget.PopulateComparison(category_id, listed.a, listed.b, get_a, get_b,
                              m_compare_options);
}

void
ComputeTableView::RestoreMetricPining()
{
    for(MetricId id : m_pinned_metrics)
    {
        auto table_it = m_table_widgets.find(id.GetTableKey());
        if(table_it != m_table_widgets.end())
        {
            table_it->second.ChangePinState(id);
        }
    }
}

ComputeTableView::Preset::Preset(ComputeTableView& widget)
: PresetComponent(PresetManager::ComputeTableView,
                  widget.m_data_provider.GetTraceFilePath())
, m_widget(widget)
{}

bool
ComputeTableView::Preset::ToJson(jt::Json& json)
{
    // Saved even when empty: a missing list would leave the current one on load.
    jt::Json& pins = json[JSON_KEY_PINNED_METRICS];
    pins.setArray();
    const ComputeDataModel& model       = m_widget.m_data_provider.ComputeModel();
    const uint32_t          workload_id = m_widget.m_compute_selection->GetSelectedWorkload();
    int                     pin_index   = 0;
    for(const MetricId& key : m_widget.m_pinned_metrics)
    {
        const MetricId      metric_id = RowKeyMetricId(key);
        const WorkloadInfo* workload  = model.FindWorkloadWithMetric(workload_id, metric_id);
        if(!workload)
        {
            continue;
        }
        SavedMetric saved =
            MakeSavedMetric(*workload, *ComputeDataModel::GetMetricInfo(*workload, metric_id));
        saved.only_in_b = IsBOnlyRowKey(key);
        WriteSavedMetric(saved, pins[pin_index]);
        pin_index++;
    }
    jt::Json& tables = json[JSON_KEY_SHOWN_TABLES];
    tables.setArray();
    int table_index = 0;
    for(uint64_t key : m_widget.m_enabled_tables)
    {
        for(const WorkloadInfo* workload : model.GetWorkloadList())
        {
            const uint32_t                 category_id = MetricId::ExtractCategoryId(key);
            const AvailableMetrics::Table* table =
                FindMetricTable(workload, category_id, MetricId::ExtractTableId(key));
            if(table)
            {
                WriteSavedTable(
                    { workload->available_metrics.tree.at(category_id).name, table->name, {} },
                    tables[table_index]);
                table_index++;
                break;
            }
        }
    }
    const MetricCompareOptions& compare = m_widget.m_compare_options;
    jt::Json&                   columns = json[JSON_KEY_COMPARE_COLUMNS];
    for(size_t column = 0; column < compare.columns.size(); ++column)
    {
        columns[column] = compare.columns.test(column);
    }
    json[JSON_KEY_COMPARE_UNMATCHED] = compare.show_unmatched;
    json[JSON_KEY_COMPARE_HIGHLIGHT] = static_cast<double>(compare.highlight_pct);
    return true;
}

bool
ComputeTableView::Preset::FromJson(jt::Json& json)
{
    if(!json.isObject())
    {
        return false;
    }

    // What this trace lacks is left out.
    const ComputeDataModel& model       = m_widget.m_data_provider.ComputeModel();
    const uint32_t          workload_id = m_widget.m_compute_selection->GetSelectedWorkload();

    bool               has_pins = false;
    std::set<MetricId> parsed_pins;
    if(json.contains(JSON_KEY_PINNED_METRICS))
    {
        jt::Json& pins = json[JSON_KEY_PINNED_METRICS];
        if(!pins.isArray())
        {
            return false;
        }
        for(jt::Json& obj : pins.getArray())
        {
            SavedMetric saved;
            if(!ReadSavedMetric(obj, saved))
            {
                return false;
            }
            const AvailableMetrics::Entry* entry = FindSavedMetric(model, workload_id, saved);
            if(!entry)
            {
                spdlog::warn("Preset: no metric {} {} to pin in this trace", saved.id,
                             saved.name);
                continue;
            }
            const MetricId metric_id{ entry->category_id, entry->table_id, entry->id };
            parsed_pins.insert(saved.only_in_b ? BOnlyRowKey(metric_id) : metric_id);
        }
        has_pins = true;
    }

    bool               has_tables = false;
    std::set<uint64_t> parsed_tables;
    if(json.contains(JSON_KEY_SHOWN_TABLES))
    {
        jt::Json& tables = json[JSON_KEY_SHOWN_TABLES];
        if(!tables.isArray())
        {
            return false;
        }
        for(jt::Json& obj : tables.getArray())
        {
            SavedTable saved;
            if(!ReadSavedTable(obj, saved))
            {
                return false;
            }
            const std::optional<uint64_t> key = FindSavedTable(model, workload_id, saved);
            if(!key)
            {
                spdlog::warn("Preset: no metric table {}{} in this trace",
                             saved.legacy_table_prefix, saved.table);
                continue;
            }
            parsed_tables.insert(*key);
        }
        has_tables = true;
    }

    // Legacy presets only stored pins; when pins are present, omitted fields
    // fall back to Reset() defaults instead of carrying over prior state.
    MetricCompareOptions compare =
        has_pins ? MetricCompareOptions() : m_widget.m_compare_options;
    bool has_compare = false;

    if(json.contains(JSON_KEY_COMPARE_COLUMNS))
    {
        jt::Json& columns_json = json[JSON_KEY_COMPARE_COLUMNS];
        if(!columns_json.isArray())
        {
            return false;
        }
        const std::vector<jt::Json>&             columns = columns_json.getArray();
        std::bitset<METRIC_COMPARE_COLUMN_COUNT> parsed_columns;
        for(size_t column = 0; column < columns.size(); ++column)
        {
            if(!columns[column].isBool())
            {
                return false;
            }
            if(column < parsed_columns.size())
            {
                parsed_columns.set(column, columns[column].getBool());
            }
        }
        // A table shows at least one comparison column.
        if(!parsed_columns.any())
        {
            return false;
        }
        compare.columns = parsed_columns;
        has_compare     = true;
    }

    if(json.contains(JSON_KEY_COMPARE_UNMATCHED))
    {
        if(!json[JSON_KEY_COMPARE_UNMATCHED].isBool())
        {
            return false;
        }
        compare.show_unmatched = json[JSON_KEY_COMPARE_UNMATCHED].getBool();
        has_compare            = true;
    }

    if(json.contains(JSON_KEY_COMPARE_HIGHLIGHT))
    {
        if(!json[JSON_KEY_COMPARE_HIGHLIGHT].isNumber())
        {
            return false;
        }
        const double raw = json[JSON_KEY_COMPARE_HIGHLIGHT].getNumber();
        if(!std::isfinite(raw) || raw < 0.0 ||
           raw > static_cast<double>(COMPARE_HIGHLIGHT_MAX_PCT))
        {
            return false;
        }
        compare.highlight_pct = static_cast<float>(raw);
        has_compare           = true;
    }

    if(has_pins)
    {
        m_widget.m_pinned_metrics  = std::move(parsed_pins);
        m_widget.m_enabled_tables  = has_tables
                                         ? std::move(parsed_tables)
                                         : std::set<uint64_t>{ m_widget.m_default_table };
        m_widget.m_compare_options = compare;
        m_widget.RebuildTableDataCache();
        m_widget.RefreshPins();
    }
    else
    {
        if(has_tables)
        {
            m_widget.m_enabled_tables = std::move(parsed_tables);
        }
        if(has_compare)
        {
            m_widget.m_compare_options = compare;
            m_widget.RebuildTableDataCache();
            m_widget.RefreshPins();
        }
    }
    return true;
}

void
ComputeTableView::Preset::Reset()
{
    m_widget.m_pinned_metrics.clear();
    m_widget.m_enabled_tables  = { m_widget.m_default_table };
    m_widget.m_compare_options = MetricCompareOptions();
    m_widget.RebuildTableDataCache();
    m_widget.RefreshPins();
}

ComputeMetricTablesPane::ComputeMetricTablesPane(const IKernelCompare&             compare,
                                                 std::shared_ptr<ComputeTableView> table_view)
: ComputeKernelDetailsPane(compare)
, m_table_view(std::move(table_view))
{
    m_table_view->SetChromeless(true);
}

const char*
ComputeMetricTablesPane::Title() const
{
    return "Metric Tables";
}

bool
ComputeMetricTablesPane::IsAvailable() const
{
    return m_table_view->HasAvailableMetrics();
}

const char*
ComputeMetricTablesPane::UnavailableMessage() const
{
    return ComputeTableView::NO_METRICS_MESSAGE;
}

void
ComputeMetricTablesPane::RenderBody()
{
    m_table_view->Render();
}

ImVec2
ComputeMetricTablesPane::MinSize() const
{
    const float frames = m_compare.IsComparing()
                             ? METRIC_TABLES_PANE_COMPARE_MIN_WIDTH_FRAMES
                             : METRIC_TABLES_PANE_MIN_WIDTH_FRAMES;
    return ImVec2(ImGui::GetFrameHeight() * frames, DefaultMinSize().y);
}

void
ComputeMetricTablesPane::Update()
{
    m_table_view->Update();
}

void
ComputeMetricTablesPane::OnWorkloadSelected(uint32_t)
{
    m_table_view->OnWorkloadSelected();
}

void
ComputeMetricTablesPane::OnKernelSelected(uint32_t)
{
    m_table_view->OnKernelSelected();
}

void
ComputeMetricTablesPane::OnMetricsFetched(uint64_t client_id)
{
    m_table_view->OnMetricsFetched(client_id);
}

void
ComputeMetricTablesPane::OnCompareSwapping(uint32_t a_workload_id, uint32_t b_workload_id)
{
    m_table_view->SwapComparePins(a_workload_id, b_workload_id);
}

void
ComputeMetricTablesPane::ApplyCompare(bool)
{
    if(m_compare.IsComparing())
    {
        m_table_view->SetCompareTarget(m_compare.CompareWorkloadId(),
                                       m_compare.CompareKernelId());
    }
    else
    {
        m_table_view->ClearCompareTarget();
    }
}

ComputePinnedMetricsPane::ComputePinnedMetricsPane(const IKernelCompare&             compare,
                                                   std::shared_ptr<ComputeTableView> table_view)
: ComputeKernelDetailsPane(compare)
, m_table_view(std::move(table_view))
{}

const char*
ComputePinnedMetricsPane::Title() const
{
    return "Pinned Metrics";
}

bool
ComputePinnedMetricsPane::IsAvailable() const
{
    return m_table_view->HasAvailableMetrics();
}

const char*
ComputePinnedMetricsPane::UnavailableMessage() const
{
    return ComputeTableView::NO_METRICS_MESSAGE;
}

void
ComputePinnedMetricsPane::RenderBody()
{
    m_table_view->RenderPinnedMetricsPane();
}

void
ComputePinnedMetricsPane::SetShown(bool shown)
{
    m_table_view->SetPinnedMetricsPaneShown(shown);
}

}  // namespace View
}  // namespace RocProfVis
