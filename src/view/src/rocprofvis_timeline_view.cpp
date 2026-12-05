// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_timeline_view.h"
#include "icons/rocprovfis_icon_defines.h"
#include "imgui.h"
#include "rocprofvis_annotations.h"
#include "rocprofvis_click_manager.h"
#include "rocprofvis_hotkey_manager.h"
#include "rocprofvis_core_assert.h"
#include "rocprofvis_flame_track_item.h"
#include "rocprofvis_font_manager.h"
#include "rocprofvis_line_track_item.h"
#include "rocprofvis_measurement_controller.h"
#include "rocprofvis_render_scheduler.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_timeline_selection.h"
#include "rocprofvis_timeline_track_options.h"
#include "rocprofvis_utils.h"
#include "spdlog/spdlog.h"
#include "widgets/rocprofvis_notification_manager.h"
#include "widgets/rocprofvis_gui_helpers.h"
#include <algorithm>
#include <sstream>
#include <unordered_set>

namespace RocProfVis
{
namespace View
{

// 20% top and bottom of the window size
constexpr float    REORDER_AUTO_SCROLL_THRESHOLD = 0.2f;
constexpr float    SIDEBAR_WIDTH_MAX             = 600.0f;
constexpr float    SIDEBAR_DEFAULT_SIZE          = 400.0f;
constexpr float    LOADING_TRACK_DISTANCE        = DEFAULT_TRACK_HEIGHT * 14;
constexpr float    SCROLL_SPEED                  = 100.0f;
// ImGui rounds window->Scroll with ImRound64, so sub-pixel remainders are not
// a distinct view position. Treat them as already applied.
constexpr float    SCROLL_APPLY_TOLERANCE_PX     = 1.0f;
constexpr uint64_t DEFAULT_LOADING_TIMER         = 150;  // milliseconds
constexpr float    ARTIFICIAL_SCROLLBAR_HEIGHT   = 18.0f;
constexpr float    SIDEBAR_SPLITTER_WIDTH        = 5.0f;
constexpr float    LABEL_PADDING                 = 4.0f;
constexpr float    LABEL_ROUNDING                = 6.0f;
// Thickness (px) of the selection boundary markers on the overview histogram.
constexpr float    OVERVIEW_MARKER_THICKNESS     = 2.0f;
// Overview duration bracket: end-cap half-height and label gap (px).
constexpr float    OVERVIEW_BRACKET_CAP_HALF     = 3.0f;
constexpr float    OVERVIEW_BRACKET_LABEL_GAP    = 4.0f;
// BT.601 luma weights for desaturating out-of-view overview bars.
constexpr float    LUMA_WEIGHT_R                 = 0.299f;
constexpr float    LUMA_WEIGHT_G                 = 0.587f;
constexpr float    LUMA_WEIGHT_B                 = 0.114f;
// Pixels the mouse must travel before a press becomes a drag; matches the click
// test in IsMouseReleasedWithDragCheck.
constexpr float    DRAG_START_THRESHOLD          = 5.0f;
constexpr float    AREA_DRAG_OUTLINE_THICKNESS   = 1.0f;
// Share of the view left empty on each side of a focused span.
constexpr double   FOCUS_MARGIN_FRACTION         = 0.1;
// View width around a focused zero-length span, as a share of the current width.
constexpr double   FOCUS_INSTANT_VIEW_FRACTION   = 0.002;
// Share of the view kept clear at the edge an event is panned in from.
constexpr double   PAN_INTO_VIEW_MARGIN_FRACTION = 0.1;
constexpr const char* HIDDEN_TRACKS_MENU_POPUP_NAME = "HiddenTracksMenu";
constexpr const char* SORT_TRACKS_MENU_POPUP_NAME   = "SortTracksMenu";
// Build a text block mirroring the on-hover tooltip (name, timing, and id)
// for the clipboard.
static std::string
FormatEventDetails(const EventInfo& info, double trace_start_time,
                   TimeFormat time_format)
{
    std::ostringstream    out;
    const BasicEventData& basic = info.basic_info;

    out << "Name: " << basic.name << "\n";
    out << "Start: "
        << nanosecond_to_formatted_str(basic.start_ts - trace_start_time, time_format,
                                       true)
        << "\n";
    out << "Duration: "
        << nanosecond_to_formatted_str(basic.duration, time_format, true) << "\n";
    out << "ID: " << basic.id.bitfield.event_id << "\n";

    return out.str();
}

TimelineView::TimelineView(DataProvider&                          dp,
                           std::shared_ptr<TimelineSelection>     timeline_selection,
                           std::shared_ptr<MeasurementController> measurement,
                           std::shared_ptr<AnnotationsManager>    annotations)
: m_data_provider(dp)
, m_scroll_position_y(0.0f)
, m_content_max_y_scroll(0.0f)
, m_meta_map_made(false)
, m_previous_scroll_position(0.0f)
, m_ruler_height(ImGui::GetTextLineHeightWithSpacing())
, m_ruler_padding(4.0f)
, m_unload_track_distance(LOADING_TRACK_DISTANCE)
, m_sidebar_size(SIDEBAR_DEFAULT_SIZE)
, m_resize_activity(false)
, m_reorder_auto_scrolling(false)
, m_highlighted_region({ TimelineSelection::INVALID_SELECTION_TIME,
                         TimelineSelection::INVALID_SELECTION_TIME })
, m_new_track_token(EventManager::InvalidSubscriptionToken)
, m_scroll_to_track_token(EventManager::InvalidSubscriptionToken)
, m_font_changed_token(EventManager::InvalidSubscriptionToken)
, m_set_view_range_token(EventManager::InvalidSubscriptionToken)
, m_timeline_time_range_changed_token(EventManager::InvalidSubscriptionToken)
, m_track_visibility_token(EventManager::InvalidSubscriptionToken)
, m_focus_range_token(EventManager::InvalidSubscriptionToken)
, m_settings(SettingsManager::GetInstance())
, m_last_data_req_v_width(0.0)
, m_last_data_req_view_time_offset_ns(0.0)
, m_can_drag_to_pan(false)
, m_grid_interval_ns(0.0)
, m_grid_interval_count(0)
, m_recalculate_grid_interval(true)
, m_last_zoom(1.0f)
, m_last_graph_size(0.0f, 0.0f)
, m_reorder_request({ true, 0, 0 })
, m_track_height_sum(0.0f)
, m_hidden_track_count(0)
, m_arrow_layer(m_data_provider, timeline_selection)
, m_stop_user_interaction(false)
, m_timeline_selection(timeline_selection)
, m_measurement(measurement)
, m_project_settings(m_data_provider.GetTraceFilePath(), *this)
, m_annotations(annotations)
, m_dragged_sticky_id(INVALID_STICKY_ID)
, m_reordering_track_id(INVALID_TRACK_ID)
, m_reorder_preview_screen_top_y(0.0f)
, m_histogram(nullptr)
, m_pseudo_focus(false)
, m_histogram_pseudo_focus(false)
, m_max_meta_scale_area_size(0.0f)
, m_tpt(std::make_shared<TimePixelTransform>())
, m_track_options_context_menu(
      std::make_unique<TimelineTrackOptions>(*timeline_selection))
, m_dragging_selection_start(false)
, m_dragging_selection_end(false)
, m_press_target(PressTarget::kNone)
, m_empty_click_frame(-1)
, m_dragging_measurement_ruler(MeasurementRulerDragTarget::kNone)
, m_measure_copy_target(MeasurementCopyTarget::kNone)
, m_loading_timer(DEFAULT_LOADING_TIMER)
, m_sort_mode(TrackSortMode::kDefault)
, m_topology_sort_pending(false)
{
    m_track_options_context_menu->SetTrackSortSubmenu(
        [this]() { RenderTrackSortMenu(); });

    // Subscribe to events
    auto new_track_data_handler = [this](std::shared_ptr<RocEvent> e) {
        this->HandleNewTrackData(e);
    };
    m_new_track_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kNewTrackData), new_track_data_handler);

    // Used to move to track when tree view clicks on it.
    auto scroll_to_track_handler = [this](std::shared_ptr<RocEvent> e) {
        auto evt = std::dynamic_pointer_cast<ScrollToTrackEvent>(e);
        if(evt)
        {
            if(evt->GetSourceId() == m_data_provider.GetTraceFilePath())
            {
                this->ScrollToTrack(evt->GetTrackID());
            }
        }
    };
    m_scroll_to_track_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kHandleUserGraphNavigationEvent),
        scroll_to_track_handler);

    auto set_view_range_handle = [this](std::shared_ptr<RocEvent> e) {
        auto evt = std::dynamic_pointer_cast<RangeEvent>(e);
        if(evt)
        {
            if(evt->GetSourceId() == m_data_provider.GetTraceFilePath())
            {
                this->SetViewableRangeNS(evt->GetStartNs(), evt->GetEndNs());
            }
        }
    };
    m_set_view_range_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kSetViewRange), set_view_range_handle);

    auto font_changed_handler = [this](std::shared_ptr<RocEvent> e) {
        (void) e;
        m_recalculate_grid_interval = true;
        m_ruler_height              = ImGui::GetTextLineHeightWithSpacing();
        UpdateMaxMetaAreaSize(true);
        FlameTrackItem::CalculateMaxEventLabelWidth();
        m_sidebar_size = std::clamp(static_cast<float>(m_sidebar_size),
                                    m_max_meta_scale_area_size +
                                        2 * ImGui::GetFrameHeightWithSpacing(),
                                    SIDEBAR_WIDTH_MAX);
    };
    m_font_changed_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kFontSizeChanged), font_changed_handler);

    // This is used for navigation from other views like the annotation view.
    auto navigation_handler = [this](std::shared_ptr<RocEvent> e) {
        auto evt = std::dynamic_pointer_cast<NavigationEvent>(e);
        if(!evt) return;
        // Track-bound annotations pass a track-relative y; resolve it to an
        // absolute Y. Other sources already pass an absolute Y.
        double y_position = evt->GetYPosition();
        if(evt->GetTrackId() != INVALID_TRACK_ID)
        {
            TrackLayout layout      = BuildTrackLayout();
            float       track_top_y = 0.0f;
            if(layout.top_of && layout.top_of(evt->GetTrackId(), track_top_y))
            {
                y_position = track_top_y + evt->GetYPosition();
            }
        }
        MoveToPosition(evt->GetVMin(), evt->GetVMax(), y_position, evt->GetCenter());
    };
    m_navigation_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kGoToTimelineSpot), navigation_handler);

    auto time_range_changed_handler = [this](std::shared_ptr<RocEvent> e) {
        auto evt = std::dynamic_pointer_cast<TimeRangeSelectionChangedEvent>(e);
        if(evt && evt->GetSourceId() == m_data_provider.GetTraceFilePath())
        {
            if(m_timeline_selection->HasValidTimeRangeSelection())
            {
                m_data_provider.DataModel().GetAnalysis().SetAnalysisRange(
                    evt->GetStartNs(), evt->GetEndNs());
            }
            // Ranges set from outside the timeline, such as by Ask Optiq, are drawn too.
            SyncHighlightedRegion();
        }
    };
    m_timeline_time_range_changed_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kTimelineTimeRangeChanged),
        time_range_changed_handler);

    m_focus_range_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kFocusTimelineRange),
        [this](std::shared_ptr<RocEvent> e) {
            auto evt = std::dynamic_pointer_cast<RangeEvent>(e);
            if(evt && evt->GetSourceId() == m_data_provider.GetTraceFilePath())
            {
                FocusTimeSpan(evt->GetStartNs(), evt->GetEndNs());
            }
        });

    m_track_visibility_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kTrackVisibilityChanged),
        [this](std::shared_ptr<RocEvent> e) {
            if(e && e->GetSourceId() == m_data_provider.GetTraceFilePath())
            {
                m_data_provider.DataModel().GetTimeline().UpdateHistogram(
                    *m_tracks.get());
                m_resize_activity = true;
            }
        });

    m_tracks = std::make_shared<std::vector<TrackItem*>>();

    // force initial calculation of flame track label width
    FlameTrackItem::CalculateMaxEventLabelWidth();
    m_loading_timer.Start();
}

void
TimelineView::RenderInteractiveUI()
{
    ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                    ImGuiWindowFlags_NoScrollbar |
                                    ImGuiWindowFlags_NoInputs;

    ImGui::SetCursorPos(ImVec2(m_sidebar_size, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kTransparent));

    float overlay_height =
        m_tpt->GetGraphSizeY() - m_ruler_height - ARTIFICIAL_SCROLLBAR_HEIGHT;
    float overlay_width = m_tpt->GetGraphSizeX();

    ImGui::BeginChild("UI Interactive Overlay", ImVec2(overlay_width, overlay_height),
                      false, window_flags);

    ImGui::SetScrollY(static_cast<float>(m_scroll_position_y));
    ImGui::BeginChild("UI Interactive Content",
                      ImVec2(m_tpt->GetGraphSizeX(), m_track_height_sum), false,
                      window_flags | ImGuiWindowFlags_NoScrollbar);

    ImDrawList* draw_list       = ImGui::GetWindowDrawList();
    ImVec2      window_position = ImGui::GetWindowPos();

    m_arrow_layer.Render(draw_list, window_position, m_track_position_y, m_tracks, m_tpt);

    RenderAnnotations(draw_list, window_position);

    ImGui::EndChild();  // UI Interactive Content

    // Measurement input + draw run here, as later siblings of the content child (above
    // the anchors) but in the viewport-sized overlay, so the centered label isn't
    // clipped on short traces. Input before draw so a drag lands this frame.
    HandleMeasurementLabelInput();

    // window_position is the content origin (viewport top - scroll); add scroll back.
    ImGui::SetCursorScreenPos(
        ImVec2(window_position.x, window_position.y + m_scroll_position_y));
    ImGui::BeginChild("Measurement Overlay", ImVec2(overlay_width, overlay_height), false,
                      ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoScrollbar);
    RenderMeasurement(ImGui::GetWindowDrawList(), window_position);
    ImGui::EndChild();

    ImGui::PopStyleColor();
    ImGui::EndChild();  // UI Interactive Overlay
}

TrackLayout
TimelineView::BuildTrackLayout()
{
    TrackLayout layout;

    layout.top_of = [this](uint64_t track_id, float& out_top_y) -> bool {
        auto it = m_track_position_y.find(track_id);
        if(it == m_track_position_y.end()) return false;
        out_top_y = it->second;
        return true;
    };

    // Snapshot heights once so per-note lookups are O(1), not a per-note rescan.
    std::unordered_map<uint64_t, float> track_heights;
    if(m_tracks)
    {
        for(TrackItem* track : *m_tracks)
        {
            if(track)
            {
                track_heights[track->GetID()] = track->GetTrackHeight();
            }
        }
    }
    layout.height_of = [heights = std::move(track_heights)](
                           uint64_t track_id, float& out_height) -> bool {
        auto it = heights.find(track_id);
        if(it == heights.end()) return false;
        out_height = it->second;
        return true;
    };

    layout.track_at = [this](float abs_y, uint64_t& out_track_id,
                             float& out_top_y) -> bool {
        if(!m_tracks || m_tracks->empty()) return false;

        bool     have_first = false;
        uint64_t first_id   = 0;
        float    first_top  = 0.0f;
        uint64_t last_id    = 0;
        float    last_top   = 0.0f;

        for(TrackItem* track : *m_tracks)
        {
            if(!track || !track->IsDisplayed()) continue;
            const uint64_t track_id = track->GetID();
            auto           pos      = m_track_position_y.find(track_id);
            if(pos == m_track_position_y.end()) continue;
            const float top    = pos->second;
            const float height = track->GetTrackHeight();

            if(!have_first)
            {
                have_first = true;
                first_id   = track_id;
                first_top  = top;
            }
            last_id  = track_id;
            last_top = top;

            if(abs_y >= top && abs_y < top + height)
            {
                out_track_id = track_id;
                out_top_y    = top;
                return true;
            }
        }

        if(!have_first) return false;

        // Outside all tracks: clamp to the nearest end so the note stays
        // anchored while keeping the user's vertical offset.
        out_track_id = (abs_y < first_top) ? first_id : last_id;
        out_top_y    = (abs_y < first_top) ? first_top : last_top;
        return true;
    };

    // Visible track viewport in content-space Y, used to keep a dragged anchor
    // on-screen (see StickyNote::HandleDrag).
    layout.view_min_y = m_scroll_position_y;
    layout.view_max_y = m_scroll_position_y + GetTrackViewportHeight();

    return layout;
}

bool
TimelineView::IsAnnotationTrackVisible(uint64_t track_id) const
{
    // Notes that aren't bound to a track (legacy / free-floating) always show.
    if(track_id == INVALID_TRACK_ID || !m_tracks) return true;

    for(TrackItem* track : *m_tracks)
    {
        if(track && track->GetID() == track_id)
        {
            // A note follows its track's eye-toggle: hidden track, hidden note.
            return track->IsDisplayed();
        }
    }

    // Bound track is no longer present in the current view; keep the note so it
    // isn't silently lost.
    return true;
}

void
TimelineView::RenderAnnotations(ImDrawList* draw_list, ImVec2 window_position)
{
    bool movement_drag = false;

    TrackLayout layout = BuildTrackLayout();

    // Refresh every note's cached track-hidden state (even when annotations are
    // globally hidden) so the annotation table can grey out the visibility
    // toggle for notes whose track is hidden.
    for(StickyNote& note : m_annotations->GetStickyNotes())
    {
        note.SetTrackHidden(!IsAnnotationTrackVisible(note.GetTrackId()));
    }

    if(m_annotations->IsVisibile())
    {
        // Interaction --> top-most gets priority
        for(int i = static_cast<int>(m_annotations->GetStickyNotes().size()) - 1; i >= 0;
            --i)
        {
            StickyNote& note = m_annotations->GetStickyNotes()[i];
            if(!note.IsVisible() ||
               TimelineFocusManager::GetInstance().GetFocusedLayer() ==
                   Layer::kScrubberLayer)
                continue;

            // A note whose track is hidden is hidden too: don't let it grab
            // input over whatever visible track now occupies that row.
            if(!IsAnnotationTrackVisible(note.GetTrackId())) continue;

            // The note on the reordering track is drawn as a foreground ghost
            // below; skip its interaction so it doesn't fight the track drag.
            if(m_reordering_track_id != INVALID_TRACK_ID &&
               note.GetTrackId() == m_reordering_track_id)
                continue;

            movement_drag |=
                note.HandleDrag(window_position, m_tpt, m_dragged_sticky_id, layout);
        }

        // While an anchor is dragged toward an edge, scroll the view that way so
        // the note can be moved beyond the currently visible range.
        if(m_dragged_sticky_id != INVALID_STICKY_ID)
        {
            AutoScrollForAnnotationDrag(window_position);
        }

        bool annotation_blocks_timeline_input = false;

        // Rendering --> based on added order (old bottom new on top)
        for(size_t i = 0; i < m_annotations->GetStickyNotes().size(); ++i)
        {
            StickyNote& note = m_annotations->GetStickyNotes()[i];
            if(!note.IsVisible()) continue;

            // Hide the note on the timeline when its bound track is hidden.
            if(!IsAnnotationTrackVisible(note.GetTrackId())) continue;

            // A note on the reordering track rides the floating preview, which
            // is an opaque foreground window, so draw it on the foreground draw
            // list to keep it visible above the preview.
            if(m_reordering_track_id != INVALID_TRACK_ID &&
               note.GetTrackId() == m_reordering_track_id)
            {
                ImVec2 ghost_pos = ImVec2(
                    window_position.x + m_tpt->TimeToPixel(note.GetTimeNs()),
                    m_reorder_preview_screen_top_y + note.GetYOffset());
                note.RenderDragGhost(ImGui::GetForegroundDrawList(), ghost_pos);
                continue;
            }

            annotation_blocks_timeline_input |=
                note.Render(draw_list, window_position, m_tpt, layout);

            if(note.WantsNavigate())
            {
                auto nav = std::make_shared<NavigationEvent>(
                    note.GetVMinX(), note.GetVMaxX(), note.GetYOffset(), true,
                    note.GetTrackId());
                EventManager::GetInstance()->AddEvent(nav);
                note.ClearNavigate();
            }
        }
        m_stop_user_interaction |= annotation_blocks_timeline_input;
    }
    m_stop_user_interaction |= movement_drag;

    RenderTimelineViewOptionsMenu(window_position);
    m_annotations->RemoveNotesPendingDelete();
}

void
TimelineView::AutoScrollForAnnotationDrag(ImVec2 content_origin)
{
    // Distance from a viewport edge that begins scrolling, and the maximum
    // per-frame scroll applied right at the edge (scaled by how deep in we are).
    constexpr float kEdgeMargin  = 36.0f;
    constexpr float kMaxScrollPx = 16.0f;

    const float graph_w = m_tpt->GetGraphSizeX();
    if(graph_w <= 0.0f) return;

    const ImVec2 mouse     = ImGui::GetMousePos();
    const float  vp_left   = content_origin.x;
    const float  vp_right  = content_origin.x + graph_w;
    const float  vp_top    = content_origin.y + m_scroll_position_y;
    const float  vp_bottom = vp_top + GetTrackViewportHeight();

    // Scroll speed ramped by how far the cursor has crossed into the margin.
    auto edge_speed = [kEdgeMargin, kMaxScrollPx](float distance_into_margin) {
        return kMaxScrollPx * std::clamp(distance_into_margin / kEdgeMargin, 0.0f, 1.0f);
    };

    float horizontal_px = 0.0f;
    if(mouse.x < vp_left + kEdgeMargin)
    {
        horizontal_px = -edge_speed(vp_left + kEdgeMargin - mouse.x);
    }
    else if(mouse.x > vp_right - kEdgeMargin)
    {
        horizontal_px = edge_speed(mouse.x - (vp_right - kEdgeMargin));
    }
    if(horizontal_px != 0.0f)
    {
        const double view_width = m_tpt->GetRangeX() / m_tpt->GetZoom();
        const double move_ns    = (horizontal_px / graph_w) * view_width;
        const double max_offset =
            std::max(0.0, m_tpt->GetRangeX() - m_tpt->GetVWidth());
        m_tpt->SetViewTimeOffsetNs(
            std::clamp(m_tpt->GetViewTimeOffsetNs() + move_ns, 0.0, max_offset));
    }

    float vertical_px = 0.0f;
    if(mouse.y < vp_top + kEdgeMargin)
    {
        vertical_px = -edge_speed(vp_top + kEdgeMargin - mouse.y);
    }
    else if(mouse.y > vp_bottom - kEdgeMargin)
    {
        vertical_px = edge_speed(mouse.y - (vp_bottom - kEdgeMargin));
    }
    if(vertical_px != 0.0f)
    {
        m_scroll_position_y = std::clamp(m_scroll_position_y + vertical_px, 0.0f,
                                         m_content_max_y_scroll);
    }
}

void
TimelineView::HandleMeasurementLabelInput()
{
    // Hit-test last frame's rect; RenderMeasurement refreshes it later this frame.
    if(!m_measure_label_duration.valid) return;

    const ImVec2 mn   = m_measure_label_duration.min;
    const ImVec2 mx   = m_measure_label_duration.max;
    const ImVec2 size = ImVec2(mx.x - mn.x, mx.y - mn.y);

    // The overlay is NoInputs, so the button needs its own input-capable child, sized
    // to the label. Zero padding so the whole label is hittable.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::SetCursorScreenPos(mn);
    ImGui::BeginChild("Measurement Label Input", size, false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::InvisibleButton("##measure_duration_label", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool active  = ImGui::IsItemActive();
    ImGui::EndChild();
    ImGui::PopStyleVar();

    if(hovered || active)
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        TimelineFocusManager::GetInstance().RequestLayerFocus(Layer::kInteractiveLayer);
    }
    // Block the layers below only while grabbing, not on hover, so wheel/keys still
    // work; "active" fires on mouse-down like the scrubber/selection IsMouseClicked.
    if(active)
    {
        m_stop_user_interaction = true;
        m_measure_label_offset_y += ImGui::GetIO().MouseDelta.y;
    }
}

void
TimelineView::RenderMeasurement(ImDrawList* draw_list, ImVec2 window_position)
{
    MeasurementController& fm = *m_measurement;

    // Reset captured label rects each frame; they are re-set below as labels are
    // drawn, and consumed by the right-click context menu hit-test.
    m_measure_label_start.valid    = false;
    m_measure_label_end.valid      = false;
    m_measure_label_duration.valid = false;

    const auto& p1 = fm.GetPoint(0);
    const auto& p2 = fm.GetPoint(1);
    if(!p1.valid && !p2.valid)
    {
        // No measurement: drop any manual label offset (session-only).
        m_measure_label_offset_y = 0.0f;
        return;
    }

    SettingsManager& settings    = SettingsManager::GetInstance();
    ImU32            color       = settings.GetColor(Colors::kMeasurementColor);
    const auto&      time_format = settings.GetUserSettings().unit_settings.time_format;

    constexpr float CURVE_THICK       = 2.5f;
    constexpr float VLINE_THICK       = 1.5f;
    constexpr float RULER_LABEL_PAD_X = 4.0f;
    constexpr float RULER_LABEL_PAD_Y = 2.0f;
    constexpr float RULER_LABEL_ROUND = 3.0f;
    // Opaque fill so underlying lines don't bleed through the labels.
    ImU32 label_bg_opaque = settings.GetColor(Colors::kMeasurementLabelBg) | IM_COL32_A_MASK;
    ImU32 label_edge      = settings.GetColor(Colors::kMeasurementLabelEdge);
    ImU32 label_text      = settings.GetColor(Colors::kMeasurementLabelText);

    float top = window_position.y;

    float visible_bot = window_position.y + m_scroll_position_y +
                        m_tpt->GetGraphSizeY() - m_ruler_height -
                        ARTIFICIAL_SCROLLBAR_HEIGHT;

    // Run the rulers to the viewport bottom (not just the last track) so short
    // traces still meet the centered label; max() leaves tall traces unchanged.
    float bot = std::max(window_position.y + m_track_height_sum, visible_bot);
    float visible_center_y = m_scroll_position_y +
                             (m_tpt->GetGraphSizeY() - m_ruler_height -
                              ARTIFICIAL_SCROLLBAR_HEIGHT) / 2.0f;
    float label_y     = visible_bot - ImGui::CalcTextSize("0").y - LABEL_PADDING;
    float visible_top = window_position.y + m_scroll_position_y;

    // Left ruler timestamp sits at the top, right one at the bottom, so they don't
    // overlap when the rulers are close together.
    float ruler_top_y    = visible_top + RULER_LABEL_PAD_Y;
    float ruler_bottom_y = label_y;

    float graph_min_x = window_position.x;
    float graph_max_x = window_position.x + m_tpt->GetGraphSizeX();

    // Draws a ruler timestamp centered on x at height y, capturing its rect
    // (index 0 = start, 1 = end) for the context menu.
    auto draw_ruler_label = [&](int index, float x, float y, const char* text) {
        ImVec2 sz = ImGui::CalcTextSize(text);
        float  lx = x - sz.x * 0.5f;

        float label_min_x = graph_min_x + RULER_LABEL_PAD_X;
        float label_max_x = graph_max_x - sz.x - RULER_LABEL_PAD_X;
        if(x >= graph_min_x && x <= graph_max_x && label_min_x < label_max_x)
        {
            lx = std::clamp(lx, label_min_x, label_max_x);
        }

        ImVec2 mn(lx - RULER_LABEL_PAD_X, y - RULER_LABEL_PAD_Y);
        ImVec2 mx(lx + sz.x + RULER_LABEL_PAD_X, y + sz.y + RULER_LABEL_PAD_Y);
        draw_list->AddRectFilled(mn, mx, label_bg_opaque, RULER_LABEL_ROUND);
        draw_list->AddText(ImVec2(lx, y), label_text, text);

        MeasurementLabelRect& rect = (index == 0) ? m_measure_label_start : m_measure_label_end;
        rect.min   = mn;
        rect.max   = mx;
        rect.valid = true;
    };

    // Draws the boxed duration label centered at (cx, cy), capturing its rect for
    // the context menu.
    auto draw_label = [&](float cx, float cy, const char* text) {
        ImVec2 sz = ImGui::CalcTextSize(text);
        float  lx = cx - sz.x * 0.5f;
        float  ly = cy - sz.y * 0.5f;
        ImVec2 mn(lx - LABEL_PADDING, ly - LABEL_PADDING);
        ImVec2 mx(lx + sz.x + LABEL_PADDING, ly + sz.y + LABEL_PADDING);
        draw_list->AddRectFilled(mn, mx, label_bg_opaque, LABEL_ROUNDING);
        draw_list->AddRect(mn, mx, label_edge, LABEL_ROUNDING, 0, 1.0f);
        draw_list->AddText(ImVec2(lx, ly), label_text, text);

        m_measure_label_duration.min   = mn;
        m_measure_label_duration.max   = mx;
        m_measure_label_duration.valid = true;
    };

    // The interactive-content child clips at m_track_height_sum, cutting off labels
    // that fall below the last track on short traces. Clip to the full visible graph
    // area instead (a no-op on tall/scrolled traces).
    draw_list->PushClipRect(ImVec2(graph_min_x, visible_top),
                            ImVec2(graph_max_x, visible_bot + RULER_LABEL_PAD_Y), false);

    // Draw the full-height ruler lines first; labels go on top of them below.
    int         valid_count = 0;
    float       px[2]       = {};
    bool        pt_valid[2] = { false, false };
    std::string ts_str[2];
    for(int i = 0; i < 2; ++i)
    {
        const auto& pt = fm.GetPoint(i);
        if(!pt.valid) continue;
        ++valid_count;
        pt_valid[i] = true;

        double eff = fm.GetEffectiveTimestamp(i);
        px[i]      = window_position.x + m_tpt->RawTimeToPixel(eff);
        draw_list->AddLine(ImVec2(px[i], top), ImVec2(px[i], bot), color, VLINE_THICK);
        ts_str[i] =
            nanosecond_to_formatted_str(eff - m_tpt->GetMinX(), time_format, true);
    }

    // Single (in-progress) measurement: just draw its timestamp and stop.
    if(valid_count < 2)
    {
        for(int i = 0; i < 2; ++i)
            if(pt_valid[i])
                draw_ruler_label(i, px[i], ruler_bottom_y, ts_str[i].c_str());
        m_measure_label_offset_y = 0.0f;
        draw_list->PopClipRect();
        return;
    }

    // The duration label and connecting line share one vertical position, so
    // dragging the label moves the line too. Clamp the offset to the visible area.
    double      delta     = std::abs(fm.GetEffectiveTimestamp(1) - fm.GetEffectiveTimestamp(0));
    std::string delta_str = nanosecond_to_formatted_str(delta, time_format, true);
    float       label_cx  = (px[0] + px[1]) * 0.5f;
    float       base_cy   = window_position.y + visible_center_y;
    float       half_h    = ImGui::CalcTextSize(delta_str.c_str()).y * 0.5f + LABEL_PADDING;
    float       off_lo    = (visible_top + half_h) - base_cy;
    float       off_hi    = (visible_bot - half_h) - base_cy;
    if(off_lo <= off_hi)
        m_measure_label_offset_y = std::clamp(m_measure_label_offset_y, off_lo, off_hi);
    float line_y = base_cy + m_measure_label_offset_y;

    // All lines first (notches + connecting line), so the labels sit on top.
    if(fm.IsFreehandMode())
    {
        constexpr float NOTCH_H   = 10.0f;
        ImU32           notch_col = settings.GetColor(Colors::kMeasurementNotch);

        for(int i = 0; i < 2; ++i)
        {
            const auto& pt = fm.GetPoint(i);
            if(pt.freehand) continue;
            for(double ts : { pt.timestamp, pt.timestamp + pt.duration })
            {
                float nx = window_position.x + m_tpt->RawTimeToPixel(ts);
                draw_list->AddLine(ImVec2(nx, line_y - NOTCH_H),
                                   ImVec2(nx, line_y + NOTCH_H), notch_col, 1.0f);
            }
        }
    }
    draw_list->AddLine(ImVec2(px[0], line_y), ImVec2(px[1], line_y), color, CURVE_THICK);

    // Then the labels on top: left ruler at top, right at bottom, duration on line.
    {
        int left  = (px[0] <= px[1]) ? 0 : 1;
        int right = 1 - left;
        draw_ruler_label(left, px[left], ruler_top_y, ts_str[left].c_str());
        draw_ruler_label(right, px[right], ruler_bottom_y, ts_str[right].c_str());
    }
    draw_label(label_cx, line_y, delta_str.c_str());

    draw_list->PopClipRect();

    // Drag interaction lives in HandleMeasurementLabelInput(); here we only draw and
    // capture m_measure_label_duration for its hit-test next frame.
}

ImVec2
TimelineView::GetGraphSize()
{
    return m_tpt->GetGraphSize();
}
void
TimelineView::RenderTimelineViewOptionsMenu(ImVec2 window_position)
{
    ImVec2 mouse_pos = ImGui::GetMousePos();
    // Mouse position relative without adjusting for user scroll.
    ImVec2 rel_mouse_pos =
        ImVec2(mouse_pos.x - window_position.x, mouse_pos.y - window_position.y);

    // Use the visible area for hover detection adjusted for user scroll.
    ImVec2 win_min = window_position;
    ImVec2 win_max =
        ImVec2(window_position.x + m_tpt->GetGraphSizeX(),
               window_position.y + m_tpt->GetGraphSizeY() + m_scroll_position_y);

    if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) &&
       ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows |
                              ImGuiHoveredFlags_NoPopupHierarchy) &&
       ImGui::IsMouseHoveringRect(win_min, win_max))
    {
        // Capture which measurement label (if any) was right-clicked so the menu
        // can offer a copy action only for that label.
        m_measure_copy_target = MeasurementCopyTarget::kNone;
        if(m_measure_label_duration.valid &&
           ImGui::IsMouseHoveringRect(m_measure_label_duration.min,
                                      m_measure_label_duration.max))
        {
            m_measure_copy_target = MeasurementCopyTarget::kDuration;
        }
        else if(m_measure_label_start.valid &&
                ImGui::IsMouseHoveringRect(m_measure_label_start.min,
                                           m_measure_label_start.max))
        {
            m_measure_copy_target = MeasurementCopyTarget::kStart;
        }
        else if(m_measure_label_end.valid &&
                ImGui::IsMouseHoveringRect(m_measure_label_end.min,
                                           m_measure_label_end.max))
        {
            m_measure_copy_target = MeasurementCopyTarget::kEnd;
        }

        // Remember where the right-click landed; menu actions anchor here, not at
        // the cursor's later position on the menu item.
        m_context_menu_pos = rel_mouse_pos;

        ImGui::OpenPopup("TimelineContextMenu");
    }

    if(!ImGui::IsPopupOpen("TimelineContextMenu"))
    {
        return;
    }
    auto style = m_settings.GetDefaultStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.WindowPadding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, style.ItemSpacing);
    if(ImGui::BeginPopup("TimelineContextMenu"))
    {
        // Show event actions whenever events are selected, regardless of where the
        // right-click landed.
        if(m_timeline_selection->HasSelectedEvents())
        {
            if(IconMenuItem(ICON_EXPAND, "Make Time Range Selection"))
            {
                ConvertSelectionToArea();
            }

            std::vector<uint64_t> selected_event_ids;
            m_timeline_selection->GetSelectedEvents(selected_event_ids);
            const bool multiple_events = selected_event_ids.size() > 1;
            if(IconMenuItem(ICON_COPY,
                            multiple_events ? "Copy Event Names" : "Copy Event Name"))
            {
                CopySelectedEventNames();
            }
            if(IconMenuItem(ICON_COPY, "Copy Event Details"))
            {
                CopySelectedEventDetails();
            }
        }
        if(m_highlighted_region.first != TimelineSelection::INVALID_SELECTION_TIME ||
           m_highlighted_region.second != TimelineSelection::INVALID_SELECTION_TIME)
        {
            if(m_highlighted_region.first != TimelineSelection::INVALID_SELECTION_TIME &&
               m_highlighted_region.second != TimelineSelection::INVALID_SELECTION_TIME)
            {
                if(IconMenuItem(ICON_ARROWS_EXPAND, "Zoom to Time Range Selection"))
                {
                    ZoomToTimeRangeSelection();
                }
            }

            if(IconMenuItem(ICON_TRASH_CAN, "Remove Time Range Selection"))
            {
                ClearTimeRangeSelection();
            }
        }

        if(IconMenuItem(ICON_ADD_NOTE, "Add Annotation"))
        {
            float  x_in_chart = m_context_menu_pos.x;
            double time_ns    = m_tpt->PixelToTime(x_in_chart);
            // Anchor the new note to the track under the right-click, storing a
            // track-relative click offset.
            TrackLayout layout      = BuildTrackLayout();
            uint64_t    track_id    = INVALID_TRACK_ID;
            float       track_top_y = 0.0f;
            float       y_offset    = m_context_menu_pos.y;
            if(layout.track_at &&
               layout.track_at(m_context_menu_pos.y, track_id, track_top_y))
            {
                y_offset = m_context_menu_pos.y - track_top_y;
            }
            m_annotations->CreateStickyNote(time_ns, y_offset, m_tpt->GetVMinX(),
                                            m_tpt->GetVMaxX(), m_tpt->GetGraphSize(),
                                            track_id);
        }

        ImGui::Separator();

        MeasurementController& fm = *m_measurement;
        if(fm.IsMeasurementMode())
        {
            if(IconMenuItem(ICON_CROP, "Exit Measurement Mode"))
            {
                fm.ExitMeasurementMode();
            }
        }
        else
        {
            if(IconMenuItem(ICON_CROP, "Enter Measurement Mode"))
            {
                fm.EnterMeasurementMode();
            }
        }
        const bool has_start = fm.GetPoint(0).valid;
        const bool has_end   = fm.GetPoint(1).valid;
        if(has_start || has_end)
        {
            const TimeFormat& time_format =
                m_settings.GetUserSettings().unit_settings.time_format;

            // Copy options are shown only for the specific measurement label the
            // user right-clicked (resolved when the popup opened).
            if(m_measure_copy_target == MeasurementCopyTarget::kDuration && has_start &&
               has_end)
            {
                double delta =
                    std::abs(fm.GetEffectiveTimestamp(1) - fm.GetEffectiveTimestamp(0));
                if(IconMenuItem(ICON_COPY, "Copy Measurement Duration"))
                {
                    ImGui::SetClipboardText(
                        nanosecond_to_formatted_str(delta, time_format, true).c_str());
                    NotificationManager::GetInstance().Show(
                        "Measurement duration was copied", NotificationLevel::Info);
                }
            }
            else if(m_measure_copy_target == MeasurementCopyTarget::kStart && has_start)
            {
                if(IconMenuItem(ICON_COPY, "Copy Start Timestamp"))
                {
                    ImGui::SetClipboardText(
                        nanosecond_to_formatted_str(
                            fm.GetEffectiveTimestamp(0) - m_tpt->GetMinX(), time_format,
                            true)
                            .c_str());
                    NotificationManager::GetInstance().Show("Start timestamp was copied",
                                                            NotificationLevel::Info);
                }
            }
            else if(m_measure_copy_target == MeasurementCopyTarget::kEnd && has_end)
            {
                if(IconMenuItem(ICON_COPY, "Copy End Timestamp"))
                {
                    ImGui::SetClipboardText(
                        nanosecond_to_formatted_str(
                            fm.GetEffectiveTimestamp(1) - m_tpt->GetMinX(), time_format,
                            true)
                            .c_str());
                    NotificationManager::GetInstance().Show("End timestamp was copied",
                                                            NotificationLevel::Info);
                }
            }

            if(has_start && has_end)
            {
                if(IconMenuItem(ICON_ARROWS_EXPAND, "Zoom to Measurement"))
                {
                    ZoomToMeasurement();
                }
            }

            if(IconMenuItem(ICON_TRASH_CAN, "Clear Measurement"))
            {
                fm.ClearMeasurement();
                m_timeline_selection->UnhighlightPersistentEvents();
            }
        }

        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}

void
TimelineView::ScrollToTrack(const uint64_t& track_id)
{
    if(m_track_position_y.count(track_id) > 0)
    {
        float track_y = m_track_position_y[track_id];
        m_scroll_position_y =
            std::clamp(track_y - m_tpt->GetGraphSizeY() * 0.5f, 0.0f,
                       m_content_max_y_scroll);
        ImGui::SetScrollY(m_scroll_position_y);
    }
}

// Helper to clear any active time range selection and reset highlight state
void
TimelineView::ClearTimeRangeSelection()
{
    if(m_timeline_selection->HasValidTimeRangeSelection())
    {
        m_timeline_selection->ClearTimeRange();
    }
    m_highlighted_region.first  = TimelineSelection::INVALID_SELECTION_TIME;
    m_highlighted_region.second = TimelineSelection::INVALID_SELECTION_TIME;
}

void
TimelineView::ClearAllSelections()
{
    ClearTimeRangeSelection();
    if(m_timeline_selection->HasSelectedEvents())
    {
        m_timeline_selection->UnselectAllEvents();
    }
    if(m_timeline_selection->HasSelectedTracks())
    {
        m_timeline_selection->UnselectAllTracks();
    }
}

void
TimelineView::SetTimeRangeSelection(double start_ns, double end_ns)
{
    m_highlighted_region = { m_tpt->NormalizeTime(start_ns),
                             m_tpt->NormalizeTime(end_ns) };
    m_timeline_selection->SelectTimeRange(start_ns, end_ns);
}

void
TimelineView::SyncHighlightedRegion()
{
    if(m_area_drag.active || m_dragging_selection_start || m_dragging_selection_end)
    {
        return;
    }
    double start_ns = 0.0;
    double end_ns   = 0.0;
    if(m_timeline_selection->GetSelectedTimeRange(start_ns, end_ns))
    {
        m_highlighted_region = { m_tpt->NormalizeTime(start_ns),
                                 m_tpt->NormalizeTime(end_ns) };
    }
    else
    {
        m_highlighted_region.first  = TimelineSelection::INVALID_SELECTION_TIME;
        m_highlighted_region.second = TimelineSelection::INVALID_SELECTION_TIME;
    }
}

void
TimelineView::FocusSelection()
{
    double start_ns = 0.0;
    double end_ns   = 0.0;
    if(m_timeline_selection->GetSelectedEventsTimeRange(start_ns, end_ns))
    {
        FocusTimeSpan(start_ns, end_ns);
        uint64_t track_id = 0;
        uint64_t event_id = 0;
        if(m_timeline_selection->GetLastSelectedEvent(track_id, event_id))
        {
            RevealTrack(track_id);
        }
    }
    else if(m_timeline_selection->GetSelectedTimeRange(start_ns, end_ns))
    {
        FocusTimeSpan(start_ns, end_ns);
    }
}

void
TimelineView::ConvertSelectionToArea()
{
    double start_ns = 0.0;
    double end_ns   = 0.0;
    if(!m_timeline_selection->GetSelectedEventsTimeRange(start_ns, end_ns))
    {
        NotificationManager::GetInstance().Show(
            m_timeline_selection->HasSelectedEvents()
                ? "The selected events' details are still loading."
                : "Select an event first.",
            NotificationLevel::Warning);
        return;
    }
    std::vector<uint64_t> track_ids;
    if(m_timeline_selection->GetSelectedEventTracks(track_ids))
    {
        m_timeline_selection->SetSelectedTracks(track_ids);
    }
    SetTimeRangeSelection(start_ns, end_ns);
}

void
TimelineView::SelectAll()
{
    const double trace_start_ns = m_tpt->GetMinX();
    const double trace_end_ns   = m_tpt->GetMaxX();
    if(trace_end_ns <= trace_start_ns || !m_tracks)
    {
        return;
    }

    double     start_ns  = 0.0;
    double     end_ns    = 0.0;
    const bool has_range = m_timeline_selection->GetSelectedTimeRange(start_ns, end_ns);
    if(!has_range || (start_ns <= trace_start_ns && end_ns >= trace_end_ns))
    {
        std::vector<uint64_t> track_ids;
        for(TrackItem* track : *m_tracks)
        {
            if(track && track->IsDisplayed())
            {
                track_ids.push_back(track->GetID());
            }
        }
        m_timeline_selection->SetSelectedTracks(track_ids);
    }
    SetTimeRangeSelection(trace_start_ns, trace_end_ns);
}

void
TimelineView::SelectAdjacentEvent(bool forward)
{
    uint64_t track_id = 0;
    uint64_t event_id = 0;
    if(!m_timeline_selection->GetLastSelectedEvent(track_id, event_id))
    {
        NotificationManager::GetInstance().Show("Select an event first.",
                                                NotificationLevel::Warning);
        return;
    }

    const RawTrackEventData* track_data = dynamic_cast<const RawTrackEventData*>(
        m_data_provider.DataModel().GetTimeline().GetTrackData(track_id));
    if(!track_data)
    {
        return;
    }
    const std::vector<TraceEvent>& events = track_data->GetData();

    double   current_start = 0.0;
    uint32_t current_level = 0;
    bool     have_current  = false;
    for(const TraceEvent& event : events)
    {
        if(event.m_id.uuid == event_id)
        {
            current_start = event.m_start_ts;
            current_level = event.m_level;
            have_current  = true;
            break;
        }
    }
    if(!have_current)
    {
        const EventInfo* info =
            m_data_provider.DataModel().GetEvents().GetEvent(event_id);
        if(!info)
        {
            return;
        }
        current_start = info->basic_info.start_ts;
        current_level = info->basic_info.level;
    }

    // Ties on start time go by depth, so a parent comes before a child that starts
    // with it.
    auto precedes = [](double a_start, uint32_t a_level, double b_start,
                       uint32_t b_level) {
        return a_start < b_start || (a_start == b_start && a_level < b_level);
    };

    const TraceEvent* best = nullptr;
    for(const TraceEvent& event : events)
    {
        // Combined boxes stand for many events, so there is no one event to select.
        if(event.m_child_count > 1 || event.m_id.uuid == event_id)
        {
            continue;
        }
        const bool candidate =
            forward
                ? precedes(current_start, current_level, event.m_start_ts, event.m_level)
                : precedes(event.m_start_ts, event.m_level, current_start, current_level);
        if(!candidate)
        {
            continue;
        }
        if(!best || (forward ? precedes(event.m_start_ts, event.m_level, best->m_start_ts,
                                        best->m_level)
                             : precedes(best->m_start_ts, best->m_level, event.m_start_ts,
                                        event.m_level)))
        {
            best = &event;
        }
    }

    if(!best)
    {
        NotificationManager::GetInstance().Show(
            forward ? "No later event is loaded on this track."
                    : "No earlier event is loaded on this track.",
            NotificationLevel::Info);
        return;
    }

    m_timeline_selection->UnselectAllEvents();
    m_timeline_selection->SelectTrackEvent(track_id, best->m_id.uuid);
    PanSpanIntoView(best->m_start_ts, best->m_start_ts + best->m_duration);
    RevealEventDetails();
}

void
TimelineView::ClearSelection()
{
    MeasurementController& measure = *m_measurement;
    if(measure.IsMeasurementMode())
    {
        // With one point placed, drop it and stay in the mode; otherwise leave the
        // mode and keep any complete measurement.
        if(measure.GetMeasurementState() == MeasurementState::kWaitingForSecond)
        {
            measure.ClearMeasurement();
            m_timeline_selection->UnhighlightPersistentEvents();
        }
        else
        {
            measure.ExitMeasurementMode();
        }
    }
    else if(m_area_drag.active)
    {
        m_area_drag.active = false;
        SyncHighlightedRegion();
    }
    else
    {
        ClearAllSelections();
    }
}

void
TimelineView::FocusTimeSpan(double start_ns, double end_ns)
{
    double margin_ns = 0.0;
    if(end_ns > start_ns)
    {
        // The fraction is of the new view, which includes both margins.
        margin_ns = (end_ns - start_ns) * FOCUS_MARGIN_FRACTION /
                    (1.0 - 2.0 * FOCUS_MARGIN_FRACTION);
    }
    else
    {
        margin_ns = m_tpt->GetVWidth() * FOCUS_INSTANT_VIEW_FRACTION * 0.5;
    }
    ZoomToTimeSpan(start_ns - margin_ns, end_ns + margin_ns);
}

void
TimelineView::PanSpanIntoView(double start_ns, double end_ns)
{
    const double view_min_ns   = m_tpt->GetVMinX();
    const double view_max_ns   = m_tpt->GetVMaxX();
    const double view_width_ns = m_tpt->GetVWidth();
    const double margin_ns     = view_width_ns * PAN_INTO_VIEW_MARGIN_FRACTION;

    double new_min_ns = view_min_ns;
    if(end_ns - start_ns > view_width_ns - 2.0 * margin_ns ||
       start_ns < view_min_ns + margin_ns)
    {
        new_min_ns = start_ns - margin_ns;
    }
    else if(end_ns > view_max_ns - margin_ns)
    {
        new_min_ns = end_ns + margin_ns - view_width_ns;
    }

    if(new_min_ns != view_min_ns)
    {
        m_tpt->SetViewTimeOffsetNs(m_tpt->NormalizeTime(new_min_ns));
    }
}

void
TimelineView::RevealTrack(uint64_t track_id)
{
    if(!m_tracks)
    {
        return;
    }
    for(TrackItem* track : *m_tracks)
    {
        if(track && track->GetID() == track_id)
        {
            auto it = m_track_position_y.find(track_id);
            if(track->IsDisplayed() && !track->IsInViewVertical() &&
               it != m_track_position_y.end())
            {
                // Only the member is set: RenderGraphView applies it to its own window.
                m_scroll_position_y =
                    std::clamp(it->second - GetTrackViewportHeight() * 0.5f, 0.0f,
                               m_content_max_y_scroll);
            }
            break;
        }
    }
}

void
TimelineView::RevealEventDetails()
{
    EventManager::GetInstance()->AddEvent(
        std::make_shared<RocEvent>(static_cast<int>(RocEvents::kRevealEventDetails),
                                   m_data_provider.GetTraceFilePath()));
}

float
TimelineView::ContentYAt(float screen_y, float lanes_top_y) const
{
    const float in_view = std::clamp(screen_y - lanes_top_y, 0.0f,
                                     std::max(0.0f, GetTrackViewportHeight()));
    return std::clamp(in_view + m_previous_scroll_position, 0.0f, m_track_height_sum);
}

void
TimelineView::BeginAreaDrag(float graph_min_x, float lanes_top_y, bool with_tracks,
                            bool additive)
{
    TimelineFocusManager::GetInstance().RequestLayerFocus(Layer::kInteractiveLayer);

    // The drag starts where the button went down, not where it crossed the threshold.
    const ImVec2 press_pos = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
    const float  press_x =
        std::clamp(press_pos.x - graph_min_x, 0.0f, m_tpt->GetGraphSizeX());

    m_area_drag.active      = true;
    m_area_drag.with_tracks = with_tracks;
    m_area_drag.additive    = additive;
    m_area_drag.start_y     = ContentYAt(press_pos.y, lanes_top_y);
    m_area_drag.current_y   = m_area_drag.start_y;

    m_highlighted_region.first =
        std::clamp(m_tpt->PixelToTime(press_x), 0.0, m_tpt->GetRangeX());
    m_highlighted_region.second = m_highlighted_region.first;
}

void
TimelineView::FinishAreaDrag()
{
    m_area_drag.active = false;
    if(m_highlighted_region.first == TimelineSelection::INVALID_SELECTION_TIME ||
       m_highlighted_region.second == TimelineSelection::INVALID_SELECTION_TIME)
    {
        return;
    }

    if(m_area_drag.with_tracks)
    {
        SelectTracksInRange(std::min(m_area_drag.start_y, m_area_drag.current_y),
                            std::max(m_area_drag.start_y, m_area_drag.current_y),
                            m_area_drag.additive);
    }
    m_timeline_selection->SelectTimeRange(
        m_tpt->DenormalizeTime(
            std::min(m_highlighted_region.first, m_highlighted_region.second)),
        m_tpt->DenormalizeTime(
            std::max(m_highlighted_region.first, m_highlighted_region.second)));
}

void
TimelineView::SelectTracksInRange(float top_y, float bottom_y, bool additive)
{
    std::vector<uint64_t> track_ids;
    if(additive)
    {
        m_timeline_selection->GetSelectedTracks(track_ids);
    }
    for(TrackItem* track : *m_tracks)
    {
        if(!track || !track->IsDisplayed())
        {
            continue;
        }
        auto it = m_track_position_y.find(track->GetID());
        if(it == m_track_position_y.end())
        {
            continue;
        }
        const float track_top    = it->second;
        const float track_bottom = track_top + track->GetTrackHeight();
        if(track_bottom > top_y && track_top < bottom_y)
        {
            track_ids.push_back(track->GetID());
        }
    }
    m_timeline_selection->SetSelectedTracks(track_ids);
}

void
TimelineView::RenderAreaDragOutline(ImDrawList* draw_list, ImVec2 window_position)
{
    if(!m_area_drag.active || !m_area_drag.with_tracks)
    {
        return;
    }
    const float lanes_top    = window_position.y;
    const float lanes_bottom = lanes_top + GetTrackViewportHeight();
    const float offset_y     = lanes_top - m_previous_scroll_position;
    const float top_y =
        std::clamp(offset_y + std::min(m_area_drag.start_y, m_area_drag.current_y),
                   lanes_top, lanes_bottom);
    const float bottom_y =
        std::clamp(offset_y + std::max(m_area_drag.start_y, m_area_drag.current_y),
                   lanes_top, lanes_bottom);

    const double first_ns =
        std::min(m_highlighted_region.first, m_highlighted_region.second);
    const double last_ns =
        std::max(m_highlighted_region.first, m_highlighted_region.second);
    draw_list->AddRect(ImVec2(window_position.x + m_tpt->TimeToPixel(first_ns), top_y),
                       ImVec2(window_position.x + m_tpt->TimeToPixel(last_ns), bottom_y),
                       m_settings.GetColor(Colors::kSelectionBorder), 0.0f, ImDrawFlags_None,
                       AREA_DRAG_OUTLINE_THICKNESS);
}

void
TimelineView::CopySelectedEventNames()
{
    std::vector<uint64_t> event_ids;
    if(!m_timeline_selection->GetSelectedEvents(event_ids))
    {
        return;
    }

    const EventModel&  events = m_data_provider.DataModel().GetEvents();
    std::ostringstream out;
    size_t             count = 0;
    for(uint64_t event_id : event_ids)
    {
        const EventInfo* info = events.GetEvent(event_id);
        if(info)
        {
            if(count > 0)
            {
                out << "\n";
            }
            out << info->basic_info.name;
            ++count;
        }
    }

    if(count == 0)
    {
        return;
    }

    ImGui::SetClipboardText(out.str().c_str());
    NotificationManager::GetInstance().Show(
        count > 1 ? "Event names were copied" : "Event name was copied",
        NotificationLevel::Info);
}

void
TimelineView::CopySelectedEventDetails()
{
    std::vector<uint64_t> event_ids;
    if(!m_timeline_selection->GetSelectedEvents(event_ids))
    {
        return;
    }

    const EventModel& events = m_data_provider.DataModel().GetEvents();
    const double      trace_start_time =
        m_data_provider.DataModel().GetTimeline().GetStartTime();
    const TimeFormat time_format =
        m_settings.GetUserSettings().unit_settings.time_format;

    std::ostringstream out;
    size_t             count = 0;
    for(uint64_t event_id : event_ids)
    {
        const EventInfo* info = events.GetEvent(event_id);
        if(info)
        {
            if(count > 0)
            {
                out << "\n----------------------------------------\n\n";
            }
            out << FormatEventDetails(*info, trace_start_time, time_format);
            ++count;
        }
    }

    if(count == 0)
    {
        return;
    }

    ImGui::SetClipboardText(out.str().c_str());
    NotificationManager::GetInstance().Show("Event details were copied",
                                            NotificationLevel::Info);
}

float
TimelineView::GetScrollPosition()
{
    return m_scroll_position_y;
}

void
TimelineView::MoveToPosition(double start_ns, double end_ns, double y_position,
                             bool center)
{
    /*
    Use this funtion for all future navigation requests that do not need to scroll to a
    particular track. Ex) Annotation and Bookmarks.
    */

    SetViewableRangeNS(start_ns, end_ns);

    if(center)
    {
        m_scroll_position_y =
            std::clamp(static_cast<float>(y_position) - m_tpt->GetGraphSizeY() * 0.5f,
                       0.0f, m_content_max_y_scroll);
    }
    else
    {
        m_scroll_position_y =
            std::clamp(static_cast<float>(y_position), 0.0f, m_content_max_y_scroll);
    }

    ImGui::SetScrollY(m_scroll_position_y);
}

void
TimelineView::SetViewableRangeNS(double start_ns, double end_ns)
{
    // Configure the timeline view so that the visible horizontal range is
    // [start_ns, end_ns] in absolute timestamp units.
    // Guard against invalid inputs.
    if(end_ns <= start_ns) return;

    double new_width_ns = end_ns - start_ns;
    // Prevent division by zero and overly small widths.
    const double kMinWidth = 10.0;  // 10 ns minimum span.
    if(new_width_ns < kMinWidth) new_width_ns = kMinWidth;

    // Compute zoom: m_v_width = m_range_x / m_zoom  =>  m_zoom = m_range_x / m_v_width
    if(m_tpt->GetRangeX() > 0.0)
    {
        m_tpt->SetZoom(
            static_cast<float>(std::max(0.000001, m_tpt->GetRangeX() / new_width_ns)));
    }

    // view_time_offset is relative to m_min_x
    m_tpt->SetViewTimeOffsetNs(m_tpt->NormalizeTime(start_ns));

    // Mark grid for recalculation since scale changed.
    m_recalculate_grid_interval = true;
}

void
TimelineView::ZoomToTimeSpan(double start_ns, double end_ns)
{
    double span_ns = end_ns - start_ns;
    if(span_ns <= 0.0)
    {
        return;
    }

    // Zoom is capped at one pixel per nanosecond, so center a span too narrow
    // to fill the viewport rather than let the clamp pin it to the left edge.
    double margin_ns   = 0.0;
    double min_span_ns = static_cast<double>(m_tpt->GetGraphSizeX());
    if(span_ns < min_span_ns)
    {
        margin_ns = (min_span_ns - span_ns) * 0.5;
    }

    SetViewableRangeNS(std::max(m_tpt->GetMinX(), start_ns - margin_ns),
                       std::min(m_tpt->GetMaxX(), end_ns + margin_ns));
}

void
TimelineView::ZoomToMeasurement()
{
    MeasurementController& fm = *m_measurement;
    if(!fm.GetPoint(0).valid || !fm.GetPoint(1).valid)
    {
        return;
    }

    double first_ns = fm.GetEffectiveTimestamp(0);
    double last_ns  = fm.GetEffectiveTimestamp(1);
    ZoomToTimeSpan(std::min(first_ns, last_ns), std::max(first_ns, last_ns));
}

void
TimelineView::ZoomToTimeRangeSelection()
{
    if(m_highlighted_region.first == TimelineSelection::INVALID_SELECTION_TIME ||
       m_highlighted_region.second == TimelineSelection::INVALID_SELECTION_TIME)
    {
        return;
    }

    // The highlighted region is kept in normalized time, the zoom helper works
    // in absolute timestamps.
    double first_ns = m_tpt->DenormalizeTime(m_highlighted_region.first);
    double last_ns  = m_tpt->DenormalizeTime(m_highlighted_region.second);
    ZoomToTimeSpan(std::min(first_ns, last_ns), std::max(first_ns, last_ns));
}

TimelineView::~TimelineView()
{
    DestroyGraphs();
    EventManager::GetInstance()->Unsubscribe(static_cast<int>(RocEvents::kNewTrackData),
                                             m_new_track_token);
    EventManager::GetInstance()->Unsubscribe(
        static_cast<int>(RocEvents::kHandleUserGraphNavigationEvent),
        m_scroll_to_track_token);
    EventManager::GetInstance()->Unsubscribe(
        static_cast<int>(RocEvents::kFontSizeChanged), m_font_changed_token);
    EventManager::GetInstance()->Unsubscribe(static_cast<int>(RocEvents::kSetViewRange),
                                             m_set_view_range_token);
    EventManager::GetInstance()->Unsubscribe(
        static_cast<int>(RocEvents::kGoToTimelineSpot), m_navigation_token);
    EventManager::GetInstance()->Unsubscribe(
        static_cast<int>(RocEvents::kTimelineTimeRangeChanged),
        m_timeline_time_range_changed_token);
    EventManager::GetInstance()->Unsubscribe(
        static_cast<int>(RocEvents::kTrackVisibilityChanged), m_track_visibility_token);
    EventManager::GetInstance()->Unsubscribe(
        static_cast<int>(RocEvents::kFocusTimelineRange), m_focus_range_token);
}

void
TimelineView::ResetView()
{
    // Handles y positioning reset
    m_scroll_position_y = 0.0f;

    // Handles x positioning reset
    if(m_tpt) m_tpt->Reset();
}

void
TimelineView::HandleNewTrackData(std::shared_ptr<RocEvent> e)
{
    if(!e)
    {
        spdlog::debug("Null event, cannot process new track data");
        return;
    }

    std::shared_ptr<TrackDataEvent> tde = std::dynamic_pointer_cast<TrackDataEvent>(e);
    if(!tde)
    {
        spdlog::debug("Invalid event type {}, cannot process new track data",
                      static_cast<int>(e->GetType()));
    }
    else
    {
        const std::string& trace_path = tde->GetSourceId();
        // check if event trace path matches the current our data provider's trace path
        // since events are global for all views
        if(m_data_provider.GetTraceFilePath() != trace_path)
        {
            spdlog::debug("Trace path {} does not match current trace path {}",
                          trace_path, m_data_provider.GetTraceFilePath());
            return;
        }

        const TrackInfo* metadata =
            m_data_provider.DataModel().GetTimeline().GetTrack(tde->GetTrackID());
        if(!metadata)
        {
            spdlog::warn(
                "No metadata found for track id {}, cannot process new track data",
                tde->GetTrackID());
            
            // try to find request by request id on all tracks so that it can
            // be cleared from pending queue
            for(size_t i = 0; i < m_tracks->size(); ++i)
            {
                TrackItem *track = (*m_tracks)[i];
                if(track && track->HasPendingRequest(tde->GetRequestID()))
                {
                    track->HandleTrackDataChanged(tde->GetRequestID(),
                                                  tde->GetResponseCode());
                    break;
                }
            }
            return;
        }

        uint64_t track_index = metadata->index;
        if(track_index < m_tracks->size())
        {
            if((*m_tracks)[track_index])
            {
                (*m_tracks)[track_index]->HandleTrackDataChanged(
                    tde->GetRequestID(), tde->GetResponseCode());
            }
            else
            {
                spdlog::error("Chart object for track index {} is null. Cannot handle "
                              "track data changed.",
                              track_index);
            }
        }
        else
        {
            spdlog::warn("Track index {} not found in graph_map. Cannot handle track "
                         "data changed.",
                         track_index);
        }
    }
}

void
TimelineView::Update()
{
    if(m_meta_map_made)
    {
        // Apply the menu-requested sort off the render pass. Consumed even on
        // failure so a rejected order can't retry every frame.
        if(m_pending_sort_mode)
        {
            SortTracksBy(*m_pending_sort_mode);
            m_pending_sort_mode.reset();
        }

        // Apply a topology sort deferred until the order was ready; fall back to
        // Default if the derived order isn't a full permutation of the current tracks.
        if(m_topology_sort_pending && m_sort_mode == TrackSortMode::kTopology)
        {
            const std::vector<uint64_t> topology_order = BuildTopologyOrder();
            if(!topology_order.empty())
            {
                if(!ApplyTrackOrder(topology_order))
                {
                    m_sort_mode = TrackSortMode::kDefault;
                }
                m_topology_sort_pending = false;
            }
        }

        if(!m_reorder_request.handled)
        {
            // Move the dragged track to its drop index; this becomes the custom order.
            std::vector<uint64_t> order;
            order.reserve(m_tracks->size());
            for(TrackItem* track : *m_tracks)
            {
                if(track)
                {
                    order.push_back(track->GetID());
                }
            }
            auto it = std::find(order.begin(), order.end(), m_reorder_request.track_id);
            if(it != order.end())
            {
                order.erase(it);
                int idx = std::clamp(m_reorder_request.new_index, 0,
                                     static_cast<int>(order.size()));
                order.insert(order.begin() + idx, m_reorder_request.track_id);
                if(ApplyTrackOrder(order))
                {
                    m_sort_mode    = TrackSortMode::kCustom;
                    m_custom_order = order;
                }
            }
        }
        // Rebuild the positioning map.
        if(m_resize_activity || !m_reorder_request.handled)
        {
            m_track_position_y.clear();
            m_track_height_sum   = 0;
            m_hidden_track_count = 0;
            for(int i = 0; i < m_tracks->size(); i++)
            {
                if((*m_tracks)[i])
                {
                    const bool displayed = (*m_tracks)[i]->IsDisplayed();
                    m_track_position_y[(*m_tracks)[i]->GetID()] = m_track_height_sum;
                    m_track_height_sum +=
                        displayed ? (*m_tracks)[i]
                                        ->GetTrackHeight()  // Get the height of the track.
                                  : 0;
                    m_hidden_track_count += displayed ? 0 : 1;
                }
            }
        }
        m_reorder_request.handled = true;
        m_resize_activity         = false;
        if(m_track_options_context_menu)
        {
            m_track_options_context_menu->Update();
        }
        for(TrackItem* track : *m_tracks)
        {
            if(track)
            {
                track->Update();
            }
        }
    }

    // Loading-timer debounce, sticky-note drag and reorder auto-scroll advance
    // only while rendering; keep rendering while any is active.
    if(m_loading_timer.IsRunning() || m_dragged_sticky_id != INVALID_STICKY_ID ||
       m_reorder_auto_scrolling)
    {
        RenderScheduler::GetInstance().RequestRender();
    }
}

void
TimelineView::Render()
{
    if(m_meta_map_made)
    {
        RenderGraphPoints();
    }
    if(m_tpt->GetGraphSizeX() != m_last_graph_size.x || m_tpt->GetZoom() != m_last_zoom)
    {
        m_recalculate_grid_interval = true;
    }

    m_last_zoom       = m_tpt->GetZoom();
    m_last_graph_size = m_tpt->GetGraphSize();
}

void
TimelineView::RenderSplitter()
{
    ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                    ImGuiWindowFlags_NoScrollWithMouse;

    ImVec2 display_size = ImGui::GetWindowSize();

    ImGui::SetNextWindowSize(ImVec2(SIDEBAR_SPLITTER_WIDTH, display_size.y),
                             ImGuiCond_Always);
    ImGui::SetCursorPos(ImVec2(m_sidebar_size, 0));

    ImGui::PushStyleColor(ImGuiCol_ChildBg,
                          m_settings.GetColor(Colors::kSplitterColor));

    ImGui::BeginChild("Splitter View", ImVec2(0, 0), ImGuiChildFlags_None, window_flags);

    ImGui::Selectable("##MovePositionLineVert", false,
                      ImGuiSelectableFlags_AllowDoubleClick,
                      ImVec2(SIDEBAR_SPLITTER_WIDTH, display_size.y));

    const bool sidebar_splitter_hovered = ImGui::IsItemHovered();
    if(sidebar_splitter_hovered)
    {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }

    if(sidebar_splitter_hovered || ImGui::IsItemActive())
    {
        ImGui::GetWindowDrawList()->AddRectFilled(
            ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
            m_settings.GetColor(Colors::kAccent));
    }

    // Resize with a plain drag rather than a drag-drop source, so the splitter
    // does not publish a payload-less drag that track reordering and ImGui's
    // multi-viewport window dragging would both see.
    if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
    {
        ImVec2 drag_delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);

        // Resize only; leave zoom/offset untouched. SetGraphSize() picks up the
        // new width later this frame and recomputes pixels_per_ns on its own, so
        // the visible ns-range (and thus v_min_x) never moves and this can't be
        // mistaken for a real zoom change by IsRequestDataNeeded(). AIPROFVIS-333.
        m_sidebar_size = std::clamp(m_sidebar_size + drag_delta.x,
                                    m_max_meta_scale_area_size +
                                        2 * ImGui::GetFrameHeightWithSpacing(),
                                    SIDEBAR_WIDTH_MAX);
        ImGui::ResetMouseDragDelta();
        m_resize_activity |= true;
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Horizontal Splitter
    ImGui::SetNextWindowSize(ImVec2(display_size.x, 1.0f), ImGuiCond_Always);
    ImGui::SetCursorPos(ImVec2(0, m_tpt->GetGraphSizeY() - m_ruler_height - ARTIFICIAL_SCROLLBAR_HEIGHT));

    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kSplitterColor));

    ImGui::BeginChild("Splitter View Horizontal", ImVec2(0, 0), ImGuiChildFlags_None,
                      window_flags);

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void
TimelineView::TimelineDragShimmy(int shimmy_amount)
{
    // Get current view state (all in nanoseconds as double)
    double view_offset = m_tpt->GetViewTimeOffsetNs();
    double view_width  = m_tpt->GetVWidth();
    double total_range = m_tpt->GetRangeX();

    // Calculate shimmy amount (1% of view width)
    double shimmy_delta = view_width * 0.01;

    if(shimmy_amount < 0)
    {
        // Trying to shimmy left - only if there's more timeline to the left
        if(view_offset > 0.0)
        {
            double new_offset = view_offset - shimmy_delta;
            // Clamp to not go below 0
            new_offset = std::max(new_offset, 0.0);
            m_tpt->SetViewTimeOffsetNs(new_offset);
        }
    }
    else if(shimmy_amount > 0)
    {
        // Trying to shimmy right - only if there's more timeline to the right
        double max_offset = total_range - view_width;
        if(view_offset < max_offset)
        {
            double new_offset = view_offset + shimmy_delta;
            // Clamp to not exceed max
            new_offset = std::min(new_offset, max_offset);
            m_tpt->SetViewTimeOffsetNs(new_offset);
        }
    }
}

double
TimelineView::CalculateHighlightTimeWithShimmy(float mouse_x, float origin_x)
{
    float max_x = m_tpt->GetGraphSizeX();
    float cursor_screen_position = mouse_x - origin_x;
    cursor_screen_position = std::clamp(cursor_screen_position, 0.0f, max_x);
    
    float left_threshold  = max_x * 0.10f;
    float right_threshold = max_x * 0.90f;
    
    if(cursor_screen_position < left_threshold)
        TimelineDragShimmy(-1);
    else if(cursor_screen_position > right_threshold)
        TimelineDragShimmy(1);

    // Recalculate after potential shimmy to ensure alignment
    cursor_screen_position = mouse_x - origin_x;
    cursor_screen_position = std::clamp(cursor_screen_position, 0.0f, max_x);
    return std::clamp(m_tpt->PixelToTime(cursor_screen_position), 0.0,
                      m_tpt->GetRangeX());
}

void
TimelineView::RenderScrubber(ImVec2 screen_pos)
{
    // Scrubber Line
    ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                    ImGuiWindowFlags_NoScrollWithMouse |
                                    ImGuiWindowFlags_NoInputs;

    ImVec2 container_size  = ImGui::GetWindowSize();
    ImGui::SetNextWindowSize(m_tpt->GetGraphSize(), ImGuiCond_Always);
    ImGui::SetCursorPos(ImVec2(m_sidebar_size, 0));

    // Overlay children need transparent bg so earlier layers stay visible.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kTransparent));

    ImGui::SetNextItemAllowOverlap();
    ImGui::BeginChild("Scrubber View",
                      ImVec2(m_tpt->GetGraphSizeX(),
                             m_tpt->GetGraphSizeY() - ARTIFICIAL_SCROLLBAR_HEIGHT),
                      ImGuiChildFlags_None, window_flags);

    ImDrawList* draw_list = ImGui::GetWindowDrawList();

    ImVec2 window_position = ImGui::GetWindowPos();
    ImVec2 mouse_position  = ImGui::GetMousePos();

    ImVec2 relative_mouse_pos = ImVec2(mouse_position.x - window_position.x,
                                       mouse_position.y - window_position.y);

    // Render range selection box
    ImVec2 cursor_position = screen_pos;

    ImVec2      mouse_pos     = ImGui::GetMousePos();
    bool        mouse_clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    bool        mouse_down    = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const float kGripWidth    = 10.0f;

    // Process Dragging
    if(!mouse_down)
    {
        // Check if we were dragging and just released - call SelectTimeRange once on
        // completion
        if(m_dragging_selection_start || m_dragging_selection_end)
        {
            if(m_highlighted_region.first != TimelineSelection::INVALID_SELECTION_TIME &&
               m_highlighted_region.second != TimelineSelection::INVALID_SELECTION_TIME)
            {
                m_timeline_selection->SelectTimeRange(
                    m_tpt->DenormalizeTime(std::min(m_highlighted_region.first,
                                                    m_highlighted_region.second)),
                    m_tpt->DenormalizeTime(std::max(m_highlighted_region.first,
                                                    m_highlighted_region.second)));
            }
        }
        m_dragging_selection_start = false;
        m_dragging_selection_end   = false;
    }
    else if(!m_stop_user_interaction)
    {
        if(m_dragging_selection_start)
        {
            m_stop_user_interaction = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            m_highlighted_region.first =
                CalculateHighlightTimeWithShimmy(mouse_pos.x, window_position.x);
        }
        if(m_dragging_selection_end)
        {
            m_stop_user_interaction = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            m_highlighted_region.second =
                CalculateHighlightTimeWithShimmy(mouse_pos.x, window_position.x);
        }
    }

    if(m_highlighted_region.first != TimelineSelection::INVALID_SELECTION_TIME)
    {
        float normalized_start_box_highlighted =
            window_position.x + m_tpt->TimeToPixel(m_highlighted_region.first);

        float line_y_start = cursor_position.y;
        float line_y_end   = cursor_position.y + container_size.y - m_ruler_height;

        // Check hover for start line
        if(!m_dragging_selection_end && !m_stop_user_interaction)  // Don't hover start if dragging end
        {
            bool hovered =
                (mouse_pos.x >= normalized_start_box_highlighted - kGripWidth / 2 &&
                 mouse_pos.x <= normalized_start_box_highlighted + kGripWidth / 2 &&
                 mouse_pos.y >= line_y_start && mouse_pos.y <= line_y_end);

            if(hovered)
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

                if(TimelineFocusManager::GetInstance().GetFocusedLayer() ==
                   Layer::kScrubberLayer)
                {
                    std::string label = nanosecond_to_formatted_str(
                        m_highlighted_region.first,
                        m_settings.GetUserSettings().unit_settings.time_format, true);
                    SetTooltipStyled("%s", label.c_str());
                }

                if(mouse_clicked)
                {
                    m_dragging_selection_start = true;
                    m_stop_user_interaction    = true;
                }
                TimelineFocusManager::GetInstance().RequestLayerFocus(
                    Layer::kScrubberLayer);
            }
            else
            {
                TimelineFocusManager::GetInstance().RequestLayerFocus(Layer::kNone);
            }
        }

        draw_list->AddLine(ImVec2(normalized_start_box_highlighted, cursor_position.y),
                           ImVec2(normalized_start_box_highlighted,
                                  cursor_position.y + container_size.y - m_ruler_height),
                           m_settings.GetColor(Colors::kSelectionBorder), 3.0f);
    }
    if(m_highlighted_region.first != TimelineSelection::INVALID_SELECTION_TIME)
    {
        float normalized_start_box_highlighted_end =
            window_position.x + m_tpt->TimeToPixel(m_highlighted_region.second);

        float line_y_start = cursor_position.y;
        float line_y_end   = cursor_position.y + container_size.y - m_ruler_height;

        // Check hover for end line
        if(!m_dragging_selection_start && !m_stop_user_interaction)
        {
            bool hovered =
                (mouse_pos.x >= normalized_start_box_highlighted_end - kGripWidth / 2 &&
                 mouse_pos.x <= normalized_start_box_highlighted_end + kGripWidth / 2 &&
                 mouse_pos.y >= line_y_start && mouse_pos.y <= line_y_end);

            if(hovered)
            {
                if(TimelineFocusManager::GetInstance().GetFocusedLayer() ==
                   Layer::kScrubberLayer)
                {
                    std::string label = nanosecond_to_formatted_str(
                        m_highlighted_region.second,
                        m_settings.GetUserSettings().unit_settings.time_format, true);
                    SetTooltipStyled("%s", label.c_str());
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                }
                if(mouse_clicked)
                {
                    m_dragging_selection_end = true;
                    m_stop_user_interaction  = true;
                }

                TimelineFocusManager::GetInstance().RequestLayerFocus(
                    Layer::kScrubberLayer);
            }

            else
            {
                TimelineFocusManager::GetInstance().RequestLayerFocus(Layer::kNone);
            }
        }

        draw_list->AddLine(
            ImVec2(normalized_start_box_highlighted_end, cursor_position.y),
            ImVec2(normalized_start_box_highlighted_end,
                   cursor_position.y + container_size.y - m_ruler_height),
            m_settings.GetColor(Colors::kSelectionBorder), 3.0f);
    }

    RenderAreaDragOutline(draw_list, window_position);

    // IsMouseHoveringRect check in screen coordinates
    if(ImGui::IsMouseHoveringRect(window_position,
                                  ImVec2(window_position.x + m_tpt->GetGraphSizeX(),
                                         window_position.y + m_tpt->GetGraphSizeY())) &&
       !m_stop_user_interaction)
    {
        float  cursor_screen_position = mouse_position.x - window_position.x;
        double scrubber_position      = m_tpt->PixelToTime(cursor_screen_position);

        std::string label = nanosecond_to_formatted_str(
            scrubber_position, m_settings.GetUserSettings().unit_settings.time_format,
            true);

        ImVec2 label_size = ImGui::CalcTextSize(label.c_str());

        ImVec2 rect_pos1 = ImVec2(mouse_position.x, screen_pos.y + container_size.y -
                                                        label_size.y - m_ruler_padding);
        ImVec2 rect_pos2 = ImVec2(mouse_position.x + label_size.x + LABEL_PADDING * 2,
                                  screen_pos.y + container_size.y - m_ruler_padding);
        ImVec2 text_pos  = ImVec2(rect_pos1.x + LABEL_PADDING, rect_pos1.y);

        draw_list->AddRectFilled(rect_pos1, rect_pos2,
                                 m_settings.GetColor(Colors::kScrubberNumberColor));
        draw_list->AddText(text_pos, m_settings.GetColor(Colors::kFillerColor),
                           label.c_str());
        draw_list->AddLine(
            ImVec2(mouse_position.x, screen_pos.y),
            ImVec2(mouse_position.x, screen_pos.y + container_size.y - m_ruler_padding),
            m_settings.GetColor(Colors::kGridColor), 2.0f);
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

std::shared_ptr<std::vector<TrackItem*>>
TimelineView::GetTracks()
{
    return m_tracks;
}

void
TimelineView::CalculateGridInterval()
{
    std::string label =
        nanosecond_to_formatted_str(
            m_tpt->GetRangeX(), m_settings.GetUserSettings().unit_settings.time_format,
            true) +
        "gap";
    ImVec2 label_size = ImGui::CalcTextSize(label.c_str());

    FittedGraphAxisInterval fitted_interval = fit_graph_axis_interval(
        m_tpt->GetVWidth(), m_tpt->GetGraphSizeX(), label_size.x, false, 3);

    m_grid_interval_ns    = fitted_interval.interval_ns;
    m_grid_interval_count = fitted_interval.interval_count;
}

void
TimelineView::RenderGrid()
{
    ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                    ImGuiWindowFlags_NoScrollWithMouse;

    ImVec2 container_pos =
        ImVec2(ImGui::GetWindowPos().x + m_sidebar_size, ImGui::GetWindowPos().y);

    ImVec2 container_size  = ImGui::GetWindowSize();
    ImVec2 cursor_position = ImGui::GetCursorScreenPos();
    ImVec2 content_size    = ImVec2(container_size.x - m_sidebar_size, container_size.y);

    if(m_recalculate_grid_interval)
    {
        CalculateGridInterval();
        m_recalculate_grid_interval = false;
    }

    constexpr float tick_height = 10.0f;
    double          start_ns    = m_tpt->GetViewTimeOffsetNs();
    double          grid_line_start_ns =
        std::floor(start_ns / m_grid_interval_ns) * m_grid_interval_ns;

    ImGui::SetCursorPos(ImVec2(m_sidebar_size, 0));

    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kBgFrame));
    if(ImGui::BeginChild("Grid", content_size, true, window_flags))
    {
        ImDrawList* draw_list = ImGui::GetWindowDrawList();

        ImVec2 child_win  = ImGui::GetWindowPos();
        ImVec2 child_size = ImGui::GetWindowSize();

        // Background for the ruler area
        draw_list->AddRectFilled(
            ImVec2(container_pos.x, cursor_position.y + content_size.y - m_ruler_height),
            ImVec2(container_pos.x + m_tpt->GetGraphSizeX(),
                   cursor_position.y + content_size.y),
            m_settings.GetColor(Colors::kRulerBgColor));

        // Detect right mouse click in the ruler area
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) &&
           ImGui::IsMouseHoveringRect(
               ImVec2(container_pos.x,
                      cursor_position.y + content_size.y - m_ruler_height),
               ImVec2(container_pos.x + m_tpt->GetGraphSizeX(),
                      cursor_position.y + content_size.y)))
        {
            // Show context menu for time format selection
            ImGui::OpenPopup("Time Format Selection");
        }

        std::string label;
        for(auto i = 0; i < m_grid_interval_count; i++)
        {
            double grid_line_ns     = grid_line_start_ns + (i * m_grid_interval_ns);
            float  normalized_start = child_win.x + m_tpt->TimeToPixel(grid_line_ns);

            draw_list->AddLine(
                ImVec2(normalized_start, cursor_position.y),
                ImVec2(normalized_start,
                       cursor_position.y + content_size.y + tick_height - m_ruler_height),
                m_settings.GetColor(Colors::kBoundBox), 0.5f);

            label = nanosecond_to_formatted_str(
                grid_line_ns, m_settings.GetUserSettings().unit_settings.time_format,
                true);

            ImVec2 label_size = ImGui::CalcTextSize(label.c_str());

            ImVec2 label_pos;
            if(grid_line_start_ns == 0)
            {
                label_pos = ImVec2(normalized_start + ImGui::CalcTextSize("0").x,
                                   cursor_position.y + content_size.y - label_size.y -
                                       m_ruler_padding);
            }
            else
            {
                label_pos = ImVec2(normalized_start - label_size.x / 2,
                                   cursor_position.y + content_size.y - label_size.y -
                                       m_ruler_padding);
            }

            draw_list->AddText(label_pos, m_settings.GetColor(Colors::kRulerTextColor),
                               label.c_str());
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void
TimelineView::RenderGraphView()
{
    ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                    ImGuiWindowFlags_NoScrollWithMouse;

    ImVec2 container_size = ImGui::GetWindowSize();
    ImGui::SetCursorPos(ImVec2(0, 0));

    // Overlay children need transparent bg so earlier layers stay visible.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kTransparent));
    ImGui::BeginChild("Graph View Main",
                      ImVec2(container_size.x, container_size.y - m_ruler_height), false,
                      window_flags);
    m_content_max_y_scroll = ImGui::GetScrollMaxY();

    // The scrollbar writes ImGui's scroll directly; the wheel and hotkeys write
    // m_scroll_position_y and only land on the next Begin. Take the scrollbar's
    // value only when nothing newer of ours is pending, else a fast wheel flick
    // is overwritten by last frame's request.
    //
    // ImGui stores Scroll as whole pixels, so a fractional remainder is not a
    // real pending jump. Exact equality would keep SetScrollY() every frame and
    // treat that residue as "ours", which then fights a later scrollbar drag.
    // Sub-pixel deltas stay in m_scroll_position_y so they can accumulate.
    const float applied_scroll = ImGui::GetScrollY();
    const bool  pending_request =
        std::abs(m_scroll_position_y - m_previous_scroll_position) >=
        SCROLL_APPLY_TOLERANCE_PX;

    if(applied_scroll != m_previous_scroll_position)
    {
        if(!pending_request)
        {
            m_scroll_position_y = applied_scroll;
        }
        m_previous_scroll_position = applied_scroll;
    }
    if(std::abs(m_scroll_position_y - applied_scroll) >= SCROLL_APPLY_TOLERANCE_PX)
    {
        ImGui::SetScrollY(m_scroll_position_y);
    }

    bool request_data = IsRequestDataNeeded();

    // Reset per frame; set by RenderReorderingTrack while a track drag is active.
    m_reordering_track_id = INVALID_TRACK_ID;
    // Re-set each frame by RenderReorderingTrack while in the auto-scroll zone.
    m_reorder_auto_scrolling = false;

    for(int index = 0; index < m_tracks->size(); index++)
    {
        RenderTrack(index, request_data, window_flags, container_size);
    }

    RenderEmptyTrackAreaMenu();

    TrackItem::SetSidebarSize(m_sidebar_size);
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

bool
TimelineView::IsRequestDataNeeded()
{
    bool request_data = false;
    if(!m_loading_timer.IsExpired())
        return request_data;

    // for zooming out
    if(m_tpt->GetVWidth() - m_last_data_req_v_width > m_last_data_req_v_width)
    {
        spdlog::debug("Zooming out: m_last_data_req_v_width: {}, m_v_width: {}, "
                      "m_last_data_req_view_time_offset_ns: {}",
                      m_last_data_req_v_width, m_tpt->GetVWidth(),
                      m_last_data_req_view_time_offset_ns);

        m_last_data_req_v_width             = m_tpt->GetVWidth();
        m_last_data_req_view_time_offset_ns = m_tpt->GetViewTimeOffsetNs();
        request_data                        = true;
    }
    // zooming in
    else if(m_last_data_req_v_width > m_tpt->GetVWidth() * 2.0f)
    {
        spdlog::debug("Zooming in: m_last_data_req_v_width: {}, m_v_width: {}, "
                      "m_last_data_req_view_time_offset_ns: {}",
                      m_last_data_req_v_width, m_tpt->GetVWidth(),
                      m_last_data_req_view_time_offset_ns);

        m_last_data_req_v_width             = m_tpt->GetVWidth();
        m_last_data_req_view_time_offset_ns = m_tpt->GetViewTimeOffsetNs();
        request_data                        = true;
    }
    // for panning
    else if(std::abs(m_tpt->GetViewTimeOffsetNs() - m_last_data_req_view_time_offset_ns) >
            m_tpt->GetVWidth())
    {
        spdlog::debug("Panning: m_last_data_req_v_width: {}, m_v_width: {}, "
                      "m_last_data_req_view_time_offset_ns: {}",
                      m_last_data_req_v_width, m_tpt->GetVWidth(),
                      m_last_data_req_view_time_offset_ns);

        m_last_data_req_view_time_offset_ns = m_tpt->GetViewTimeOffsetNs();
        request_data                        = true;
    }
    return request_data;
}

void
TimelineView::RenderEmptyTrackAreaMenu()
{
    if(m_hidden_track_count == 0 || !m_track_options_context_menu)
    {
        return;
    }

    const ImGuiStyle& style       = m_settings.GetDefaultStyle();
    const ImVec2      window_pos  = ImGui::GetWindowPos();
    const ImVec2      window_size = ImGui::GetWindowSize();

    // Starts below the last rendered track, so tracks keep their own context
    // menu, and stops at the description column, so the graph area keeps
    // TimelineContextMenu. Called after the track loop, hence the cursor.
    const ImVec2 area_min = ImVec2(window_pos.x, ImGui::GetCursorScreenPos().y);
    const ImVec2 area_max =
        ImVec2(window_pos.x + m_sidebar_size, window_pos.y + window_size.y);
    if(area_min.y >= area_max.y)
    {
        return;
    }

    // A blank timeline offers no affordance at all, so point at the right-click.
    if(m_track_height_sum <= 0.0f)
    {
        ImGui::SetCursorPos(style.WindowPadding);
        ImGui::PushTextWrapPos(std::max(m_sidebar_size - style.WindowPadding.x, 0.0f));
        ImGui::TextDisabled("All tracks are hidden.\nRight-click here to show them.");
        ImGui::PopTextWrapPos();
    }

    if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) && ImGui::IsWindowHovered() &&
       ImGui::IsMouseHoveringRect(area_min, area_max))
    {
        ImGui::OpenPopup(HIDDEN_TRACKS_MENU_POPUP_NAME);
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.WindowPadding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, style.ItemSpacing);
    if(ImGui::BeginPopup(HIDDEN_TRACKS_MENU_POPUP_NAME))
    {
        m_track_options_context_menu->RenderHiddenTracksSubmenu();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}

void
TimelineView::RenderTrack(int track_index, bool request_data,
                          ImGuiWindowFlags window_flags, ImVec2 container_size)
{
    TrackItem* track_item = (*m_tracks)[track_index];
    if(track_item)
    {
        m_resize_activity |= track_item->TrackHeightChanged();

        if(track_item->IsDisplayed())
        {
            // Get track height and position to check if the track is in view
            float  track_height = track_item->GetTrackHeight();
            ImVec2 track_pos    = ImGui::GetCursorPos();

            // Calculate the track's position in the scrollable area
            float track_top    = track_pos.y;
            float track_bottom = track_top + track_height;

            // Cull against the scroll this window was laid out with, not
            // m_scroll_position_y, which SetScrollY only applies next frame.
            float view_top    = ImGui::GetScrollY();
            float view_bottom = view_top + ImGui::GetWindowHeight();

            // Calculate deltas for out-of-view tracks
            float delta_top =
                view_top - track_bottom;  // Positive if the track is above the view
            float delta_bottom =
                track_top - view_bottom;  // Positive if the track is below the view

            // Save distance for book keeping
            track_item->SetDistanceToView(std::max(std::max(delta_bottom, delta_top), 0.0f));

            // This item is being reordered if there is an active reorder payload
            // and its id matches the payload's id. Matching on the payload type
            // keeps unrelated drags (e.g. ImGui window moves under
            // multi-viewport) from being treated as a reorder.
            const ImGuiPayload* payload = ImGui::GetDragDropPayload();
            bool                is_reordering =
                payload && payload->IsDataType("reorder_request") &&
                m_reorder_request.track_id == track_item->GetID();

            // Check if the track is visible
            bool is_visible =
                (track_bottom >= view_top && track_top <= view_bottom) || is_reordering;

            track_item->SetInViewVertical(is_visible);

            if(m_loading_timer.IsExpired())
            {
                if(is_visible || track_item->GetDistanceToView() <= m_unload_track_distance)
                {
                    RequestDataIfEmpty(track_item, request_data);
                    track_item->RequestAnalysis();
                }
                else if(track_item->IsSelected())
                {
                    track_item->RequestAnalysis();
                }
            }

            if(is_visible)
            {
                RenderNormalTrack(track_item, track_index, window_flags, is_reordering);
            }
            else
            {
                RenderEmptyTrack(track_item);
            }

            if(is_reordering)
            {
                RenderReorderingTrack(track_item, container_size);
            }
        }
    }
}

void
TimelineView::RequestDataIfEmpty(TrackItem* track_item, bool request_data)
{
    bool idle = track_item->GetRequestState() == TrackDataRequestState::kIdle;

    // True when the track holds no data at all, and also when it holds only some
    // of its chunks: a track that scrolled out of view released its data and
    // cancelled its requests, but cancellation is best effort, so whatever
    // completed first recreates the data with just the chunks that landed.
    bool incomplete = !track_item->AllDataReady();
    bool refetch    = incomplete && idle;

    // Request data for the chart if any of it is missing.
    if(refetch || request_data)
    {
        if(refetch && track_item->HasData())
        {
            track_item->ReleaseData();
        }

        // Request one viewport worth of data on each side of the current
        // view.
        double buffer_distance = m_tpt->GetVWidth();
        track_item->RequestData(
            (m_tpt->GetViewTimeOffsetNs() - buffer_distance) + m_tpt->GetMinX(),
            (m_tpt->GetViewTimeOffsetNs() + m_tpt->GetVWidth() + buffer_distance) +
                m_tpt->GetMinX(),
            m_tpt->GetGraphSizeX() * 3);
    }
}

void
TimelineView::RenderNormalTrack(TrackItem* track_item, int track_index,
                        ImGuiWindowFlags window_flags, bool is_reordering)
{
    float track_height = track_item->GetTrackHeight();

    ImU32 selection_color = m_settings.GetColor(Colors::kTransparent);
    if(track_item->IsSelected())
    {
        selection_color = m_settings.GetColor(Colors::kHighlightChart);
    }

    ImVec2 lane_min = ImGui::GetCursorScreenPos();
    ImVec2 lane_max(lane_min.x + ImGui::GetContentRegionAvail().x,
                    lane_min.y + track_height - 1.0f);
    ImU32       lane_color = m_settings.GetColor(Colors::kBgPanel);
    ImDrawList* lane_dl    = ImGui::GetWindowDrawList();
    lane_dl->AddRectFilled(lane_min, lane_max, lane_color);

    if(m_grid_interval_ns > 0.0 && m_grid_interval_count > 0)
    {
        constexpr int   MINOR_GRID_DIVISIONS = 4;
        const double    start_ns = m_tpt->GetViewTimeOffsetNs();
        const double    first_major_ns =
            std::floor(start_ns / m_grid_interval_ns) * m_grid_interval_ns;
        const double minor_interval_ns = m_grid_interval_ns / MINOR_GRID_DIVISIONS;
        const float  graph_min_x       = lane_min.x + m_sidebar_size;
        const float  graph_max_x       = graph_min_x + m_tpt->GetGraphSizeX();
        const ImU32  minor_grid_color =
            ApplyAlpha(m_settings.GetColor(Colors::kGridColor), 0.10f);
        const ImU32 major_grid_color =
            ApplyAlpha(m_settings.GetColor(Colors::kBoundBox), 0.12f);

        for(int i = 0; i < m_grid_interval_count; ++i)
        {
            const double major_ns = first_major_ns + i * m_grid_interval_ns;

            for(int j = 1; j < MINOR_GRID_DIVISIONS; ++j)
            {
                const double minor_ns = major_ns + j * minor_interval_ns;
                const float  x        = graph_min_x + m_tpt->TimeToPixel(minor_ns);
                if(x <= graph_min_x || x >= graph_max_x) continue;

                lane_dl->AddLine(ImVec2(x, lane_min.y), ImVec2(x, lane_max.y),
                                 minor_grid_color, 1.0f);
            }

            const float x = graph_min_x + m_tpt->TimeToPixel(major_ns);
            if(x <= graph_min_x || x >= graph_max_x) continue;

            lane_dl->AddLine(ImVec2(x, lane_min.y), ImVec2(x, lane_max.y),
                             major_grid_color, 1.0f);
        }
    }

    RenderTimeRangeSelectionFill(lane_dl, lane_min, lane_max);

    if(track_item->IsSelected())
    {
        // Mark the selected lane without covering the track contents.
        lane_dl->AddRectFilled(
            ImVec2(lane_min.x, lane_min.y),
            ImVec2(lane_min.x + 2.0f, lane_max.y),
            m_settings.GetColor(Colors::kAccent));
    }

    // Keep the track row square so the highlight fill reaches the corners; otherwise the
    // rounded corners leave notches where the accent selection stripe bleeds through.
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, selection_color);
    ImGui::PushID(track_index);
    if(ImGui::BeginChild("", ImVec2(0, track_height), false,
                         window_flags | ImGuiWindowFlags_NoScrollbar |
                             ImGuiWindowFlags_NoMouseInputs))
    {
        if(is_reordering)
        {
            // Empty space if the track is being reordered
            ImGui::Dummy(ImVec2(0, track_height));
        }
        else
        {
            track_item->Render(m_tpt->GetGraphSizeX());
        }

        // Region for receiving reordering request.
        if(ImGui::BeginDragDropTarget())
        {
            if(ImGui::AcceptDragDropPayload("reorder_request"))
            {
                m_reorder_request.handled   = false;
                m_reorder_request.new_index = track_index;
            }
            ImGui::EndDragDropTarget();
        }

        ImGui::PopStyleColor();  // ImGuiCol_ChildBg

        ImGui::SetCursorPos(ImVec2(0, 0));
        // Transparent region where reordering can be initiated.
        if(ImGui::BeginChild("reorder_handle",
                             ImVec2(track_item->GetReorderGripWidth(), 0), false,
                             window_flags | ImGuiWindowFlags_NoScrollbar))
        {
            // Check if the resize grip area is hovered to change the cursor
            ImVec2 cursor_pos             = ImGui::GetCursorPos();
            ImVec2 invisible_hotspot_size = ImGui::GetContentRegionAvail();
            ImVec2 invisible_hotspot_pos  = cursor_pos;
            ImGui::SetCursorPos(invisible_hotspot_pos);
            ImGui::InvisibleButton("##InvisibleHotspot", invisible_hotspot_size,
                                   ImGuiButtonFlags_None);
            if(ImGui::IsItemHovered())
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            }
            ImGui::SetCursorPos(cursor_pos);  // Reset cursor position

            if(ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
            {
                char dummy_payload;
                ImGui::SetDragDropPayload("reorder_request", &dummy_payload,
                                          sizeof(char));
                m_reorder_request.track_id = track_item->GetID();
                ImGui::EndDragDropSource();
            }
        }
        ImGui::EndChild();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, selection_color);

        // check for mouse click
        if(track_item->IsMetaAreaClicked())
        {
            std::vector<uint64_t> rows;
            rows.reserve(m_tracks->size());
            for(TrackItem* track : *m_tracks)
            {
                if(track && track->IsDisplayed())
                {
                    rows.push_back(track->GetID());
                }
            }
            const ImGuiIO& io = ImGui::GetIO();
            m_timeline_selection->ClickTrack(*track_item, rows, io.KeyCtrl, io.KeyShift);
        }
    }
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();  // ImGuiStyleVar_ChildRounding

    // Draw border around the track
    // This is done after the child window to ensure it is on top
    ImVec2 p_min = ImGui::GetItemRectMin();
    ImVec2 p_max = ImGui::GetItemRectMax();
    // Draw only the bottom rule; the lane fill supplies the row body.
    ImGui::GetWindowDrawList()->AddLine(
        ImVec2(p_min.x, p_max.y - 0.5f),
        ImVec2(p_max.x, p_max.y - 0.5f),
        m_settings.GetColor(Colors::kTableBorderLight), 1.0f);
}

void
TimelineView::RenderTimeRangeSelectionFill(ImDrawList* draw_list, ImVec2 lane_min,
                                           ImVec2 lane_max)
{
    if(m_highlighted_region.first == TimelineSelection::INVALID_SELECTION_TIME ||
       m_highlighted_region.second == TimelineSelection::INVALID_SELECTION_TIME)
    {
        return;
    }

    const float  graph_min_x = lane_min.x + m_sidebar_size;
    const float  graph_max_x = graph_min_x + m_tpt->GetGraphSizeX();
    const double range_min_ns =
        std::min(m_highlighted_region.first, m_highlighted_region.second);
    const double range_max_ns =
        std::max(m_highlighted_region.first, m_highlighted_region.second);

    const float fill_start = std::clamp(graph_min_x + m_tpt->TimeToPixel(range_min_ns),
                                        graph_min_x, graph_max_x);
    const float fill_end   = std::clamp(graph_min_x + m_tpt->TimeToPixel(range_max_ns),
                                        graph_min_x, graph_max_x);

    if(fill_start >= fill_end) return;

    draw_list->AddRectFilled(ImVec2(fill_start, lane_min.y),
                             ImVec2(fill_end, lane_max.y),
                             m_settings.GetColor(Colors::kSelection));
}

void
TimelineView::RenderEmptyTrack(TrackItem* track_item)
{
    // If the track is not visible past a certain distance, release its
    // data to free up memory
    float track_height = track_item->GetTrackHeight();
    if(track_item->GetDistanceToView() > m_unload_track_distance &&
       (track_item->HasData() || track_item->HasPendingRequests()))
    {
        track_item->ReleaseData();
    }
    // Render dummy to maintain layout
    ImGui::Dummy(ImVec2(0, track_height));
}

void
TimelineView::RenderReorderingTrack(TrackItem* track_item, ImVec2 container_size)
{
    // Show the track as tooltip while being reordered.
    ImVec2 graph_view_pos     = ImGui::GetWindowPos();
    ImVec2 mouse_pos          = ImGui::GetMousePos();
    ImVec2 mouse_relative_pos = mouse_pos - graph_view_pos;

    // Clamp the preview within the track area so it never renders outside its
    // box when the mouse moves above or below the visible track region.
    const float track_height  = track_item->GetTrackHeight();
    const float view_height   = container_size.y - m_ruler_height;
    const float preview_min_y = graph_view_pos.y;
    const float preview_max_y =
        std::max(preview_min_y, graph_view_pos.y + view_height - track_height);
    const float preview_y = std::clamp(mouse_pos.y - ImGui::GetFrameHeight() / 2,
                                       preview_min_y, preview_max_y);

    // Expose the live preview top so annotations on this track follow it.
    m_reordering_track_id          = track_item->GetID();
    m_reorder_preview_screen_top_y = preview_y;

    ImGui::SetNextWindowPos(ImVec2(graph_view_pos.x, preview_y), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if(ImGui::Begin(
           "##ReorderPreview", nullptr,
           ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
               ImGuiWindowFlags_NoBringToFrontOnFocus))
    {
        track_item->Render(m_tpt->GetGraphSizeX());
    }
    ImGui::End();
    ImGui::PopStyleVar();

    // Scroll the view if the mouse is near the top or bottom of the
    // window. Speed is proportional to frame height and depth of mouse
    // inside auto-scroll zone
    if(mouse_relative_pos.y < container_size.y * REORDER_AUTO_SCROLL_THRESHOLD)
    {
        ImGui::SetScrollY(
            m_scroll_position_y -
            ImGui::GetFrameHeight() *
                std::min(1.0f, (container_size.y * REORDER_AUTO_SCROLL_THRESHOLD -
                                mouse_relative_pos.y) /
                                   (container_size.y * REORDER_AUTO_SCROLL_THRESHOLD)));
        m_reorder_auto_scrolling = true;
    }
    else if(mouse_relative_pos.y > container_size.y * (1 - REORDER_AUTO_SCROLL_THRESHOLD))
    {
        ImGui::SetScrollY(
            m_scroll_position_y +
            ImGui::GetFrameHeight() *
                std::min(1.0f, (mouse_relative_pos.y -
                                container_size.y * (1 - REORDER_AUTO_SCROLL_THRESHOLD)) /
                                   (container_size.y * REORDER_AUTO_SCROLL_THRESHOLD)));
        m_reorder_auto_scrolling = true;
    }
    m_scroll_position_y = ImGui::GetScrollY();
}

void
TimelineView::DestroyGraphs()
{
    if(m_tracks)
    {
        for(TrackItem* track : *m_tracks)
        {
            delete track;
        }
        m_tracks->clear();
    }
    m_meta_map_made = false;
}

void
TimelineView::MakeGraphView()
{
    if(!m_tpt)
    {
        spdlog::error("TimelineView::MakeGraphView: m_tpt shared_ptr is null, cannot "
                      "create graph view");
        return;
    }
    // Destroy any existing data
    DestroyGraphs();
    ResetView();

    const TimelineModel& tlm = m_data_provider.DataModel().GetTimeline();
    m_tpt->SetMinMaxX(tlm.GetStartTime(), tlm.GetEndTime());

    m_last_data_req_v_width = m_tpt->GetVWidth();

    /*This section makes the charts both line and flamechart are constructed here*/
    uint64_t num_graphs = tlm.GetTrackCount();
    m_tracks->resize(num_graphs);

    // Build the track vector in the natural load order. The persisted sort
    // selection (custom/topology/default) is restored afterwards in
    // LoadSortSettings() as a view-only reorder.
    std::vector<const TrackInfo*> track_list = tlm.GetTrackList();

    for(int i = 0; i < track_list.size(); i++)
    {
        const TrackInfo* track_info = track_list[i];

        if(!track_info)
        {
            // log warning (should this be an error?)
            spdlog::warn("Missing track meta data for track id {}", i);
            continue;
        }

        TrackItem* track = nullptr;
        switch(track_info->track_type)
        {
            case kRPVControllerTrackTypeEvents:
            {
                // Create FlameChart
                track = new FlameTrackItem(m_data_provider, track_info->id,
                                           *m_track_options_context_menu, m_tpt,
                                           m_timeline_selection, m_measurement);
                break;
            }
            case kRPVControllerTrackTypeSamples:
            {
                // Linechart
                track = new LineTrackItem(m_data_provider, track_info->id,
                                          *m_track_options_context_menu, m_tpt,
                                          m_timeline_selection);
                break;
            }
            default:
            {
                break;
            }
        }
        if(track)
        {
            m_tpt->SetMinMaxX(std::min(track_info->min_ts, m_tpt->GetMinX()),
                              std::max(track_info->max_ts, m_tpt->GetMaxX()));

            (*m_tracks)[track_info->index] = track;
        }
    }

    m_data_provider.DataModel().GetTimeline().UpdateHistogram(*m_tracks.get());
    UpdateMaxMetaAreaSize();
    m_histogram       = &tlm.GetHistogram();
    m_meta_map_made   = true;
    m_resize_activity = true;

    CalculateTrackCounts();

    // Snapshot the "Default" sort: the order ranking the data model gives each
    // track, with ties in load order. Then restore whatever sort selection the
    // project last used.
    std::vector<const TrackItem*> ranked;
    ranked.reserve(m_tracks->size());
    for(TrackItem* track : *m_tracks)
    {
        if(track)
        {
            ranked.push_back(track);
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const TrackItem* a, const TrackItem* b) {
                         const TrackInfo* a_info = a->GetTrackInfo();
                         const TrackInfo* b_info = b->GetTrackInfo();
                         if(!a_info || !b_info)
                         {
                             return a_info != nullptr && b_info == nullptr;
                         }
                         return a_info->order_rank < b_info->order_rank;
                     });
    m_default_order.clear();
    m_default_order.reserve(ranked.size());
    for(const TrackItem* track : ranked)
    {
        m_default_order.push_back(track->GetID());
    }
    LoadSortSettings();
}

std::vector<uint64_t>
TimelineView::BuildTopologyOrder() const
{
    const TimelineModel&         timeline = m_data_provider.DataModel().GetTimeline();
    const std::vector<uint64_t>& topology_order =
        m_data_provider.DataModel().GetTopology().GetTrackOrder();
    if(topology_order.empty())
    {
        return {};
    }

    std::vector<uint64_t>        order;
    std::unordered_set<uint64_t> placed;
    order.reserve(timeline.GetTrackCount());
    for(uint64_t track_id : topology_order)
    {
        if(timeline.GetTrack(track_id) && placed.insert(track_id).second)
        {
            order.push_back(track_id);
        }
    }
    for(const TrackInfo* track : timeline.GetTrackList())
    {
        if(track && placed.insert(track->id).second)
        {
            order.push_back(track->id);
        }
    }
    return order;
}

void
TimelineView::SortTracksBy(TrackSortMode mode)
{
    switch(mode)
    {
        case TrackSortMode::kTopology:
        {
            const std::vector<uint64_t> topology_order = BuildTopologyOrder();
            if(!topology_order.empty())
            {
                if(!ApplyTrackOrder(topology_order))
                {
                    return;
                }
                m_topology_sort_pending = false;
            }
            else
            {
                // Tree not built yet; Update() applies this once it is available.
                m_topology_sort_pending = true;
            }
            break;
        }
        case TrackSortMode::kDefault:
            if(!m_default_order.empty() && !ApplyTrackOrder(m_default_order))
            {
                return;
            }
            break;
        case TrackSortMode::kCustom:
            if(!m_custom_order.empty() && !ApplyTrackOrder(m_custom_order))
            {
                return;
            }
            break;
    }
    m_sort_mode = mode;
}

bool
TimelineView::ApplyTrackOrder(const std::vector<uint64_t>& order)
{
    if(!m_tracks)
    {
        return false;
    }

    // Callers pass a full permutation, so this is a straight reindex;
    // SetTrackIndex guards against a malformed order.
    if(!m_data_provider.SetTrackIndex(order))
    {
        return false;
    }

    RebuildTrackVectorFromMetadata();
    // Force the position map / layout to recompute on the next Update().
    m_resize_activity = true;
    return true;
}

// Replaces m_tracks; only call from Update(), never mid-render, since the render
// loops iterate this list.
void
TimelineView::RebuildTrackVectorFromMetadata()
{
    TimelineModel&          tlm = m_data_provider.DataModel().GetTimeline();
    std::vector<TrackItem*> reordered(tlm.GetTrackCount(), nullptr);
    for(TrackItem* track : *m_tracks)
    {
        if(track)
        {
            const TrackInfo* metadata = tlm.GetTrack(track->GetID());
            if(metadata && metadata->index < reordered.size())
            {
                reordered[metadata->index] = track;
            }
        }
    }
    *m_tracks = std::move(reordered);
}

void
TimelineView::LoadSortSettings()
{
    // Defaults for a trace with no persisted sort selection.
    m_sort_mode             = TrackSortMode::kDefault;
    m_custom_order.clear();
    m_topology_sort_pending = false;

    // The persisted "order" list is the remembered custom order.
    const bool custom_valid = m_project_settings.Valid();
    if(custom_valid)
    {
        m_custom_order = m_project_settings.CustomOrder();
    }

    if(m_project_settings.HasSortSettings())
    {
        int mode = m_project_settings.SortMode();
        if(mode == static_cast<int>(TrackSortMode::kTopology) ||
           mode == static_cast<int>(TrackSortMode::kCustom))
        {
            m_sort_mode = static_cast<TrackSortMode>(mode);
        }
    }
    else if(custom_valid)
    {
        // Legacy projects stored only the order; restore it as the custom sort.
        m_sort_mode = TrackSortMode::kCustom;
    }

    switch(m_sort_mode)
    {
        case TrackSortMode::kCustom:
            if(m_custom_order.size() == m_tracks->size())
            {
                ApplyTrackOrder(m_custom_order);
            }
            else
            {
                m_sort_mode = TrackSortMode::kDefault;
            }
            break;
        case TrackSortMode::kTopology:
            // Applied by Update() once the topology tree is available.
            m_topology_sort_pending = true;
            break;
        case TrackSortMode::kDefault:
        default:
            break;
    }
    if(m_sort_mode == TrackSortMode::kDefault && !m_default_order.empty())
    {
        ApplyTrackOrder(m_default_order);
    }
}

void
TimelineView::RenderTrackSortMenu()
{
    // Record only; Update() applies the sort off the render pass.
    if(IconMenuItem(ICON_TREE, "Topology", true,
                    m_sort_mode == TrackSortMode::kTopology))
    {
        m_pending_sort_mode = TrackSortMode::kTopology;
    }
    if(IconMenuItem(ICON_LIST, "Default (Track type)", true,
                    m_sort_mode == TrackSortMode::kDefault))
    {
        m_pending_sort_mode = TrackSortMode::kDefault;
    }
    // Custom is only selectable once a manual ordering has been established.
    if(IconMenuItem(ICON_EDIT, "Custom", HasCustomOrder(),
                    m_sort_mode == TrackSortMode::kCustom))
    {
        m_pending_sort_mode = TrackSortMode::kCustom;
    }
}

void
TimelineView::CalculateTrackCounts()
{
    m_track_counts = TrackTypeCounts{};

    const TimelineModel&          tlm        = m_data_provider.DataModel().GetTimeline();
    std::vector<const TrackInfo*> track_list = tlm.GetTrackList();

    for(const TrackInfo* track : track_list)
    {
        if(!track)
        {
            continue;
        }

        ++m_track_counts.total;
        switch(track->topology.type)
        {
            case TrackInfo::TrackType::InstrumentedThread:
                ++m_track_counts.instrumented_threads;
                break;
            case TrackInfo::TrackType::SampledThread:
                ++m_track_counts.sampled_threads;
                break;
            case TrackInfo::TrackType::Queue:
                ++m_track_counts.queues;
                break;
            case TrackInfo::TrackType::Stream:
                ++m_track_counts.streams;
                break;
            case TrackInfo::TrackType::Counter:
                ++m_track_counts.counters;
                break;
            default:
                ++m_track_counts.other;
                break;
        }
    }

    BuildTrackCountLabels();
}

void
TimelineView::BuildTrackCountLabels()
{
    m_track_counts.total_label =
        std::to_string(m_track_counts.total) +
        (m_track_counts.total == 1 ? " Track" : " Tracks");

    // Builds a ", "-separated summary of the non-empty track categories.
    auto append_part = [](std::string& out, uint64_t count, const char* singular,
                          const char* plural) {
        if(count == 0)
        {
            return;
        }
        if(!out.empty())
        {
            out += ", ";
        }
        out += std::to_string(count) + " " + (count == 1 ? singular : plural);
    };

    m_track_counts.breakdown.clear();
    append_part(m_track_counts.breakdown, m_track_counts.instrumented_threads, "thread",
                "threads");
    append_part(m_track_counts.breakdown, m_track_counts.sampled_threads, "sampled",
                "sampled");
    append_part(m_track_counts.breakdown, m_track_counts.queues, "queue", "queues");
    append_part(m_track_counts.breakdown, m_track_counts.streams, "stream", "streams");
    append_part(m_track_counts.breakdown, m_track_counts.counters, "counter", "counters");
    append_part(m_track_counts.breakdown, m_track_counts.other, "other", "other");

    // One "<label>: <count>" row per non-empty category for the hover tooltip.
    auto append_row = [&](const char* label, uint64_t count) {
        if(count == 0)
        {
            return;
        }
        m_track_counts.tooltip_lines.emplace_back(std::string(label) + ": " +
                                                  std::to_string(count));
    };

    m_track_counts.tooltip_lines.clear();
    append_row("Instrumented threads", m_track_counts.instrumented_threads);
    append_row("Sampled threads", m_track_counts.sampled_threads);
    append_row("Queues", m_track_counts.queues);
    append_row("Streams", m_track_counts.streams);
    append_row("Counters", m_track_counts.counters);
    append_row("Other", m_track_counts.other);
}

void
TimelineView::RenderTrackStats(float available_width)
{
    constexpr float PAD_X         = 12.0f;
    constexpr float PAD_Y         = 6.0f;
    const float     content_width = std::max(0.0f, available_width - (2.0f * PAD_X));

    FontManager& fonts = m_settings.GetFontManager();

    const std::string& total_label = m_track_counts.total_label;
    const std::string& breakdown   = m_track_counts.breakdown;

    ImGui::SetCursorPos(ImVec2(PAD_X, PAD_Y));
    ImGui::BeginGroup();

    ImGui::PushFont(fonts.GetFont(FontType::kDefault),
                    fonts.GetFontSize(FontSize::kMedLarge));
    ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextMain));
    ImGui::TextUnformatted(total_label.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();

    if(!breakdown.empty())
    {
        ImGui::SetCursorPosX(PAD_X);
        ImGui::PushFont(fonts.GetFont(FontType::kDefault),
                        fonts.GetFontSize(FontSize::kSmall));
        ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextDim));
        // tooltip_width 0: the full breakdown is shown by the group tooltip below,
        // so the elided text should not raise a second, competing tooltip.
        ElidedText(breakdown.c_str(), content_width, 0.0f, Alignment_Left);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    ImGui::EndGroup();

    // Hovering the summary reveals the full per-type breakdown.
    if(BeginItemTooltipStyled())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextMain));
        ImGui::TextUnformatted(total_label.c_str());
        ImGui::PopStyleColor();
        ImGui::Separator();
        ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextDim));
        for(const std::string& line : m_track_counts.tooltip_lines)
        {
            ImGui::TextUnformatted(line.c_str());
        }
        ImGui::PopStyleColor();
        EndTooltipStyled();
    }
}

void
TimelineView::RenderTrackInfo(float available_width)
{
    RenderTrackStats(available_width);

    FontManager& fonts = m_settings.GetFontManager();

    // Full-width sort affordance pinned to the bottom of the header, so the sort
    // options are discoverable without the right-click menu. The height is clamped
    // to the arrow glyph with no vertical padding.
    const std::string sort_label = std::string(ICON_CHEVRON_DOWN) + "##sort_tracks_btn";
    ImGui::PushStyleColor(ImGuiCol_Button, m_settings.GetColor(Colors::kBgFrame));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          m_settings.GetColor(Colors::kButtonHovered));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          m_settings.GetColor(Colors::kButtonActive));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
    ImGui::PushFont(fonts.GetFont(FontType::kIcon), fonts.GetFontSize(FontSize::kXSmall));
    const float arrow_h = ImGui::GetTextLineHeight();
    ImGui::SetCursorPos(ImVec2(0.0f, ImGui::GetWindowHeight() - arrow_h));
    // Open the sort menu from the button itself (left- or right-click), rather than
    // a right-click anywhere on the stats block.
    ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextDim));
    if(ImGui::Button(sort_label.c_str(), ImVec2(available_width, arrow_h)) ||
       ImGui::IsItemClicked(ImGuiMouseButton_Right))
    {
        ImGui::OpenPopup(SORT_TRACKS_MENU_POPUP_NAME);
    }
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(3);
    if(BeginItemTooltipStyled())
    {
        ImGui::TextUnformatted("Sort Tracks");
        EndTooltipStyled();
    }

    // Sort menu opened from the button above. Pull spacing from the base style; the
    // histogram strip's child has zero padding, which would otherwise leave the
    // popup cramped.
    if(ImGui::IsPopupOpen(SORT_TRACKS_MENU_POPUP_NAME))
    {
        const ImGuiStyle& base = m_settings.GetDefaultStyle();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, base.WindowPadding);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, base.ItemSpacing);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, base.FramePadding);
        ImGui::SetNextWindowPos(
            ImGui::GetItemRectMin() +
                ImVec2(0.5f * ImGui::GetItemRectSize().x, ImGui::GetItemRectSize().y),
            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        if(ImGui::BeginPopup(SORT_TRACKS_MENU_POPUP_NAME))
        {
            ImGui::SeparatorText("Sort Tracks");
            RenderTrackSortMenu();
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(3);
    }
}

void
TimelineView::RenderHeader()
{
    if(!m_histogram || m_histogram->empty()) return;

    const float total_height = ImGui::GetContentRegionAvail().y;

    ImGui::SetCursorPos(ImVec2(0, 0));
    // Origin the overview draws its time axis from. The histogram and the timeline
    // are stacked panels that share this left edge and the same sidebar width, so
    // (panel-left + sidebar) is exactly where the timeline graph starts. Drawing
    // from here (rather than the bars child's own screen pos, which the 1px
    // internal splitter + item spacing push a couple of pixels right) makes the
    // overview line up with the tracks when fully zoomed out.
    const float graph_origin_x = ImGui::GetCursorScreenPos().x + m_sidebar_size;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kBgMain));
    ImGui::BeginChild("HistogramSidebar", ImVec2(m_sidebar_size, total_height), false,
                      ImGuiWindowFlags_NoScrollbar);
    RenderTrackInfo(m_sidebar_size);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::SameLine();

    // Vertical splitter
    float splitter_size = 1.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kSplitterColor));
    ImGui::BeginChild("HistogramSplitter", ImVec2(splitter_size, total_height), false);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::SameLine();

    RenderHistogram(total_height, graph_origin_x);
}

void
TimelineView::RenderHistogram(float total_height, float graph_origin_x)
{
    const float kHistogramTotalHeight = total_height;
    const float kHistogramBarHeight   = kHistogramTotalHeight - m_ruler_height;
    const auto& time_format = m_settings.GetUserSettings().unit_settings.time_format;

    constexpr float splitter_size = 1.0f;
    float           histogram_width = m_tpt->GetGraphSizeX() - splitter_size;

    // Outer container
    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kBgMain));
    ImGui::BeginChild("Histogram", ImVec2(histogram_width, kHistogramTotalHeight), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    // Ruler area
    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kRulerBgColor));
    ImGui::BeginChild("Histogram Ruler", ImVec2(histogram_width, m_ruler_height), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* draw_list_ruler = ImGui::GetWindowDrawList();
    ImVec2      ruler_pos       = ImGui::GetCursorScreenPos();
    float       ruler_width     = m_tpt->GetGraphSizeX();
    float       tick_top        = ruler_pos.y + 2.0f;
    ImFont*     font            = m_settings.GetFontManager().GetFont(FontType::kDefault);
    float       label_font_size = m_settings.GetFontManager().GetFontSize(FontSize::kSmall);

    std::string label =
        nanosecond_to_formatted_str(m_tpt->GetRangeX(), time_format, true) + "gap";
    ImVec2 label_size = ImGui::CalcTextSize(label.c_str());

    FittedGraphAxisInterval fitted_interval =
        fit_graph_axis_interval(m_tpt->GetRangeX(), ruler_width, label_size.x, true, 0);

    double pixels_per_ns = m_tpt->GetGraphSizeX() / m_tpt->GetRangeX();

    for(int i = 0; i < fitted_interval.interval_count; i++)
    {
        double tick_ns = i * fitted_interval.interval_ns;
        // calculate x pos avoiding tpt related functions because histogram does not
        // use zoom/pan logic
        float       tick_x = static_cast<float>(graph_origin_x + tick_ns * pixels_per_ns);
        std::string tick_label = nanosecond_to_formatted_str(tick_ns, time_format, true);
        label_size             = ImGui::CalcTextSize(tick_label.c_str());

        float label_x;
        if(i == 0)
        {
            label_x = tick_x + ImGui::CalcTextSize("0").x;
        }
        else
        {
            label_x = tick_x;
        }

        ImVec2 label_pos(label_x, tick_top);
        draw_list_ruler->AddText(font, label_font_size, label_pos,
                                 m_settings.GetColor(Colors::kRulerTextColor),
                                 tick_label.c_str());

        // Draw tick below the label
        float tick_label_bottom = label_pos.y + label_size.y + 2.0f;  // 2.0f is padding
        float tick_length       = 5.0f;  // Length of the tick mark
        draw_list_ruler->AddLine(ImVec2(tick_x, tick_label_bottom),
                                 ImVec2(tick_x, tick_label_bottom + tick_length),
                                 m_settings.GetColor(Colors::kRulerTextColor), 1.0f);
    }

    // Duration bracket across the selection, drawn in the ruler's tick-mark row.
    double bracket_start_ns = 0.0;
    double bracket_end_ns   = 0.0;
    if(m_timeline_selection &&
       m_timeline_selection->GetSelectedTimeRange(bracket_start_ns, bracket_end_ns) &&
       m_tpt->GetRangeX() > 0.0)
    {
        auto sel_x = [&](double raw_ns) {
            float frac = std::clamp(
                static_cast<float>(m_tpt->NormalizeTime(raw_ns) / m_tpt->GetRangeX()),
                0.0f, 1.0f);
            return graph_origin_x + frac * ruler_width;
        };
        const float xs = sel_x(bracket_start_ns);
        const float xe = sel_x(bracket_end_ns);
        if(xe > xs)
        {
            const ImU32       col = m_settings.GetColor(Colors::kSelectionBorder);
            const std::string dur = nanosecond_to_formatted_str(
                bracket_end_ns - bracket_start_ns, time_format, true);
            const ImVec2 dsz =
                font->CalcTextSizeA(label_font_size, FLT_MAX, 0.0f, dur.c_str());
            const float by  = ruler_pos.y + m_ruler_height - dsz.y * 0.5f - 1.0f;
            const float mid = (xs + xe) * 0.5f;
            const float gap = dsz.x * 0.5f + OVERVIEW_BRACKET_LABEL_GAP;

            draw_list_ruler->AddLine(ImVec2(xs, by - OVERVIEW_BRACKET_CAP_HALF),
                                     ImVec2(xs, by + OVERVIEW_BRACKET_CAP_HALF), col, 1.0f);
            draw_list_ruler->AddLine(ImVec2(xe, by - OVERVIEW_BRACKET_CAP_HALF),
                                     ImVec2(xe, by + OVERVIEW_BRACKET_CAP_HALF), col, 1.0f);

            if(mid - gap > xs && mid + gap < xe)
            {
                draw_list_ruler->AddLine(ImVec2(xs, by), ImVec2(mid - gap, by), col, 1.0f);
                draw_list_ruler->AddLine(ImVec2(mid + gap, by), ImVec2(xe, by), col, 1.0f);
                draw_list_ruler->AddText(font, label_font_size,
                                         ImVec2(mid - dsz.x * 0.5f, by - dsz.y * 0.5f), col,
                                         dur.c_str());
            }
            else
            {
                draw_list_ruler->AddLine(ImVec2(xs, by), ImVec2(xe, by), col, 1.0f);
                const float right_edge = graph_origin_x + ruler_width;
                float       label_x    = mid - dsz.x * 0.5f;
                if(xe + OVERVIEW_BRACKET_LABEL_GAP + dsz.x <= right_edge)
                {
                    label_x = xe + OVERVIEW_BRACKET_LABEL_GAP;
                }
                else if(xs - OVERVIEW_BRACKET_LABEL_GAP - dsz.x >= graph_origin_x)
                {
                    label_x = xs - OVERVIEW_BRACKET_LABEL_GAP - dsz.x;
                }
                draw_list_ruler->AddText(font, label_font_size,
                                         ImVec2(label_x, by - dsz.y * 0.5f), col,
                                         dur.c_str());
            }
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Histogram bars area
    ImGui::BeginChild("Histogram Bars", ImVec2(histogram_width, kHistogramBarHeight),
                      false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImDrawList* draw_list   = ImGui::GetWindowDrawList();
    ImVec2      bars_pos    = ImGui::GetCursorScreenPos();
    float       bars_width  = m_tpt->GetGraphSizeX();
    float       bars_height = kHistogramBarHeight;
    size_t      bin_count   = m_histogram->size();

    const float y0 = bars_pos.y;
    const float y1 = bars_pos.y + bars_height;

    // Maps a view-relative timestamp (ns) to an x coordinate on the overview.
    auto overview_x = [&](double view_ns) -> float {
        const double range = m_tpt->GetRangeX();
        if(range <= 0.0)
        {
            return graph_origin_x;
        }
        float frac = std::clamp(static_cast<float>(view_ns / range), 0.0f, 1.0f);
        return graph_origin_x + frac * bars_width;
    };

    // Minimap behaviour: keep the current view in colour and grey everything
    // outside it. Fully zoomed out the view covers the trace, so nothing is greyed.
    const float x_view_start = overview_x(m_tpt->GetViewTimeOffsetNs());
    const float x_view_end =
        overview_x(m_tpt->GetViewTimeOffsetNs() + m_tpt->GetVWidth());
    const bool dim_outside_view =
        (x_view_start > graph_origin_x) || (x_view_end < graph_origin_x + bars_width);

    // Colour is kept only inside the "focus" region: the current view, further
    // narrowed to the active time-range selection so the selected span pops in the
    // overview while everything outside it goes greyscale.
    float focus_left  = x_view_start;
    float focus_right = x_view_end;
    bool  grey_bars   = dim_outside_view;
    {
        double sel_start_ns = 0.0;
        double sel_end_ns   = 0.0;
        if(m_timeline_selection &&
           m_timeline_selection->GetSelectedTimeRange(sel_start_ns, sel_end_ns) &&
           m_tpt->GetRangeX() > 0.0)
        {
            focus_left =
                std::max(focus_left, overview_x(m_tpt->NormalizeTime(sel_start_ns)));
            focus_right =
                std::min(focus_right, overview_x(m_tpt->NormalizeTime(sel_end_ns)));
            grey_bars = true;
        }
    }

    auto to_greyscale = [](ImU32 color) -> ImU32 {
        ImVec4 rgba = ImGui::ColorConvertU32ToFloat4(color);
        float  luma =
            LUMA_WEIGHT_R * rgba.x + LUMA_WEIGHT_G * rgba.y + LUMA_WEIGHT_B * rgba.z;
        return ImGui::ColorConvertFloat4ToU32(ImVec4(luma, luma, luma, rgba.w));
    };

    // Bars alternate between two colours; resolve both (and their greyed variants)
    // once rather than per bin.
    const ImU32 bar_colors[2]  = { m_settings.GetColor(Colors::kLineChartColor),
                                   m_settings.GetColor(Colors::kLineChartColorAlt) };
    const ImU32 grey_colors[2] = { to_greyscale(bar_colors[0]),
                                   to_greyscale(bar_colors[1]) };

    // Draw histogram bars
    if(bin_count > 0)
    {
        float bin_width = bars_width / static_cast<float>(bin_count);

        for(size_t i = 0; i < bin_count; ++i)
        {
            float x0 = graph_origin_x + i * bin_width;
            float x1 = x0 + bin_width;
            // Use the normalized value directly (assumed in [0, 1])
            float bar_height = static_cast<float>((*m_histogram)[i]) * bars_height;
            float y_bar      = y1 - bar_height;
            if(grey_bars)
            {
                // Grey the whole bar, then repaint the in-focus slice; this splits a
                // bar that straddles a focus edge into coloured and grey parts.
                draw_list->AddRectFilled(ImVec2(x0, y_bar), ImVec2(x1, y1),
                                         grey_colors[i % 2], 1.5f);
                float in_left  = std::max(x0, focus_left);
                float in_right = std::min(x1, focus_right);
                if(in_right > in_left)
                {
                    // Round only the corners meeting the bar's real edges so the
                    // split stays flush with the greyed part.
                    ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
                    if(in_left <= x0 && in_right >= x1)
                    {
                        corners = ImDrawFlags_RoundCornersAll;
                    }
                    else if(in_left <= x0)
                    {
                        corners = ImDrawFlags_RoundCornersLeft;
                    }
                    else if(in_right >= x1)
                    {
                        corners = ImDrawFlags_RoundCornersRight;
                    }
                    draw_list->AddRectFilled(ImVec2(in_left, y_bar), ImVec2(in_right, y1),
                                             bar_colors[i % 2], 1.5f, corners);
                }
            }
            else
            {
                draw_list->AddRectFilled(ImVec2(x0, y_bar), ImVec2(x1, y1),
                                         bar_colors[i % 2], 1.5f);
            }
        }
    }

    // View-range boundary lines and labels (over the greyed bars).
    // Left overlay
    if(x_view_start > graph_origin_x)
    {
        draw_list->AddRectFilled(ImVec2(graph_origin_x, y0), ImVec2(x_view_start, y1),
                                 m_settings.GetColor(Colors::kGridColor));
        draw_list->AddLine(ImVec2(x_view_start, y0), ImVec2(x_view_start, y1),
                           m_settings.GetColor(Colors::kRulerTextColor), 1.0f);
        std::string vmin_label = nanosecond_to_formatted_str(
            m_tpt->NormalizeTime(m_tpt->GetVMinX()), time_format, true);
        ImVec2 vmin_label_size = ImGui::CalcTextSize(vmin_label.c_str());
        float  vmin_label_x =
            std::max(x_view_start - vmin_label_size.x - 6, graph_origin_x + 2);
        ImVec2 vmin_label_pos(vmin_label_x, y0);
        draw_list->AddText(vmin_label_pos, m_settings.GetColor(Colors::kRulerTextColor),
                           vmin_label.c_str());
    }

    // Right overlay
    if(x_view_end < graph_origin_x + bars_width)
    {
        draw_list->AddRectFilled(ImVec2(x_view_end, y0),
                                 ImVec2(graph_origin_x + bars_width, y1),
                                 m_settings.GetColor(Colors::kGridColor));
        draw_list->AddLine(ImVec2(x_view_end, y0), ImVec2(x_view_end, y1),
                           m_settings.GetColor(Colors::kRulerTextColor), 1.0f);
        std::string vmax_label = nanosecond_to_formatted_str(
            m_tpt->NormalizeTime(m_tpt->GetVMaxX()), time_format, true);
        ImVec2 vmax_label_size = ImGui::CalcTextSize(vmax_label.c_str());
        float  vmax_label_x =
            std::min(x_view_end + 6, graph_origin_x + bars_width - vmax_label_size.x - 2);
        ImVec2 vmax_label_pos(vmax_label_x, y0 + (bars_height - vmax_label_size.y));
        draw_list->AddText(vmax_label_pos, m_settings.GetColor(Colors::kRulerTextColor),
                           vmax_label.c_str());
    }

    // Selection markers: two bars showing where the time-range selection sits in
    // the full trace, independent of the view greyscale.
    if(m_timeline_selection)
    {
        double sel_start_ns = 0.0;
        double sel_end_ns   = 0.0;
        if(m_timeline_selection->GetSelectedTimeRange(sel_start_ns, sel_end_ns) &&
           m_tpt->GetRangeX() > 0.0)
        {
            const float x_sel_start = overview_x(m_tpt->NormalizeTime(sel_start_ns));
            const float x_sel_end   = overview_x(m_tpt->NormalizeTime(sel_end_ns));
            if(x_sel_end > x_sel_start)
            {
                draw_list->AddRectFilled(ImVec2(x_sel_start, y0), ImVec2(x_sel_end, y1),
                                         m_settings.GetColor(Colors::kSelection));
            }
            const ImU32 marker_color = m_settings.GetColor(Colors::kSelectionBorder);
            draw_list->AddLine(ImVec2(x_sel_start, y0), ImVec2(x_sel_start, y1),
                               marker_color, OVERVIEW_MARKER_THICKNESS);
            draw_list->AddLine(ImVec2(x_sel_end, y0), ImVec2(x_sel_end, y1), marker_color,
                               OVERVIEW_MARKER_THICKNESS);
        }
    }

    if(!m_resize_activity && !m_stop_user_interaction && ImGui::IsWindowHovered())
    {
        HandleHistogramTouch();
    }

    {
        const ImGuiStyle& popup_style = m_settings.GetDefaultStyle();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, popup_style.WindowPadding);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, popup_style.ItemSpacing);
        if(ImGui::BeginPopupContextWindow("##HistogramOptions"))
        {
            TimelineModel& tl        = m_data_provider.DataModel().GetTimeline();
            bool           is_global = tl.IsNormalizeGlobal();
            if(ImGui::MenuItem("Normalize: All Tracks", nullptr, is_global))
            {
                if(!is_global)
                {
                    tl.ToggleNormalization();
                    tl.UpdateHistogram(*m_tracks.get());
                }
            }
            if(ImGui::MenuItem("Normalize: Visible Tracks", nullptr, !is_global))
            {
                if(is_global)
                {
                    tl.ToggleNormalization();
                    tl.UpdateHistogram(*m_tracks.get());
                }
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(2);
    }

    ImGui::EndChild();  // Histogram Bars
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Check if mouse is inside histogram area
    ImVec2   window_pos = ImGui::GetWindowPos();
    ImGuiIO& io         = ImGui::GetIO();
    bool     mouse_any = io.MouseDown[ImGuiMouseButton_Left] ||
                     io.MouseDown[ImGuiMouseButton_Right] ||
                     io.MouseDown[ImGuiMouseButton_Middle];

    ImVec2 mouse_position = io.MousePos;
    bool   mouse_inside   = mouse_position.x >= window_pos.x &&
                        mouse_position.x <= window_pos.x + m_tpt->GetGraphSizeX() &&
                        mouse_position.y >= window_pos.y &&
                        mouse_position.y <= window_pos.y + m_tpt->GetGraphSizeY();

    // Update pseudo focus state based on mouse interaction
    if(mouse_any)
    {
        if(mouse_inside)
            m_histogram_pseudo_focus = true;
        else
            m_histogram_pseudo_focus = false;
    }
}

void
TimelineView::RenderTraceView()
{
    m_loading_timer.Tick();
    ImVec2 screen_pos             = ImGui::GetCursorScreenPos();
    ImVec2 subcomponent_size_main = ImGui::GetWindowSize();

    // Filled panel with a single hairline border.
    ImDrawList* bg_draw_list = ImGui::GetWindowDrawList();
    bg_draw_list->AddRectFilled(screen_pos,
                                screen_pos + subcomponent_size_main,
                                m_settings.GetColor(Colors::kBgPanel),
                                m_settings.GetDefaultStyle().ChildRounding);

    ImGui::BeginChild("Grid View 2",
                      ImVec2(subcomponent_size_main.x,
                             subcomponent_size_main.y - ARTIFICIAL_SCROLLBAR_HEIGHT),
                      false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    // Scale used in all graphs computed here

    float scrollbar_width = ImGui::GetStyle().ScrollbarSize;
    float available_height =
        subcomponent_size_main.y - m_ruler_height - ARTIFICIAL_SCROLLBAR_HEIGHT;
    float width_adjustment = (m_track_height_sum > available_height) ? scrollbar_width : 0.0f;

    m_tpt->SetGraphSize(subcomponent_size_main.x - m_sidebar_size - width_adjustment,
                        subcomponent_size_main.y);

    m_stop_user_interaction |= !ImGui::IsWindowHovered(
        ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_NoPopupHierarchy);

    RenderGrid();

    RenderGraphView();
    RenderSplitter();
    RenderInteractiveUI();

    RenderScrubber(screen_pos);

    if(!m_resize_activity && !m_stop_user_interaction)
    {
        // Funtion enables user interactions to be captured
        HandleTopSurfaceTouch();
    }
    UpdatePointerDrags();

    ImGui::EndChild();  // End of Grid View 2

    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kTransparent));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));

    ImGui::BeginChild("scrollbar",
                      ImVec2(subcomponent_size_main.x, ARTIFICIAL_SCROLLBAR_HEIGHT),
                      false, ImGuiWindowFlags_NoScrollbar);

    const float scrollbar_frame_height = 8.0f;
    ImGui::SetCursorPosY(std::max(
        0.0f, (ARTIFICIAL_SCROLLBAR_HEIGHT - scrollbar_frame_height) * 0.5f));

    ImGui::Dummy(ImVec2(m_sidebar_size, 0));
    ImGui::SameLine();

    float  available_width = subcomponent_size_main.x - m_sidebar_size;
    double view_width      = std::min(m_tpt->GetVWidth(), m_tpt->GetRangeX());
    double max_offset      = std::max(0.0, m_tpt->GetRangeX() - view_width);
    float  view_offset =
        static_cast<float>(std::clamp(m_tpt->GetViewTimeOffsetNs(), 0.0, max_offset));

    float min_grab = 12.0f;
    float max_grab = available_width;
    float grab_fraction =
        (m_tpt->GetRangeX() > 0.0)
            ? static_cast<float>(m_tpt->GetVWidth() / m_tpt->GetRangeX())
            : 1.0f;
    float grab_width = std::clamp(available_width * grab_fraction, min_grab, max_grab);

    ImGui::InvisibleButton("##scrollbar", ImVec2(available_width, scrollbar_frame_height));
    ImVec2 track_min = ImGui::GetItemRectMin();
    ImVec2 track_max = ImGui::GetItemRectMax();

    if((ImGui::IsItemActive() || ImGui::IsItemClicked()) && max_offset > 0.0)
    {
        const float mouse_x = std::clamp(ImGui::GetIO().MousePos.x - track_min.x,
                                         0.0f, available_width);
        const float grab_center = std::clamp(mouse_x, grab_width * 0.5f,
                                             available_width - grab_width * 0.5f);
        const float t = (available_width > grab_width)
                            ? (grab_center - grab_width * 0.5f) /
                                  (available_width - grab_width)
                            : 0.0f;
        view_offset = static_cast<float>(t * max_offset);
        m_tpt->SetViewTimeOffsetNs(static_cast<double>(view_offset));
        m_loading_timer.Restart();
    }

    const float grab_x = max_offset > 0.0 && available_width > grab_width
                             ? static_cast<float>(view_offset / max_offset) *
                                   (available_width - grab_width)
                             : 0.0f;
    ImDrawList* scrollbar_draw_list = ImGui::GetWindowDrawList();
    const float scrollbar_rounding = scrollbar_frame_height * 0.5f;
    scrollbar_draw_list->AddRectFilled(track_min, track_max,
                                       m_settings.GetColor(Colors::kScrollBg),
                                       scrollbar_rounding);
    scrollbar_draw_list->AddRectFilled(
        ImVec2(track_min.x + grab_x, track_min.y),
        ImVec2(track_min.x + grab_x + grab_width, track_max.y),
        ImGui::IsItemActive() ? m_settings.GetColor(Colors::kScrollBarColor)
                              : m_settings.GetColor(Colors::kScrollGrab),
        scrollbar_rounding);
    m_stop_user_interaction = false;
    m_tpt->ComputePixelMapping();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    TimelineFocusManager::GetInstance().EvaluateFocusedLayer();
    if(m_loading_timer.IsExpired() && !m_timeline_selection->HasValidTimeRangeSelection())
    {
        m_data_provider.DataModel().GetAnalysis().SetAnalysisRange(m_tpt->GetVMinX(),
                                                                   m_tpt->GetVMaxX());
    }
}
void
TimelineView::RenderGraphPoints()
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGuiChildFlags flags = ImGuiChildFlags_None;

    if(ImGui::BeginChild("Main Trace", ImVec2(0, 0), flags))
    {
        RenderTraceView();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

void
TimelineView::HandleHistogramTouch()
{
    ImVec2 container_pos  = ImGui::GetWindowPos();
    ImVec2 container_size = ImGui::GetWindowSize();

    ImVec2 histogram_area_min = ImVec2(container_pos.x, container_pos.y);
    ImVec2 histogram_area_max = ImVec2(
        container_pos.x + m_sidebar_size + m_tpt->GetGraphSizeX(), container_pos.y + 100);

    bool is_mouse_in_graph =
        ImGui::IsMouseHoveringRect(histogram_area_min, histogram_area_max);

    ImGuiIO& io = ImGui::GetIO();

    // Histogram area: allow full interaction
    if(is_mouse_in_graph)
    {
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_can_drag_to_pan = true;
        }
    }
    if(ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        m_can_drag_to_pan = false;
    }

    // Handle Panning (but only if in Histogram area)
    if(m_can_drag_to_pan && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
       is_mouse_in_graph)
    {
        m_loading_timer.Restart();
        float drag = io.MouseDelta.x;
        float user_requested_move =
            static_cast<float>((drag / m_tpt->GetGraphSizeX()) * m_tpt->GetRangeX());

        m_tpt->SetViewTimeOffsetNs(m_tpt->GetViewTimeOffsetNs() + user_requested_move);
    }
}

void
TimelineView::HandleTopSurfaceTouch()
{
    ImVec2 container_pos = ImGui::GetWindowPos();

    // Define sidebar and graph areas
    ImVec2 sidebar_min = container_pos;
    ImVec2 sidebar_max = ImVec2(container_pos.x + m_sidebar_size,
                                container_pos.y + m_tpt->GetGraphSizeY());

    ImVec2 graph_area_min = ImVec2(container_pos.x + m_sidebar_size, container_pos.y);
    ImVec2 graph_area_max =
        ImVec2(container_pos.x + m_sidebar_size + m_tpt->GetGraphSizeX(),
               container_pos.y + m_tpt->GetGraphSizeY());
    // Top to bottom the graph area holds the track lanes, the time ruler, then
    // the scrollbar.
    const float lanes_max_y = graph_area_min.y + GetTrackViewportHeight();
    const float ruler_max_y = lanes_max_y + m_ruler_height;

    bool is_mouse_in_sidebar = ImGui::IsMouseHoveringRect(sidebar_min, sidebar_max);
    bool is_mouse_in_graph   = ImGui::IsMouseHoveringRect(graph_area_min, graph_area_max);

    ImGuiIO&               io         = ImGui::GetIO();
    HotkeyManager&         hk         = HotkeyManager::GetInstance();
    MeasurementController& measure    = *m_measurement;
    const float            zoom_speed = 0.1f;

    bool mouse_any = io.MouseDown[ImGuiMouseButton_Left] ||
                     io.MouseDown[ImGuiMouseButton_Right] ||
                     io.MouseDown[ImGuiMouseButton_Middle];

    double offset_ns = m_tpt->GetViewTimeOffsetNs();

    // Sidebar: scroll wheel pans vertically
    if(is_mouse_in_sidebar)
    {
        if(mouse_any && !m_pseudo_focus)
        {
            m_pseudo_focus = true;
        }

        float scroll_wheel = io.MouseWheel;
        if(scroll_wheel != 0.0f)
        {
            m_loading_timer.Restart();
            m_scroll_position_y =
                std::clamp(m_scroll_position_y - scroll_wheel * SCROLL_SPEED, 0.0f,
                           m_content_max_y_scroll);
        }
    }
    // Graph area: allow full interaction
    else if(is_mouse_in_graph)
    {
        if(mouse_any && !m_pseudo_focus)
        {
            m_pseudo_focus = true;
        }

        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const float press_y = io.MouseClickedPos[ImGuiMouseButton_Left].y;
            // A press on a widget over the graph, such as the description splitter
            // or a track's resize bar, belongs to that widget. ImGui marks any
            // press on window space as active too, so only hover tells them apart.
            if(ImGui::IsAnyItemHovered())
            {
                m_press_target = PressTarget::kNone;
            }
            else if(press_y < lanes_max_y)
            {
                m_press_target = PressTarget::kLanes;
            }
            else if(press_y < ruler_max_y)
            {
                m_press_target = PressTarget::kRuler;
            }
            else
            {
                m_press_target = PressTarget::kNone;
            }
        }

        // Measurement mode: ruler hover cursor, drag, and freehand click-to-place
        MeasurementController& fm_touch = measure;
        if(fm_touch.IsMeasurementMode())
        {
            constexpr float GRAB_RADIUS = 8.0f;
            ImVec2 mouse_pos = ImGui::GetMousePos();
            float  mouse_x   = mouse_pos.x - graph_area_min.x;

            auto drag_target_to_index = [](MeasurementRulerDragTarget target) {
                return (target == MeasurementRulerDragTarget::kStart) ? 0 : 1;
            };

            if(fm_touch.IsFreehandMode() &&
               fm_touch.GetMeasurementState() == MeasurementState::kComplete)
            {
                float rx[2] = {
                    static_cast<float>(m_tpt->RawTimeToPixel(fm_touch.GetEffectiveTimestamp(0))),
                    static_cast<float>(m_tpt->RawTimeToPixel(fm_touch.GetEffectiveTimestamp(1)))
                };

                bool hovering = std::abs(mouse_x - rx[0]) < GRAB_RADIUS ||
                                std::abs(mouse_x - rx[1]) < GRAB_RADIUS;
                if(hovering ||
                   m_dragging_measurement_ruler != MeasurementRulerDragTarget::kNone)
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

                if(ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    if(std::abs(mouse_x - rx[0]) < GRAB_RADIUS)
                        m_dragging_measurement_ruler = MeasurementRulerDragTarget::kStart;
                    else if(std::abs(mouse_x - rx[1]) < GRAB_RADIUS)
                        m_dragging_measurement_ruler = MeasurementRulerDragTarget::kEnd;
                    else
                        m_dragging_measurement_ruler = MeasurementRulerDragTarget::kNone;
                }

                if(m_dragging_measurement_ruler != MeasurementRulerDragTarget::kNone &&
                   ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f))
                {
                    double      mouse_time = m_tpt->PixelToTime(mouse_x) + m_tpt->GetMinX();
                    int         target_index = drag_target_to_index(m_dragging_measurement_ruler);
                    const auto& pt           = fm_touch.GetPoint(target_index);
                    double      base = pt.freehand
                                           ? pt.timestamp
                                           : (fm_touch.GetEdge(target_index) == MeasureEdge::kStart)
                                                 ? pt.timestamp
                                                 : pt.timestamp + pt.duration;
                    fm_touch.SetFreehandOffset(target_index, mouse_time - base);
                    TimelineFocusManager::GetInstance().RequestLayerFocus(Layer::kInteractiveLayer);
                }
            }

            if(!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                m_dragging_measurement_ruler = MeasurementRulerDragTarget::kNone;

            MeasurementState state = fm_touch.GetMeasurementState();
            if(fm_touch.IsFreehandMode() &&
               m_dragging_measurement_ruler == MeasurementRulerDragTarget::kNone &&
               ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
               (state == MeasurementState::kWaitingForFirst ||
                state == MeasurementState::kWaitingForSecond ||
                state == MeasurementState::kComplete))
            {
                // Clicking after a complete measurement resets and starts a new one,
                // matching event-anchored behavior in FlameTrackItem::DrawBox.
                if(state == MeasurementState::kComplete)
                {
                    m_timeline_selection->UnhighlightPersistentEvents();
                    fm_touch.ClearMeasurement();
                }
                float  clamped_x  = std::clamp(mouse_x, 0.0f, m_tpt->GetGraphSizeX());
                double click_time = m_tpt->PixelToTime(clamped_x) + m_tpt->GetMinX();
                fm_touch.SetFreehandMeasurementPoint(click_time);
                TimelineFocusManager::GetInstance().RequestLayerFocus(Layer::kInteractiveLayer);
            }
        }

        // A drag pans while the pan modifier is held and otherwise selects an
        // area. Measurement mode keeps plain drags for its own rulers.
        bool measurement_blocking =
            m_dragging_measurement_ruler != MeasurementRulerDragTarget::kNone;
        if(ImGui::IsMouseDragging(ImGuiMouseButton_Left, DRAG_START_THRESHOLD) &&
           m_press_target != PressTarget::kNone && !m_area_drag.active &&
           !m_can_drag_to_pan && !measurement_blocking)
        {
            if(hk.IsActionHeld(HotkeyActionId::kDragPan))
            {
                m_can_drag_to_pan = true;
            }
            else if(!measure.IsMeasurementMode() &&
                    TimelineFocusManager::GetInstance().GetFocusedLayer() == Layer::kNone)
            {
                BeginAreaDrag(graph_area_min.x, graph_area_min.y,
                              m_press_target == PressTarget::kLanes,
                              hk.IsActionHeld(HotkeyActionId::kMultiSelect));
            }
        }

        float scroll_wheel_h = io.MouseWheelH;
        float scroll_wheel   = io.MouseWheel;
        // Shift turns the vertical wheel into a horizontal pan.
        if(scroll_wheel != 0.0f && io.KeyShift && !io.KeyCtrl)
        {
            scroll_wheel_h += scroll_wheel;
            scroll_wheel = 0.0f;
        }

        // Enables horizontal scrolling using mouse.
        if(scroll_wheel_h != 0.0f)
        {
            // Keep calculation in double precision to avoid chunking when fully
            // zoomed in
            double move_amount = scroll_wheel_h * m_tpt->GetVWidth() * zoom_speed;
            offset_ns -= move_amount;
        }

        // The wheel scrolls the tracks; with Ctrl it zooms at the cursor.
        if(scroll_wheel != 0.0f)
        {
            m_loading_timer.Restart();
            if(io.KeyCtrl)
            {
                float mouse_x_in_graph = ImGui::GetMousePos().x - graph_area_min.x;
                float zoom_delta       = scroll_wheel > 0 ? zoom_speed : -zoom_speed;

                // Zoom at cursor position (handles everything internally)
                m_tpt->ZoomAtPixel(mouse_x_in_graph, zoom_delta);

                // Update offset from the transform
                offset_ns = m_tpt->GetViewTimeOffsetNs();
            }
            else
            {
                m_scroll_position_y =
                    std::clamp(m_scroll_position_y - scroll_wheel * SCROLL_SPEED, 0.0f,
                               m_content_max_y_scroll);
            }
        }
    }
    else if(mouse_any)
    {
        // mouse activity outside the graph area removes pseudo focus
        m_pseudo_focus = false;
    }

    // Only handle keyboard input if not typing in a text input and no item is active
    // and this view has focus
    if(m_pseudo_focus ||
       m_histogram_pseudo_focus && !io.WantTextInput && !ImGui::IsAnyItemActive())
    {
        float pan_speed_sped_up = 2;
        bool  is_speed_boost    = hk.IsActionHeld(HotkeyActionId::kSpeedBoost);

        float pan_speed = is_speed_boost ? pan_speed_sped_up : 1.0f;

        float region_moved_per_click_x = 0.01f * m_tpt->GetGraphSizeX();
        float region_moved_per_click_y = 0.01f * m_content_max_y_scroll;

        if(hk.WasActionTriggered(HotkeyActionId::kPanLeft))
        {
            offset_ns -=
                pan_speed * ((region_moved_per_click_x / m_tpt->GetGraphSizeX()) *
                             m_tpt->GetVWidth());
        }
        if(hk.WasActionTriggered(HotkeyActionId::kPanRight))
        {
            offset_ns -=
                pan_speed * ((-region_moved_per_click_x / m_tpt->GetGraphSizeX()) *
                             m_tpt->GetVWidth());
        }

        if(hk.WasActionTriggered(HotkeyActionId::kZoomIn))
        {
            // Get mouse position relative to graph area
            ImVec2 mouse_pos        = ImGui::GetMousePos();
            ImVec2 graph_pos        = graph_area_min;
            float  mouse_x_in_graph = mouse_pos.x - graph_pos.x;

            // Zoom in at cursor position (handles everything internally)
            m_tpt->ZoomAtPixel(mouse_x_in_graph, zoom_speed * pan_speed);

            // Update offset from the transform
            offset_ns = m_tpt->GetViewTimeOffsetNs();
        }
        if(hk.WasActionTriggered(HotkeyActionId::kZoomOut))
        {
            // Get mouse position relative to graph area
            ImVec2 mouse_pos        = ImGui::GetMousePos();
            ImVec2 graph_pos        = graph_area_min;
            float  mouse_x_in_graph = mouse_pos.x - graph_pos.x;

            // Zoom out at cursor position (handles everything internally)
            m_tpt->ZoomAtPixel(mouse_x_in_graph, -zoom_speed * pan_speed);

            // Update offset from the transform
            offset_ns = m_tpt->GetViewTimeOffsetNs();
        }

        if(hk.WasActionTriggered(HotkeyActionId::kScrollUp))
        {
            m_loading_timer.Restart();
            m_scroll_position_y =
                std::clamp(m_scroll_position_y - pan_speed * region_moved_per_click_y,
                           0.0f, m_content_max_y_scroll);
        }
        if(hk.WasActionTriggered(HotkeyActionId::kScrollDown))
        {
            m_loading_timer.Restart();
            m_scroll_position_y =
                std::clamp(m_scroll_position_y + pan_speed * region_moved_per_click_y,
                           0.0f, m_content_max_y_scroll);
        }
    }

    if(ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        // A click on the lanes that no layer claims clears the selection. The
        // layers claim it later this frame, so UpdatePointerDrags decides next frame.
        if(m_press_target == PressTarget::kLanes && !m_area_drag.active &&
           !m_can_drag_to_pan && is_mouse_in_graph && !measure.IsMeasurementMode() &&
           IsMouseReleasedWithDragCheck(ImGuiMouseButton_Left))
        {
            m_empty_click_frame = ImGui::GetFrameCount();
        }
        m_can_drag_to_pan = false;
        m_press_target    = PressTarget::kNone;
    }

    // Handle Panning (but only if in graph area)
    if(m_can_drag_to_pan && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
       is_mouse_in_graph)
    {
        m_loading_timer.Restart();
        float drag_y = io.MouseDelta.y;
        m_scroll_position_y =
            std::clamp(m_scroll_position_y - drag_y, 0.0f, m_content_max_y_scroll);
        float  drag       = io.MouseDelta.x;
        double view_width = (m_tpt->GetRangeX()) / m_tpt->GetZoom();

        // Keep calculation in double precision to avoid chunking when fully zoomed in
        double user_requested_move = (drag / m_tpt->GetGraphSizeX()) * view_width;

        offset_ns -= user_requested_move;
    }

    m_tpt->SetViewTimeOffsetNs(offset_ns);
}

void
TimelineView::UpdatePointerDrags()
{
    if(m_empty_click_frame >= 0 && ImGui::GetFrameCount() > m_empty_click_frame)
    {
        m_empty_click_frame = -1;
        if(TimelineFocusManager::GetInstance().GetFocusedLayer() == Layer::kNone &&
           !m_measurement->IsMeasurementMode())
        {
            ClearAllSelections();
        }
    }

    const bool mouse_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if(!mouse_down)
    {
        m_can_drag_to_pan = false;
        m_press_target    = PressTarget::kNone;
    }

    if(!m_area_drag.active)
    {
        return;
    }

    const ImVec2 lanes_min =
        ImVec2(ImGui::GetWindowPos().x + m_sidebar_size, ImGui::GetWindowPos().y);
    const ImVec2 mouse_pos = ImGui::GetMousePos();
    m_area_drag.current_y  = ContentYAt(mouse_pos.y, lanes_min.y);
    if(mouse_down)
    {
        // Keeps event clicks and tooltips from firing under the drag.
        TimelineFocusManager::GetInstance().RequestLayerFocus(Layer::kInteractiveLayer);
        m_highlighted_region.second =
            CalculateHighlightTimeWithShimmy(mouse_pos.x, lanes_min.x);
    }
    else
    {
        const float release_x =
            std::clamp(mouse_pos.x - lanes_min.x, 0.0f, m_tpt->GetGraphSizeX());
        m_highlighted_region.second =
            std::clamp(m_tpt->PixelToTime(release_x), 0.0, m_tpt->GetRangeX());
        FinishAreaDrag();
    }
}

ViewCoords
TimelineView::GetViewCoords() const
{
    return { m_scroll_position_y, m_tpt->GetZoom(), m_tpt->GetVMinX(),
             m_tpt->GetVMaxX() };
}

std::shared_ptr<TimePixelTransform>
TimelineView::GetTransform() const
{
    return m_tpt;
}

float
TimelineView::GetTotalTrackHeight() const
{
    return m_track_height_sum;
}

float
TimelineView::GetTrackViewportHeight() const
{
    return m_tpt->GetGraphSizeY() - m_ruler_height - ARTIFICIAL_SCROLLBAR_HEIGHT;
}

void
TimelineView::GetVisibleTrackFractions(float& start_fraction, float& end_fraction) const
{
    start_fraction = 0.0f;
    end_fraction   = 1.0f;

    if(!m_tracks || m_tracks->empty()) return;

    // Count displayed tracks and find visible range
    int   displayed_count = 0;
    float first_visible   = -1.0f;
    float last_visible    = -1.0f;
    float view_top        = static_cast<float>(m_scroll_position_y);
    float view_bottom     = view_top + GetTrackViewportHeight();
    float cumulative_y    = 0.0f;

    for(int i = 0; i < static_cast<int>(m_tracks->size()); i++)
    {
        const auto& track = (*m_tracks)[i];
        if(!track || !track->IsDisplayed()) continue;

        float track_height = track->GetTrackHeight();
        float track_top    = cumulative_y;
        float track_bottom = cumulative_y + track_height;

        // Check if this track overlaps with the viewport
        if(track_bottom > view_top && track_top < view_bottom)
        {
            // Calculate fractional visibility within this track
            float visible_top    = std::max(track_top, view_top);
            float visible_bottom = std::min(track_bottom, view_bottom);

            if(first_visible < 0.0f)
            {
                // First visible track - include partial
                float partial = (visible_top - track_top) / track_height;
                first_visible = static_cast<float>(displayed_count) + partial;
            }
            // Update last visible with partial coverage
            float partial = (visible_bottom - track_top) / track_height;
            last_visible  = static_cast<float>(displayed_count) + partial;
        }

        cumulative_y += track_height;
        displayed_count++;
    }

    if(displayed_count > 0 && first_visible >= 0.0f)
    {
        start_fraction = first_visible / static_cast<float>(displayed_count);
        end_fraction   = last_visible / static_cast<float>(displayed_count);
    }
}

TimelineArrow&
TimelineView::GetArrowLayer()
{
    return m_arrow_layer;
}

void
TimelineView::UpdateMaxMetaAreaSize(bool update_tracks)
{
    m_max_meta_scale_area_size = 0.0f;
    for(TrackItem* track : (*m_tracks))
    {
        if(track)
        {
            if(update_tracks)
            {
                track->UpdateMaxMetaScaleAreaSize();
            }
            m_max_meta_scale_area_size = std::max(track->GetMaxMetaAreaScaleWidth(),
                                                  m_max_meta_scale_area_size);
        }
    }
}

TimelineViewProjectSettings::TimelineViewProjectSettings(const std::string& project_id,
                                                         TimelineView&      timeline_view)
: ProjectSetting(project_id)
, m_timeline_view(timeline_view)
{}

TimelineViewProjectSettings::~TimelineViewProjectSettings() {}

void
TimelineViewProjectSettings::ToJson()
{
    // Persist the remembered custom order (reusing the track "order" key) and the
    // active sort mode. The custom order is the only ordering that can't be derived
    // at load; default and topology are recomputed.
    const std::vector<uint64_t>& custom = m_timeline_view.m_custom_order;
    for(size_t i = 0; i < custom.size(); i++)
    {
        m_settings_json[JSON_KEY_GROUP_TIMELINE][JSON_KEY_TIMELINE_TRACK_ORDER][i] =
            custom[i];
    }
    m_settings_json[JSON_KEY_GROUP_TIMELINE][JSON_KEY_TIMELINE_SORT_MODE] =
        static_cast<int>(m_timeline_view.m_sort_mode);
}

bool
TimelineViewProjectSettings::Valid() const
{
    jt::Json& node =
        m_settings_json[JSON_KEY_GROUP_TIMELINE][JSON_KEY_TIMELINE_TRACK_ORDER];
    if(!node.isArray())
    {
        return false;
    }
    std::vector<jt::Json>& order = node.getArray();
    if(order.size() != m_timeline_view.m_tracks->size())
    {
        return false;
    }
    // Require a real permutation (every id known, no duplicates) so the apply path
    // can trust the stored order without re-checking it.
    const TimelineModel& tlm =
        m_timeline_view.m_data_provider.DataModel().GetTimeline();
    std::unordered_set<uint64_t> seen;
    for(jt::Json& id : order)
    {
        if(!id.isLong())
        {
            return false;
        }
        const uint64_t track_id = static_cast<uint64_t>(id.getLong());
        if(!tlm.GetTrack(track_id) || !seen.insert(track_id).second)
        {
            return false;
        }
    }
    return true;
}

bool
TimelineViewProjectSettings::HasSortSettings() const
{
    return m_settings_json[JSON_KEY_GROUP_TIMELINE][JSON_KEY_TIMELINE_SORT_MODE].isLong();
}

int
TimelineViewProjectSettings::SortMode() const
{
    return static_cast<int>(
        m_settings_json[JSON_KEY_GROUP_TIMELINE][JSON_KEY_TIMELINE_SORT_MODE].getLong());
}

std::vector<uint64_t>
TimelineViewProjectSettings::CustomOrder() const
{
    std::vector<uint64_t> order;
    jt::Json&             node =
        m_settings_json[JSON_KEY_GROUP_TIMELINE][JSON_KEY_TIMELINE_TRACK_ORDER];
    if(node.isArray())
    {
        for(jt::Json& id : node.getArray())
        {
            if(id.isLong())
            {
                order.push_back(static_cast<uint64_t>(id.getLong()));
            }
        }
    }
    return order;
}

LoadingTimer::LoadingTimer(uint64_t delay)
: m_timer(0)
, m_started(false)
, m_delay(std::chrono::milliseconds(delay))
{}

void
LoadingTimer::Start()
{
    m_started   = true;
    m_last_tick = std::chrono::steady_clock::now();
}

bool
LoadingTimer::IsExpired()
{
    if(m_started)
        return (m_timer >= m_delay);
    else
        return false;
}

void
LoadingTimer::Restart()
{
    m_timer     = std::chrono::milliseconds(0);
    m_last_tick = std::chrono::steady_clock::now();
}

void
LoadingTimer::Tick()
{
    if(!m_started) return;

    if(m_timer < m_delay)
    {
        auto now = std::chrono::steady_clock::now();
        m_timer +=
            std::chrono::duration_cast<std::chrono::milliseconds>(now - m_last_tick);
        m_last_tick = now;
    }
}

}  // namespace View
}  // namespace RocProfVis
