// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once
#include "model/compute/rocprofvis_compute_model_types.h"
#include "rocprofvis_widget.h"

#include <bitset>
#include <map>
#include <set>
#include <limits>
#include <string>
#include <vector>
#include <optional>

namespace RocProfVis
{
namespace View
{
inline constexpr float TABLE_TOOLTIP_MAX_WIDTH = 400.0f;
// Row keys of metrics only B has carry this bit so they cannot collide with A's.
inline constexpr uint32_t COMPARE_B_ONLY_ENTRY_BIT = 1u << 31;

class DataProvider;
class ComputeSelection;

// Columns a two-kernel comparison can show for each metric value: A (the
// baseline), B (the compare target), their difference B - A, and it as a
// percentage of A.
enum class MetricCompareColumn : uint32_t
{
    kA,
    kB,
    kDelta,
    kDeltaPct,
    kCount
};
inline constexpr size_t METRIC_COMPARE_COLUMN_COUNT =
    static_cast<size_t>(MetricCompareColumn::kCount);

struct MetricCompareOptions
{
    MetricCompareOptions();

    std::bitset<METRIC_COMPARE_COLUMN_COUNT> columns;
    // Also list metrics found on only one side (e.g. across GPU architectures).
    bool show_unmatched = true;
    // Shade the cells of values that changed by at least this many percent of A.
    float highlight_pct = 0.0f;

    bool Shows(MetricCompareColumn column) const
    {
        return columns.test(static_cast<size_t>(column));
    }
};

// `workload`'s table `table_id` of category `category_id`; null when the workload
// is null or lacks it.
const AvailableMetrics::Table*
FindMetricTable(const WorkloadInfo* workload, uint32_t category_id, uint32_t table_id);

// `table`'s counterpart of another workload's `entry`: the same metric, else the
// one of the same name (ids can shift between GPU architectures); null when
// there is none.
const AvailableMetrics::Entry*
MatchMetricEntry(const AvailableMetrics::Table* table, const AvailableMetrics::Entry& entry);

// The key a compare pin takes once A (`a_workload`) and B (`b_workload`) trade
// places, so it keeps naming the same metric: A's metric becomes its match in B
// (else B's only), and a metric only B had becomes A's.
MetricId
SwappedComparePinKey(const MetricId& key, const WorkloadInfo* a_workload,
                     const WorkloadInfo* b_workload);

// The row key of a metric only B has, whether a key is one, and the metric a key
// stands for.
MetricId BOnlyRowKey(const MetricId& metric_id);
bool     IsBOnlyRowKey(const MetricId& key);
MetricId RowKeyMetricId(const MetricId& key);

class MetricTableBase : public RocWidget
{
public:
    struct RowValue
    {
        std::string value;
        std::string tooltip;
        ImU32       bg_color = 0;  // Cell shading; 0 for none.
    };
    struct Row
    {
        std::map<uint32_t, RowValue> values;
        bool                         pinned    = false;
        // A metric found on only one side of a comparison.
        bool                         unmatched = false;
    };
    // Listing order, with a comparison's metric only B has right after A's of
    // the same key.
    struct RowOrder
    {
        bool operator()(const MetricId& lhs, const MetricId& rhs) const;
    };
    using RowMap = std::map<MetricId, Row, RowOrder>;

    explicit MetricTableBase(std::string event_source_id = {});
    virtual ~MetricTableBase() = default;
    void Render() override;
    // Pins and pin callbacks use the row's key: the metric's handles, or for a
    // row only B has, those with the B-only bit, so it stays apart from A's
    // metric.
    void ChangePinState(const MetricId& metric_id);
    bool IsMetricPinned(MetricId metric_id);
    void SetPinMetricCallback(std::function<void(MetricId)> callback);
    // Drop the card and title, for a table listed under its container's own
    // (collapsible) header. The table is as tall as its rows up to the
    // SetMaxHeight limit, past which they scroll under the header row. Without
    // a limit the container scrolls it, and its header row sticks to the top of
    // the container's view while any of its rows are under it.
    void SetEmbedded(bool embedded);
    // An embedded table's limit; 0 for none.
    void SetMaxHeight(float max_height);
protected:
    virtual void ContextMenu(const char* value_to_copy, uint32_t column_index,
                             std::pair<const MetricId, Row>& row);

    void RenderTooltip(const RowValue& row);
    void RenderRowValues(uint32_t index, std::pair<const MetricId, Row>& row,
                         std::function<void(const char* value_to_copy)> menu_func);
    void RenderUnitValue(std::pair<const MetricId, Row>& row);
    void FillDefaultColumns(std::map<uint32_t, std::string>& columns,
                            std::uint32_t&                    last_column_index);
    void AddMetricToKernelDetails(const MetricId& metric_id, const std::string& value_name);
    // The value name column `column_index` shows, as the kernel table queries
    // it; null for the pin, id, name and unit columns, and a table's single
    // unnamed value.
    const std::string* ColumnValueName(uint32_t column_index) const;
    bool CanBePinned();
    virtual void RenderEmptyTable() = 0;
    // Only way to set the title: the ImGui ids are derived from it.
    void SetTableTitle(std::string title);
    // Call after every change to m_columns.
    void UpdateLayoutId();

    std::map<uint32_t, std::string> m_columns;
    // The column names joined; each column layout is a table of its own (see
    // Render).
    std::string                     m_layout_id;
    // Value name of each value column, by column index; every comparison
    // column of a value ("Avg A", "Avg B", ...) maps to it ("Avg").
    std::map<uint32_t, std::string> m_column_values;
    std::uint32_t                   m_last_column_index = 0;
    RowMap                          m_rows;

    std::function<void(MetricId)> m_pin_metric_clicked;
    std::string                   m_event_source_id;

    static constexpr uint32_t LAST_INDEX = std::numeric_limits<uint32_t>::max();
    ImGuiTableFlags           m_table_flags;
    uint32_t                  m_max_rows_in_table;
    // Suppress the outer card when an embedding container paints its own.
    bool                      m_no_panel   = false;
    bool                      m_embedded   = false;
    float                     m_max_height = 0.0f;

    uint32_t m_freezed_columns = 0;
    uint32_t m_freezed_rows    = 0;

private:
    // A header cell as drawn this frame, in screen space, for the sticky header.
    // The label points into the ImGui table's column names, valid until the
    // table is begun again.
    struct HeaderCell
    {
        const char* label;
        const char* label_end;
        float       min_x;
        float       max_x;
        float       text_x;
        float       text_offset_y;  // From the row's top.
        ImVec2      clip_min;
        ImVec2      clip_max;
    };

    float GetTableHeight() const;
    void  RenderPinCheckBox(std::pair<const MetricId, Row>& row);
    // Flips the pin of the row `key` and reports it.
    void  TogglePin(const MetricId& key);
    // The header row; returns its top. When the row is above `sticky_view_top`
    // (so the sticky header will be drawn) its cells go to m_header_cells.
    float RenderHeaderRow(int column_count, float sticky_view_top);
    // Draws the header row over the table at the top of the current window's
    // view (the container that scrolls the table), while the header is above
    // it and rows are still under it; the last row pushes it out. `draw_list`
    // is the table's, so the copy covers the rows but not popups.
    void  RenderStickyHeader(ImDrawList* draw_list, float header_top, float header_h,
                             float rows_bottom);

    std::string m_table_title;
    std::string m_panel_id_str;
    std::string m_table_id_str;

    std::vector<HeaderCell> m_header_cells;
    // Where the sticky header was drawn last frame; rows under it take no input.
    bool                    m_sticky_shown = false;
    ImVec2                  m_sticky_min;
    ImVec2                  m_sticky_max;

    friend struct MetricTableTestPeer;
};


class MetricTable : public MetricTableBase
{
public:
    using MetricValueLookup =
        std::function<std::shared_ptr<MetricValue>(uint32_t entry_id)>;

    explicit MetricTable(std::string event_source_id = {});

    void Clear();
    bool Empty() const;
    void Populate(const AvailableMetrics::Table& table,
                  const MetricValueLookup&       get_value);
    // One table compared across two kernels: `a_table` from A's workload and
    // `b_table` from B's (either may be null when only one workload has it).
    // Metrics pair up as MatchMetricEntry has it.
    void PopulateComparison(uint32_t category_id, const AvailableMetrics::Table* a_table,
                            const AvailableMetrics::Table* b_table,
                            const MetricValueLookup& get_a, const MetricValueLookup& get_b,
                            const MetricCompareOptions& options);

private:
    void ContextMenu(const char* value_to_copy, uint32_t column_index,
                     std::pair<const MetricId, Row>& row) override;
    virtual void RenderEmptyTable() override;
    // The id, name and unit cells every row starts with.
    static void FillEntryCells(const AvailableMetrics::Entry& entry, Row& row);
};

class PinnedMetricTable: public MetricTableBase
{
public:
    PinnedMetricTable(DataProvider&                     data_provider,
                      std::shared_ptr<ComputeSelection> compute_selection,
                      uint64_t                          client_id);
    void Update() override;
    void AddRow(MetricId metric_id);
    void RefillTable(const std::set<MetricId>& pinned_ids);
    // Compare each pin with B: `client_id`'s fetched metrics for the kernel.
    // Takes effect with the next RefillTable.
    void SetCompareSource(uint64_t client_id, uint32_t workload_id, uint32_t kernel_id,
                          const MetricCompareOptions& options);
    void ClearCompareSource();

private:
    struct CompareSource
    {
        uint64_t             client_id;
        uint32_t             workload_id;
        uint32_t             kernel_id;
        MetricCompareOptions options;
    };
    // A pin of a row only B has compares B's metric with an empty A; a pin A's
    // workload lacks is unavailable.
    void FillCompareRow(const MetricId& key, std::map<uint32_t, std::string>& columns,
                        std::map<uint32_t, std::string>& column_values,
                        uint32_t& last_column_index, RowMap& rows);

    void ContextMenu(const char* value_to_copy, uint32_t column_index,
                     std::pair<const MetricId, Row>& row) override;
    bool HasMetricInCurrentWorkload(const MetricId& metric_id) const;
    void FillUnavailableRow(const MetricId& key,
                            RowMap& rows);
    void UpdateColumns(MetricId                        metric_id,
                       std::map<uint32_t, std::string>& columns,
                       std::map<uint32_t, std::string>& column_values,
                       uint32_t&                        last_column_index);
    void FillTableRow(const MetricId&              metric_id,
                      const std::map<uint32_t, std::string>& columns,
                      RowMap&                      rows);
    void FillMandatoryColumns(const MetricId&                metric_id,
                              const AvailableMetrics::Table& table,
                              Row&                           row);

    const AvailableMetrics::Table& GetTable(const MetricId& metric_id, uint32_t workload_id);

    std::optional<uint32_t> GetColumnIndex(const std::string&                  column_name,
                                           const std::map<uint32_t, std::string>& columns);

    virtual void RenderEmptyTable() override;

    std::set<MetricId>                m_pending_pinned_ids;
    bool                              m_rebuild_pending = false;
    DataProvider&                     m_data_provider;
    std::shared_ptr<ComputeSelection> m_compute_selection;
    uint64_t                          m_client_id;
    std::optional<CompareSource>      m_compare;
};

class MetricTableWidget : public RocWidget
{
public:
    MetricTableWidget(DataProvider&                     data_provider,
                      std::shared_ptr<ComputeSelection> compute_selection,
                      uint32_t category_id, uint32_t table_id);

    void Render() override;

    virtual void FetchMetrics();
    virtual void UpdateTable();
    void         Clear();
    uint64_t     GetClientId() const { return m_client_id; }

protected:
    DataProvider&                     m_data_provider;
    std::shared_ptr<ComputeSelection> m_compute_selection;
    uint32_t                          m_category_id;
    uint32_t                          m_table_id;
    uint64_t                          m_client_id;
    MetricTable                       m_table;
};

class WorkloadMetricTableWidget : public MetricTableWidget
{
public:
    WorkloadMetricTableWidget(DataProvider&                     data_provider,
                              std::shared_ptr<ComputeSelection> compute_selection,
                              uint32_t category_id, uint32_t table_id);

    virtual void FetchMetrics() override;
    virtual void UpdateTable() override;
};

}  // namespace View
}  // namespace RocProfVis
