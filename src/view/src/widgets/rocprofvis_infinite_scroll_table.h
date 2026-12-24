// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "imgui.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_event_manager.h"
#include "widgets/rocprofvis_widget.h"
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace RocProfVis
{
namespace View
{

class SettingsManager;
class TableDataEvent;
class TimelineSelection;

class InfiniteScrollTable : public RocWidget
{
public:
    InfiniteScrollTable(DataProvider& dp, TableType table_type,
                        rocprofvis_controller_table_type_t        request_table_type,
                        uint64_t                                  request_id,
                        const std::function<const TablesModel&()> table_model,
                        const std::function<TablesModel&()>       table_model_mutable,
                        std::shared_ptr<TimelineSelection> timeline_selection = nullptr,
                        uint64_t                           default_sort_column_index = 1,
                        rocprofvis_controller_sort_order_t default_sort_order =
                            kRPVControllerSortOrderAscending,
                        const std::string& friendly_name = "",
                        const std::string& no_data_text  = "");
    virtual ~InfiniteScrollTable();

    virtual void Update() override;
    virtual void Render() override;

    void HandleNewTableData(std::shared_ptr<RocEvent> e);

    // Important columns in the table
    enum ImportantColumns
    {
        kUUId,
        kDbEventId,
        kCategory,
        kName,
        kTrackId,
        kStreamId,
        kNumImportantColumns
    };

    friend struct EventSearchTestPeer;
    friend struct InfiniteScrollTableTestPeer;

protected:
    enum TimeColumns
    {
        kTimeStartNs = 0,
        kTimeEndNs,
        kDurationNs,
        kNumTimeColumns
    };

    struct FilterOptions
    {
        std::string group_by;
        std::string group_columns;
        std::string filter;
    };

    // Header names of the id columns the controller adds to event and sample rows.
    static constexpr const char* TRACK_ID_COLUMN_NAME  = "__trackId";
    static constexpr const char* STREAM_ID_COLUMN_NAME = "__streamTrackId";
    static constexpr const char* ID_COLUMN_NAME        = "__uuid";
    static constexpr const char* EVENT_ID_COLUMN_NAME  = "id";

    virtual void UpdateFetchParams(std::shared_ptr<TableRequestParams>& params) const;
    // Default formats the start/end/duration columns found by IndexColumns.
    virtual void FormatData() const;
    // Default locates the time columns and the track, stream and uuid columns.
    // Overrides call it first, then index their own columns.
    virtual void IndexColumns();
    // Default opens the row context menu on right-click.
    virtual void RowSelected(const ImGuiMouseButton mouse_button);

    uint64_t                      SelectedRowToTrackID(size_t track_id_column_index,
                                                       size_t stream_id_column_index) const;
    std::pair<uint64_t, uint64_t> SelectedRowToTimeRange() const;
    void                          SelectedRowToClipboard() const;
    void                          SelectedCellToClipboard(bool use_formatted_data) const;
    void                          SelectedRowNavigateEvent(size_t track_id_column_index,
                                                           size_t stream_id_column_index) const;
    // Makes the selected row's event the timeline's selected event, which opens
    // it in Event Details. Rows without a uuid, such as grouped rows, are ignored.
    void                          SelectedRowSelectEvent() const;
    void                          SelectedRowContextMenu();

    // Signal for data fetch, caller should prepare to recieve UpdateFetchParams. 
    void RequestFetch();
    void RequestFilter();

    // Clears the formatted-cell cache and sizes it to the current header, so a
    // FormatData override only fills the columns it formats.
    std::vector<FormattedColumnInfo>& ResetFormattedData() const;
    void                              FormatTimeColumns() const;
    void                              ExportToFile() const;
    /* Whether this table is waiting on data: either a request is out with the
     * controller, or one is held until the controller table frees up.
     */
    bool TableRequestInFlight() const;
    /* Cancels the request this table has with the controller, so a late response
     * cannot refill a table whose selection has already moved on. Cancellation is
     * asynchronous and only issued once, so calling this every frame is safe.
     *
     * A fetch that is queued but not yet sent is left alone by default, which is
     * what FetchData wants when it retires the outstanding request to make room for
     * the one it is about to send. Pass clear_pending when nothing will replace it -
     * the selection emptied - so the queued fetch is dropped as well.
     */
    void CancelFetch(bool clear_pending = false);
    /* When false the body draws without its own frame, so a parent that already
     * draws one around the title and the table supplies the only border.
     */
    void SetDrawBorder(bool draw);
    /* Applies an externally chosen sort on the next render. Named rather than
     * indexed because the caller may be looking at a table with a different
     * schema; the name is resolved against this table's own header, and a sort on
     * a column this table does not have is dropped.
     */
    void SetPendingSort(const std::string&                 column_name,
                        rocprofvis_controller_sort_order_t order);
    // The header cell this table sorts by, empty until the header arrives.
    const std::string& SortColumnName() const;
    // Position of a header cell in this table, INVALID_UINT64_INDEX if absent.
    size_t ColumnIndexOf(const std::string& column_name) const;
    virtual void OnSortChanged() {}
    // Drops or rewrites filter fields that this table cannot send. Default is
    // a no-op so non-compare tables keep the values the user applied.
    virtual void AdjustFilterForRequest(FilterOptions&) const {}

    // Filter row...
    const std::string& ActiveFilterRowClause() const;
    void               DisplayFilterRow(bool display);
    void               ResetFilterRow();

    FilterOptions                      m_filter_options;
    uint64_t                           m_sort_column_index;
    uint64_t                           m_default_sort_column_index;
    rocprofvis_controller_sort_order_t m_sort_order;
    rocprofvis_controller_sort_order_t m_default_sort_order;
    std::vector<size_t>                m_important_column_idxs;

    std::vector<int> m_hidden_column_indices;  // This must be sorted in increasing order.
    std::array<size_t, kNumTimeColumns> m_time_column_indices;

    TableType m_table_type;  // Type of table (e.g., EventTable, SampleTable)
    rocprofvis_controller_table_type_t  m_request_table_type;
    uint64_t                            m_request_id;
    std::function<const TablesModel&()> m_table_model;
    std::function<TablesModel&()>       m_table_model_mutable;
    DataProvider&                       m_data_provider;
    SettingsManager&                    m_settings;
    std::shared_ptr<TimelineSelection>  m_timeline_selection;

    uint64_t m_fetch_chunk_size;

    bool m_data_changed;
    // True when the last request sent included a group_by. Grouped results
    // must not rebuild the eligible column cache from the aggregate header.
    bool m_last_fetch_grouped;

    // Track the selected row for context menu actions
    int m_selected_row;
    int m_selected_column;
    int m_hovered_row;

    bool m_horizontal_scroll;
    bool m_draw_border;

private:
    struct FilterInput
    {
        std::string                            column_name;
        rocprofvis_controller_primitive_type_t column_type;
        std::string                            input;
        bool                                   is_time;  // Value is a timestamp (ns).
    };

    void FetchData();
    // Draws a table cell, eliding to the column width. tooltip_extra (e.g. a time
    // column's raw ns value) is appended to the same hover tooltip as elided text.
    void RenderCell(const std::string* cell_text, int row, int column,
                    const std::string* tooltip_extra = nullptr);
    void RenderContextMenu();
    void ProcessSortOrFilterRequest(uint64_t frame_count);

    // Hover tooltip explaining how to filter a column, with an example.
    void RenderFilterHelpTooltip(const FilterInput& input) const;

    // Sizes non-user-resized columns to their widest loaded value, clamped to
    // [MIN_COLUMN_WIDTH_EM, MAX_COLUMN_FIT_WIDTH_EM]. With grow_only, columns only
    // grow (scroll page-in); otherwise they fit fresh. Call while the table is active.
    void FitColumnsToContent(bool grow_only);

    // Flags columns the user manually resized so FitColumnsToContent skips them.
    void DetectUserColumnResizes();

    int      m_fetch_pad_items;
    int      m_fetch_threshold_items;
    uint64_t m_fetch_start_row;
    bool     m_fetch_data;
    bool     m_fetch_cancelled;

    bool m_filter_requested;

    // Internal state flags below
    bool                                   m_open_context_menu;
    bool                                   m_skip_data_fetch;
    bool                                   m_pending_sort;
    std::string                            m_pending_sort_column;
    rocprofvis_controller_sort_order_t     m_pending_sort_order;
    bool     m_refit_pending;    // Fresh content-change data is loaded; re-fit columns.
    bool     m_refit_requested;  // A content change (filter/selection) is in flight.
    bool     m_grow_pending;     // A scroll page loaded; grow columns to fit it.
    bool     m_columns_emptied;  // Table went empty; the next fit forgets manual sizes.
    // Keyed by column name so adding/removing columns never disturbs existing sizing.
    std::unordered_set<std::string>        m_user_sized_columns;  // User-resized columns.
    std::unordered_map<std::string, float> m_column_fit_widths;   // Last auto-fit width.
    uint64_t                               m_last_total_row_count;
    ImVec2                                 m_last_table_size;

    // Filter row...
    bool                                         m_display_filter_row;
    bool                                         m_reset_filter_row;
    bool                                         m_update_filter_row;
    std::vector<FilterInput*>                    m_displayed_filter_row_inputs;
    std::string                                  m_active_filter_row_clause;
    std::unordered_set<FilterInput*>             m_active_filter_row_inputs;
    std::unordered_map<std::string, FilterInput> m_filter_row_inputs;

    std::string m_no_data_text;
    std::string m_export_notification_id;
    // Guards the export dialog callback if the table is destroyed while open.
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    EventManager::SubscriptionToken m_new_table_data_token;
    EventManager::SubscriptionToken m_format_changed_token;
    EventManager::SubscriptionToken m_request_progress_update_token;
};

}  // namespace View
}  // namespace RocProfVis
