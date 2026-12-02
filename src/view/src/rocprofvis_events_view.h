// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once
#include "widgets/rocprofvis_flex_container.h"
#include "widgets/rocprofvis_gui_helpers.h"
#include "widgets/rocprofvis_split_containers.h"
#include <array>
#include <cstdint>
#include <limits>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

class DataProvider;
class SettingsManager;
class TimelineSelection;
class TraceDataModel;
struct EventFlowData;
struct EventInfo;
enum class RequestType;
enum class TimeFormat;

class EventsView : public RocWidget
{
public:
    EventsView(DataProvider& dp, std::shared_ptr<TimelineSelection> timeline_selection);
    ~EventsView();
    void Render() override;

    void HandleEventSelectionChanged(const uint64_t event_id, const bool selected);
    // One card per selected event.
    size_t GetEventCount() const;

    /*
     * The card as text, as its Copy button puts it on the clipboard. The
     * timeline's Copy Event Details uses it too, so both copy the same thing.
     */
    static std::string FormatEventDetails(const EventInfo&      info,
                                          const TraceDataModel& model,
                                          TimeFormat            time_format);

    friend struct EventsViewTestPeer;

private:
    // The card's property sections, in the order they wrap across the pane. Flow
    // and call stack are tables that take the card's full width below them.
    enum Group : uint32_t
    {
        kGroupContext,
        kGroupWorkload,
        kGroupArguments,
        kGroupOther,
        kGroupCount
    };

    struct Property
    {
        std::string label;
        std::string value;
    };

    // A flow entry, timed against the event the card is for.
    struct FlowRow
    {
        const EventFlowData* flow;
        std::string          track;
        std::string          start_offset;
        std::string          duration;
    };

    /*
     * What a card shows, derived from its EventInfo. Rebuilt every frame: the
     * event's extended data, flow and call stack arrive in separate requests.
     */
    struct Details
    {
        std::string           kind;
        std::string           category;
        std::string           start;
        std::string           end;
        std::string           duration;
        std::string           track;
        std::vector<Property> context;
        std::vector<Property> workload;
        std::vector<Property> other;
        std::vector<FlowRow>  flow;
        // A call stack column is shown only when some frame fills it in.
        bool stack_has_file    = false;
        bool stack_has_address = false;
        bool stack_has_pc      = false;
        // False when the only frame is the event itself, known by name alone.
        bool stack_recorded = false;
    };

    struct EventItem
    {
        int      id       = 0;
        uint64_t event_id = 0;  // Info is deleted upon deselection so this must be
                                // cached separately.
        const EventInfo*                                    info = nullptr;
        bool                                                open = true;
        Details                                             details;
        FlexContainer                                       groups;
        std::array<std::shared_ptr<RocWidget>, kGroupCount> group_widgets;
    };

    struct FlowHighlightState
    {
        uint64_t owner_event_id;
        uint64_t flow_event_id;
        uint64_t flow_track_id;

        bool IsValid() const;
        void Reset();
    };

    struct CallStackHoverState
    {
        static constexpr uint64_t kInvalidId     = std::numeric_limits<uint64_t>::max();
        uint64_t                  owner_event_id = kInvalidId;
        uint64_t                  frame_event_id = kInvalidId;
        uint64_t                  frame_track_id = kInvalidId;
    };

    static void BuildDetails(const EventInfo& info, const TraceDataModel& model,
                             TimeFormat time_format, Details& details);

    /* Renders the selected events' cards and returns how many were drawn. In
     * compare mode source_index limits a column to one source's events.
     */
    size_t RenderEventList(std::optional<uint64_t> source_index);
    void   RenderSourceColumn(size_t source_index);

    void CreateGroupWidgets(EventItem& item);
    // Sets deselect when the card's X was clicked.
    void RenderCard(EventItem& item, bool& deselect);
    void RenderCardHeader(EventItem& item, bool& deselect);
    void RenderCardBody(EventItem& item);
    void RenderTiming(const Details& details);
    void LayoutGroups(EventItem& item);
    void RenderProperties(const char* title, const char* table_id,
                          const std::vector<Property>& properties);
    void RenderArguments(const EventInfo& info);
    void RenderFlow(const EventItem& item);
    void RenderCallStack(const EventItem& item);
    // One line each for a flow or call stack the event does not have.
    void RenderMissingRelations(const EventItem& item);
    void RenderRawRecord(const EventInfo& info);

    // Whether the given part of the event, or the extended data it waits on, is
    // still being fetched.
    bool IsFetching(const EventInfo& info, RequestType part) const;

    DataProvider&                      m_data_provider;
    SettingsManager&                   m_settings;
    std::shared_ptr<TimelineSelection> m_timeline_selection;
    std::list<EventItem>               m_event_items;
    int                                m_event_item_id;
    bool                               m_compare_mode;
    std::shared_ptr<HSplitContainer>   m_events_split;
    // Shared by the property tables of every card: only one menu is open at a time.
    CellMenuTarget                     m_property_menu;
    CellMenuTarget                     m_arg_menu;
    CellMenuTarget                     m_flow_menu;
    CellMenuTarget                     m_callstack_menu;
    FlowHighlightState                 m_flow_hover;
    FlowHighlightState                 m_frame_flow_hover;
    CallStackHoverState                m_callstack_hover;
    CallStackHoverState                m_frame_callstack_hover;
};

}  // namespace View
}  // namespace RocProfVis
