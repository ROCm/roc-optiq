// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_events_view.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <sstream>
#include <string_view>
#include <vector>

#include "icons/rocprovfis_icon_defines.h"
#include "model/rocprofvis_common_defs.h"
#include "model/rocprofvis_model_types.h"
#include "model/rocprofvis_trace_data_model.h"
#include "rocprofvis_compare_panes.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_font_manager.h"
#include "rocprofvis_requests.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_timeline_selection.h"
#include "rocprofvis_utils.h"
#include "widgets/rocprofvis_gui_helpers.h"
#include "widgets/rocprofvis_notification_manager.h"

namespace RocProfVis
{
namespace View
{

// Label and value lists: no rules, labels sized to the longest one. None of the
// tables is resizable, which keeps their fixed columns fitted to the widest value,
// and a fixed last column needs the outer padding to fit inside the table.
constexpr ImGuiTableFlags PROPERTY_TABLE_FLAGS =
    ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;
constexpr ImGuiTableFlags ARGUMENT_TABLE_FLAGS =
    PROPERTY_TABLE_FLAGS | ImGuiTableFlags_PadOuterX;
// Flow, call stack and the raw record: striped rows, the first two under a header.
constexpr ImGuiTableFlags RELATION_TABLE_FLAGS =
    ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp |
    ImGuiTableFlags_PadOuterX | ImGuiTableFlags_NoSavedSettings;

// A longer table scrolls inside its section rather than pushing the cards below
// it out of view.
constexpr int MAX_VISIBLE_TABLE_ROWS = 10;

constexpr int PROPERTY_COLUMN_COUNT = 2;
constexpr int ARGUMENT_COLUMN_COUNT = 3;
constexpr int FLOW_COLUMN_COUNT     = 4;

// Narrowest a property section is laid out at, in multiples of the font size.
constexpr float PROPERTY_GROUP_MIN_WIDTH_EM = 18.0f;
constexpr float ARGUMENT_GROUP_MIN_WIDTH_EM = 26.0f;
constexpr float PROPERTY_GROUP_GROW         = 1.0f;
constexpr float ARGUMENT_GROUP_GROW         = 2.0f;
// Gaps between sections and between the fields of the timing line, in item spacings.
constexpr float GROUP_GAP_SPACINGS  = 3.0f;
constexpr float TIMING_GAP_SPACINGS = 3.0f;
// A section title sits on a hairline, with this much room between the text and it.
constexpr float SECTION_RULE_THICKNESS = 1.0f;
constexpr float SECTION_RULE_GAP       = 3.0f;
// Card tables use a fraction of the style's cell padding: property rows the
// least, striped tables a little more so their rows read as bands.
constexpr float CARD_CELL_PADDING_SCALE_X     = 0.5f;
constexpr float PROPERTY_CELL_PADDING_SCALE_Y = 0.25f;
constexpr float RELATION_CELL_PADDING_SCALE_Y = 0.5f;
// Most of the header the kind and category may take while the name is cut short.
constexpr float HEADER_SECONDARY_MAX_SHARE = 0.4f;
// Space kept between the kind and category and what is right-aligned after them,
// in item spacings.
constexpr float HEADER_TRAILING_GAP_SPACINGS = 3.0f;
// Relative widths of the stretched table columns.
constexpr float NAME_COLUMN_WEIGHT  = 3.0f;
constexpr float TRACK_COLUMN_WEIGHT = 2.0f;
constexpr float FILE_COLUMN_WEIGHT  = 1.5f;

constexpr const char* NO_DATA_TEXT =
    "Select an event on the timeline or in the Event Table.";
constexpr const char* LOADING_TEXT    = "Loading...";
constexpr const char* NO_FLOW_TEXT    = "No linked events.";
constexpr const char* NO_STACK_TEXT   = "None recorded for this event.";
constexpr const char* OWNER_FLOW_TEXT = "This is the selected event for this flow.";
constexpr const char* OWNER_FRAME_TEXT =
    "This is the event you opened to view this call stack.";
constexpr const char* COPIED_TEXT = "Event details were copied";
constexpr const char* SEPARATOR   = " \xC2\xB7 ";

constexpr const char* CONTEXT_TITLE    = "Execution context";
constexpr const char* WORKLOAD_TITLE   = "Workload";
constexpr const char* ARGUMENTS_TITLE  = "Arguments";
constexpr const char* OTHER_TITLE      = "Other";
constexpr const char* FLOW_TITLE       = "Flow";
constexpr const char* CALL_STACK_TITLE = "Call stack";

constexpr std::array<const char*, FLOW_COLUMN_COUNT> FLOW_COLUMNS = { "Event", "Track",
                                                                      "Start offset",
                                                                      "Duration" };

constexpr const char* PROPERTY_MENU_ID   = "##PropertyMenu";
constexpr const char* ARGUMENT_MENU_ID   = "##ArgumentMenu";
constexpr const char* FLOW_MENU_ID       = "##FlowMenu";
constexpr const char* CALL_STACK_MENU_ID = "##CallStackMenu";
constexpr const char* RAW_MENU_ID        = "##RawMenu";

namespace
{

// Where a field of the extended data is shown, going by the tag the model gave
// its column.
enum class FieldGroup
{
    kSummary,
    kContext,
    kWorkload,
    kOther,
    kRawOnly,
};

// The execution context, in the order it is listed.
enum ContextField : uint32_t
{
    kContextNode,
    kContextProcess,
    kContextThread,
    kContextAgentType,
    kContextAgentIndex,
    kContextQueue,
    kContextStream,
    kContextFieldCount
};

ContextField
GetContextField(uint64_t category_enum)
{
    ContextField field = kContextFieldCount;
    switch(category_enum)
    {
        case kRocProfVisEventEssentialDataNode: field = kContextNode; break;
        case kRocProfVisEventEssentialDataProcess: field = kContextProcess; break;
        case kRocProfVisEventEssentialDataThread: field = kContextThread; break;
        case kRocProfVisEventEssentialDataAgentType: field = kContextAgentType; break;
        case kRocProfVisEventEssentialDataAgentIndex: field = kContextAgentIndex; break;
        case kRocProfVisEventEssentialDataQueue: field = kContextQueue; break;
        case kRocProfVisEventEssentialDataStream: field = kContextStream; break;
        default: break;
    }
    return field;
}

FieldGroup
GetFieldGroup(uint64_t category_enum)
{
    FieldGroup group = FieldGroup::kRawOnly;
    switch(category_enum)
    {
        case kRocProfVisEventEssentialDataCategory:
        case kRocProfVisEventEssentialDataName:
        case kRocProfVisEventEssentialDataStart:
        case kRocProfVisEventEssentialDataEnd:
        case kRocProfVisEventEssentialDataDuration: group = FieldGroup::kSummary; break;
        case kRocProfVisEventWorkloadData: group = FieldGroup::kWorkload; break;
        case kRocProfVisEventEssentialDataUncategorized:
            group = FieldGroup::kOther;
            break;
        default:
            // Ids, join keys, blobs, track ids and levels stay in the raw record.
            if(GetContextField(category_enum) != kContextFieldCount)
            {
                group = FieldGroup::kContext;
            }
            break;
    }
    return group;
}

const char*
GetOperationLabel(uint64_t event_op)
{
    const char* label = "";
    switch(event_op)
    {
        case kRocProfVisDmOperationLaunch: label = "Instrumented region"; break;
        case kRocProfVisDmOperationLaunchSample: label = "Sampled region"; break;
        case kRocProfVisDmOperationDispatch: label = "Dispatch"; break;
        case kRocProfVisDmOperationMemoryAllocate: label = "Memory allocation"; break;
        case kRocProfVisDmOperationMemoryCopy: label = "Memory copy"; break;
        case kRocProfVisDmOperationHipEvent: label = "HIP event"; break;
        default: break;
    }
    return label;
}

enum class StackColumn
{
    kFunction,
    kFile,
    kAddress,
    kPc,
};

constexpr size_t MAX_STACK_COLUMNS = 4;

struct StackColumns
{
    std::array<StackColumn, MAX_STACK_COLUMNS> columns = {};
    int                                        count   = 0;
};

// Function always, then whichever of the other columns some frame fills in.
StackColumns
VisibleStackColumns(bool has_file, bool has_address, bool has_pc)
{
    StackColumns visible;
    visible.columns[visible.count++] = StackColumn::kFunction;
    if(has_file)
    {
        visible.columns[visible.count++] = StackColumn::kFile;
    }
    if(has_address)
    {
        visible.columns[visible.count++] = StackColumn::kAddress;
    }
    if(has_pc)
    {
        visible.columns[visible.count++] = StackColumn::kPc;
    }
    return visible;
}

const char*
StackColumnName(StackColumn column)
{
    const char* name = "";
    switch(column)
    {
        case StackColumn::kFunction: name = "Function"; break;
        case StackColumn::kFile: name = "File"; break;
        case StackColumn::kAddress: name = "Address"; break;
        case StackColumn::kPc: name = "PC"; break;
    }
    return name;
}

const std::string&
StackCell(const CallStackData& frame, StackColumn column)
{
    const std::string* cell = &frame.name;
    switch(column)
    {
        case StackColumn::kFunction: cell = &frame.name; break;
        case StackColumn::kFile: cell = &frame.file; break;
        case StackColumn::kAddress: cell = &frame.address; break;
        case StackColumn::kPc: cell = &frame.pc; break;
    }
    return *cell;
}

// The part of a path after its last separator.
std::string
FileName(const std::string& path)
{
    const size_t separator = path.find_last_of("/\\");
    return separator == std::string::npos ? path : path.substr(separator + 1);
}

// Right-aligned in its cell, so a column of times lines up. The column needs an
// explicit width: the offset fills whatever is left, so auto-fit would only ever grow.
void
RightAlignedCellText(const std::string& text, std::string_view unique_id)
{
    const float offset =
        ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(text.c_str()).x;
    if(offset > 0.0f)
    {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset);
    }
    CopyableTextUnformatted(text.c_str(), unique_id, COPY_DATA_NOTIFICATION, false,
                            false);
}

// A table that scrolls once it has more rows than MAX_VISIBLE_TABLE_ROWS. Call it
// with the table's cell padding pushed, since that sets the row height.
ImVec2
ScrollingTableSize(int row_count, bool has_header, ImGuiTableFlags& flags)
{
    ImVec2 size(0.0f, 0.0f);
    if(row_count > MAX_VISIBLE_TABLE_ROWS)
    {
        flags |= ImGuiTableFlags_ScrollY;
        size.y = TableRowHeight() * (MAX_VISIBLE_TABLE_ROWS + (has_header ? 1 : 0));
    }
    return size;
}

// A section's title, then a hairline under it out to the section's right edge.
// The line sits in the gap ImGui already leaves below the text.
void
SectionHeading(const char* title)
{
    ImGui::TextUnformatted(title);
    const float  y      = ImGui::GetItemRectMax().y + SECTION_RULE_GAP;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float  width  = ImGui::GetContentRegionAvail().x;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(origin.x, y), ImVec2(origin.x + width, y),
                                        ImGui::GetColorU32(ImGuiCol_Separator),
                                        SECTION_RULE_THICKNESS);
}

// Column titles for a flow or call stack. The background is read when this row
// ends, on the body's first TableNextRow, so the caller pops it there.
void
BeginRelationHeader()
{
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg,
                          SettingsManager::GetInstance().GetColor(Colors::kTabAccent));
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
}

void
RelationHeaderCell(int column, const char* label, bool right_align)
{
    ImGui::TableSetColumnIndex(column);
    if(right_align)
    {
        const float offset =
            ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(label).x;
        if(offset > 0.0f)
        {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset);
        }
    }
    ImGui::TextUnformatted(label);
}

void
EndRelationHeaderText()
{
    ImGui::PopStyleColor();
}

// The app's table padding suits wide data tables; a card's rows sit closer.
void
PushCardCellPadding(float vertical_scale)
{
    const ImVec2 padding = ImGui::GetStyle().CellPadding;
    ImGui::PushStyleVar(
        ImGuiStyleVar_CellPadding,
        ImVec2(padding.x * CARD_CELL_PADDING_SCALE_X, padding.y * vertical_scale));
}

}  // namespace

bool
EventsView::FlowHighlightState::IsValid() const
{
    return flow_event_id != TimelineSelection::INVALID_SELECTION_ID;
}

void
EventsView::FlowHighlightState::Reset()
{
    owner_event_id = TimelineSelection::INVALID_SELECTION_ID;
    flow_event_id  = TimelineSelection::INVALID_SELECTION_ID;
    flow_track_id  = TimelineSelection::INVALID_SELECTION_ID;
}

EventsView::EventsView(DataProvider&                      dp,
                       std::shared_ptr<TimelineSelection> timeline_selection)
: m_data_provider(dp)
, m_settings(SettingsManager::GetInstance())
, m_timeline_selection(timeline_selection)
, m_event_item_id(0)
, m_compare_mode(false)
, m_events_split(nullptr)
{
    static_assert(CallStackHoverState::kInvalidId ==
                      TimelineSelection::INVALID_SELECTION_ID,
                  "CallStackHoverState invalid sentinel must match "
                  "TimelineSelection::INVALID_SELECTION_ID");
    m_flow_hover.Reset();
    m_frame_flow_hover.Reset();

    m_compare_mode = IsCompareTrace(m_data_provider.DataModel());
    if(m_compare_mode)
    {
        m_events_split = MakeCompareSplit(
            std::make_shared<RocCustomWidget>(
                [this]() { RenderSourceColumn(COMPARE_SOURCE_A); }),
            std::make_shared<RocCustomWidget>(
                [this]() { RenderSourceColumn(COMPARE_SOURCE_B); }));
    }
}

EventsView::~EventsView()
{
    if(m_callstack_hover.frame_event_id != TimelineSelection::INVALID_SELECTION_ID)
    {
        m_timeline_selection->UnhighlightTrackEvent(m_callstack_hover.frame_track_id,
                                                    m_callstack_hover.frame_event_id);
    }
    if(m_flow_hover.IsValid())
    {
        m_timeline_selection->UnhighlightTrackEvent(m_flow_hover.flow_track_id,
                                                    m_flow_hover.flow_event_id);
    }
}

void
EventsView::Render()
{
    const ImGuiStyle& style = m_settings.GetDefaultStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, style.ChildRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.WindowPadding);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, m_settings.GetColor(Colors::kBgPanel));
    ImGui::PushStyleColor(ImGuiCol_Border, m_settings.GetColor(Colors::kBorderColor));
    // Compare cards draw their own borders, so keep the outer frame borderless.
    // Flattened so keyboard navigation never outlines the pane, or a card in it.
    ImGui::BeginChild("events_view", ImVec2(0, 0),
                      ImGuiChildFlags_NavFlattened |
                          (m_compare_mode ? ImGuiChildFlags_AlwaysUseWindowPadding
                                          : (ImGuiChildFlags_Borders |
                                             ImGuiChildFlags_AlwaysUseWindowPadding)));
    m_frame_callstack_hover = {};
    m_frame_flow_hover.Reset();
    // Use subtler borders for nested event panes.
    ImGui::PushStyleColor(ImGuiCol_Border,
                          m_settings.GetColor(Colors::kPanelBorderSubtle));
    ImGui::PushStyleColor(ImGuiCol_TableBorderStrong,
                          m_settings.GetColor(Colors::kTableBorderOuter));
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight,
                          m_settings.GetColor(Colors::kTableBorderInner));
    if(m_compare_mode && m_events_split)
    {
        m_events_split->Render();
    }
    else if(m_event_items.empty())
    {
        CenterNextTextItem(NO_DATA_TEXT);
        ImGui::SetCursorPosY((ImGui::GetWindowHeight() - ImGui::GetTextLineHeight()) *
                             0.5f);
        ImGui::TextDisabled("%s", NO_DATA_TEXT);
    }
    else
    {
        RenderEventList(std::nullopt);
    }
    if(m_frame_callstack_hover.frame_event_id != m_callstack_hover.frame_event_id)
    {
        if(m_callstack_hover.frame_event_id != TimelineSelection::INVALID_SELECTION_ID)
        {
            m_timeline_selection->UnhighlightTrackEvent(m_callstack_hover.frame_track_id,
                                                        m_callstack_hover.frame_event_id);
        }
        if(m_frame_callstack_hover.frame_event_id != TimelineSelection::INVALID_SELECTION_ID)
        {
            m_timeline_selection->HighlightTrackEvent(m_frame_callstack_hover.frame_track_id,
                                                      m_frame_callstack_hover.frame_event_id);
        }
    }
    m_callstack_hover = m_frame_callstack_hover;
    if(m_frame_flow_hover.flow_event_id != m_flow_hover.flow_event_id)
    {
        if(m_flow_hover.IsValid())
        {
            m_timeline_selection->UnhighlightTrackEvent(m_flow_hover.flow_track_id,
                                                        m_flow_hover.flow_event_id);
        }
        if(m_frame_flow_hover.IsValid())
        {
            m_timeline_selection->HighlightTrackEvent(m_frame_flow_hover.flow_track_id,
                                                      m_frame_flow_hover.flow_event_id);
        }
    }
    m_flow_hover = m_frame_flow_hover;
    ImGui::PopStyleColor(3);
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

size_t
EventsView::GetEventCount() const
{
    return m_event_items.size();
}

void
EventsView::BuildDetails(const EventInfo& info, const TraceDataModel& model,
                         TimeFormat time_format, Details& details)
{
    const BasicEventData& basic       = info.basic_info;
    const double          trace_start = model.GetTimeline().GetStartTime();

    details.kind = GetOperationLabel(basic.id.bitfield.event_op);
    details.category.clear();
    // Relative first: at large timestamps an absolute sum rounds a short duration away.
    const double start = basic.start_ts - trace_start;
    details.start      = nanosecond_to_formatted_str(start, time_format, true);
    details.end = nanosecond_to_formatted_str(start + basic.duration, time_format, true);
    details.duration = nanosecond_to_formatted_str(basic.duration, time_format, true);
    details.track    = model.BuildTrackName(info.track_id);
    details.context.clear();
    details.workload.clear();
    details.other.clear();
    details.flow.clear();

    // A field can come from more than one column, so the first one wins.
    std::array<const std::string*, kContextFieldCount> context_values = {};
    for(const EventExtData& ext : info.ext_info)
    {
        if(ext.value.empty())
        {
            continue;
        }
        switch(GetFieldGroup(ext.category_enum))
        {
            case FieldGroup::kSummary:
                if(ext.category_enum == kRocProfVisEventEssentialDataCategory &&
                   details.category.empty())
                {
                    details.category = ext.value;
                }
                break;
            case FieldGroup::kContext:
            {
                const std::string*& slot =
                    context_values[GetContextField(ext.category_enum)];
                if(slot == nullptr)
                {
                    slot = &ext.value;
                }
                break;
            }
            case FieldGroup::kWorkload:
                details.workload.push_back({ ext.name, ext.value });
                break;
            case FieldGroup::kOther:
                details.other.push_back({ ext.name, ext.value });
                break;
            case FieldGroup::kRawOnly: break;
        }
    }

    // Node and process are named through the track the event is drawn on, the way
    // Track Details names them; the raw ids are the fallback.
    const TopologyTree& topology = model.GetTopology();
    const TrackInfo*    track    = model.GetTimeline().GetTrack(info.track_id);
    const NodeInfo*    node = track ? topology.GetNode(track->topology.node_id) : nullptr;
    const ProcessInfo* process =
        track ? topology.GetProcess(track->topology.process_id) : nullptr;
    auto value_of = [&context_values](ContextField field) -> std::string {
        return context_values[field] ? *context_values[field] : std::string();
    };
    auto add_context = [&details](const char* label, const std::string& value) {
        if(!value.empty())
        {
            details.context.push_back({ label, value });
        }
    };
    add_context("Node", node && !node->host_name.empty() ? node->host_name
                                                         : value_of(kContextNode));
    add_context("Process", process && !process->GetHeader().empty()
                               ? process->GetHeader()
                               : value_of(kContextProcess));
    add_context("Thread", value_of(kContextThread));
    std::string       agent       = value_of(kContextAgentType);
    const std::string agent_index = value_of(kContextAgentIndex);
    if(!agent_index.empty())
    {
        agent += agent.empty() ? agent_index : " " + agent_index;
    }
    add_context("Agent", agent);
    add_context("Queue", value_of(kContextQueue));
    add_context("Stream", value_of(kContextStream));

    for(const EventFlowData& flow : info.flow_info)
    {
        const double offset = static_cast<double>(flow.start_timestamp) - basic.start_ts;
        const double duration =
            flow.end_timestamp > flow.start_timestamp
                ? static_cast<double>(flow.end_timestamp - flow.start_timestamp)
                : 0.0;
        FlowRow row;
        row.flow  = &flow;
        row.track = model.BuildTrackName(flow.track_id);
        // The other rows are timed against this event, so its own offset is left out.
        if(flow.id.uuid != basic.id.uuid)
        {
            row.start_offset = (offset > 0.0 ? "+" : "") +
                               nanosecond_to_formatted_str(offset, time_format, true);
        }
        row.duration = nanosecond_to_formatted_str(duration, time_format, true);
        details.flow.push_back(std::move(row));
    }

    details.stack_has_file    = false;
    details.stack_has_address = false;
    details.stack_has_pc      = false;
    for(const CallStackData& frame : info.call_stack_info)
    {
        details.stack_has_file    = details.stack_has_file || !frame.file.empty();
        details.stack_has_address = details.stack_has_address || !frame.address.empty();
        details.stack_has_pc      = details.stack_has_pc || !frame.pc.empty();
    }
    const bool only_self = info.call_stack_info.size() == 1 &&
                           info.call_stack_info.front().id.uuid == basic.id.uuid;
    const bool symbolized =
        details.stack_has_file || details.stack_has_address || details.stack_has_pc;
    details.stack_recorded = !info.call_stack_info.empty() && (!only_self || symbolized);
}

std::string
EventsView::FormatEventDetails(const EventInfo& info, const TraceDataModel& model,
                               TimeFormat time_format)
{
    Details details;
    BuildDetails(info, model, time_format, details);

    std::ostringstream out;
    out << "Name: " << info.basic_info.name << "\n";
    if(!details.kind.empty())
    {
        out << "Kind: " << details.kind << "\n";
    }
    if(!details.category.empty())
    {
        out << "Category: " << details.category << "\n";
    }
    out << "Start: " << details.start << "\n";
    out << "End: " << details.end << "\n";
    out << "Duration: " << details.duration << "\n";
    if(!details.track.empty())
    {
        out << "Track: " << details.track << "\n";
    }
    out << "ID: " << info.basic_info.id.bitfield.event_id << "\n";

    auto append_properties = [&out](const char*                  title,
                                    const std::vector<Property>& properties) {
        if(!properties.empty())
        {
            out << "\n" << title << "\n";
            for(const Property& property : properties)
            {
                out << property.label << ": " << property.value << "\n";
            }
        }
    };
    append_properties(CONTEXT_TITLE, details.context);
    append_properties(WORKLOAD_TITLE, details.workload);
    if(!info.args.empty())
    {
        out << "\n" << ARGUMENTS_TITLE << "\n";
        for(const EventArg& arg : info.args)
        {
            out << arg.name << ": " << arg.value;
            if(!arg.data_type.empty())
            {
                out << " (" << arg.data_type << ")";
            }
            out << "\n";
        }
    }
    append_properties(OTHER_TITLE, details.other);

    if(!details.flow.empty())
    {
        out << "\n" << FLOW_TITLE << "\n";
        for(size_t column = 0; column < FLOW_COLUMNS.size(); column++)
        {
            out << (column > 0 ? "\t" : "") << FLOW_COLUMNS[column];
        }
        out << "\n";
        for(const FlowRow& row : details.flow)
        {
            out << row.flow->name << "\t" << row.track << "\t" << row.start_offset << "\t"
                << row.duration << "\n";
        }
    }

    if(details.stack_recorded)
    {
        const StackColumns columns = VisibleStackColumns(
            details.stack_has_file, details.stack_has_address, details.stack_has_pc);
        out << "\n" << CALL_STACK_TITLE << "\n";
        for(int column = 0; column < columns.count; column++)
        {
            out << (column > 0 ? "\t" : "") << StackColumnName(columns.columns[column]);
        }
        out << "\n";
        // Innermost frame first: the model lists them outermost first.
        for(size_t i = info.call_stack_info.size(); i > 0; i--)
        {
            const CallStackData& frame = info.call_stack_info[i - 1];
            for(int column = 0; column < columns.count; column++)
            {
                out << (column > 0 ? "\t" : "")
                    << StackCell(frame, columns.columns[column]);
            }
            out << "\n";
        }
    }
    return out.str();
}

size_t
EventsView::RenderEventList(std::optional<uint64_t> source_index)
{
    const TraceDataModel& model  = m_data_provider.DataModel();
    const TimeFormat time_format = m_settings.GetUserSettings().unit_settings.time_format;
    size_t           rendered    = 0;
    for(EventItem& item : m_event_items)
    {
        if(!item.info)
        {
            continue;
        }
        if(source_index.has_value())
        {
            const TrackInfo* track_info =
                model.GetTimeline().GetTrack(item.info->track_id);
            if(!track_info || track_info->file_id != source_index.value())
            {
                continue;
            }
        }
        ++rendered;
        BuildDetails(*item.info, model, time_format, item.details);

        ImGui::PushID(item.id);
        bool deselect = false;
        RenderCard(item, deselect);
        ImGui::PopID();
        if(deselect)
        {
            m_timeline_selection->UnselectTrackEvent(item.info->track_id,
                                                     item.info->basic_info.id.uuid);
        }
    }
    return rendered;
}

void
EventsView::RenderSourceColumn(size_t source_index)
{
    const CompareSourceInfo* source =
        m_data_provider.DataModel().GetCompareSource(source_index);
    if(!source)
    {
        return;
    }

    BeginCompareCard("##ev_source_card", m_settings);
    RenderCompareCardTitle(*source, m_settings);

    if(RenderEventList(source_index) == 0)
    {
        CenterNextTextItem(NO_DATA_TEXT);
        ImGui::SetCursorPosY((ImGui::GetWindowHeight() - ImGui::GetTextLineHeight()) *
                             0.5f);
        ImGui::TextDisabled("%s", NO_DATA_TEXT);
    }

    EndCompareCard();
}

void
EventsView::RenderCard(EventItem& item, bool& deselect)
{
    // One bordered box holds the header and the body, so their edges line up.
    // Flattened, so keyboard navigation does not outline it.
    ImGui::BeginChild("##event_card", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                          ImGuiChildFlags_AlwaysUseWindowPadding |
                          ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    RenderCardHeader(item, deselect);
    if(item.open)
    {
        RenderCardBody(item);
    }
    ImGui::EndChild();
}

void
EventsView::RenderCardHeader(EventItem& item, bool& deselect)
{
    const EventInfo&  info      = *item.info;
    const Details&    details   = item.details;
    const ImGuiStyle& style     = ImGui::GetStyle();
    ImFont*           icon_font = m_settings.GetFontManager().GetFont(FontType::kIcon);

    // The whole row toggles the card; the buttons drawn over it take their own clicks.
    const ImVec2 row_pos    = ImGui::GetCursorScreenPos();
    const float  row_height = ImGui::GetFrameHeight();
    ImGui::SetNextItemAllowOverlap();
    // An invisible button may not be zero wide, which a squeezed pane can ask for.
    if(ImGui::InvisibleButton(
           "##toggle",
           ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x), row_height)))
    {
        item.open = !item.open;
    }
    const bool row_hovered = ImGui::IsItemHovered();

    // The band fills the card inside its border down to the padding below the row,
    // so a collapsed card is all band.
    const ImVec2 card_pos = ImGui::GetWindowPos();
    const float  border   = style.ChildBorderSize;
    const ImVec2 band_min(card_pos.x + border, card_pos.y + border);
    const ImVec2 band_max(card_pos.x + ImGui::GetWindowWidth() - border,
                          std::min(row_pos.y + row_height + style.WindowPadding.y,
                                   card_pos.y + ImGui::GetWindowHeight() - border));
    ImGui::GetWindowDrawList()->AddRectFilled(
        band_min, band_max,
        m_settings.GetColor(row_hovered ? Colors::kButtonHovered : Colors::kBgFrame),
        std::max(0.0f, style.ChildRounding - border),
        item.open ? ImDrawFlags_RoundCornersTop : ImDrawFlags_RoundCornersAll);

    // The buttons are as tall as the row, which centers their glyphs on its text.
    const ImVec2 button_padding(style.FramePadding.x * 0.5f, style.FramePadding.y);
    ImGui::PushFont(icon_font, 0.0f);
    const float go_to_width =
        ImGui::CalcTextSize(ICON_ARROW_FORWARD).x + button_padding.x * 2.0f;
    const float copy_width  = ImGui::CalcTextSize(ICON_COPY).x + button_padding.x * 2.0f;
    const float close_width = ImGui::CalcTextSize(ICON_X_CIRCLED).x;
    ImGui::PopFont();
    const float spacing = style.ItemSpacing.x;
    // An open card shows the duration on its timing line, with start and end.
    const bool  show_duration = !item.open;
    const float duration_width =
        show_duration ? ImGui::CalcTextSize(details.duration.c_str()).x + spacing : 0.0f;
    const float right_width =
        duration_width + go_to_width + copy_width + close_width + spacing * 2.0f;

    ImGui::SetCursorScreenPos(row_pos);
    const float row_x = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::PushFont(icon_font, 0.0f);
    // Sized to the wider glyph, so the name stays put when the card toggles.
    const float chevron_width = std::max(ImGui::CalcTextSize(ICON_CHEVRON_DOWN).x,
                                         ImGui::CalcTextSize(ICON_CHEVRON_RIGHT).x);
    ImGui::TextUnformatted(item.open ? ICON_CHEVRON_DOWN : ICON_CHEVRON_RIGHT);
    ImGui::PopFont();
    const float left_x = row_x + chevron_width + spacing;
    ImGui::SameLine(left_x);
    const float right_x =
        left_x + std::max(0.0f, ImGui::GetContentRegionAvail().x - right_width);
    const float left_width =
        std::max(0.0f, right_x - left_x - spacing * HEADER_TRAILING_GAP_SPACINGS);

    std::string secondary = details.kind;
    if(!details.category.empty())
    {
        secondary += secondary.empty() ? details.category : SEPARATOR + details.category;
    }
    const std::string& name      = info.basic_info.name;
    const float        name_full = ImGui::CalcTextSize(name.c_str()).x;
    const float        secondary_full =
        secondary.empty() ? 0.0f : ImGui::CalcTextSize(secondary.c_str()).x + spacing;
    // The name comes first; the kind and category get what it leaves, and no
    // less than a share of the line.
    const float secondary_width =
        std::min(secondary_full, std::max(left_width - name_full,
                                          left_width * HEADER_SECONDARY_MAX_SHARE));
    const float name_width  = std::max(0.0f, left_width - secondary_width);
    const bool  name_elided = name_full > name_width;

    ImGui::TextUnformatted(name_elided ? ElideWithEllipsis(name, name_width).c_str()
                                       : name.c_str());
    if(name_elided && ImGui::IsItemHovered())
    {
        ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f),
                                            ImVec2(CELL_TOOLTIP_MAX_WIDTH, FLT_MAX));
        BeginTooltipStyled();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + CELL_TOOLTIP_MAX_WIDTH);
        ImGui::TextUnformatted(name.c_str());
        ImGui::PopTextWrapPos();
        EndTooltipStyled();
    }
    if(!secondary.empty() && secondary_width > spacing)
    {
        ImGui::SameLine();
        ImGui::TextDisabled(
            "%s", secondary_full > secondary_width
                      ? ElideWithEllipsis(secondary, secondary_width - spacing).c_str()
                      : secondary.c_str());
    }

    ImGui::SameLine(right_x);
    if(show_duration)
    {
        ImGui::TextUnformatted(details.duration.c_str());
        ImGui::SameLine();
    }

    const ImU32 transparent = m_settings.GetColor(Colors::kTransparent);
    const ImU32 hovered     = m_settings.GetColor(Colors::kButtonHovered);
    const ImU32 active      = m_settings.GetColor(Colors::kButtonActive);
    // The track is only known once the extended data has arrived.
    ImGui::BeginDisabled(info.track_id == INVALID_UINT64_INDEX);
    if(IconButton(ICON_ARROW_FORWARD, icon_font, ImVec2(0.0f, 0.0f), "Go to event", false,
                  button_padding, transparent, hovered, active))
    {
        m_timeline_selection->NavigateToEvent(info.track_id, info.basic_info.id.uuid,
                                              info.basic_info.start_ts,
                                              info.basic_info.duration);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if(IconButton(ICON_COPY, icon_font, ImVec2(0.0f, 0.0f), "Copy event details", false,
                  button_padding, transparent, hovered, active))
    {
        const std::string text =
            FormatEventDetails(info, m_data_provider.DataModel(),
                               m_settings.GetUserSettings().unit_settings.time_format);
        ImGui::SetClipboardText(text.c_str());
        NotificationManager::GetInstance().Show(COPIED_TEXT, NotificationLevel::Info);
    }
    ImGui::SameLine();
    deselect = XButton(nullptr, "Unselect event", &m_settings);

    if(item.open)
    {
        // The body starts a row's spacing below the band, not inside it.
        ImGui::SetCursorScreenPos(ImVec2(row_pos.x, band_max.y + style.ItemSpacing.y));
    }
}

void
EventsView::RenderCardBody(EventItem& item)
{
    const Details& details = item.details;
    RenderTiming(details);
    LayoutGroups(item);
    if(!item.groups.items.empty())
    {
        ImGui::Spacing();
        item.groups.Render();
    }
    if(!details.flow.empty())
    {
        ImGui::Spacing();
        RenderFlow(item);
    }
    if(details.stack_recorded)
    {
        ImGui::Spacing();
        RenderCallStack(item);
    }
    RenderMissingRelations(item);
    if(!item.info->ext_info.empty())
    {
        ImGui::Spacing();
        RenderRawRecord(*item.info);
    }
}

void
EventsView::RenderTiming(const Details& details)
{
    struct TimingField
    {
        const char*        label;
        const std::string* value;
    };
    const TimingField fields[] = { { "Start", &details.start },
                                   { "End", &details.end },
                                   { "Duration", &details.duration },
                                   { "Track", &details.track } };

    const ImGuiStyle& style = ImGui::GetStyle();
    const float       gap   = style.ItemSpacing.x * TIMING_GAP_SPACINGS;
    const float       right_edge =
        ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    for(const TimingField& field : fields)
    {
        if(field.value->empty())
        {
            continue;
        }
        const float width = ImGui::CalcTextSize(field.label).x + style.ItemSpacing.x +
                            ImGui::CalcTextSize(field.value->c_str()).x;
        if(!first && ImGui::GetItemRectMax().x + gap + width <= right_edge)
        {
            ImGui::SameLine(0.0f, gap);
        }
        ImGui::TextDisabled("%s", field.label);
        ImGui::SameLine();
        CopyableTextUnformatted(field.value->c_str(), field.label, COPY_DATA_NOTIFICATION,
                                false, true);
        first = false;
    }
}

void
EventsView::LayoutGroups(EventItem& item)
{
    const Details&   details = item.details;
    const EventInfo& info    = *item.info;
    const float      em      = ImGui::GetFontSize();
    FlexContainer&   groups  = item.groups;

    groups.gap = ImGui::GetStyle().ItemSpacing.x * GROUP_GAP_SPACINGS;
    // Wrapped rows sit as far apart as the card's other sections.
    groups.row_gap       = 0.0f;
    groups.nav_flattened = true;
    groups.items.clear();
    auto add = [&](Group group, const char* id, float min_width_em, float grow) {
        FlexItem flex_item;
        flex_item.id        = id;
        flex_item.widget    = item.group_widgets[group];
        flex_item.min_width = min_width_em * em;
        flex_item.flex_grow = grow;
        groups.items.push_back(std::move(flex_item));
    };
    if(!details.context.empty())
    {
        add(kGroupContext, "context", PROPERTY_GROUP_MIN_WIDTH_EM, PROPERTY_GROUP_GROW);
    }
    if(!details.workload.empty())
    {
        add(kGroupWorkload, "workload", PROPERTY_GROUP_MIN_WIDTH_EM, PROPERTY_GROUP_GROW);
    }
    if(!info.args.empty())
    {
        add(kGroupArguments, "arguments", ARGUMENT_GROUP_MIN_WIDTH_EM,
            ARGUMENT_GROUP_GROW);
    }
    if(!details.other.empty())
    {
        add(kGroupOther, "other", PROPERTY_GROUP_MIN_WIDTH_EM, PROPERTY_GROUP_GROW);
    }
}

void
EventsView::RenderProperties(const char* title, const char* table_id,
                             const std::vector<Property>& properties)
{
    SectionHeading(title);
    PushCardCellPadding(PROPERTY_CELL_PADDING_SCALE_Y);
    const int       row_count  = static_cast<int>(properties.size());
    ImGuiTableFlags flags      = PROPERTY_TABLE_FLAGS;
    const ImVec2    outer_size = ScrollingTableSize(row_count, false, flags);
    if(!ImGui::BeginTable(table_id, PROPERTY_COLUMN_COUNT, flags, outer_size))
    {
        ImGui::PopStyleVar();
        return;
    }
    ImGui::TableSetupColumn("Field", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

    bool open_menu = false;
    for(int i = 0; i < row_count; i++)
    {
        const Property& property = properties[i];
        ImGui::PushID(i);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        const bool row_hovered = RenderRowHitbox("##row", i, PROPERTY_COLUMN_COUNT,
                                                 m_property_menu, open_menu);
        if(row_hovered)
        {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                   m_settings.GetColor(Colors::kButtonHovered));
        }

        PositionCell(0);
        ImGui::TextDisabled("%s", property.label.c_str());
        CaptureCellRightClick(0, i, m_property_menu, open_menu);

        PositionCell(1);
        CopyableElidedText(property.value, "##value");
        CaptureCellRightClick(1, i, m_property_menu, open_menu);
        ImGui::PopID();
    }

    if(open_menu)
    {
        ImGui::OpenPopup(PROPERTY_MENU_ID);
    }
    if(BeginCellContextMenu(PROPERTY_MENU_ID))
    {
        if(m_property_menu.row >= 0 && m_property_menu.row < row_count)
        {
            const Property&   property = properties[m_property_menu.row];
            const std::string cells[PROPERTY_COLUMN_COUNT] = { property.label,
                                                               property.value };
            AddCopyRowCellMenuItems(cells, PROPERTY_COLUMN_COUNT, m_property_menu.column);
        }
        EndCellContextMenu();
    }
    ImGui::EndTable();
    ImGui::PopStyleVar();
}

void
EventsView::RenderArguments(const EventInfo& info)
{
    const int         row_count = static_cast<int>(info.args.size());
    const std::string title =
        std::string(ARGUMENTS_TITLE) + SEPARATOR + std::to_string(row_count);
    SectionHeading(title.c_str());
    PushCardCellPadding(PROPERTY_CELL_PADDING_SCALE_Y);
    ImGuiTableFlags flags      = ARGUMENT_TABLE_FLAGS;
    const ImVec2    outer_size = ScrollingTableSize(row_count, false, flags);
    if(!ImGui::BeginTable("##arguments", ARGUMENT_COLUMN_COUNT, flags, outer_size))
    {
        ImGui::PopStyleVar();
        return;
    }
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed);

    // Every row is drawn, rather than clipped, so the fixed columns fit their widest
    // value from the first frame.
    bool open_menu = false;
    for(int i = 0; i < row_count; i++)
    {
        const EventArg& arg = info.args[i];
        ImGui::PushID(i);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        const bool row_hovered =
            RenderRowHitbox("##row", i, ARGUMENT_COLUMN_COUNT, m_arg_menu, open_menu);
        if(row_hovered)
        {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                   m_settings.GetColor(Colors::kButtonHovered));
        }

        PositionCell(0);
        ImGui::TextDisabled("%s", arg.name.c_str());
        CaptureCellRightClick(0, i, m_arg_menu, open_menu);

        PositionCell(1);
        CopyableElidedText(arg.value, "##value");
        CaptureCellRightClick(1, i, m_arg_menu, open_menu);

        PositionCell(2);
        ImGui::TextDisabled("%s", arg.data_type.c_str());
        CaptureCellRightClick(2, i, m_arg_menu, open_menu);
        ImGui::PopID();
    }

    if(open_menu)
    {
        ImGui::OpenPopup(ARGUMENT_MENU_ID);
    }
    if(BeginCellContextMenu(ARGUMENT_MENU_ID))
    {
        if(m_arg_menu.row >= 0 && m_arg_menu.row < row_count)
        {
            const EventArg&   arg                          = info.args[m_arg_menu.row];
            const std::string cells[ARGUMENT_COLUMN_COUNT] = { arg.name, arg.value,
                                                               arg.data_type };
            AddCopyRowCellMenuItems(cells, ARGUMENT_COLUMN_COUNT, m_arg_menu.column);
        }
        EndCellContextMenu();
    }
    ImGui::EndTable();
    ImGui::PopStyleVar();
}

void
EventsView::RenderFlow(const EventItem& item)
{
    const EventInfo& info      = *item.info;
    const Details&   details   = item.details;
    const int        row_count = static_cast<int>(details.flow.size());
    // The event itself is one of the rows.
    const int   linked = std::max(0, row_count - 1);
    std::string title  = FLOW_TITLE;
    if(linked > 0)
    {
        title += SEPARATOR + std::to_string(linked) + " linked";
    }
    SectionHeading(title.c_str());

    PushCardCellPadding(RELATION_CELL_PADDING_SCALE_Y);
    ImGuiTableFlags flags      = RELATION_TABLE_FLAGS;
    const ImVec2    outer_size = ScrollingTableSize(row_count, true, flags);
    if(!ImGui::BeginTable("##flow", FLOW_COLUMN_COUNT, flags, outer_size))
    {
        ImGui::PopStyleVar();
        return;
    }
    // The time columns are right-aligned, which leaves auto-fit nothing to measure,
    // so they are sized to their widest value here. The values are monospaced, so
    // the width has to be measured in that face.
    float   offset_width   = ImGui::CalcTextSize(FLOW_COLUMNS[2]).x;
    float   duration_width = ImGui::CalcTextSize(FLOW_COLUMNS[3]).x;
    ImFont* code_font      = m_settings.GetFontManager().GetFont(FontType::kCode);
    ImGui::PushFont(code_font, 0.0f);
    for(const FlowRow& row : details.flow)
    {
        offset_width =
            std::max(offset_width, ImGui::CalcTextSize(row.start_offset.c_str()).x);
        duration_width =
            std::max(duration_width, ImGui::CalcTextSize(row.duration.c_str()).x);
    }
    ImGui::PopFont();
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(FLOW_COLUMNS[0], ImGuiTableColumnFlags_WidthStretch,
                            NAME_COLUMN_WEIGHT);
    ImGui::TableSetupColumn(FLOW_COLUMNS[1], ImGuiTableColumnFlags_WidthStretch,
                            TRACK_COLUMN_WEIGHT);
    ImGui::TableSetupColumn(FLOW_COLUMNS[2], ImGuiTableColumnFlags_WidthFixed,
                            offset_width);
    ImGui::TableSetupColumn(FLOW_COLUMNS[3], ImGuiTableColumnFlags_WidthFixed,
                            duration_width);
    BeginRelationHeader();
    RelationHeaderCell(0, FLOW_COLUMNS[0], false);
    RelationHeaderCell(1, FLOW_COLUMNS[1], false);
    RelationHeaderCell(2, FLOW_COLUMNS[2], true);
    RelationHeaderCell(3, FLOW_COLUMNS[3], true);
    EndRelationHeaderText();

    const uint64_t owner_id = info.basic_info.id.uuid;
    const uint64_t prev_hovered_flow_event_id =
        (m_flow_hover.owner_event_id == owner_id)
            ? m_flow_hover.flow_event_id
            : TimelineSelection::INVALID_SELECTION_ID;
    auto navigate_to = [this](const EventFlowData& flow) {
        m_timeline_selection->NavigateToEvent(
            flow.track_id, flow.id.uuid, static_cast<double>(flow.start_timestamp),
            static_cast<double>(flow.end_timestamp - flow.start_timestamp));
    };

    bool open_menu = false;
    bool header_bg = true;
    for(int i = 0; i < row_count; i++)
    {
        const FlowRow&       row  = details.flow[i];
        const EventFlowData& flow = *row.flow;
        ImGui::PushID(i);
        ImGui::TableNextRow();
        // The header row's fill is taken as this row begins.
        if(header_bg)
        {
            ImGui::PopStyleColor();
            header_bg = false;
        }
        if(flow.id.uuid == prev_hovered_flow_event_id)
        {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                   m_settings.GetColor(Colors::kHighlightChart));
        }
        else if(flow.id.uuid == owner_id)
        {
            // The timeline's tint is nearly clear on a white row.
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                   m_settings.GetColor(Colors::kComboFill));
        }
        ImGui::TableSetColumnIndex(0);
        const bool row_hovered =
            RenderRowHitbox("##row", i, FLOW_COLUMN_COUNT, m_flow_menu, open_menu);

        PositionCell(0);
        CopyableElidedText(flow.name, "##event");
        CaptureCellRightClick(0, i, m_flow_menu, open_menu);
        PositionCell(1);
        CopyableElidedText(row.track, "##track");
        CaptureCellRightClick(1, i, m_flow_menu, open_menu);
        ImGui::PushFont(code_font, 0.0f);
        PositionCell(2);
        RightAlignedCellText(row.start_offset, "##offset");
        CaptureCellRightClick(2, i, m_flow_menu, open_menu);
        PositionCell(3);
        RightAlignedCellText(row.duration, "##duration");
        CaptureCellRightClick(3, i, m_flow_menu, open_menu);
        ImGui::PopFont();

        if(row_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            navigate_to(flow);
        }
        if(row_hovered)
        {
            m_frame_flow_hover.owner_event_id = owner_id;
            m_frame_flow_hover.flow_event_id  = flow.id.uuid;
            m_frame_flow_hover.flow_track_id  = flow.track_id;
            if(flow.id.uuid == owner_id)
            {
                SetTooltipStyled("%s", OWNER_FLOW_TEXT);
            }
        }
        ImGui::PopID();
    }
    if(header_bg)
    {
        ImGui::PopStyleColor();
    }

    if(open_menu)
    {
        ImGui::OpenPopup(FLOW_MENU_ID);
    }
    if(BeginCellContextMenu(FLOW_MENU_ID))
    {
        if(m_flow_menu.row >= 0 && m_flow_menu.row < row_count)
        {
            const FlowRow& row = details.flow[m_flow_menu.row];
            if(IconMenuItem(ICON_ARROW_FORWARD, "Go To Event"))
            {
                navigate_to(*row.flow);
            }
            const std::string cells[FLOW_COLUMN_COUNT] = { row.flow->name, row.track,
                                                           row.start_offset,
                                                           row.duration };
            AddCopyRowCellMenuItems(cells, FLOW_COLUMN_COUNT, m_flow_menu.column);
        }
        EndCellContextMenu();
    }
    ImGui::EndTable();
    ImGui::PopStyleVar();
}

void
EventsView::RenderCallStack(const EventItem& item)
{
    const EventInfo&  info        = *item.info;
    const Details&    details     = item.details;
    const int         frame_count = static_cast<int>(info.call_stack_info.size());
    const std::string title       = std::string(CALL_STACK_TITLE) + SEPARATOR +
                                    std::to_string(frame_count) +
                                    (frame_count == 1 ? " frame" : " frames");
    SectionHeading(title.c_str());

    const StackColumns columns = VisibleStackColumns(
        details.stack_has_file, details.stack_has_address, details.stack_has_pc);
    PushCardCellPadding(RELATION_CELL_PADDING_SCALE_Y);
    ImGuiTableFlags flags      = RELATION_TABLE_FLAGS;
    const ImVec2    outer_size = ScrollingTableSize(frame_count, true, flags);
    if(!ImGui::BeginTable("##call_stack", columns.count, flags, outer_size))
    {
        ImGui::PopStyleVar();
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    for(int column = 0; column < columns.count; column++)
    {
        const StackColumn kind = columns.columns[column];
        if(kind == StackColumn::kFunction || kind == StackColumn::kFile)
        {
            ImGui::TableSetupColumn(
                StackColumnName(kind), ImGuiTableColumnFlags_WidthStretch,
                kind == StackColumn::kFunction ? NAME_COLUMN_WEIGHT : FILE_COLUMN_WEIGHT);
        }
        else
        {
            ImGui::TableSetupColumn(StackColumnName(kind),
                                    ImGuiTableColumnFlags_WidthFixed);
        }
    }
    BeginRelationHeader();
    for(int column = 0; column < columns.count; column++)
    {
        RelationHeaderCell(column, StackColumnName(columns.columns[column]), false);
    }
    EndRelationHeaderText();

    const uint64_t owner_id = info.basic_info.id.uuid;
    const uint64_t prev_hovered_frame_event_id =
        (m_callstack_hover.owner_event_id == owner_id)
            ? m_callstack_hover.frame_event_id
            : TimelineSelection::INVALID_SELECTION_ID;
    // Frames carry only a region id, so they open at the event's own place.
    auto navigate_to_frame = [this, &info](uint64_t uuid) {
        m_timeline_selection->NavigateToEvent(
            info.track_id, uuid, info.basic_info.start_ts, info.basic_info.duration);
    };
    // Innermost frame first: the model lists them outermost first.
    auto frame_at = [&info, frame_count](int row) -> const CallStackData& {
        return info.call_stack_info[frame_count - 1 - row];
    };

    bool open_menu = false;
    bool header_bg = true;
    for(int i = 0; i < frame_count; i++)
    {
        const CallStackData& frame = frame_at(i);
        const uint64_t       uuid  = frame.id.uuid;
        ImGui::PushID(i);
        ImGui::TableNextRow();
        if(header_bg)
        {
            ImGui::PopStyleColor();
            header_bg = false;
        }
        if(uuid == prev_hovered_frame_event_id)
        {
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                   m_settings.GetColor(Colors::kHighlightChart));
        }
        else if(uuid == owner_id)
        {
            // The timeline's tint is nearly clear on a white row.
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                   m_settings.GetColor(Colors::kComboFill));
        }
        ImGui::TableSetColumnIndex(0);
        const bool row_hovered =
            RenderRowHitbox("##row", i, columns.count, m_callstack_menu, open_menu);

        for(int column = 0; column < columns.count; column++)
        {
            const StackColumn  kind = columns.columns[column];
            const std::string& text = StackCell(frame, kind);
            PositionCell(column);
            if(kind == StackColumn::kFunction)
            {
                CopyableElidedText(text, StackColumnName(kind));
            }
            else if(kind == StackColumn::kFile)
            {
                // The file name, with the whole path on hover and in copies.
                const std::string file_name = FileName(text);
                CopyableElidedText(file_name, StackColumnName(kind),
                                   file_name.size() != text.size() ? &text : nullptr);
            }
            else
            {
                // Fitted to the widest address rather than cut short.
                CopyableTextUnformatted(text.c_str(), StackColumnName(kind),
                                        COPY_DATA_NOTIFICATION, false, false);
            }
            CaptureCellRightClick(column, i, m_callstack_menu, open_menu);
        }

        if(row_hovered)
        {
            m_frame_callstack_hover.owner_event_id = owner_id;
            m_frame_callstack_hover.frame_event_id = uuid;
            m_frame_callstack_hover.frame_track_id = info.track_id;
            if(uuid == owner_id)
            {
                SetTooltipStyled("%s", OWNER_FRAME_TEXT);
            }
        }
        if(row_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            navigate_to_frame(uuid);
        }
        ImGui::PopID();
    }
    if(header_bg)
    {
        ImGui::PopStyleColor();
    }

    if(open_menu)
    {
        ImGui::OpenPopup(CALL_STACK_MENU_ID);
    }
    if(BeginCellContextMenu(CALL_STACK_MENU_ID))
    {
        if(m_callstack_menu.row >= 0 && m_callstack_menu.row < frame_count)
        {
            const CallStackData& frame = frame_at(m_callstack_menu.row);
            if(IconMenuItem(ICON_ARROW_FORWARD, "Go To Event"))
            {
                navigate_to_frame(frame.id.uuid);
            }
            std::array<std::string, MAX_STACK_COLUMNS> cells;
            for(int column = 0; column < columns.count; column++)
            {
                cells[column] = StackCell(frame, columns.columns[column]);
            }
            AddCopyRowCellMenuItems(cells.data(), columns.count, m_callstack_menu.column);
        }
        EndCellContextMenu();
    }
    ImGui::EndTable();
    ImGui::PopStyleVar();
}

void
EventsView::RenderMissingRelations(const EventItem& item)
{
    struct MissingRelation
    {
        const char* title;
        const char* note;
    };
    std::array<MissingRelation, 2> missing = {};
    size_t                         count   = 0;
    if(item.details.flow.empty())
    {
        missing[count++] = { FLOW_TITLE,
                             IsFetching(*item.info, RequestType::kFetchEventFlowDetails)
                                 ? LOADING_TEXT
                                 : NO_FLOW_TEXT };
    }
    if(!item.details.stack_recorded)
    {
        missing[count++] = { CALL_STACK_TITLE,
                             IsFetching(*item.info, RequestType::kFetchEventCallStack)
                                 ? LOADING_TEXT
                                 : NO_STACK_TEXT };
    }
    if(count == 0)
    {
        return;
    }

    // The same "Title · note" shape as a section heading, without a rule or a table.
    ImGui::Spacing();
    for(size_t i = 0; i < count; i++)
    {
        ImGui::TextDisabled("%s%s%s", missing[i].title, SEPARATOR, missing[i].note);
    }
}

void
EventsView::RenderRawRecord(const EventInfo& info)
{
    // The fixed id keeps the node open when the field count changes.
    const std::string label = std::string("Raw record") + SEPARATOR +
                              std::to_string(info.ext_info.size()) +
                              " fields###raw_record";
    // Without the horizontal frame padding the arrow lines up with the titles above.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(0.0f, ImGui::GetStyle().FramePadding.y));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    const bool open = ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if(!open)
    {
        return;
    }

    PushCardCellPadding(RELATION_CELL_PADDING_SCALE_Y);
    if(ImGui::BeginTable("##raw_record", PROPERTY_COLUMN_COUNT, RELATION_TABLE_FLAGS))
    {
        ImGui::TableSetupColumn("Field", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        const TimeFormat time_format =
            m_settings.GetUserSettings().unit_settings.time_format;

        auto format_ext_value = [&](int i) -> std::string {
            double offset_ns = 0;
            switch(info.ext_info[i].category_enum)
            {
                case kRocProfVisEventEssentialDataStart:
                case kRocProfVisEventEssentialDataEnd:
                    offset_ns = m_data_provider.DataModel().GetTimeline().GetStartTime();
                    [[fallthrough]];
                case kRocProfVisEventEssentialDataDuration:
                    return nanosecond_str_to_formatted_str(info.ext_info[i].value,
                                                           offset_ns, time_format, true);
                default: return info.ext_info[i].value;
            }
        };

        const int row_count = static_cast<int>(info.ext_info.size());
        bool      open_menu = false;
        for(int i = 0; i < row_count; i++)
        {
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            RenderRowHitbox("##row", i, PROPERTY_COLUMN_COUNT, m_property_menu,
                            open_menu);

            PositionCell(0);
            ImGui::TextDisabled("%s", info.ext_info[i].name.c_str());
            CaptureCellRightClick(0, i, m_property_menu, open_menu);

            PositionCell(1);
            CopyableElidedText(format_ext_value(i), "##value");
            CaptureCellRightClick(1, i, m_property_menu, open_menu);
            ImGui::PopID();
        }

        if(open_menu)
        {
            ImGui::OpenPopup(RAW_MENU_ID);
        }
        if(BeginCellContextMenu(RAW_MENU_ID))
        {
            if(m_property_menu.row >= 0 && m_property_menu.row < row_count)
            {
                const std::string cells[PROPERTY_COLUMN_COUNT] = {
                    info.ext_info[m_property_menu.row].name,
                    format_ext_value(m_property_menu.row)
                };
                AddCopyRowCellMenuItems(cells, PROPERTY_COLUMN_COUNT,
                                        m_property_menu.column);
            }
            EndCellContextMenu();
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ImGui::TreePop();
}

bool
EventsView::IsFetching(const EventInfo& info, RequestType part) const
{
    const uint64_t event_id = info.basic_info.id.uuid;
    return m_data_provider.IsRequestPending(RequestIdBuilder::MakeEventDataRequestId(
               event_id, RequestType::kFetchEventExtendedData)) ||
           m_data_provider.IsRequestPending(
               RequestIdBuilder::MakeEventDataRequestId(event_id, part));
}

void
EventsView::CreateGroupWidgets(EventItem& item)
{
    // The list never moves its items, so the widgets can hold on to this one.
    const EventItem* owner = &item;
    item.group_widgets[kGroupContext] =
        std::make_shared<RocCustomWidget>([this, owner]() {
            RenderProperties(CONTEXT_TITLE, "##context", owner->details.context);
        });
    item.group_widgets[kGroupWorkload] =
        std::make_shared<RocCustomWidget>([this, owner]() {
            RenderProperties(WORKLOAD_TITLE, "##workload", owner->details.workload);
        });
    item.group_widgets[kGroupArguments] = std::make_shared<RocCustomWidget>(
        [this, owner]() { RenderArguments(*owner->info); });
    item.group_widgets[kGroupOther] = std::make_shared<RocCustomWidget>([this, owner]() {
        RenderProperties(OTHER_TITLE, "##other", owner->details.other);
    });
}

void
EventsView::HandleEventSelectionChanged(const uint64_t event_id, const bool selected)
{
    if(selected)
    {
        const EventInfo* event_data =
            m_data_provider.DataModel().GetEvents().GetEvent(event_id);
        if(event_data)
        {
            EventItem& item = m_event_items.emplace_front();
            item.id         = m_event_item_id++;
            item.event_id   = event_id;
            item.info       = event_data;
            CreateGroupWidgets(item);
        }
    }
    else if(event_id == TimelineSelection::INVALID_SELECTION_ID)
    {
        m_event_items.clear();
    }
    else
    {
        m_event_items.remove_if(
            [event_id](const EventItem& item) { return item.event_id == event_id; });
    }
}

}  // namespace View
}  // namespace RocProfVis
