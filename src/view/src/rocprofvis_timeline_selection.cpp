// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_timeline_selection.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_event_manager.h"
#include "rocprofvis_render_scheduler.h"
#include "rocprofvis_track_item.h"
#include "rocprofvis_utils.h"
#include "spdlog/spdlog.h"
#include <algorithm>
#include <cstddef>

namespace RocProfVis
{
namespace View
{

TimelineSelection::TimelineSelection(DataProvider& dp)
: m_selected_range_start(INVALID_SELECTION_TIME)
, m_selected_range_end(INVALID_SELECTION_TIME)
, m_data_provider(dp)
, m_last_highlighted_event_id(INVALID_SELECTION_ID)
, m_last_selected_event_id(INVALID_SELECTION_ID)
, m_range_anchor_id(INVALID_SELECTION_ID)
{}

TimelineSelection::~TimelineSelection() {}

void
TimelineSelection::SelectTrack(TrackItem& track)
{
    if(!IsTrackSelected(track))
    {
        m_selected_track_ids.insert(track.GetID());
        SendTrackSelectionChanged(track.GetID(), true);
    }
}

void
TimelineSelection::UnselectTrack(TrackItem& track)
{
    if(IsTrackSelected(track))
    {
        m_selected_track_ids.erase(track.GetID());
        SendTrackSelectionChanged(track.GetID(), false);
    }
}

void
TimelineSelection::UnselectAllTracks()
{
    m_selected_track_ids.clear();
    m_range_anchor_id = INVALID_SELECTION_ID;
    SendTrackSelectionChanged(INVALID_SELECTION_ID, false);
}

void
TimelineSelection::ToggleSelectTrack(TrackItem& track)
{
    if(IsTrackSelected(track))
    {
        UnselectTrack(track);
    }
    else
    {
        SelectTrack(track);
    }
}

void
TimelineSelection::ClickTrack(TrackItem& track, const std::vector<uint64_t>& row_order,
                              bool ctrl, bool shift)
{
    const uint64_t track_id = track.GetID();
    if(shift && m_range_anchor_id != INVALID_SELECTION_ID)
    {
        auto first = std::find(row_order.begin(), row_order.end(), m_range_anchor_id);
        auto last  = std::find(row_order.begin(), row_order.end(), track_id);
        if(first != row_order.end() && last != row_order.end())
        {
            if(last < first)
            {
                std::swap(first, last);
            }
            std::vector<uint64_t> span(first, last + 1);
            if(ctrl)
            {
                GetSelectedTracks(span);
            }
            SetSelectedTracks(span);
            return;
        }
    }

    if(ctrl)
    {
        ToggleSelectTrack(track);
    }
    else
    {
        SetSelectedTracks({ track_id });
    }
    m_range_anchor_id = track_id;
}

void
TimelineSelection::SetSelectedTracks(const std::vector<uint64_t>& track_ids)
{
    // The same per-track events a single click sends. Listeners only flag a
    // refresh per event, so selecting many tracks still refreshes once.
    const std::unordered_set<uint64_t> next(track_ids.begin(), track_ids.end());
    std::vector<uint64_t>              removed;
    for(uint64_t id : m_selected_track_ids)
    {
        if(next.count(id) == 0)
        {
            removed.push_back(id);
        }
    }
    for(uint64_t id : removed)
    {
        m_selected_track_ids.erase(id);
        SendTrackSelectionChanged(id, false);
    }
    for(uint64_t id : track_ids)
    {
        if(m_selected_track_ids.insert(id).second)
        {
            SendTrackSelectionChanged(id, true);
        }
    }
}

bool
TimelineSelection::GetSelectedTracks(std::vector<uint64_t>& track_ids) const
{
    if(m_selected_track_ids.empty())
    {
        return false;
    }

    track_ids.insert(track_ids.end(), m_selected_track_ids.begin(),
                     m_selected_track_ids.end());
    return true;
}

bool
TimelineSelection::HasSelectedTracks() const
{
    return !m_selected_track_ids.empty();
}

bool
TimelineSelection::IsTrackSelected(TrackItem& track) const
{
    return m_selected_track_ids.count(track.GetID()) > 0;
}

void
TimelineSelection::SelectTimeRange(double start_ts, double end_ts)
{
    if(start_ts != m_selected_range_start || end_ts != m_selected_range_end)
    {
        m_selected_range_start = start_ts;
        m_selected_range_end   = end_ts;
        SendTimeRangeChanged(m_selected_range_start, m_selected_range_end);
    }
}

bool
TimelineSelection::GetSelectedTimeRange(double& start_ts_out, double& end_ts_out) const
{
    if(!HasValidTimeRangeSelection())
    {
        return false;  // No valid selection
    }

    start_ts_out = m_selected_range_start;
    end_ts_out   = m_selected_range_end;
    return true;
}

void
TimelineSelection::ClearTimeRange()
{
    m_selected_range_start = TimelineSelection::INVALID_SELECTION_TIME;
    m_selected_range_end   = TimelineSelection::INVALID_SELECTION_TIME;
    SendTimeRangeChanged(m_selected_range_start, m_selected_range_end);
}

bool
TimelineSelection::HasValidTimeRangeSelection() const
{
    return m_selected_range_start != TimelineSelection::INVALID_SELECTION_TIME ||
           m_selected_range_end != TimelineSelection::INVALID_SELECTION_TIME;
}

void
TimelineSelection::NoteSelectedEvent(uint64_t event_id)
{
    for(size_t i = 0; i < m_selected_event_order.size(); ++i)
    {
        if(m_selected_event_order[i] == event_id)
        {
            m_selected_event_order.erase(m_selected_event_order.begin() +
                                         static_cast<std::ptrdiff_t>(i));
            break;
        }
    }
    m_selected_event_order.push_back(event_id);
    m_last_selected_event_id = event_id;
}

void
TimelineSelection::SelectTrackEvent(uint64_t track_id, uint64_t event_id)
{
    if(m_selected_events.count(event_id) == 0)
    {
        m_selected_events[event_id] = track_id;
        SendEventSelectionChanged(event_id, track_id, true);
    }
    NoteSelectedEvent(event_id);
}

void
TimelineSelection::UnselectTrackEvent(uint64_t track_id, uint64_t event_id)
{
    if(m_selected_events.count(event_id) > 0)
    {
        m_selected_events.erase(event_id);
        SendEventSelectionChanged(event_id, track_id, false);
    }
    for(size_t i = 0; i < m_selected_event_order.size();)
    {
        if(m_selected_event_order[i] == event_id)
        {
            m_selected_event_order.erase(m_selected_event_order.begin() +
                                         static_cast<std::ptrdiff_t>(i));
        }
        else
        {
            ++i;
        }
    }
    // The anchor follows the most recently selected event that is still selected.
    m_last_selected_event_id = m_selected_event_order.empty()
                                   ? INVALID_SELECTION_ID
                                   : m_selected_event_order.back();
}

bool
TimelineSelection::GetSelectedEvents(std::vector<uint64_t>& event_ids) const
{
    if(m_selected_events.empty())
    {
        return false;
    }

    for(const auto& [event_id, track_id] : m_selected_events)
    {
        event_ids.push_back(event_id);
    }
    return true;
}

bool
TimelineSelection::GetLastSelectedEvent(uint64_t& track_id_out,
                                        uint64_t& event_id_out) const
{
    auto it = m_selected_events.find(m_last_selected_event_id);
    if(it == m_selected_events.end())
    {
        return false;
    }
    event_id_out = it->first;
    track_id_out = it->second;
    return true;
}

bool
TimelineSelection::EventSelected(uint64_t event_id) const
{
    return m_selected_events.count(event_id) > 0;
}

void
TimelineSelection::UnselectAllEvents()
{
    m_selected_events.clear();
    m_selected_event_order.clear();
    m_last_selected_event_id = INVALID_SELECTION_ID;
    SendEventSelectionChanged(INVALID_SELECTION_ID, INVALID_SELECTION_ID, false, true);
}

bool
TimelineSelection::GetSelectedEventsTimeRange(double& start_ts_out, double& end_ts_out) const
{
    std::vector<uint64_t> event_ids;
    GetSelectedEvents(event_ids);
    return m_data_provider.DataModel().GetEvents().GetEventTimeRange(event_ids, start_ts_out,
                                                                     end_ts_out);
}

void
TimelineSelection::SendEventSelectionChanged(uint64_t event_id, uint64_t track_id,
                                             bool selected, bool all)
{
    EventManager::GetInstance()->AddEvent(std::make_shared<EventSelectionChangedEvent>(
        event_id, track_id, selected, m_data_provider.GetTraceFilePath(), all));
}

void
TimelineSelection::SendTrackSelectionChanged(uint64_t track_id, bool selected)
{
    EventManager::GetInstance()->AddEvent(std::make_shared<TrackSelectionChangedEvent>(
        track_id, selected, m_data_provider.GetTraceFilePath()));
}

void
TimelineSelection::SendTimeRangeChanged(double start_ts, double end_ts)
{
    EventManager::GetInstance()->AddEvent(
        std::make_shared<TimeRangeSelectionChangedEvent>(
            start_ts, end_ts, m_data_provider.GetTraceFilePath()));
}

bool
TimelineSelection::HasSelectedEvents() const
{
    return !m_selected_events.empty();
}

void
TimelineSelection::NavigateToEvent(uint64_t track_id, uint64_t event_uuid,
                                   double start_ns, double duration_ns)
{
    ViewRangeNS view_range = calculate_adaptive_view_range(start_ns, duration_ns);

    EventManager::GetInstance()->AddEvent(std::make_shared<ScrollToTrackEvent>(
        static_cast<int>(RocEvents::kHandleUserGraphNavigationEvent), track_id,
        m_data_provider.GetTraceFilePath()));
    EventManager::GetInstance()->AddEvent(std::make_shared<RangeEvent>(
        static_cast<int>(RocEvents::kSetViewRange), view_range.start_ns, view_range.end_ns,
        m_data_provider.GetTraceFilePath()));

    if(event_uuid != INVALID_SELECTION_ID)
    {
        HighlightTrackEvent(track_id, event_uuid);
    }
}

void
TimelineSelection::HighlightTrackEvent(uint64_t track_id, uint64_t event_id)
{
    bool is_new = m_highlighted_events.count(event_id) == 0;
    m_highlighted_events[event_id] = { std::chrono::steady_clock::now(), track_id, false };
    if(is_new)
        SendEventHighlightChanged(event_id, track_id, true);
    m_last_highlighted_event_id = event_id;
}

void
TimelineSelection::HighlightTrackEventPersistent(uint64_t track_id, uint64_t event_id)
{
    bool is_new = m_highlighted_events.count(event_id) == 0;
    m_highlighted_events[event_id] = { std::chrono::steady_clock::now(), track_id, true };
    if(is_new)
        SendEventHighlightChanged(event_id, track_id, true);
    m_last_highlighted_event_id = event_id;
}

void
TimelineSelection::UnhighlightTrackEvent(uint64_t track_id, uint64_t event_id)
{
    if(m_highlighted_events.count(event_id) > 0)
    {
        m_highlighted_events.erase(event_id);
        SendEventHighlightChanged(event_id, track_id, false);
    }
}

bool
TimelineSelection::EventHighlighted(uint64_t event_id) const
{
    return m_highlighted_events.count(event_id) > 0;
}

void
TimelineSelection::UnhighlightAllEvents()
{
    m_highlighted_events.clear();
    m_last_highlighted_event_id = INVALID_SELECTION_ID;
    SendEventHighlightChanged(INVALID_SELECTION_ID, INVALID_SELECTION_ID, false, true);
}

void
TimelineSelection::UnhighlightPersistentEvents()
{
    for(auto it = m_highlighted_events.begin(); it != m_highlighted_events.end();)
    {
        if(it->second.persistent)
        {
            SendEventHighlightChanged(it->first, it->second.track_id, false);
            it = m_highlighted_events.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

bool
TimelineSelection::HasHighlightedEvents() const
{
    return !m_highlighted_events.empty();
}

uint64_t
TimelineSelection::GetLastHighlightedEventId() const
{
    return m_last_highlighted_event_id;
}

double
TimelineSelection::GetHighlightElapsedSeconds() const
{
    auto it = m_highlighted_events.find(m_last_highlighted_event_id);
    if(it == m_highlighted_events.end())
        return 0.0;
    auto elapsed = std::chrono::steady_clock::now() - it->second.start_time;
    return std::chrono::duration<double>(elapsed).count();
}

double
TimelineSelection::GetHighlightElapsedSeconds(uint64_t event_id) const
{
    auto it = m_highlighted_events.find(event_id);
    if(it == m_highlighted_events.end())
        return 0.0;
    auto elapsed = std::chrono::steady_clock::now() - it->second.start_time;
    return std::chrono::duration<double>(elapsed).count();
}

bool
TimelineSelection::IsHighlightPersistent(uint64_t event_id) const
{
    auto it = m_highlighted_events.find(event_id);
    if(it == m_highlighted_events.end())
        return false;
    return it->second.persistent;
}

void
TimelineSelection::UpdateHighlightTimer()
{
    auto now                  = std::chrono::steady_clock::now();
    bool has_active_transient = false;
    for(auto it = m_highlighted_events.begin(); it != m_highlighted_events.end();)
    {
        if(it->second.persistent)
        {
            ++it;
            continue;
        }
        double elapsed_s = std::chrono::duration<double>(now - it->second.start_time).count();
        if(elapsed_s >= HIGHLIGHT_TIMEOUT_S)
        {
            SendEventHighlightChanged(it->first, it->second.track_id, false);
            it = m_highlighted_events.erase(it);
        }
        else
        {
            has_active_transient = true;
            ++it;
        }
    }

    // A transient highlight pulses every frame; keep rendering while it lasts.
    if(has_active_transient)
    {
        RenderScheduler::GetInstance().RequestRender();
    }
}

void
TimelineSelection::SendEventHighlightChanged(uint64_t event_id, uint64_t track_id,
                                              bool highlighted, bool all)
{
    EventManager::GetInstance()->AddEvent(std::make_shared<EventHighlightChangedEvent>(
        event_id, track_id, highlighted, m_data_provider.GetTraceFilePath(), all));
}

}  // namespace View
}  // namespace RocProfVis
