// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once
#include <chrono>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace RocProfVis
{
namespace View
{

struct HighlightInfo
{
    std::chrono::steady_clock::time_point start_time;
    uint64_t                              track_id   = 0;
    bool                                  persistent = false;
};

}  // namespace View
}  // namespace RocProfVis

namespace RocProfVis
{
namespace View
{

class DataProvider;
class TrackItem;

class TimelineSelection
{
public:
    TimelineSelection(DataProvider& dp);
    ~TimelineSelection();

    void SelectTrack(TrackItem& track);
    void UnselectTrack(TrackItem& track);
    void ToggleSelectTrack(TrackItem& track);
    /*
     * File Explorer click rules. row_order is the clicked view's rows, top to
     * bottom. Click selects only this track and Ctrl toggles it; both make it
     * the anchor. Shift selects the rows from the anchor through this track,
     * and Ctrl+Shift adds them to the selection.
     */
    void ClickTrack(TrackItem& track, const std::vector<uint64_t>& row_order, bool ctrl,
                    bool shift);
    // Selects exactly these tracks.
    void SetSelectedTracks(const std::vector<uint64_t>& track_ids);
    void UnselectAllTracks();
    bool GetSelectedTracks(std::vector<uint64_t>& track_ids) const;
    bool HasSelectedTracks() const;
    bool IsTrackSelected(TrackItem& track) const;

    void SelectTimeRange(double start_ts, double end_ts);
    bool GetSelectedTimeRange(double& start_ts_out, double& end_ts_out) const;
    void ClearTimeRange();
    bool HasValidTimeRangeSelection() const;

    void SelectTrackEvent(uint64_t track_id, uint64_t event_id);
    void UnselectTrackEvent(uint64_t track_id, uint64_t event_id);
    bool GetSelectedEvents(std::vector<uint64_t>& event_ids) const;
    // The most recently selected event that is still selected.
    bool GetLastSelectedEvent(uint64_t& track_id_out, uint64_t& event_id_out) const;
    bool EventSelected(uint64_t event_id) const;
    void UnselectAllEvents();
    bool HasSelectedEvents() const;
    bool GetSelectedEventsTimeRange(double& start_ts_out, double& end_ts_out) const;

    void NavigateToEvent(uint64_t track_id, uint64_t event_uuid, double start_ns,
                         double duration_ns);
    void HighlightTrackEvent(uint64_t track_id, uint64_t event_id);
    void HighlightTrackEventPersistent(uint64_t track_id, uint64_t event_id);
    void     UnhighlightTrackEvent(uint64_t track_id, uint64_t event_id);
    bool     EventHighlighted(uint64_t event_id) const;
    void     UnhighlightAllEvents();
    void     UnhighlightPersistentEvents();
    bool     HasHighlightedEvents() const;
    void     UpdateHighlightTimer();
    uint64_t GetLastHighlightedEventId() const;
    double   GetHighlightElapsedSeconds() const;
    double   GetHighlightElapsedSeconds(uint64_t event_id) const;
    bool     IsHighlightPersistent(uint64_t event_id) const;

    static constexpr double INVALID_SELECTION_TIME =
        std::numeric_limits<double>::lowest();
    static constexpr uint64_t INVALID_SELECTION_ID = std::numeric_limits<uint64_t>::max();

private:
    /*
     * Notifies event manager if selections have changed.
     */
    void SendEventSelectionChanged(uint64_t event_id, uint64_t track_id, bool selected,
                                   bool all = false);
    void SendEventHighlightChanged(uint64_t event_id, uint64_t track_id, bool highlighted,
                                   bool all = false);
    void SendTrackSelectionChanged(uint64_t track_id, bool selected);
    void SendTimeRangeChanged(double start_ts, double end_ts);
    // Records event_id as the most recently selected event.
    void NoteSelectedEvent(uint64_t event_id);

    DataProvider& m_data_provider;

    std::unordered_set<uint64_t> m_selected_track_ids;
    double                       m_selected_range_start;
    double                       m_selected_range_end;

    // Selected event id -> owning track id.
    std::unordered_map<uint64_t, uint64_t>      m_selected_events;
    // Selection order, oldest first. The back is the navigation anchor.
    std::vector<uint64_t>                       m_selected_event_order;
    std::unordered_map<uint64_t, HighlightInfo> m_highlighted_events;

    static constexpr double HIGHLIGHT_TIMEOUT_S = 10.0;
    uint64_t                m_last_highlighted_event_id;
    uint64_t                m_last_selected_event_id;
    uint64_t                m_range_anchor_id;
};

}  // namespace View
}  // namespace RocProfVis
