// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_compute_widget.h"
#include "compute/rocprofvis_compute_selection.h"
#include "rocprofvis_event_manager.h"
#include "rocprofvis_events.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_gui_helpers.h"
#include "rocprofvis_requests.h"
#include "rocprofvis_settings_manager.h"
#include "widgets/rocprofvis_notification_manager.h"
#include "icons/rocprovfis_icon_defines.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <iterator>
#include <unordered_map>

namespace RocProfVis
{
namespace View
{

// The sticky header's borders sit this far inside its cells, on the pixel the
// table's own borders take.
constexpr float STICKY_BORDER_INSET = 1.0f;

constexpr const char* COMPARE_ONLY_IN_B_TOOLTIP = "Only in B";
// Faintest shading of a changed value, so small changes still show.
constexpr float  COMPARE_HIGHLIGHT_MIN_ALPHA = 0.1f;
constexpr double PERCENT                     = 100.0;
// Compare cells print two decimals.
constexpr double COMPARE_SHOWN_SCALE = 100.0;
// Header suffix per MetricCompareColumn.
constexpr const char* COMPARE_COLUMN_SUFFIXES[] = { "A", "B", "\xCE\x94", "\xCE\x94%" };
static_assert(sizeof(COMPARE_COLUMN_SUFFIXES) / sizeof(COMPARE_COLUMN_SUFFIXES[0]) ==
                  METRIC_COMPARE_COLUMN_COUNT,
              "one suffix per MetricCompareColumn");

// A compared value and, per MetricCompareColumn, the index of its column (set
// for the shown ones only).
struct CompareValueColumns
{
    std::string                                       value_name;
    std::array<uint32_t, METRIC_COMPARE_COLUMN_COUNT> columns = {};
};

MetricCompareOptions::MetricCompareOptions()
{
    columns.set(static_cast<size_t>(MetricCompareColumn::kA));
    columns.set(static_cast<size_t>(MetricCompareColumn::kB));
    columns.set(static_cast<size_t>(MetricCompareColumn::kDeltaPct));
}

const AvailableMetrics::Table*
FindMetricTable(const WorkloadInfo* workload, uint32_t category_id, uint32_t table_id)
{
    if(!workload)
    {
        return nullptr;
    }
    std::unordered_map<uint32_t, AvailableMetrics::Category>::const_iterator category =
        workload->available_metrics.tree.find(category_id);
    if(category == workload->available_metrics.tree.end())
    {
        return nullptr;
    }
    std::unordered_map<uint32_t, AvailableMetrics::Table>::const_iterator table =
        category->second.tables.find(table_id);
    return table != category->second.tables.end() ? &table->second : nullptr;
}

// `table`'s entry `entry_id`; null when the table is null or lacks it.
static const AvailableMetrics::Entry*
FindMetricEntry(const AvailableMetrics::Table* table, uint32_t entry_id)
{
    if(!table)
    {
        return nullptr;
    }
    std::unordered_map<uint32_t, AvailableMetrics::Entry&>::const_iterator it =
        table->entries.find(entry_id);
    return it != table->entries.end() ? &it->second : nullptr;
}

MetricId
BOnlyRowKey(const MetricId& metric_id)
{
    return { metric_id.category_id, metric_id.table_id,
             metric_id.entry_id | COMPARE_B_ONLY_ENTRY_BIT };
}

bool
IsBOnlyRowKey(const MetricId& key)
{
    return (key.entry_id & COMPARE_B_ONLY_ENTRY_BIT) != 0;
}

MetricId
RowKeyMetricId(const MetricId& key)
{
    return { key.category_id, key.table_id, key.entry_id & ~COMPARE_B_ONLY_ENTRY_BIT };
}

// "Avg A", "Avg Δ%", ...; just the suffix for a table's single unnamed value.
static std::string
CompareColumnName(const std::string& value_name, MetricCompareColumn column)
{
    const char* suffix = COMPARE_COLUMN_SUFFIXES[static_cast<size_t>(column)];
    return value_name.empty() ? std::string(suffix) : value_name + " " + suffix;
}

// A fetched metric's value `value_name`; its first value when the name is empty.
static const double*
MetricValueOf(const MetricValue* metric, const std::string& value_name)
{
    if(!metric || !metric->entry || metric->values.empty())
    {
        return nullptr;
    }
    if(value_name.empty())
    {
        return &metric->values.begin()->second;
    }
    std::unordered_map<std::string, double>::const_iterator it =
        metric->values.find(value_name);
    return it != metric->values.end() ? &it->second : nullptr;
}

const AvailableMetrics::Entry*
MatchMetricEntry(const AvailableMetrics::Table* table, const AvailableMetrics::Entry& entry)
{
    if(!table)
    {
        return nullptr;
    }
    std::unordered_map<uint32_t, AvailableMetrics::Entry&>::const_iterator it =
        table->entries.find(entry.id);
    if(it != table->entries.end() && it->second.name == entry.name)
    {
        return &it->second;
    }
    for(const AvailableMetrics::Entry* candidate : table->ordered_entries)
    {
        if(candidate->name == entry.name)
        {
            return candidate;
        }
    }
    return nullptr;
}

MetricId
SwappedComparePinKey(const MetricId& key, const WorkloadInfo* a_workload,
                     const WorkloadInfo* b_workload)
{
    const MetricId metric_id = RowKeyMetricId(key);
    if(IsBOnlyRowKey(key))
    {
        return metric_id;
    }
    const AvailableMetrics::Entry* a_entry = FindMetricEntry(
        FindMetricTable(a_workload, metric_id.category_id, metric_id.table_id),
        metric_id.entry_id);
    if(!a_entry)
    {
        return key;
    }
    const AvailableMetrics::Entry* b_entry = MatchMetricEntry(
        FindMetricTable(b_workload, metric_id.category_id, metric_id.table_id), *a_entry);
    return b_entry ? MetricId{ b_entry->category_id, b_entry->table_id, b_entry->id }
                   : BOnlyRowKey(metric_id);
}

// A's value names, then any only B has; one unnamed value when neither lists any.
static std::vector<std::string>
CompareValueNames(const AvailableMetrics::Table* a_table,
                  const AvailableMetrics::Table* b_table)
{
    std::vector<std::string> names;
    for(const AvailableMetrics::Table* table : { a_table, b_table })
    {
        if(!table)
        {
            continue;
        }
        for(const std::string& name : table->value_names)
        {
            if(std::find(names.begin(), names.end(), name) == names.end())
            {
                names.push_back(name);
            }
        }
    }
    if(names.empty())
    {
        names.emplace_back();
    }
    return names;
}

// Index of the column headed `name`, which is added when there is none.
static uint32_t
FindOrAddColumn(const std::string& name, std::map<uint32_t, std::string>& columns,
                uint32_t& last_column_index)
{
    for(const std::pair<const uint32_t, std::string>& column : columns)
    {
        if(column.second == name)
        {
            return column.first;
        }
    }
    columns[last_column_index] = name;
    return last_column_index++;
}

// The values compared across `a_table` and `b_table`, with the shown comparison
// columns of each (added to `columns`, and their value to `column_values`, when
// missing).
static std::vector<CompareValueColumns>
AddCompareColumns(const AvailableMetrics::Table*   a_table,
                  const AvailableMetrics::Table*   b_table,
                  const MetricCompareOptions&      options,
                  std::map<uint32_t, std::string>& columns,
                  std::map<uint32_t, std::string>& column_values,
                  uint32_t&                        last_column_index)
{
    std::vector<std::string>         value_names = CompareValueNames(a_table, b_table);
    std::vector<CompareValueColumns> values(value_names.size());
    for(size_t value = 0; value < value_names.size(); ++value)
    {
        for(size_t column = 0; column < METRIC_COMPARE_COLUMN_COUNT; ++column)
        {
            if(options.columns.test(column))
            {
                const uint32_t index = FindOrAddColumn(
                    CompareColumnName(value_names[value],
                                      static_cast<MetricCompareColumn>(column)),
                    columns, last_column_index);
                values[value].columns[column] = index;
                column_values[index]          = value_names[value];
            }
        }
        values[value].value_name = std::move(value_names[value]);
    }
    return values;
}

static double
RoundToShown(double value)
{
    return std::round(value * COMPARE_SHOWN_SCALE) / COMPARE_SHOWN_SCALE;
}

static std::string
FormatCompareNumber(const char* format, double value)
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), format, value);
    return buf;
}

// Fills the shown comparison cells of one value.
static void
FillCompareCells(MetricTableBase::Row& row, const CompareValueColumns& value,
                 const double* a, const double* b, const MetricCompareOptions& options)
{
    const std::string a_text = a ? FormatCompareNumber("%.2f", *a) : std::string();
    const std::string b_text = b ? FormatCompareNumber("%.2f", *b) : std::string();
    std::string       delta_text;
    std::string       pct_text;
    std::string       tooltip;
    ImU32             shade   = 0;
    ImU32             a_shade = 0;
    ImU32             b_shade = 0;
    // Compared as shown, so a difference too small to show is no change. An infinite
    // value has no difference (N/A).
    const double shown_a = a ? RoundToShown(*a) : 0.0;
    const double shown_b = b ? RoundToShown(*b) : 0.0;
    if(a && b && std::isfinite(shown_a) && std::isfinite(shown_b))
    {
        const double delta   = shown_b - shown_a;
        const bool   has_pct = shown_a != 0.0;
        const double pct     = has_pct ? delta / std::fabs(shown_a) * PERCENT : 0.0;
        delta_text           = FormatCompareNumber("%+.2f", delta);
        if(has_pct || delta == 0.0)
        {
            pct_text = FormatCompareNumber("%+.1f%%", pct);
        }
        tooltip = "A: " + a_text + "\nB: " + b_text + "\n\xCE\x94: " + delta_text;
        if(!pct_text.empty())
        {
            tooltip += " (" + pct_text + ")";
        }
        // Rising from zero has no percentage; shade it as a full change.
        const double change = has_pct ? std::fabs(pct) : PERCENT;
        if(delta != 0.0 && change >= options.highlight_pct)
        {
            SettingsManager& settings = SettingsManager::GetInstance();
            const Colors     color =
                delta > 0.0 ? Colors::kComparisonGreater : Colors::kComparisonLesser;
            const float alpha = std::clamp(static_cast<float>(change / PERCENT),
                                           COMPARE_HIGHLIGHT_MIN_ALPHA, 1.0f);
            shade   = ApplyAlpha(settings.GetColor(color), alpha);
            a_shade = ApplyAlpha(settings.GetColor(Colors::kComparisonBase), alpha);
            b_shade = ApplyAlpha(settings.GetColor(Colors::kComparisonTarget), alpha);
        }
    }

    auto set_cell = [&](MetricCompareColumn column, const std::string& text,
                        const std::string& cell_tooltip, ImU32 bg) {
        if(!options.Shows(column))
        {
            return;
        }
        MetricTableBase::RowValue& cell =
            row.values[value.columns[static_cast<size_t>(column)]];
        cell.value    = text;
        cell.tooltip  = cell_tooltip;
        cell.bg_color = bg;
    };
    set_cell(MetricCompareColumn::kA, a_text, std::string(), a_shade);
    set_cell(MetricCompareColumn::kB, b_text, std::string(), b_shade);
    set_cell(MetricCompareColumn::kDelta, delta_text, tooltip, shade);
    set_cell(MetricCompareColumn::kDeltaPct, pct_text, tooltip, shade);
}

// Fills every value's comparison cells from A's and B's fetched metric (either
// may be null).
static void
FillCompareValues(MetricTableBase::Row&                   row,
                  const std::vector<CompareValueColumns>& values, const MetricValue* a,
                  const MetricValue* b, const MetricCompareOptions& options)
{
    for(const CompareValueColumns& value : values)
    {
        FillCompareCells(row, value, MetricValueOf(a, value.value_name),
                         MetricValueOf(b, value.value_name), options);
    }
}

bool
MetricTableBase::RowOrder::operator()(const MetricId& lhs, const MetricId& rhs) const
{
    const MetricId lhs_id = RowKeyMetricId(lhs);
    const MetricId rhs_id = RowKeyMetricId(rhs);
    if(!(lhs_id == rhs_id))
    {
        return lhs_id < rhs_id;
    }
    return !IsBOnlyRowKey(lhs) && IsBOnlyRowKey(rhs);
}

MetricTableBase::MetricTableBase(std::string event_source_id)
: m_max_rows_in_table(0)
, m_event_source_id(std::move(event_source_id))
, m_last_column_index(0)
{
    // The columns are fixed in code (nothing to resize, reorder or hide), and
    // the ids are per-run addresses, so there are no settings worth saving.
    m_table_flags =
        ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_NoSavedSettings;
    SetTableTitle("");
}

void
MetricTableBase::SetTableTitle(std::string title)
{
    m_table_title = std::move(title);
    m_panel_id_str = GenUniqueName("##" + m_table_title + "_panel_");
    m_table_id_str = GenUniqueName("##" + m_table_title + "_table");
}

void
MetricTableBase::UpdateLayoutId()
{
    m_layout_id.clear();
    for(const std::pair<const uint32_t, std::string>& column : m_columns)
    {
        m_layout_id += column.second;
        m_layout_id += '\n';
    }
}

void
MetricTableBase::SetPinMetricCallback(std::function<void(MetricId)> callback)
{
    m_pin_metric_clicked = callback;
}

void
MetricTableBase::SetEmbedded(bool embedded)
{
    m_embedded = embedded;
    m_no_panel = embedded;
}

void
MetricTableBase::SetMaxHeight(float max_height)
{
    m_max_height = max_height;
}

void
MetricTableBase::Render()
{
    SettingsManager& settings = SettingsManager::GetInstance();
    const ImGuiStyle& style   = settings.GetDefaultStyle();

    // Outer card; skipped when an embedding container already paints one.
    const bool paint_panel = !m_no_panel;
    if(paint_panel)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, settings.GetColor(Colors::kBgPanel));
        ImGui::PushStyleColor(ImGuiCol_Border, settings.GetColor(Colors::kBorderColor));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, style.ChildRounding);
        ImGui::BeginChild(m_panel_id_str.c_str(), ImVec2(0, 0),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders |
                              ImGuiChildFlags_AlwaysUseWindowPadding);
    }

    auto pop_panel = [paint_panel]() {
        if(paint_panel)
        {
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
        }
    };

    if(!m_table_title.empty() && !m_embedded)
    {
        SectionTitle(m_table_title.c_str());
    }

    if(m_rows.empty())
    {
        RenderEmptyTable();
        pop_panel();
        return;
    }

    int num_columns = static_cast<int>(m_columns.size());
    if(!CanBePinned())
    {
        if(num_columns > 0)
            num_columns--;
        if(num_columns == 0)
        {
            RenderEmptyTable();
            pop_panel();
            return;
        }
    }

    const float row_hover_height =
        ImGui::GetTextLineHeight() + style.CellPadding.y * 2.0f;

    // Embedded: as tall as its rows, which scroll under the frozen header row
    // past m_max_height. A table that keeps ScrollX is still a child window,
    // where a height of 0 would fill the container, so it is sized to its rows
    // plus the horizontal scrollbar.
    ImGuiTableFlags table_flags = m_table_flags;
    float           table_h     = 0.0f;
    if(m_embedded)
    {
        const bool  scroll_x = (table_flags & ImGuiTableFlags_ScrollX) != 0;
        const float rows_h   = (scroll_x ? style.ScrollbarSize : 0.0f) +
                             row_hover_height * static_cast<float>(m_rows.size() + 1);
        if(m_max_height > 0.0f && rows_h > m_max_height)
        {
            table_flags |= ImGuiTableFlags_ScrollY;
            table_h = m_max_height;
        }
        else
        {
            table_flags &= ~ImGuiTableFlags_ScrollY;
            table_h = scroll_x ? rows_h : 0.0f;
        }
    }
    else
    {
        table_h = GetTableHeight();
    }
    const ImVec2 table_size = { 0, table_h };
    // Scrolled by its container, its header row sticks to the container's top
    // (the current window's view).
    const bool  sticky_header = m_embedded && (table_flags & ImGuiTableFlags_ScrollY) == 0;
    const float view_top      = ImGui::GetWindowDrawList()->GetClipRectMin().y;
    // Not while a popup is open or over it: a row's context menu is submitted with
    // the row, and must stay usable where it overlaps the header.
    const bool  sticky_hovered =
        m_sticky_shown &&
        ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                               ImGuiHoveredFlags_NoPopupHierarchy |
                               ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        ImGui::IsMouseHoveringRect(m_sticky_min, m_sticky_max, false);
    const bool  can_be_pinned = CanBePinned();
    // Each column layout is a table of its own: when one table id changes its
    // columns, ImGui carries the columns it can match by name (e.g. Unit) over
    // at their old positions, which puts them out of order.
    ImGui::PushID(m_layout_id.c_str(), m_layout_id.c_str() + m_layout_id.size());
    if(ImGui::BeginTable(m_table_id_str.c_str(), num_columns, table_flags, table_size))
    {
        ImGui::TableSetupScrollFreeze(m_freezed_columns, m_freezed_rows);

        for(const auto& column : m_columns)
        {
            if(column.first == 0)
            {
                if(can_be_pinned)
                {
                    const float font_size = ImGui::GetFontSize();
                    ImGui::TableSetupColumn(column.second.c_str(),
                                            ImGuiTableColumnFlags_WidthFixed,
                                            font_size);
                }
            }
            else
            {
                ImGui::TableSetupColumn(column.second.c_str());
            }
        }

        const float header_top =
            RenderHeaderRow(num_columns, sticky_header ? view_top : -FLT_MAX);
        float first_row_top = header_top;

        // The sticky header is only drawn over the rows, so the ones under it must
        // not take its clicks, tooltips or context menus. They keep their look.
        if(sticky_hovered)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.0f);
            ImGui::BeginDisabled();
        }

        // Only the rows in view are submitted: a full-height table can be long,
        // and every shown table renders each frame.
        ImGuiListClipper  clipper;
        RowMap::iterator  row_it    = m_rows.begin();
        int               row_index = 0;
        clipper.Begin(static_cast<int>(m_rows.size()));
        while(clipper.Step())
        {
            std::advance(row_it, clipper.DisplayStart - row_index);
            for(row_index = clipper.DisplayStart; row_index < clipper.DisplayEnd;
                ++row_index, ++row_it)
            {
                std::pair<const MetricId, Row>& row = *row_it;
                ImGui::PushID(row_index);
                ImGui::TableNextRow();
                const ImVec2 row_min(ImGui::GetWindowPos().x, ImGui::GetCursorScreenPos().y);
                const ImVec2 row_max(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(),
                                     row_min.y + row_hover_height);
                if(row_index == 0)
                {
                    first_row_top = row_min.y;
                }
                if(ImGui::IsWindowHovered() && !sticky_hovered &&
                   ImGui::IsMouseHoveringRect(row_min, row_max, false))
                {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                           settings.GetColor(Colors::kHighlightChart));
                }

                // A metric only one side of a comparison has reads as secondary.
                if(row.second.unmatched)
                {
                    ImGui::PushStyleColor(ImGuiCol_Text,
                                          ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                }
                for(uint32_t column_index = 0; column_index < m_last_column_index;
                    column_index++)
                {
                    if(column_index == 0 && !can_be_pinned)
                    {
                        continue;
                    }
                    auto menu_func = [&](const char* value_to_copy) {
                        ImU32 mainColor = settings.GetColor(Colors::kTextMain);
                        ImGui::PushStyleColor(ImGuiCol_Text, mainColor);
                        this->ContextMenu(value_to_copy, column_index, row);
                        ImGui::PopStyleColor();
                    };
                    RenderRowValues(column_index, row, menu_func);
                }

                RenderUnitValue(row);
                if(row.second.unmatched)
                {
                    ImGui::PopStyleColor();
                }
                ImGui::PopID();
            }
        }
        if(sticky_hovered)
        {
            ImGui::EndDisabled();
            ImGui::PopStyleVar();
        }
        // Rows are all one height (the clipper relies on it), so the last row's
        // bottom follows even when it was not submitted.
        const float rows_bottom =
            first_row_top + clipper.ItemsHeight * static_cast<float>(m_rows.size());
        // The table's own draw list (its child window's, with ScrollX), which
        // EndTable has finished filling once it returns.
        ImDrawList* table_draw_list = ImGui::GetWindowDrawList();
        ImGui::EndTable();
        m_sticky_shown = false;
        if(sticky_header)
        {
            RenderStickyHeader(table_draw_list, header_top, first_row_top - header_top,
                               rows_bottom);
        }
    }
    ImGui::PopID();

    pop_panel();
}

float
MetricTableBase::RenderHeaderRow(int column_count, float sticky_view_top)
{
    // As ImGui::TableHeadersRow, noting where each cell is when the sticky header
    // will need them.
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    const float row_top = ImGui::GetCursorScreenPos().y;
    const float pad_x   = ImGui::GetStyle().CellPadding.x;
    const bool  record  = row_top < sticky_view_top;
    m_header_cells.clear();
    for(int column = 0; column < column_count; ++column)
    {
        if(!ImGui::TableSetColumnIndex(column))
        {
            continue;
        }
        const char* name = ImGui::TableGetColumnName(column);
        if(record)
        {
            // In a cell the clip rect is the column's, which keeps scrolled
            // columns off the frozen ones.
            const ImVec2 pos       = ImGui::GetCursorScreenPos();
            ImDrawList*  draw_list = ImGui::GetWindowDrawList();
            const char*  hidden    = std::strstr(name, "##");
            m_header_cells.push_back({ name, hidden ? hidden : name + std::strlen(name),
                                       pos.x - pad_x,
                                       pos.x + ImGui::GetContentRegionAvail().x + pad_x,
                                       pos.x, pos.y - row_top, draw_list->GetClipRectMin(),
                                       draw_list->GetClipRectMax() });
        }
        ImGui::PushID(column);
        ImGui::TableHeader(name);
        ImGui::PopID();
    }
    return row_top;
}

void
MetricTableBase::RenderStickyHeader(ImDrawList* draw_list, float header_top, float header_h,
                                    float rows_bottom)
{
    // Back in the container after EndTable: its clip rect is what it shows.
    ImDrawList*  host     = ImGui::GetWindowDrawList();
    const ImVec2 view_min = host->GetClipRectMin();
    const ImVec2 view_max = host->GetClipRectMax();
    if(m_header_cells.empty() || header_top >= view_min.y || rows_bottom <= view_min.y)
    {
        return;
    }
    const float top    = std::min(view_min.y, rows_bottom - header_h);
    const float bottom = top + header_h;

    SettingsManager&  settings = SettingsManager::GetInstance();
    const ImGuiStyle& style    = ImGui::GetStyle();
    const ImU32       panel    = settings.GetColor(Colors::kBgPanel);
    const ImU32       bg       = ImGui::GetColorU32(ImGuiCol_TableHeaderBg);
    const ImU32       border   = ImGui::GetColorU32(ImGuiCol_TableBorderStrong);
    const ImU32       text     = ImGui::GetColorU32(ImGuiCol_Text);
    float             min_x    = view_max.x;
    float             max_x    = view_min.x;
    for(const HeaderCell& cell : m_header_cells)
    {
        const ImVec2 clip_min(std::max(cell.clip_min.x, view_min.x), std::max(top, view_min.y));
        const ImVec2 clip_max(std::min(cell.clip_max.x, view_max.x),
                              std::min(bottom, view_max.y));
        if(clip_min.x >= clip_max.x || clip_min.y >= clip_max.y)
        {
            continue;
        }
        min_x = std::min(min_x, clip_min.x);
        max_x = std::max(max_x, clip_max.x);
        draw_list->PushClipRect(clip_min, clip_max, false);
        // The header colour may be translucent; the rows must not show through.
        draw_list->AddRectFilled(ImVec2(cell.min_x, top), ImVec2(cell.max_x, bottom), panel);
        draw_list->AddRectFilled(ImVec2(cell.min_x, top), ImVec2(cell.max_x, bottom), bg);
        const std::string label =
            ElideWithEllipsis(std::string(cell.label, cell.label_end),
                              cell.max_x - style.CellPadding.x - cell.text_x);
        draw_list->AddText(ImVec2(cell.text_x, top + cell.text_offset_y), text, label.c_str());
        const float border_x = cell.max_x - STICKY_BORDER_INSET;
        draw_list->AddLine(ImVec2(border_x, top), ImVec2(border_x, bottom), border);
        draw_list->PopClipRect();
    }
    if(min_x >= max_x)
    {
        return;
    }
    draw_list->PushClipRect(ImVec2(min_x, view_min.y), ImVec2(max_x, view_max.y), false);
    const float border_y = bottom - STICKY_BORDER_INSET;
    draw_list->AddLine(ImVec2(min_x, border_y), ImVec2(max_x, border_y), border);
    draw_list->PopClipRect();
    m_sticky_shown = true;
    m_sticky_min   = ImVec2(min_x, std::max(top, view_min.y));
    m_sticky_max   = ImVec2(max_x, bottom);
}

void
MetricTableBase::ChangePinState(const MetricId& metric_id)
{
    RowMap::iterator it = m_rows.find(metric_id);
    if(it != m_rows.end())
    {
        it->second.pinned = !it->second.pinned;
    }
}

void
MetricTableBase::TogglePin(const MetricId& key)
{
    ChangePinState(key);
    if(m_pin_metric_clicked)
    {
        m_pin_metric_clicked(key);
    }
}

float
MetricTableBase::GetTableHeight() const
{
    const ImGuiStyle& style = SettingsManager::GetInstance().GetDefaultStyle();
    float             line_height =
        ImGui::GetTextLineHeight() + style.CellPadding.y * 2.0f;

    uint32_t max_rows = 0;
    if(m_max_rows_in_table == 0)
    {
        max_rows = static_cast<uint32_t>(m_rows.size());
    }
    else
    {
        max_rows =
            m_rows.size() < m_max_rows_in_table
                ? static_cast<uint32_t>(m_rows.size())
                : m_max_rows_in_table;
    }
        
    return style.ScrollbarSize + line_height + (max_rows * line_height);
}

void
MetricTableBase::ContextMenu(const char* value_to_copy, uint32_t column_index,
                             std::pair<const MetricId, Row>& row)
{
    (void) value_to_copy;
    if(ImGui::BeginPopupContextItem())
    {
        if(IconMenuItem(ICON_CHAIN, "Pin metric"))
        {
            TogglePin(row.first);
        }
        const std::string* value_name = ColumnValueName(column_index);
        if(value_name && !m_event_source_id.empty() &&
           IconMenuItem(ICON_ARROW_FORWARD, "Add as kernel table column"))
        {
            AddMetricToKernelDetails(row.first, *value_name);
        }
        ImGui::EndPopup();
    }
}

void
MetricTableBase::RenderRowValues(uint32_t                        column_index,
                                 std::pair<const MetricId, Row>& row,
    std::function<void(const char* value_to_copy)> menu_func)
{
    if(column_index == 0)
    {
        RenderPinCheckBox(row);
    }
    else
    {
        ImGui::TableNextColumn();
        if(auto it = row.second.values.find(column_index); it == row.second.values.end())
        {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg,
                                   SettingsManager::GetInstance().GetColor(Colors::kBorderGray),
                                   static_cast<int>(column_index));
            ImGui::TextDisabled("N/A");
        }
        else if(row.second.values.at(column_index).value.empty())
        {
            ImVec4 disabled_col = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
            ImGui::PushStyleColor(ImGuiCol_Text, disabled_col);
            CopyableTextUnformatted("N/A",
                                    "##value" + std::to_string(column_index),
                                    COPY_DATA_NOTIFICATION, false, true, menu_func);
            ImGui::PopStyleColor();
        }
        else
        {
            const RowValue& cell = it->second;
            if(cell.bg_color != 0)
            {
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, cell.bg_color);
            }
            CopyableTextUnformatted(cell.value.c_str(),
                                    "##value" + std::to_string(column_index),
                                    COPY_DATA_NOTIFICATION, false, true, menu_func);
            RenderTooltip(cell);
        }
    }
}

void
MetricTableBase::RenderPinCheckBox(std::pair<const MetricId, Row>& row)
{
    ImGui::TableNextColumn();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    bool pinned = row.second.pinned;
    if(ImGui::Checkbox("", &pinned))
    {
        TogglePin(row.first);
    }
    ImGui::PopStyleVar();
}

void
MetricTableBase::RenderUnitValue(std::pair<const MetricId, Row>& row)
{
    auto menu_func = [&](const char* value_to_copy) {
        this->ContextMenu(value_to_copy, LAST_INDEX, row);
    };
    ImGui::TableNextColumn();
    if(row.second.values.at(LAST_INDEX).value.empty())
    {
        ImGui::TextDisabled("N/A");
    }
    else
    {
        CopyableTextUnformatted(row.second.values.at(LAST_INDEX).value.c_str(), "##metric_unit",
                                COPY_DATA_NOTIFICATION, false, true, menu_func);
        RenderTooltip(row.second.values.at(LAST_INDEX));
    }
}

void
MetricTableBase::RenderTooltip(const RowValue& row)
{
    auto tooltip_text = row.tooltip.empty() ? row.value : row.tooltip;

    if(ImGui::IsItemHovered())
    {
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0),
                                            ImVec2(TABLE_TOOLTIP_MAX_WIDTH, FLT_MAX));
        BeginTooltipStyled();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + TABLE_TOOLTIP_MAX_WIDTH);
        ImGui::TextUnformatted(tooltip_text.c_str());
        ImGui::PopTextWrapPos();
        EndTooltipStyled();
    }
}

void
MetricTableBase::FillDefaultColumns(std::map<uint32_t, std::string>& columns,
                                    std::uint32_t&                   last_column_index)
{
    columns[0]            = "##Pin";
    columns[1]            = "Metric ID";
    columns[2]            = "Metric";
    last_column_index     = 3;
    columns[LAST_INDEX]   = "Unit";
}

bool
MetricTableBase::IsMetricPinned(MetricId metric_id)
{
    RowMap::const_iterator it = m_rows.find(metric_id);
    return it != m_rows.end() && it->second.pinned;
}

void
MetricTableBase::AddMetricToKernelDetails(const MetricId& metric_id,
                                          const std::string& value_name)
{
    if(m_event_source_id.empty())
    {
        return;
    }

    EventManager::GetInstance()->AddEvent(
        std::make_shared<ComputeAddMetricToKernelDetailsEvent>(
            metric_id.category_id,
            metric_id.table_id,
            metric_id.entry_id,
            value_name,
            m_event_source_id));
}

const std::string*
MetricTableBase::ColumnValueName(uint32_t column_index) const
{
    std::map<uint32_t, std::string>::const_iterator it = m_column_values.find(column_index);
    return it != m_column_values.end() && !it->second.empty() ? &it->second : nullptr;
}

bool
MetricTableBase::CanBePinned()
{
    if(m_pin_metric_clicked != nullptr)
        return true;

    return false;
}

//---------------------------------------------------------

MetricTable::MetricTable(std::string event_source_id)
: MetricTableBase(std::move(event_source_id))
{
    m_table_flags |= ImGuiTableFlags_ScrollY;
    m_max_rows_in_table = 40;
    m_freezed_columns   = 3;
    m_freezed_rows      = 1;
}

void
MetricTable::ContextMenu(const char* value_to_copy, uint32_t column_index,
                                 std::pair<const MetricId, Row>& row)
{
    if(ImGui::BeginPopupContextItem())
    {
        if(IconMenuItem(ICON_COPY, "Copy"))
        {
            ImGui::SetClipboardText(value_to_copy);
            NotificationManager::GetInstance().Show(COPY_DATA_NOTIFICATION.data(),
                                                    NotificationLevel::Info);
        }
        // Value columns only (not the pin, id, name or unit). A B-only row has no
        // metric id of A's to send.
        const std::string* value_name = ColumnValueName(column_index);
        if(value_name && !IsBOnlyRowKey(row.first))
        {
            if(!m_event_source_id.empty() &&
               IconMenuItem(ICON_ARROW_FORWARD, "Add as kernel table column"))
            {
                AddMetricToKernelDetails(row.first, *value_name);
            }
        }
        ImGui::EndPopup();
    }
}

void
MetricTable::RenderEmptyTable()
{
    ImGui::TextDisabled("This table is empty for current selection");
}

void
MetricTable::Populate(const AvailableMetrics::Table& table,
                           const MetricValueLookup&       get_value)
{
    Clear();
    m_table_flags &= ~(ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit);
    FillDefaultColumns(m_columns, m_last_column_index);
    SetTableTitle(table.name);

    if(table.value_names.empty())
    {
        m_columns[m_last_column_index++] = "Value";
    }
    else
    {
        for(const auto& value_name : table.value_names)
        {
            m_column_values[m_last_column_index] = value_name;
            m_columns[m_last_column_index++]     = value_name;
        }
    }
    UpdateLayoutId();

    char buf[64];
    for(const auto* entry : table.ordered_entries)
    {
        Row row;
        MetricId metric_id{ entry->category_id, entry->table_id, entry->id };
        FillEntryCells(*entry, row);

        auto metric_value = get_value(entry->id);

        if(table.value_names.empty())
        {
            if(metric_value && metric_value->entry && !metric_value->values.empty())
            {
                snprintf(buf, sizeof(buf), "%.2f", metric_value->values.begin()->second);
                row.values[3].value = buf;
            }
        }
        else
        {
            for(size_t value_index = 0; value_index < table.value_names.size();
                value_index++)
            {
                const auto& value_name = table.value_names[value_index];
                if(metric_value && metric_value->entry &&
                   metric_value->values.count(value_name))
                {
                    snprintf(buf, sizeof(buf), "%.2f",
                             metric_value->values.at(value_name));
                    row.values[static_cast<uint32_t>(value_index + 3)].value = buf;
                }
                else
                {
                    row.values[static_cast<uint32_t>(value_index + 3)].value = "";
                }
            }
        }
        m_rows[metric_id] = std::move(row);
    }
}

void
MetricTable::PopulateComparison(uint32_t category_id, const AvailableMetrics::Table* a_table,
                                const AvailableMetrics::Table* b_table,
                                const MetricValueLookup& get_a,
                                const MetricValueLookup& get_b,
                                const MetricCompareOptions& options)
{
    Clear();
    const AvailableMetrics::Table* named = a_table ? a_table : b_table;
    if(!named)
    {
        return;
    }
    // Several columns per value: each at its natural width, scrolled sideways
    // past the frozen id and name.
    m_table_flags |= ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit;
    FillDefaultColumns(m_columns, m_last_column_index);
    SetTableTitle(named->name);
    const std::vector<CompareValueColumns> values = AddCompareColumns(
        a_table, b_table, options, m_columns, m_column_values, m_last_column_index);
    UpdateLayoutId();

    std::set<uint32_t> matched_b;
    if(a_table)
    {
        for(const AvailableMetrics::Entry* entry : a_table->ordered_entries)
        {
            const AvailableMetrics::Entry* b_entry = MatchMetricEntry(b_table, *entry);
            if(!b_entry && !options.show_unmatched)
            {
                continue;
            }
            Row            row;
            const MetricId metric_id{ entry->category_id, entry->table_id, entry->id };
            FillEntryCells(*entry, row);
            if(b_entry && b_entry->metric_id != entry->metric_id)
            {
                row.values[1].tooltip = "B: " + b_entry->metric_id;
            }
            row.unmatched = b_entry == nullptr;

            const std::shared_ptr<MetricValue> a_value = get_a(entry->id);
            const std::shared_ptr<MetricValue> b_value =
                b_entry ? get_b(b_entry->id) : nullptr;
            if(b_entry)
            {
                matched_b.insert(b_entry->id);
            }
            FillCompareValues(row, values, a_value.get(), b_value.get(), options);
            m_rows[metric_id] = std::move(row);
        }
    }
    if(b_table && options.show_unmatched)
    {
        for(const AvailableMetrics::Entry* entry : b_table->ordered_entries)
        {
            if(matched_b.count(entry->id) > 0)
            {
                continue;
            }
            Row row;
            FillEntryCells(*entry, row);
            row.values[1].tooltip = COMPARE_ONLY_IN_B_TOOLTIP;
            row.unmatched         = true;
            FillCompareValues(row, values, nullptr, get_b(entry->id).get(), options);
            m_rows[BOnlyRowKey(MetricId{ category_id, b_table->id, entry->id })] =
                std::move(row);
        }
    }
}

void
MetricTable::FillEntryCells(const AvailableMetrics::Entry& entry, Row& row)
{
    row.values[1].value          = entry.metric_id;
    row.values[2].value          = entry.name;
    row.values[2].tooltip        = entry.description;
    row.values[LAST_INDEX].value = entry.unit.empty() ? "N/A" : entry.unit;
}

void
MetricTable::Clear()
{
    m_rows.clear();
    m_columns.clear();
    m_column_values.clear();
    m_layout_id.clear();
}

bool
MetricTable::Empty() const
{
    return m_rows.empty();
}

//---------------------------------------------------------

PinnedMetricTable::PinnedMetricTable(DataProvider&                     data_provider,
                                     std::shared_ptr<ComputeSelection> compute_selection,
                                     uint64_t                          client_id)
: MetricTableBase(data_provider.GetTraceFilePath())
, m_data_provider(data_provider)
, m_compute_selection(compute_selection)
, m_client_id(client_id)
{
    FillDefaultColumns(m_columns, m_last_column_index);
    UpdateLayoutId();
    m_table_flags |= ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;
    SetTableTitle("Pinned Metrics");
    m_max_rows_in_table = 7;
    m_freezed_columns = 3;
    m_freezed_rows = 1;
}

void
PinnedMetricTable::Update()
{
    if(!m_rebuild_pending)
    {
        return;
    }

    RowMap                          new_rows;
    std::map<uint32_t, std::string> new_columns;
    std::map<uint32_t, std::string> new_column_values;
    uint32_t                        new_last_column_index = 0;

    FillDefaultColumns(new_columns, new_last_column_index);

    for(const auto& metric_id : m_pending_pinned_ids)
    {
        if(m_compare)
        {
            FillCompareRow(metric_id, new_columns, new_column_values, new_last_column_index,
                           new_rows);
            continue;
        }
        if(!HasMetricInCurrentWorkload(metric_id))
        {
            FillUnavailableRow(metric_id, new_rows);
            continue;
        }
        UpdateColumns(metric_id, new_columns, new_column_values, new_last_column_index);
        FillTableRow(metric_id, new_columns, new_rows);
    }

    m_rows.swap(new_rows);
    m_columns.swap(new_columns);
    m_column_values.swap(new_column_values);
    UpdateLayoutId();
    m_last_column_index = new_last_column_index;
    m_pending_pinned_ids.clear();
    m_rebuild_pending = false;
}

void
PinnedMetricTable::ContextMenu(const char* value_to_copy, uint32_t column_index,
                               std::pair<const MetricId, Row>& row)
{
    if(ImGui::BeginPopupContextItem())
    {
        if(value_to_copy && std::string_view(value_to_copy) != "N/A")
        {
            if(IconMenuItem(ICON_COPY, "Copy"))
            {
                ImGui::SetClipboardText(value_to_copy);
                NotificationManager::GetInstance().Show(COPY_DATA_NOTIFICATION.data(),
                                                        NotificationLevel::Info);
            }
        }

        // A pin A's workload lacks (shown from B) has no metric of A's to send.
        const std::string* value_name = ColumnValueName(column_index);
        if(value_name && HasMetricInCurrentWorkload(row.first))
        {
            if(!m_event_source_id.empty() &&
               IconMenuItem(ICON_ARROW_FORWARD, "Add as kernel table column"))
            {
                AddMetricToKernelDetails(row.first, *value_name);
            }
        }

        ImGui::EndPopup();
    }
}

void
PinnedMetricTable::FillMandatoryColumns(const MetricId&                metric_id,
                                        const AvailableMetrics::Table& table,
                                        Row&                           row)
{
    if(auto entrie = table.entries.find(metric_id.entry_id); entrie != table.entries.end())
    {
        row.values[1].value = entrie->second.metric_id;

        row.values[2].value = entrie->second.name;
        row.values[2].tooltip = entrie->second.description;

        row.values[LAST_INDEX].value = entrie->second.unit;
    }
}

void
PinnedMetricTable::RefillTable(const std::set<MetricId>& pinned_ids)
{
    m_pending_pinned_ids = pinned_ids;
    m_rebuild_pending    = true;
}

void
PinnedMetricTable::SetCompareSource(uint64_t client_id, uint32_t workload_id,
                                    uint32_t kernel_id, const MetricCompareOptions& options)
{
    m_compare = CompareSource{ client_id, workload_id, kernel_id, options };
}

void
PinnedMetricTable::ClearCompareSource()
{
    m_compare.reset();
}

void
PinnedMetricTable::FillCompareRow(const MetricId&                  key,
                                  std::map<uint32_t, std::string>& columns,
                                  std::map<uint32_t, std::string>& column_values,
                                  uint32_t&                        last_column_index,
                                  RowMap&                          rows)
{
    const bool                     b_only    = IsBOnlyRowKey(key);
    const MetricId                 metric_id = RowKeyMetricId(key);
    ComputeDataModel&              model     = m_data_provider.ComputeModel();
    const AvailableMetrics::Table* a_table   = FindMetricTable(
        model.GetWorkload(m_compute_selection->GetSelectedWorkload()), metric_id.category_id,
        metric_id.table_id);
    const AvailableMetrics::Table* b_table =
        FindMetricTable(model.GetWorkload(m_compare->workload_id), metric_id.category_id,
                        metric_id.table_id);
    const AvailableMetrics::Entry* a_entry =
        b_only ? nullptr : FindMetricEntry(a_table, metric_id.entry_id);
    const AvailableMetrics::Entry* b_entry =
        b_only ? FindMetricEntry(b_table, metric_id.entry_id)
               : (a_entry ? MatchMetricEntry(b_table, *a_entry) : nullptr);
    if(!a_entry && !b_entry)
    {
        FillUnavailableRow(key, rows);
        return;
    }
    // Pins mix tables, so columns are the union of every pin's.
    const std::vector<CompareValueColumns> values =
        AddCompareColumns(a_table, b_table, m_compare->options, columns, column_values,
                          last_column_index);

    Row row;
    row.pinned = true;
    FillMandatoryColumns(metric_id, a_entry ? *a_table : *b_table, row);
    if(!a_entry)
    {
        row.values[1].tooltip = COMPARE_ONLY_IN_B_TOOLTIP;
    }
    row.unmatched = !a_entry || !b_entry;

    const std::shared_ptr<MetricValue> a_value =
        a_entry ? model.GetKernelMetricValue(m_client_id,
                                             m_compute_selection->GetSelectedKernel(),
                                             metric_id)
                : nullptr;
    const std::shared_ptr<MetricValue> b_value =
        b_entry ? model.GetKernelMetricValue(m_compare->client_id, m_compare->kernel_id,
                                             b_entry->category_id, b_entry->table_id,
                                             b_entry->id)
                : nullptr;
    FillCompareValues(row, values, a_value.get(), b_value.get(), m_compare->options);
    rows[key] = std::move(row);
}

void
PinnedMetricTable::AddRow(MetricId metric_id)
{
    if(!HasMetricInCurrentWorkload(metric_id))
    {
        FillUnavailableRow(metric_id, m_rows);
        return;
    }

    UpdateColumns(metric_id, m_columns, m_column_values, m_last_column_index);
    UpdateLayoutId();
    FillTableRow(metric_id, m_columns, m_rows);
}

void
PinnedMetricTable::UpdateColumns(MetricId                        metric_id,
                                 std::map<uint32_t, std::string>& columns,
                                 std::map<uint32_t, std::string>& column_values,
                                 uint32_t&                        last_column_index)
{
    uint32_t workload_id = m_compute_selection->GetSelectedWorkload();
    if(workload_id == ComputeSelection::INVALID_SELECTION_ID)
    {
        return;
    }

    for(const auto& name : GetTable(metric_id, workload_id).value_names)
    {
        column_values[FindOrAddColumn(name, columns, last_column_index)] = name;
    }
}

const AvailableMetrics::Table&
PinnedMetricTable::GetTable(const MetricId& metric_id, uint32_t workload_id)
{
    const std::unordered_map<uint32_t, AvailableMetrics::Category>& tree =
        m_data_provider.ComputeModel().GetWorkload(workload_id)->available_metrics.tree;
    return tree.at(metric_id.category_id).tables.at(metric_id.table_id);
}

bool
PinnedMetricTable::HasMetricInCurrentWorkload(const MetricId& metric_id) const
{
    uint32_t workload_id = m_compute_selection->GetSelectedWorkload();
    if(workload_id == ComputeSelection::INVALID_SELECTION_ID)
        return false;

    const WorkloadInfo* workload =
        m_data_provider.ComputeModel().GetWorkload(workload_id);
    if(!workload)
        return false;

    const std::unordered_map<uint32_t, AvailableMetrics::Category>& tree =
        workload->available_metrics.tree;
    auto category_it = tree.find(metric_id.category_id);
    if(category_it == tree.end())
        return false;

    auto table_it = category_it->second.tables.find(metric_id.table_id);
    if(table_it == category_it->second.tables.end())
        return false;

    return table_it->second.entries.count(metric_id.entry_id) > 0;
}

std::optional<uint32_t>
PinnedMetricTable::GetColumnIndex(const std::string&                  column_name,
                                  const std::map<uint32_t, std::string>& columns)
{
    for(const auto& column : columns)
    {
        if(column.second == column_name)
            return column.first;
    }
    return std::nullopt;
}

void
PinnedMetricTable::RenderEmptyTable()
{
    ImGui::TextDisabled(" Pin the metric to see it here");
}

void
PinnedMetricTable::FillUnavailableRow(const MetricId& key,
                                      RowMap&         rows)
{
    Row row;
    row.pinned = true;
    const MetricId          metric_id = RowKeyMetricId(key);
    const ComputeDataModel& model     = m_data_provider.ComputeModel();
    const WorkloadInfo*     workload  = model.FindWorkloadWithMetric(
        m_compute_selection->GetSelectedWorkload(), metric_id);
    if(workload)
    {
        // Named from a workload that has it; it has no values here.
        const AvailableMetrics::Entry* entry =
            ComputeDataModel::GetMetricInfo(*workload, metric_id);
        row.values[1].value   = entry->metric_id;
        row.values[2].value   = entry->name;
        row.values[2].tooltip = entry->description;
    }
    row.values[LAST_INDEX].value = "";
    rows[key] = std::move(row);
}

void
PinnedMetricTable::FillTableRow(const MetricId&                    metric_id,
                                const std::map<uint32_t, std::string>& columns,
                                RowMap&                            rows)
{
    Row row;
    row.pinned = true;

    uint32_t kernel_id   = m_compute_selection->GetSelectedKernel();
    uint32_t workload_id = m_compute_selection->GetSelectedWorkload();
    if(workload_id == ComputeSelection::INVALID_SELECTION_ID ||
       kernel_id == ComputeSelection::INVALID_SELECTION_ID)
    {
        return;
    }
    const auto& table = GetTable(metric_id, workload_id);
    FillMandatoryColumns(metric_id, table, row);

    char buf[64];
    auto metric_value = m_data_provider.ComputeModel().GetKernelMetricValue(
        m_client_id, kernel_id, metric_id.category_id,
                                   metric_id.table_id, metric_id.entry_id);
    for(const auto& value_name : table.value_names)
    {
        if(auto column_index = GetColumnIndex(value_name, columns); column_index.has_value())
        {
            if(metric_value && metric_value->entry &&
               metric_value->values.count(value_name))
            {
                snprintf(buf, sizeof(buf), "%.2f", metric_value->values.at(value_name));
                row.values[column_index.value()].value = buf;
            }
            else
            {
                row.values[column_index.value()].value = "";
            }
        }
    }
    rows[metric_id] = std::move(row);
}

//---------------------------------------------------------

MetricTableWidget::MetricTableWidget(DataProvider& data_provider,
                                     std::shared_ptr<ComputeSelection> compute_selection,
                                     uint32_t category_id, uint32_t table_id)
: RocWidget()
, m_data_provider(data_provider)
, m_compute_selection(compute_selection)
, m_category_id(category_id)
, m_table_id(table_id)
, m_client_id(IdGenerator::GetInstance().GenerateId())
{
    m_widget_name = GenUniqueName("MetricTableWidget");
}

void
MetricTableWidget::Render()
{
    m_table.Render();
}

void
MetricTableWidget::Clear()
{
    m_table.Clear();
}

void
MetricTableWidget::FetchMetrics()
{
    m_table.Clear();
    m_data_provider.ComputeModel().ClearKernelMetricValues(m_client_id);

    uint32_t workload_id = m_compute_selection->GetSelectedWorkload();
    uint32_t kernel_id   = m_compute_selection->GetSelectedKernel();
    if(workload_id == ComputeSelection::INVALID_SELECTION_ID ||
       kernel_id == ComputeSelection::INVALID_SELECTION_ID)
    {
        return;
    }

    m_data_provider.FetchMetrics(MetricsRequestParams(
        workload_id, {kernel_id}, {{m_category_id, m_table_id, std::nullopt}}, m_client_id));
}

void
MetricTableWidget::UpdateTable()
{
    uint32_t workload_id = m_compute_selection->GetSelectedWorkload();
    uint32_t kernel_id   = m_compute_selection->GetSelectedKernel();
    if(workload_id == ComputeSelection::INVALID_SELECTION_ID ||
       kernel_id == ComputeSelection::INVALID_SELECTION_ID)
    {
        return;
    }

    ComputeDataModel&   model    = m_data_provider.ComputeModel();
    const WorkloadInfo* workload = model.GetWorkload(workload_id);
    if(!workload)
        return;

    const std::unordered_map<uint32_t, AvailableMetrics::Category>& tree =
        workload->available_metrics.tree;
    if(!tree.count(m_category_id) || !tree.at(m_category_id).tables.count(m_table_id))
        return;

    m_table.Populate(tree.at(m_category_id).tables.at(m_table_id), [&](uint32_t eid) {
        return model.GetKernelMetricValue(m_client_id, kernel_id, m_category_id, m_table_id, eid);
    });
}

//---------------------------------------------------------

WorkloadMetricTableWidget::WorkloadMetricTableWidget(
    DataProvider& data_provider, std::shared_ptr<ComputeSelection> compute_selection,
    uint32_t category_id, uint32_t table_id)
: MetricTableWidget(data_provider, compute_selection, category_id, table_id)
{}

void
WorkloadMetricTableWidget::FetchMetrics()
{
    m_table.Clear();
    m_data_provider.ComputeModel().ClearWorkloadMetricValues(m_client_id);

    uint32_t workload_id = m_compute_selection->GetSelectedWorkload();
    if(workload_id == ComputeSelection::INVALID_SELECTION_ID)
    {
        return;
    }

    m_data_provider.FetchMetrics(MetricsRequestParams(
        workload_id, {}, { { m_category_id, m_table_id, std::nullopt } }, m_client_id));
}

void
WorkloadMetricTableWidget::UpdateTable()
{
    uint32_t workload_id = m_compute_selection->GetSelectedWorkload();
    if(workload_id == ComputeSelection::INVALID_SELECTION_ID)
    {
        return;
    }

    ComputeDataModel&   model    = m_data_provider.ComputeModel();
    const WorkloadInfo* workload = model.GetWorkload(workload_id);
    if(!workload) return;

    const std::unordered_map<uint32_t, AvailableMetrics::Category>& tree =
        workload->available_metrics.tree;
    if(!tree.count(m_category_id) || !tree.at(m_category_id).tables.count(m_table_id))
        return;

    m_table.Populate(tree.at(m_category_id).tables.at(m_table_id), [&](uint32_t eid) {
        return model.GetWorkloadMetricValue(m_client_id, workload_id, m_category_id,
                                            m_table_id, eid);
    });
}

}  // namespace View
}  // namespace RocProfVis
