// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "imgui.h"
#include "rocprofvis_annotations.h"
#include "rocprofvis_controller_types.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_event_manager.h"
#include "rocprofvis_project.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_time_to_pixel.h"
#include "rocprofvis_timeline_arrow.h"
#include "rocprofvis_track_item.h"
#include "widgets/rocprofvis_widget.h"
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <chrono>
 
namespace RocProfVis
{
namespace View
{

class MeasurementController;
class TimelineSelection;
class TimelineView;
class FlameTrackItem;
class TimelineTrackOptions;
 
typedef struct ViewCoords
{
    double y;
    float  z;
    double v_min_x;
    double v_max_x;

} ViewCoords;

class LoadingTimer
{
public:
    LoadingTimer(uint64_t delay);
    ~LoadingTimer() = default;

    void Start();
    bool IsStarted() const { return m_started; }
    // Started and still counting down. Advances only via Tick() each frame, so
    // callers keep rendering until it expires instead of stalling on it.
    bool IsRunning() const { return m_started && m_timer < m_delay; }
    bool IsExpired();
    void Restart();
    void Tick();
private:
    std::chrono::time_point<std::chrono::steady_clock> m_last_tick;
    std::chrono::milliseconds                          m_timer;
    std::chrono::milliseconds                          m_delay;
    bool                                               m_started;
};

class TimelineViewProjectSettings : public ProjectSetting
{
public:
    TimelineViewProjectSettings(const std::string& project_id,
                                TimelineView&      timeline_view);
    ~TimelineViewProjectSettings() override;
    void ToJson() override;
    // True when the persisted "order" list is a valid full permutation of the
    // current tracks (the remembered custom order).
    bool Valid() const override;

    // The stored sort mode, if present; older projects only stored the "order"
    // list, which is treated as the custom order on load.
    bool                  HasSortSettings() const;
    int                   SortMode() const;
    std::vector<uint64_t> CustomOrder() const;

private:
    TimelineView& m_timeline_view;
};

class TimelineView : public RocWidget
{
    friend TimelineViewProjectSettings;

public:
    TimelineView(DataProvider& dp, std::shared_ptr<TimelineSelection> timeline_selection,
                 std::shared_ptr<MeasurementController> measurement,
                 std::shared_ptr<AnnotationsManager>   annotations);
    ~TimelineView();
    virtual void                                     Render() override;
    void                                             Update() override;
    void                                             MakeGraphView();
    void                                             ResetView();
    void                                             DestroyGraphs();
    std::shared_ptr<std::vector<TrackItem*>>         GetTracks();
    void                                             RenderInteractiveUI();
    void ScrollToTrack(const uint64_t& track_id);
    void SetViewableRangeNS(double start_ns, double end_ns);
    void MoveToPosition(double start_ns, double end_ns, double y_position, bool center);
    void ZoomToTimeRangeSelection();

    // Zooms so the selected events, or else the time range, fill most of the view.
    void FocusSelection();
    // Sets the time range to the selected events' span and selects their tracks.
    void ConvertSelectionToArea();
    // Widens the time range to the whole trace and keeps the selected tracks. When
    // there is no time range, or it already spans the trace, every displayed track
    // is selected too.
    void SelectAll();
    // Selects the event after (or before) the last selected one on its track. Only
    // the events loaded for the current view are searched.
    void SelectAdjacentEvent(bool forward);
    // Clears the selected events, tracks and time range. Measurement mode steps
    // out of the measurement instead, and an area drag in progress is cancelled.
    void ClearSelection();
    void RenderGraphPoints();
    void RenderHeader();
    void RenderHistogram(float total_height, float graph_origin_x);
    void RenderTraceView();

    void           RenderGrid();
    float          GetScrollPosition();
    void           TimelineDragShimmy(int shimmy_amount);
    double         CalculateHighlightTimeWithShimmy(float mouse_x, float origin_x);
    void           RenderScrubber(ImVec2 screen_pos);
    void           RenderSplitter();
    void           RenderGraphView();
    void           HandleTopSurfaceTouch();
    // Runs every frame, hovered or not, so a drag released outside the timeline
    // still finishes.
    void           UpdatePointerDrags();
    void           HandleHistogramTouch();
    void           HandleNewTrackData(std::shared_ptr<RocEvent> e);
    void           CalculateGridInterval();
    ImVec2         GetGraphSize();
    void           RenderAnnotations(ImDrawList* draw_list, ImVec2 window_position);
    bool           IsAnnotationTrackVisible(uint64_t track_id) const;

    void           AutoScrollForAnnotationDrag(ImVec2 content_origin);
    void           RenderMeasurement(ImDrawList* draw_list, ImVec2 window_position);
    void           HandleMeasurementLabelInput();
    ViewCoords                          GetViewCoords() const;
    std::shared_ptr<TimePixelTransform> GetTransform() const;

    friend struct TimelineViewTestPeer;
    float          GetTotalTrackHeight() const;
    float          GetTrackViewportHeight() const;
    void           GetVisibleTrackFractions(float& start_fraction, float& end_fraction) const;
    void           RenderTimelineViewOptionsMenu(ImVec2 window_position);
    TimelineArrow& GetArrowLayer();

private:
    // How the timeline track order is derived. Persisted as an int, so keep the
    // explicit values stable.
    enum class TrackSortMode
    {
        kTopology = 0,  // Match the sidebar topology tree order.
        kDefault  = 1,  // Natural load order captured when the trace opened.
        kCustom   = 2,  // The user's manual (drag-reordered) order; one remembered slot.
    };

    // Reorder the tracks according to the given sort mode. If topology order isn't
    // available yet (the tree is still building at load), the sort is deferred and
    // retried from Update().
    void          SortTracksBy(TrackSortMode mode);
    /*
     * Full permutation of the current tracks in topology order. The topology
     * tree only knows the tracks it owns, so anything it does not cover (the
     * sidebar's "Uncategorized" rows) is appended in current index order to
     * keep the result a valid permutation. Empty until the topology is loaded.
     */
    std::vector<uint64_t> BuildTopologyOrder() const;
    bool          HasCustomOrder() const { return !m_custom_order.empty(); }

    // Reindexes each TrackInfo and rebuilds m_tracks to match order, which must be
    // a full permutation of the current track ids. View-only: never syncs the
    // controller graph order. Returns false (and leaves state untouched) if the
    // order is rejected downstream.
    bool ApplyTrackOrder(const std::vector<uint64_t>& order);
    // Rebuilds the m_tracks pointer vector from the current TrackInfo::index values.
    void RebuildTrackVectorFromMetadata();
    // Restores the persisted sort selection (and remembered custom order) after a
    // trace loads.
    void LoadSortSettings();
    // Renders the "Sort tracks by" options inside an open popup.
    void RenderTrackSortMenu();
    enum class MeasurementRulerDragTarget
    {
        kNone,
        kStart,
        kEnd
    };

    // Which measurement label the right-click context menu should offer a copy
    // action for. Resolved from the cursor position when the menu opens.
    enum class MeasurementCopyTarget
    {
        kNone,
        kStart,
        kEnd,
        kDuration
    };

    // Screen-space rectangle of a measurement label, captured during
    // RenderMeasurement so the context menu can hit-test the right-click.
    struct MeasurementLabelRect
    {
        ImVec2 min   = ImVec2(0.0f, 0.0f);
        ImVec2 max   = ImVec2(0.0f, 0.0f);
        bool   valid = false;
    };

    // Per-type track counts shown in the histogram header strip. The label
    // strings are built once when the trace is loaded (CalculateTrackCounts),
    // not rebuilt every frame in RenderTrackStats.
    struct TrackTypeCounts
    {
        uint64_t total                = 0;
        uint64_t instrumented_threads = 0;
        uint64_t sampled_threads      = 0;
        uint64_t queues               = 0;
        uint64_t streams              = 0;
        uint64_t counters             = 0;
        uint64_t other                = 0;

        std::string              total_label;    // e.g. "12 Tracks"
        std::string              breakdown;      // e.g. "3 threads, 2 queues"
        std::vector<std::string> tooltip_lines;  // e.g. "Queues: 2" per non-zero type
    };

    void CalculateTrackCounts();
    void BuildTrackCountLabels();
    void RenderTrackInfo(float available_width);
    void RenderTrackStats(float available_width);

    void UpdateMaxMetaAreaSize(bool update_tracks = false);

    void RenderTrack(int track_index, bool request_data, ImGuiWindowFlags window_flags,
                     ImVec2 container_size);
    // Right-click menu for restoring hidden tracks, from the empty space below
    // the last track.
    void RenderEmptyTrackAreaMenu();
    bool IsRequestDataNeeded();
    void RequestDataIfEmpty(TrackItem* track_item, bool request_data);
    void RenderNormalTrack(TrackItem* track_item, int track_index, ImGuiWindowFlags window_flags,
                   bool is_reordering);
    void RenderTimeRangeSelectionFill(ImDrawList* draw_list, ImVec2 lane_min,
                                      ImVec2 lane_max);
    void RenderEmptyTrack(TrackItem* track_item);
    void RenderReorderingTrack(TrackItem* track_item, ImVec2 container_size);

    void                            ClearTimeRangeSelection();
    void                            ClearAllSelections();
    void                            CopySelectedEventNames();
    void                            CopySelectedEventDetails();
    void                            ZoomToTimeSpan(double start_ns, double end_ns);
    void                            ZoomToMeasurement();
    void                            RevealTrack(uint64_t track_id);
    void                            RevealEventDetails();

    // Sets the time range in absolute timestamps, keeping the drawn region in step.
    void SetTimeRangeSelection(double start_ns, double end_ns);
    // Redraws the region from the committed time range unless a drag owns it.
    void SyncHighlightedRegion();
    // Like ZoomToTimeSpan, but leaves a margin around the span, and zooms around a
    // zero-length span relative to the current view.
    void FocusTimeSpan(double start_ns, double end_ns);
    // Pans the least distance that shows the span with a margin, keeping the zoom.
    void PanSpanIntoView(double start_ns, double end_ns);

    // Content-space y (scroll included) of a screen y, clamped to the track lanes.
    float ContentYAt(float screen_y, float lanes_top_y) const;
    void  BeginAreaDrag(float graph_min_x, float lanes_top_y, bool with_tracks,
                        bool additive);
    void  FinishAreaDrag();
    void  SelectTracksInRange(float top_y, float bottom_y, bool additive);
    void  RenderAreaDragOutline(ImDrawList* draw_list, ImVec2 window_position);

    TrackLayout                     BuildTrackLayout();
    EventManager::SubscriptionToken m_scroll_to_track_token;
    EventManager::SubscriptionToken m_navigation_token;
    EventManager::SubscriptionToken m_new_track_token;
    EventManager::SubscriptionToken m_font_changed_token;
    EventManager::SubscriptionToken m_set_view_range_token;
    EventManager::SubscriptionToken m_timeline_time_range_changed_token;
    EventManager::SubscriptionToken m_track_visibility_token;
    EventManager::SubscriptionToken m_focus_range_token;

    int                                 m_dragged_sticky_id;
    uint64_t                            m_reordering_track_id;  // INVALID_TRACK_ID when idle
    float                               m_reorder_preview_screen_top_y;
    const std::vector<double>*          m_histogram;
    float                               m_ruler_height;
    float                               m_ruler_padding;
    float                               m_sidebar_size;
    float                               m_scroll_position_y;
    float                               m_content_max_y_scroll;
    bool                                m_can_drag_to_pan;
    float                               m_previous_scroll_position;
    bool                                m_meta_map_made;
    bool                                m_resize_activity;
    bool                                m_reorder_auto_scrolling;
    double                              m_last_data_req_v_width;
    float                               m_unload_track_distance;
    DataProvider&                       m_data_provider;
    std::pair<double, double>           m_highlighted_region;
    SettingsManager&                    m_settings;
    double                              m_last_data_req_view_time_offset_ns;
    double                              m_grid_interval_ns;
    int                                 m_grid_interval_count;
    bool                                m_recalculate_grid_interval;
    ImVec2                              m_last_graph_size;
    std::map<uint64_t, float>           m_track_height_total;  // Track index to height
    TimelineArrow                       m_arrow_layer;
    bool                                m_stop_user_interaction;
    float                               m_last_zoom;
    std::unordered_map<uint64_t, float> m_track_position_y;  // Track index to height
    float                               m_track_height_sum;
    size_t                              m_hidden_track_count;
    std::shared_ptr<TimelineSelection>  m_timeline_selection;
    std::shared_ptr<MeasurementController> m_measurement;
    std::shared_ptr<AnnotationsManager> m_annotations;
    bool                                m_pseudo_focus;
    bool                                m_histogram_pseudo_focus;
    float                               m_max_meta_scale_area_size;
    std::shared_ptr<std::vector<TrackItem*>>          m_tracks;
    std::shared_ptr<TimePixelTransform>               m_tpt;
    std::unique_ptr<TimelineTrackOptions>             m_track_options_context_menu;

    struct
    {
        bool     handled;
        uint64_t track_id;
        int      new_index;
    } m_reorder_request;

    bool m_dragging_selection_start;
    bool m_dragging_selection_end;

    // Where the current left press began in the graph area.
    enum class PressTarget
    {
        kNone,
        kLanes,
        kRuler
    };
    PressTarget m_press_target;

    // A drag that sets the time range on release. A drag on the lanes also
    // selects the tracks it covers; one on the ruler leaves the tracks alone.
    struct AreaDrag
    {
        bool active      = false;
        bool with_tracks = false;
        bool additive    = false;  // Add the covered tracks instead of replacing.
        // Content-space y, so scrolling mid-drag extends the covered tracks.
        float start_y   = 0.0f;
        float current_y = 0.0f;
    };
    AreaDrag m_area_drag;

    // Frame of a lane click no layer claimed yet; -1 when there is none. Layers
    // claim clicks during the frame they land, so the target is known a frame later.
    int m_empty_click_frame;

    MeasurementRulerDragTarget m_dragging_measurement_ruler;
    MeasurementLabelRect       m_measure_label_start;
    MeasurementLabelRect       m_measure_label_end;
    MeasurementLabelRect       m_measure_label_duration;
    MeasurementCopyTarget      m_measure_copy_target;

    // Session-only vertical drag offset for the floating measurement duration
    // label; its rect is captured each frame for the hit-test.
    float                      m_measure_label_offset_y = 0.0f;

    ImVec2                     m_context_menu_pos = ImVec2(0.0f, 0.0f);

    TimelineViewProjectSettings m_project_settings;
    LoadingTimer                m_loading_timer;
    TrackTypeCounts             m_track_counts;

    // Track sort state. m_default_order is captured once when the trace loads;
    // m_custom_order is the single remembered manual ordering. Topology order is
    // derived from the topology tree on demand; m_topology_sort_pending is set
    // when a topology sort is requested before that tree is available.
    TrackSortMode                m_sort_mode;
    std::vector<uint64_t>        m_default_order;
    std::vector<uint64_t>        m_custom_order;
    bool                         m_topology_sort_pending;
    // Menu-requested sort, applied in Update() (not mid-render). Empty if none.
    std::optional<TrackSortMode> m_pending_sort_mode;
};

}  // namespace View
}  // namespace RocProfVis
