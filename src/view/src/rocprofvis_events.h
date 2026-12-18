// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once
#include "rocprofvis_controller_enums.h"
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>
namespace RocProfVis
{
namespace View
{

enum class RocEvents
{
    kInvalidEvent = -1,
    kNewTrackData,
    kNewTableData,
    kTabClosed,
    kTabSelected,
    kTimelineTrackSelectionChanged,
    kTimelineTimeRangeChanged,
    kTimelineEventSelectionChanged,
    kTimelineEventHighlightChanged,
    kHandleUserGraphNavigationEvent,
    kTrackMetadataChanged,
    kTrackVisibilityChanged,
    kFontSizeChanged,
    kSetViewRange,
    kGoToTimelineSpot,
    kTimeFormatChanged,
    kRequestProgressUpdate,
    kSummaryComplete,
    kScriptExecuteComplete,
    kProfilerStatusChanged,
    kRemoteStatusChanged,
    kRevealTrackInTopology,
    kComputeWorkloadSelectionChanged,
    kComputeKernelSelectionChanged,
    kComputeMetricsFetched,
    kComputeShowMetricInKernelDetails,
    kThemeChanged,
    // RangeEvent: zoom the timeline so [start, end] fills most of the view.
    kFocusTimelineRange,
    // Base RocEvent: the user picked an event on the timeline; show its details.
    kRevealEventDetails,
};

enum class RocEventType
{
    kRocEvent,
    kTrackDataEvent,
    kTableDataEvent,
    kTabEvent,
    kTimelineTrackSelectionChangedEvent,
    kTimelineTimeRangeChangedEvent,
    kTimelineEventSelectionChangedEvent,
    kTimelineEventHighlightChangedEvent,
    kScrollToTrackEvent,
    kRangeEvent,
    kNavigationEvent,
    kRequestProgressUpdateEvent,
    kSummaryEvent,
    kScriptExecuteCompleteEvent,
    kProfilerStatusEvent,
    kRemoteStatusEvent,
    kComputeSelectionChangedEvent,
    kComputeMetricsFetchedEvent,
    kComputeAddMetricToKernelDetailsEvent,
};

class RocEvent
{
public:
    RocEvent();
    RocEvent(int event_id);
    RocEvent(int event_id, const std::string& src_id);
    virtual ~RocEvent();

    /**
     * @brief Get the event ID, see the RocEvents enum for standard event IDs.
     * @return int Event ID
     */
    int GetId() const;

    /**
     * @brief Set the event ID
     * @param id Event ID
     */
    void SetId(int id);

    /**
     * @brief Get the event type, see the RocEventType enum for standard event types.
     *        Use this to determine the actual derived type of the event object.
     * @return RocEventType Event Type
     */
    RocEventType GetType() const;

    /**
     * @brief Set whether the event can propagate to other listeners.
     *        If set to false, the event will not be propagated further.
     * @param allow True to allow propagation, false to stop propagation.
     */
    void SetAllowPropagate(bool allow);

    /**
     * @brief Stop the propagation of the event to other listeners.
     */
    void StopPropagation();

    /**
     * @brief Check if the event can propagate to other listeners.
     * @return true if the event can propagate, false otherwise.
     */
    bool CanPropagate() const;

    /**
     * @brief Set the source ID of the event.
     *        Set this so that event listeners can filter events based on source.
     * @param source_id Source ID
     */
    void SetSourceId(const std::string& source_id);

    /**
     * @brief Get the source ID of the event.
     * @return std::string Source ID
     */
    const std::string GetSourceId() const;

protected:
    void SetType(RocEventType type);

    int          m_event_id;
    RocEventType m_event_type;
    std::string  m_source_id;

private:
    bool m_allow_propagate;
};


class NavigationEvent : public RocEvent
{
public:
    // For a valid track_id, y_position is relative to that track's top;
    // otherwise it is an absolute content-space Y.
    NavigationEvent(double v_min, double v_max, double y_position, bool center,
                    uint64_t track_id = std::numeric_limits<uint64_t>::max());

    double   GetVMin() const;
    double   GetVMax() const;
    double   GetYPosition() const;
    bool     GetCenter() const;
    uint64_t GetTrackId() const;

private:
    double   m_v_min;
    double   m_v_max;
    double   m_y_position;
    bool     m_center;
    uint64_t m_track_id;
};

class TrackDataEvent : public RocEvent
{
public:
    TrackDataEvent(int event_id, uint64_t track_id, const std::string& source_id,
                   uint64_t request_id, uint64_t response_code);
    uint64_t           GetTrackID() const;
    uint64_t           GetRequestID() const;
    uint64_t           GetResponseCode() const;

private:
    uint64_t    m_track_id;
    uint64_t    m_request_id;
    uint64_t    m_response_code;
};

class TableDataEvent : public RocEvent
{
public:
    TableDataEvent(const std::string& source_id, uint64_t request_id, uint64_t response_code,
                   const std::string& error_message);
    uint64_t           GetRequestID() const;
    uint64_t           GetResponseCode() const;
    // Message the backend left for the user, such as an invalid filter. Can be set
    // on a successful response.
    const std::string& GetErrorMessage() const;

private:
    uint64_t    m_request_id;
    uint64_t    m_response_code;
    std::string m_error_message;
};

class ScrollToTrackEvent : public RocEvent
{
public:
    ScrollToTrackEvent(int event_id, const uint64_t& track_id,
                       const std::string& source_id);
    const uint64_t     GetTrackID() const;

private:
    uint64_t    m_track_id;
};

class ComputeSelectionChangedEvent : public RocEvent
{
public:
    ComputeSelectionChangedEvent(int event_id, uint32_t id, const std::string& source_id);
    uint32_t GetId() const;

private:
    uint32_t m_id;
};

class ComputeMetricsFetchedEvent : public RocEvent
{
public:
    ComputeMetricsFetchedEvent(const uint64_t client_id,
                               const std::string& source_id);
    uint64_t GetClientId() const;

private:
    uint64_t m_client_id;
};

class ComputeAddMetricToKernelDetailsEvent : public RocEvent
{
public:
    ComputeAddMetricToKernelDetailsEvent(uint32_t category_id, uint32_t table_id, uint32_t entry_id,
                                         const std::string& value_name, const std::string& source_id);
    uint32_t GetCategoryId() const;
    uint32_t GetTableId() const;
    uint32_t GetEntryId() const;
    const std::string& GetValueName() const;

private:
    uint32_t m_category_id;
    uint32_t m_table_id;
    uint32_t m_entry_id;
    std::string  m_value_name;
};

class TabEvent : public RocEvent
{
public:
    TabEvent(int event_id, const std::string& tab_id, const std::string& source_id);
    const std::string& GetTabId() const;

private:
    std::string m_tab_id;
};

class TrackSelectionChangedEvent : public RocEvent
{
public:
    TrackSelectionChangedEvent(uint64_t track_id, bool selected, const std::string& source_id);
    uint64_t GetTrackID() const;
    bool     TrackSelected() const;

private:
    uint64_t m_track_id;
    bool     m_selected;
};

class TimeRangeSelectionChangedEvent : public RocEvent
{
public:
    TimeRangeSelectionChangedEvent(double start_ns, double end_ns,
                                  const std::string& source_id);
    double GetStartNs() const;
    double GetEndNs() const;

private:
    double m_start_ns;
    double m_end_ns;
};

class EventSelectionChangedEvent : public RocEvent
{
public:
    EventSelectionChangedEvent(uint64_t event_id, uint64_t track_id, bool selected,
                               const std::string& source_id, bool batch = false);
    uint64_t           GetEventID() const;
    uint64_t           GetEventTrackID() const;
    bool               EventSelected() const;
    bool               IsBatch() const;
    
private:
    uint64_t    m_event_id;
    uint64_t    m_event_track_id;
    bool        m_selected;
    bool        m_is_batch;
};

class EventHighlightChangedEvent : public RocEvent
{
public:
    EventHighlightChangedEvent(uint64_t event_id, uint64_t track_id, bool highlighted,
                               const std::string& source_id, bool batch = false);
    uint64_t GetEventID() const;
    uint64_t GetEventTrackID() const;
    bool     EventHighlighted() const;
    bool     IsBatch() const;

private:
    uint64_t m_event_id;
    uint64_t m_event_track_id;
    bool     m_highlighted;
    bool     m_is_batch;
};

class RangeEvent : public RocEvent
{
public:
    RangeEvent(int event_id, double start_ns, double end_ns,
                      const std::string& source_id);
    double             GetStartNs() const;
    double             GetEndNs() const;

private:
    double      m_start_ns;
    double      m_end_ns;
};

enum class RequestType;

class RequestProgressUpdateEvent : public RocEvent
{
public:
    RequestProgressUpdateEvent(uint64_t request_id, RequestType request_type,
                               uint64_t progress_percent, const std::string& message,
                               const std::string& source_id);
    uint64_t           GetRequestID() const;
    RequestType        GetRequestType() const;
    uint64_t           GetProgressPercent() const;
    const std::string  GetMessage() const;

private:
    uint64_t    m_request_id;
    RequestType m_request_type;
    uint64_t    m_progress_percent;
    std::string m_message;
};

// A summary request finished on one trace. The source id is that trace's path.
// Succeeded() is false for an error and for a cancel; neither writes the summary.
class SummaryEvent : public RocEvent
{
public:
    SummaryEvent(const std::string& trace_path, bool success);
    bool Succeeded() const;

private:
    bool m_success;
};

class ScriptExecuteCompleteEvent : public RocEvent
{
public:
    ScriptExecuteCompleteEvent(bool success, const std::string& text,
                               const std::string& error, const std::string& source_id);
    bool               Succeeded() const;
    const std::string& GetText() const;
    const std::string& GetError() const;

private:
    bool        m_success;
    std::string m_text;
    std::string m_error;
};

// Emitted by AppMonitor when a monitored profiler session changes state.
// Carries the monitor operation id so concurrent profiler sessions can be
// distinguished by listeners.
class ProfilerStatusEvent : public RocEvent
{
public:
    ProfilerStatusEvent(uint64_t operation_id, rocprofvis_profiler_state_t state,
                        const std::string& source_id = std::string());
    uint64_t                    GetOperationId() const;
    rocprofvis_profiler_state_t GetState() const;

private:
    uint64_t                    m_operation_id;
    rocprofvis_profiler_state_t m_state;
};

// Emitted by AppMonitor when a monitored SSH operation changes status. Carries
// the monitor operation id so concurrent SSH sessions are distinguishable, the
// raw remote status (rocprofvis_controller_remote_status_t), and the latest
// result code reported by the operation's check phase.
class RemoteStatusEvent : public RocEvent
{
public:
    RemoteStatusEvent(uint64_t operation_id, uint32_t status, rocprofvis_result_t result,
                      const std::string& source_id = std::string());
    uint64_t            GetOperationId() const;
    uint32_t            GetStatus() const;
    rocprofvis_result_t GetResult() const;

private:
    uint64_t            m_operation_id;
    uint32_t            m_status;
    rocprofvis_result_t m_result;
};

}  // namespace View
}  // namespace RocProfVis
