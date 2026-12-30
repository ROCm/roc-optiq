// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once
#include "model/compute/rocprofvis_compute_model_types.h"
#include "model/compute/rocprofvis_memory_chart_model.h"
#include "rocprofvis_compute_kernel_details_panes.h"
#include "rocprofvis_event_manager.h"

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

struct ImDrawList;
struct ImVec2;

namespace RocProfVis
{
namespace View
{

struct MetricValue;
struct WorkloadInfo;
class DataProvider;
class ComputeSelection;

// Renders the compute kernel-details "Memory Chart" from a relational layout
// (MemChartLayout): generic blocks arranged in columns, connected by arrows.
// Metric ids/names referenced by the layout are resolved against the compute
// metric table for the selected kernel (or the one given to SetSource).
class ComputeMemoryChartView
{
public:
    ComputeMemoryChartView(DataProvider&                     data_provider,
                           std::shared_ptr<ComputeSelection> compute_selection);
    ~ComputeMemoryChartView();

    void Render();

    // Load the layout for a workload. A temporary config-folder override wins.
    // Otherwise a database blob is used as authored (its own metric ids, no
    // remap), or the embedded template for the workload's GPU architecture is
    // used and its metric ids are remapped. With neither, the chart is N/A.
    void LoadWorkloadLayout(uint32_t workload_id);

    // Fetch every metric in the layout's source category for the selected kernel
    // (or the one given to SetSource).
    void FetchMemChartMetrics();

    void UpdateMetrics();

    uint64_t GetClientId() const { return m_client_id; }

    // Fit: scale the chart down (never above actual size) so all of it shows in
    // the space it is given. Off: draw at actual size and scroll.
    void SetFitToView(bool fit) { m_fit_to_view = fit; }
    bool GetFitToView() const { return m_fit_to_view; }

    // Chart this kernel (e.g. a compare target) instead of the selected one;
    // the caller loads its workload's layout and fetches.
    void SetSource(uint32_t workload_id, uint32_t kernel_id);
    // Delta mode: every value reads B - A, B being `target`'s metrics (a chart
    // of the same layout, i.e. the same GPU architecture); nullptr shows this
    // chart's own values.
    void SetDeltaTarget(const ComputeMemoryChartView* target);
    // Re-read the shown values, e.g. after the delta target's metrics arrive.
    void RefreshValues();

    // GPU architecture (e.g. "gfx950") from a workload's system info; empty
    // when unknown.
    static std::string WorkloadArch(const WorkloadInfo* workload);

private:
    struct ChartCaption
    {
        std::string text;
        std::string full_text;  // Tooltip text, only when the display text differs.
        float       width = 0.0f;
    };

    struct ArrowGroupBox
    {
        ChartCaption title;
        float        x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    };

    // Measured once per geometry rebuild. Group keys borrow the original layout
    // names so groups remain distinct even if their visible captions match.
    struct ChartCaptions
    {
        std::vector<ChartCaption>                arrows;
        std::map<std::string_view, ChartCaption> groups;
    };

    static ChartCaption MakeCaption(const std::string& name,
                                    const std::string& suffix = {});
    ChartCaptions       BuildCaptions() const;

    // A fully computed arrow, ready to draw. Produced by BuildArrowRoutes so
    // labels can be de-overlapped before anything is drawn. Coordinates are in
    // local canvas space.
    struct ArrowRoute
    {
        std::vector<std::pair<float, float>> points;  // Polyline (x, y).
        bool              head_at_first = false;
        bool              head_at_last  = false;
        uint32_t          color         = 0;
        ChartCaption                         label;
        float             label_x       = 0.0f;
        float             label_y       = 0.0f;
        float             label_w       = 0.0f;
        float             label_h       = 0.0f;
        // Flow direction (-1/0/+1 per axis) drawn as a label marker so same-color
        // arrows are told apart by which way they point; bidir = double-headed.
        float             label_dir_x   = 0.0f;
        float             label_dir_y   = 0.0f;
        bool              label_bidir   = false;
        MemChartMetricRef metric;
        // Arrow group, set on adjacent-column routes only. Routes with the same
        // group and left column share one box.
        std::string       group;
        int32_t           group_column  = 0;
    };

    // A scope bracket, in local canvas space: a line from x0 to x1 at height y
    // with end ticks and the label centred on it.
    struct ScopeBar
    {
        std::string label;
        float       x0 = 0.0f;
        float       x1 = 0.0f;
        float       y  = 0.0f;
    };

    // How BuildArrowRoutes draws an arrow. ComputeLayout and RebuildColumnGaps
    // classify through the same function, so the room they reserve matches the
    // route that is drawn.
    enum class RouteKind : uint8_t
    {
        kNone,      // Unresolved endpoint; not drawn.
        kAdjacent,  // Neighbouring columns in one row band: horizontal.
        kSkip,      // Skips columns in one row band: highway lane below the band.
        kElbow,     // Different column and row band: vertical-first elbow.
        kVertical,  // Same column, nothing stacked between: straight vertical.
        kGutter,    // Same column otherwise: through the gutter right of the column.
    };

    // Horizontal extent a skip-column arrow occupies along its row's highway.
    struct SkipSpan
    {
        size_t index;  // into m_layout.arrows
        float  lo;
        float  hi;
        int    lane;
    };

    // Temporary: load <config-dir>/memory_chart.json into m_layout. Returns true
    // when a valid override was applied. Remove once template selection is stable.
    bool TryLoadOverrideFile();

    // Called once whenever m_layout is (re)assigned (workload change): remaps
    // metric ids when `remap_metric_ids` is set, sorts blocks by column/`order`,
    // resolves each arrow's endpoint ids to block pointers, and primes the
    // per-item/arrow render strings. `workload_id` is
    // ComputeSelection::INVALID_SELECTION_ID when no workload is open.
    void OnLayoutLoaded(uint32_t workload_id, bool remap_metric_ids);
    // Replace template ids in m_layout with the memory chart metric's for each
    // metric_name. A miss or an ambiguous name invalidates that ref. An empty
    // metric_name keeps the authored id. Failures are written to the log.
    void RemapMetricIds(uint32_t workload_id);
    // Recompute the cached label/value strings for every content item and arrow
    // from the currently-resolved metrics (on layout load and on metric fetch).
    void RefreshMetricStrings();
    // Snapshot the memory-chart palette from SettingsManager. Called on
    // construction and on kThemeChanged.
    void RefreshPalette();
    // Map each item/arrow's cached_color_kind through the current palette into
    // cached_color. Called after RefreshMetricStrings and on theme change.
    void RefreshCachedColors();
    uint32_t ColorFromKind(MemChartColorKind kind) const;

    void DrawBlockRect(ImDrawList* draw_list, ImVec2 top_left, ImVec2 bottom_right);
    float DrawBlockHeader(ImDrawList* draw_list, const char* title, float block_x,
                          float block_y, float block_w);
    // Draws a floating label. When (dir_x, dir_y) is non-zero, a small flow
    // marker is drawn to the left of the text (double-headed when `bidir`).
    // A masked label sits on the chart background, hiding any line behind it.
    void DrawFloatingLabel(ImDrawList* draw_list, ImVec2 pos, const ArrowRoute& route);
    void DrawGroupBox(ImDrawList* draw_list, ImVec2 top_left, float w, float h,
                      const char* title);
    // An arrow group's faint outline and title, with no fill.
    void DrawArrowGroupBox(ImDrawList* draw_list, ImVec2 origin,
                           const ArrowGroupBox& box);
    void DrawScopeBar(ImDrawList* draw_list, ImVec2 origin, const ScopeBar& bar);
    void DrawLegend(ImDrawList* draw_list, ImVec2 origin, float y);

    // Precompute which inter-column gaps an arrow crosses, and whether any of
    // those arrows is labeled (m_gap_kinds). Only depends on block columns,
    // arrow endpoints and label presence, so it runs on layout load rather than
    // every frame.
    void RebuildColumnGaps();

    RouteKind ClassifyArrow(const MemChartArrow& arrow) const;
    // Index in m_layout.blocks of the top-level block that is, or contains, `block`.
    size_t TopLevelIndex(const MemChartBlock& block) const;
    // True when another top-level block is stacked in the column between the two
    // blocks. Judged from row and stack order, so it holds before positions exist.
    bool StackedBetween(const MemChartBlock& a, const MemChartBlock& b) const;

    // `extra_height` is added to the common column height, stretching every
    // column (used to fill a pane taller than the chart's natural height).
    void ComputeLayout(float available_width, float extra_height,
                       const ChartCaptions& captions);
    // Layout + arrow routing into m_routes, and the canvas size they cover.
    void LayoutCanvas(float available_width, float extra_height);
    void MeasureBlock(MemChartBlock& block) const;
    // Recursively assign geometry: `conn_left`/`conn_right` are the top-level
    // ancestor's box edges (passed unchanged into children) so arrows terminate
    // at the outer box; `column`/`row` are propagated so routing sees nested blocks.
    void PositionBlock(MemChartBlock& block, float x, float y, float w, float h,
                       float conn_l, float conn_r, int32_t column, int32_t row);

    // Recursively draw a block: container -> recurse into children; leaf -> card.
    void DrawBlock(ImDrawList* draw_list, ImVec2 origin, const MemChartBlock& block);
    void DrawLeaf(ImDrawList* draw_list, ImVec2 origin, const MemChartBlock& block);
    // Group skip-column arrows by row band, spanning column centres (or the left
    // margin for left-going arrows). Shared by ComputeLayout, which reserves the
    // lanes' height under each band, and BuildArrowRoutes, which draws them.
    void CollectSkipSpans(const std::map<int32_t, float>&           col_mid_x,
                          std::map<int32_t, std::vector<SkipSpan>>& spans_by_row) const;
    // First-fit lane packing (shortest spans innermost); returns the lane count.
    static int PackSkipLanes(std::vector<SkipSpan>& spans);
    void       BuildArrowRoutes(std::vector<ArrowRoute>&   routes,
                                std::vector<ChartCaption>& captions) const;
    void ResolveLabelOverlaps(std::vector<ArrowRoute>& routes) const;
    // One box per (left column, group) around its routes' labels and lines.
    // Runs after ResolveLabelOverlaps so the boxes match the final labels.
    void BuildArrowGroupBoxes(const std::vector<ArrowRoute>& routes,
                              const ChartCaptions&           captions);
    // Height of the scope band reserved above `row` (0 for other rows).
    float ScopeBandAbove(int32_t row) const;
    void DrawArrowRoutes(ImDrawList* draw_list, ImVec2 origin,
                         const std::vector<ArrowRoute>& routes);

    // Metric resolution (by id or name) against the fetched table.
    const MetricValue* ResolveMetric(const MemChartMetricRef& ref) const;
    const MetricValue* FindFetchedMetric(uint64_t metric_uuid) const;
    // This chart's value of another chart's `metric`, matched as
    // MatchMetricEntry has it, as ids can shift between workloads; null when it
    // has none.
    const MetricValue* ResolveCounterpart(const MetricValue& metric) const;
    // Adds the (category, table) `ref`'s metric is listed in, or those of every
    // metric in `blocks`.
    void CollectTable(const MemChartMetricRef&                 ref,
                      std::set<std::pair<uint32_t, uint32_t>>& out) const;
    void CollectTables(const std::vector<MemChartBlock>&        blocks,
                       std::set<std::pair<uint32_t, uint32_t>>& out) const;
    // Definition of the metric `ref` names, or nullptr when it is not in the
    // open workload. Does not consult fetched values.
    const AvailableMetrics::Entry*
    FindMetricDefinition(const MemChartMetricRef& ref) const;
    std::string        MetricLabel(const MemChartMetricRef& ref,
                                   const std::string&       title_override) const;
    std::string        MetricValueText(const MemChartMetricRef& ref,
                                       bool include_unit = true,
                                       const std::string& unit_override = "") const;

    void ShowMetricTooltip(ImVec2 hover_min, ImVec2 hover_max,
                           const MemChartMetricRef& ref, bool show_description,
                           bool show_raw_value, const std::string& full_label = {});
    // A value and B value of a metric in delta mode; false unless both exist.
    bool DeltaValues(const MemChartMetricRef& ref, double& a, double& b) const;
    void ShowDeltaValues(const MemChartMetricRef& ref) const;
    uint32_t SourceWorkload() const;
    uint32_t SourceKernel() const;
    // Blocks and labels are laid out at actual size, then scaled into view about
    // this frame's origin; hit tests map through the same transform.
    ImVec2 ToScreen(ImVec2 unscaled) const;
    bool   IsHoveringChartRect(ImVec2 unscaled_min, ImVec2 unscaled_max) const;
    // IsHoveringChartRect, and the chart is the hovered window (no popup on top).
    bool   IsChartRectHovered(ImVec2 unscaled_min, ImVec2 unscaled_max) const;
    void DrawTextWithTooltip(ImDrawList* draw_list, ImVec2 pos, uint32_t color,
                             const char* text, const MemChartMetricRef& ref,
                             bool show_description, bool show_raw_value);

    DataProvider&                     m_data_provider;
    std::shared_ptr<ComputeSelection> m_compute_selection;

    uint64_t m_client_id;

    // Explicit source (SetSource) instead of the selection.
    bool     m_follow_selection = true;
    uint32_t m_source_workload_id;
    uint32_t m_source_kernel_id;
    // A fetch refused while this chart's previous one was in flight; retried
    // when that one lands.
    bool     m_fetch_pending = false;

    const ComputeMemoryChartView* m_delta_target = nullptr;

    bool  m_fit_to_view   = false;
    float m_view_scale    = 1.0f;
    float m_view_origin_x = 0.0f;
    float m_view_origin_y = 0.0f;

    struct ChartColors
    {
        uint32_t bg         = 0;
        uint32_t panel      = 0;
        uint32_t panel_alt  = 0;
        uint32_t border     = 0;
        uint32_t border_hot = 0;
        uint32_t text_main  = 0;
        uint32_t text_dim   = 0;
        uint32_t read       = 0;
        uint32_t write      = 0;
        uint32_t atomic     = 0;
        uint32_t util       = 0;
        uint32_t hit        = 0;
        uint32_t stall      = 0;
        uint32_t shadow     = 0;
        uint32_t delta_up   = 0;  // B above A.
        uint32_t delta_down = 0;
    };
    ChartColors m_colors;

    EventManager::SubscriptionToken m_theme_changed_token =
        EventManager::InvalidSubscriptionToken;

    MemChartLayout m_layout;
    friend struct ComputeKernelDetailsViewTestPeer;

    // Group boxes (title + rect) computed during layout, drawn behind blocks.
    std::vector<MemChartGroupBox> m_group_boxes;
    // Arrow group boxes, drawn behind the arrows they surround.
    std::vector<ArrowGroupBox> m_arrow_group_boxes;

    // Scope brackets and the band reserved for them above m_scope_row.
    std::vector<ScopeBar> m_scope_bars;
    int32_t               m_scope_row    = 0;
    float                 m_scope_band_h = 0.0f;

    // Resolved after each fetch; keyed by the metric's database key.
    std::unordered_map<uint64_t, const MetricValue*> m_ptr_by_metric_uuid;

    // Every block (nested ones included) -> index of its top-level block in
    // m_layout.blocks. Rebuilt on layout load, after the blocks are sorted.
    std::unordered_map<const MemChartBlock*, size_t> m_top_level_index;

    // What crosses each inter-column gap (between ascending distinct columns),
    // ordered by how much room the gap needs. Precomputed on layout load so
    // ComputeLayout avoids an arrow-by-gap scan every frame.
    enum class GapKind : uint8_t
    {
        kEmpty,
        kUnlabeledArrow,
        kLabeledArrow,
    };
    std::vector<GapKind> m_gap_kinds;

    // Cached geometry so the (fairly heavy) layout + arrow routing only runs when
    // something that affects it changes - the panel width, the font, or the
    // metric strings/colors (which flip m_layout_dirty). Drawing still happens
    // every frame from these cached results.
    // The natural (unstretched) canvas is cached separately: stretching to fill
    // the pane only re-lays out when the fill height changes.
    std::vector<ArrowRoute> m_routes;
    float                   m_cached_layout_width = -1.0f;
    float                   m_cached_font_size    = -1.0f;
    float                   m_canvas_w            = 0.0f;
    float                   m_canvas_h            = 0.0f;
    float                   m_natural_canvas_h    = 0.0f;
    float                   m_layout_extra_height = 0.0f;
    bool                    m_layout_dirty        = true;
};

// The Kernel Details panel of the memory chart of A, of B, or (A and B on one
// GPU architecture) B - A.
class ComputeMemoryChartPane : public ComputeSidedPane
{
public:
    ComputeMemoryChartPane(const IKernelCompare& compare, DataProvider& data_provider,
                           std::shared_ptr<ComputeSelection> compute_selection,
                           bool                              has_available_metrics);

    const char* Title() const override;
    bool        IsAvailable() const override;
    const char* UnavailableMessage() const override;
    int32_t     HeaderButtons(HeaderButton* buttons) const override;
    void        OnHeaderButton(int32_t id) override;
    void        RenderBody() override;
    void        OnWorkloadSelected(uint32_t workload_id) override;
    void        OnKernelSelected(uint32_t kernel_id) override;
    void        OnMetricsFetched(uint64_t client_id) override;
    void        OnCompareStarted() override;
    void        ApplyCompare(bool target_changed) override;
    void        SaveLayout(jt::Json& json) const override;
    bool        LoadLayout(jt::Json& json) override;
    void        ResetLayout() override;

protected:
    const char* ShowBTooltip() const override;

private:
    static constexpr int32_t SHOW_DELTA_BUTTON = FIRST_OWN_BUTTON;
    static constexpr int32_t FIT_BUTTON        = FIRST_OWN_BUTTON + 1;

    // A and B share one Fit setting, so switching sides keeps the view.
    void                          SetFit(bool fit);
    const ComputeMemoryChartView& DisplayedChart() const;
    ComputeMemoryChartView&       DisplayedChart();

    friend struct ComputeKernelDetailsViewTestPeer;

    // Without metrics every value would be N/A.
    bool                   m_has_available_metrics;
    ComputeMemoryChartView m_chart;
    // The compare target's chart; its own layout, so B of another GPU
    // architecture draws its own hierarchy.
    ComputeMemoryChartView m_chart_b;
    // Workload whose layout m_chart_b has loaded.
    uint32_t               m_chart_b_workload;
};

}  // namespace View
}  // namespace RocProfVis
