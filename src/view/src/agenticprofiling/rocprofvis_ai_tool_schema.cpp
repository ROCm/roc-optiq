// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_tool_schema.h"

#include <sstream>
#include <string>
#include <vector>

#include "rocprofvis_ai_actions.h"

namespace RocProfVis
{
namespace View
{

namespace
{

struct AssistantToolLabel
{
    const char* name;
    const char* status;
};

// Every system-trace tool the model can call, with the line the panel shows
// while it runs. One list keeps the status text and the "unknown tool" reply in
// step with what BuildAssistantToolsJson registers.
const AssistantToolLabel ASSISTANT_TOOL_LABELS[] = {
    { "trace_overview", "Reading the timeline overview..." },
    { "get_summary", "Loading summary..." },
    { "top_events", "Querying top events..." },
    { "event_instances", "Loading event instances..." },
    { "get_summary_event_metrics", "Loading event metrics..." },
    { "get_summary_counter_stats", "Reading counter statistics..." },
    { "list_tracks", "Listing tracks..." },
    { "search_events", "Searching the trace..." },
    { "track_events", "Reading track events..." },
    { "track_samples", "Reading counter samples..." },
    { "event_details", "Loading event details..." },
    { "track_statistics", "Computing track statistics..." },
    { "goto", "Moving the view..." },
    { "show_panel", "Opening a panel..." },
    { "switch_tab", "Switching tabs..." },
    { "flow_arrows", "Adjusting flow arrows..." },
    { "annotate", "Leaving a note..." },
    { "bookmark", "Working with bookmarks..." },
    { "measure", "Measuring..." },
    { "reset_view", "Resetting the view..." },
    { "offer_next_steps", "Offering next steps..." },
    { "compare_traces", "Comparing the linked runs..." },
#ifdef ROCPROFVIS_ENABLE_SCRIPTING
    { "run_analysis_script", "Running an analysis script..." },
#endif
};

// The compute-trace set. Only the two UI tools that mean the same thing on
// either kind of trace are repeated from the list above; everything else here
// reads a workload rather than a timeline. Scripting is absent on purpose -
// optiq.table requires a system trace, so the tool would always fail.
const AssistantToolLabel ASSISTANT_COMPUTE_TOOL_LABELS[] = {
    { "compute_overview", "Reading the workload overview..." },
    { "list_kernels", "Listing kernels..." },
    { "kernel_summary", "Reading the kernel summary..." },
    { "list_metrics", "Listing available metrics..." },
    { "kernel_roofline", "Reading the roofline..." },
    { "kernel_triage", "Reading the triage panel..." },
    { "get_metrics", "Reading metric values..." },
    { "kernel_pc_samples", "Reading PC samples..." },
    { "switch_tab", "Switching tabs..." },
    { "offer_next_steps", "Offering next steps..." },
};

// Remote profiling, registered on every kind of turn when the build has it,
// since it acts on the profiler launcher rather than on a trace.
const AssistantToolLabel ASSISTANT_PROFILING_TOOL_LABELS[] = {
    { "get_profiling_setup", "Checking your profiling setup..." },
    { "add_ssh_connection", "Opening the connection form..." },
    { "prepare_remote_profile", "Setting up the profile..." },
    { "test_ssh_connection", "Testing the connection..." },
    { "run_remote_profile", "Starting the run..." },
};

// Builds a JSON string array, for the enum of a tool parameter.
jt::Json
MakeStringEnum(const std::vector<const char*>& values)
{
    jt::Json array;
    for(size_t i = 0; i < values.size(); ++i)
    {
        array[i] = values[i];
    }
    return array;
}

// Registers one tool in the schema array the model receives.
void
AddTool(jt::Json& tools, size_t index, const char* name, const char* description,
        jt::Json parameters)
{
    tools[index]["type"]                    = "function";
    tools[index]["function"]["name"]        = name;
    tools[index]["function"]["description"] = description;
    tools[index]["function"]["parameters"]  = parameters;
}

// Starts an empty object schema, which every tool's parameters build on.
jt::Json
ObjectParams()
{
    jt::Json params;
    params["type"] = "object";
    params["properties"].setObject();
    return params;
}

// Adds one typed, described property to a parameter schema.
void
AddParam(jt::Json& params, const char* name, const char* type, const char* description)
{
    params["properties"][name]["type"]        = type;
    params["properties"][name]["description"] = description;
}

// The window and tracks a table tool reads from.
void
AddScopeParams(jt::Json& params)
{
    AddParam(params, "start_ns", "number",
             "Window start in nanoseconds. Defaults to the user's selected range, "
             "or the whole trace.");
    AddParam(params, "end_ns", "number", "Window end in nanoseconds.");
    AddParam(params, "track_ids", "array",
             "Track ids from list_tracks. Defaults to every track that carries the "
             "requested events.");
    params["properties"]["track_ids"]["items"]["type"] = "integer";
}

// The structured stand-in for a SQL query: filters, sort, paging, grouping.
// Only the track tables honour group_by.
void
AddQueryParams(jt::Json& params, bool with_group_by = false)
{
    jt::Json filter_item = ObjectParams();
    AddParam(filter_item, "column", "string",
             "Column name. A bad name comes back with the allowed list.");
    AddParam(filter_item, "op", "string",
             "=, !=, <, <=, >, >=, contains, or starts_with.");
    filter_item["properties"]["value"]["description"] =
        "String or number to compare against.";
    filter_item["required"][0] = "column";
    filter_item["required"][1] = "value";

    AddParam(params, "filters", "array",
             "Conditions combined with AND, e.g. "
             "[{\"column\":\"duration\",\"op\":\">=\",\"value\":5000}].");
    params["properties"]["filters"]["items"] = filter_item;

    AddParam(params, "sort_by", "string",
             "Column name to sort by. Call once without it to see the columns. "
             "Every time column - start, end, duration - is in nanoseconds, so "
             "convert before quoting one: 427747 is 427.7 microseconds, not "
             "milliseconds.");
    AddParam(params, "sort_order", "string", "asc or desc.");
    params["properties"]["sort_order"]["enum"] = MakeStringEnum({ "asc", "desc" });
    AddParam(params, "limit", "integer", "Rows to return (default 20, max 200).");
    AddParam(params, "offset", "integer",
             "Rows to skip. Use with limit to page through a big result.");
    if(with_group_by)
    {
        AddParam(params, "group_by", "string",
                 "Optional column to aggregate rows by, e.g. name. Returns one row "
                 "per value with its count and the average, min and max duration "
                 "(value for samples). No sums.");
    }
}

// The linked trace a read tool can look at instead of this one.
void
AddTraceParam(jt::Json& params)
{
    AddParam(params, "trace", "string",
             "Optional ref of a linked trace, from linked_traces, to read that trace "
             "instead of this one. Omit to read this trace.");
}

// Every tool in ASSISTANT_PROFILING_TOOL_LABELS. None takes a secret: the form
// add_ssh_connection opens is where one is typed, so it never reaches the model.
void
AddProfilingTools(jt::Json& tools)
{
    jt::Json setup_params            = ObjectParams();
    setup_params["additionalProperties"] = false;
    AddTool(tools, tools.getArray().size(), "get_profiling_setup",
            "What is set up for remote profiling: the saved SSH connections and "
            "whether each has a saved password, the saved launch profiles of every "
            "profiler, recently profiled remote programs, and what the profiler "
            "launcher holds and is doing now. Call it when you need to know what "
            "exists before running or asking anything.",
            setup_params);

    jt::Json connection_params = ObjectParams();
    AddParam(connection_params, "host", "string", "Host name or address of the machine.");
    AddParam(connection_params, "user", "string", "The user's login name on it.");
    AddParam(connection_params, "port", "string", "SSH port. Defaults to 22.");
    AddParam(connection_params, "key_file", "string",
             "Path to a private key file on this computer, if the user logs in with "
             "one.");
    AddParam(connection_params, "name", "string",
             "A short name to save the connection under. Defaults to user@host.");
    connection_params["required"][0]       = "host";
    connection_params["required"][1]       = "user";
    connection_params["additionalProperties"] = false;
    AddTool(tools, tools.getArray().size(), "add_ssh_connection",
            "Save a new SSH connection, for a machine get_profiling_setup does not "
            "list. Opens Optiq's connection form filled in with these details; the "
            "user types any password or key passphrase into that form, which keeps "
            "it in the system credential store, and saves. Waits for them and says "
            "whether they saved it. Use only details the user gave, and ask for a "
            "missing host or user first.",
            connection_params);

    jt::Json profile_params = ObjectParams();
    AddParam(profile_params, "profile", "string",
             "Exact name of a saved launch profile to start from. Omit for a new run.");
    AddParam(profile_params, "profiler", "string",
             "For a new run: rocprofv3, the default, for a timeline trace of the whole "
             "program; rocprof-compute for one kernel's hardware counters, the deeper "
             "dive once a trace has shown which kernel matters.");
    profile_params["properties"]["profiler"]["enum"] =
        MakeStringEnum({ "rocprofv3", "rocprof-compute" });
    AddParam(profile_params, "kernel", "string",
             "rocprof-compute only: the kernel to collect counters for, by its name in "
             "the trace. Its function name is enough.");
    AddParam(profile_params, "executable", "string",
             "Path of the program on the remote machine, as one path, not a command "
             "line. Needed for a new rocprofv3 run; a rocprof-compute run without one "
             "reuses the program, arguments and machine set up last. With a profile it "
             "replaces the profile's.");
    AddParam(profile_params, "arguments", "string",
             "The program's own arguments, exactly as the user gave them.");
    AddParam(profile_params, "output_directory", "string",
             "Remote folder for the results. A new profile defaults to optiq-results "
             "in the remote home folder.");
    AddParam(profile_params, "connection_name", "string",
             "Exact name of a saved SSH connection. Can be omitted when only one is "
             "saved, or when the profile names one.");
    AddParam(profile_params, "tools_directory", "string",
             "Remote folder holding the ROCm profiler tools, when they are not on "
             "the remote PATH. Saved for that connection.");
    AddParam(profile_params, "save_as", "string",
             "A new launch profile name to save this setup under, so it can be "
             "reused by name. Only when the user wants it kept.");
    profile_params["additionalProperties"] = false;
    AddTool(tools, tools.getArray().size(), "prepare_remote_profile",
            "Set a run on a remote machine up without running it, from a saved "
            "launch profile or as a new run. Returns the exact command and whether it "
            "is ready to run. Only for when the user wants it set up or saved but not "
            "run; run_remote_profile sets up and runs in one call. Use only values the "
            "user gave or get_profiling_setup showed.",
            profile_params);

    jt::Json test_params = ObjectParams();
    AddParam(test_params, "connection_name", "string",
             "Exact name of a saved SSH connection. Defaults to the one the launcher "
             "uses, or the only one saved.");
    test_params["additionalProperties"] = false;
    AddTool(tools, tools.getArray().size(), "test_ssh_connection",
            "Connect to a saved SSH connection and log in, running nothing, and say "
            "whether that worked or why not. Optiq asks for any password it lacks in a "
            "secure prompt, and macOS may ask the user to allow local network access. "
            "Waits for the answer.",
            test_params);

    jt::Json run_params = profile_params;
    AddParam(run_params, "analyze", "boolean",
             "Whether you analyze the trace once it opens. Defaults to true; false when "
             "the user only wants the capture.");
    AddTool(tools, tools.getArray().size(), "run_remote_profile",
            "Profile on a remote machine in one call: sets up the named saved launch "
            "profile or program, with the same fields as prepare_remote_profile, or "
            "runs what is already set up when given none. A launch profile the user "
            "saved, run exactly as saved, starts at once; anything new or changed "
            "runs only once the user confirms its exact command. Any password Optiq "
            "lacks is asked for in a secure prompt. A rocprof-compute run captures, "
            "then analyzes the capture into a database. Waits until the run ends and "
            "its trace is open in a new tab, where this conversation continues, then "
            "reports how it went. Only call it when the user asked to run or profile.",
            run_params);
}

}  // namespace

// Every registered tool name, for telling the model when it invents one.
std::string
AssistantToolNameList(bool is_compute)
{
    std::ostringstream out;
    bool               first = true;
    if(is_compute)
    {
        for(const AssistantToolLabel& label : ASSISTANT_COMPUTE_TOOL_LABELS)
        {
            if(!first)
            {
                out << ", ";
            }
            first = false;
            out << label.name;
        }
    }
    else
    {
        for(const AssistantToolLabel& label : ASSISTANT_TOOL_LABELS)
        {
            if(!first)
            {
                out << ", ";
            }
            first = false;
            out << label.name;
        }
    }
    if constexpr(ASSISTANT_REMOTE_PROFILING_ENABLED)
    {
        for(const AssistantToolLabel& label : ASSISTANT_PROFILING_TOOL_LABELS)
        {
            out << ", " << label.name;
        }
    }
    return out.str();
}

namespace
{

// Assembles the tool schema. The descriptions here are the only instructions
// the model gets about what each tool is for. Reads nothing but these
// literals, which is what lets the result be built once and shared.
jt::Json
MakeAssistantToolsJson()
{
    jt::Json tools;

    jt::Json summary_params = ObjectParams();
    AddParam(summary_params, "level", "string",
             "Sub-metric level to drill into, from a sub_metrics list. Omit for the "
             "trace-wide summary.");
    summary_params["properties"]["level"]["enum"] =
        MakeStringEnum({ "trace", "node", "processor", "process", "thread" });
    AddParam(summary_params, "id", "integer",
             "Sub-metric id from the same sub_metrics line as level.");
    AddTraceParam(summary_params);
    AddTool(tools, 0, "get_summary",
            "Load the prebuilt trace summary for one scope: the top kernels, memory "
            "operations and thread (CPU) operations by total time - each with "
            "share of the category, calls and total - plus how many hardware "
            "counters were summarized; read those with get_summary_counter_stats. "
            "For one name's average, min and max duration, call "
            "get_summary_event_metrics.\n"
            "With no arguments this is the trace-wide roll-up, which is only the "
            "top of the summary. Every result ends with a sub_metrics list - the "
            "nodes, then the GPUs/CPUs and processes under a node, then the "
            "threads under a process - each with its own totals. Call again with "
            "that line's level and id to see the same breakdown for one device, "
            "process or thread, without running a query.\n"
            "Each top list keeps only the busiest names plus an Others row; use "
            "top_events for a full ranking. Call this first when the briefing "
            "says the summary is not loaded.",
            summary_params);

    jt::Json top_params = ObjectParams();
    AddParam(top_params, "category", "string", "Event family to rank by duration.");
    top_params["properties"]["category"]["enum"] =
        MakeStringEnum({ "dispatch", "memory_copy", "memory_alloc", "instrumented",
                         "sampled" });
    AddScopeParams(top_params);
    AddQueryParams(top_params);
    AddTraceParam(top_params);
    top_params["required"][0] = "category";
    AddTool(tools, 1, "top_events",
            "Rank the hottest event names of one category, optionally narrowed to "
            "named tracks, an explicit time window, and column filters. Uses the "
            "same analysis tables as View > Top Events. Does not run raw SQL.\n"
            "This is an aggregate: rows are name, Invocations, DurationTotal, "
            "DurationAvg, DurationMin, DurationMax. It does NOT return __uuid or "
            "__trackId, so its rows cannot be passed to goto or event_details. "
            "Use it to find which name is worth chasing, then call "
            "event_instances or search_events on that name to get a real event.",
            top_params);

    jt::Json inst_params = ObjectParams();
    AddParam(inst_params, "name", "string",
             "Exact or unique event name from get_summary / top_events.");
    AddParam(inst_params, "category", "string",
             "Event family the name belongs to. Defaults to kernel.");
    inst_params["properties"]["category"]["enum"] =
        MakeStringEnum({ "kernel", "memory", "thread" });
    AddParam(inst_params, "level", "string",
             "Summary scope, as in get_summary, to search only that node, device, "
             "process or thread. Omit to search the whole trace.");
    inst_params["properties"]["level"]["enum"] =
        MakeStringEnum({ "trace", "node", "processor", "process", "thread" });
    AddParam(inst_params, "id", "integer",
             "Sub-metric id from a get_summary sub_metrics line, paired with level.");
    AddParam(inst_params, "start_ns", "number",
             "Window start in nanoseconds. Defaults to the whole trace.");
    AddParam(inst_params, "end_ns", "number", "Window end in nanoseconds.");
    AddQueryParams(inst_params);
    AddTraceParam(inst_params);
    inst_params["required"][0] = "name";
    AddTool(tools, 2, "event_instances",
            "List individual events for one name - kernel dispatches, memory "
            "copies/allocations, or thread (CPU) operations - with the __uuid, "
            "__trackId and timestamps that goto needs to select one. This is how "
            "you get from a name in the summary to a real event. Pass the same "
            "level and id you read it at in get_summary to keep the instances "
            "in that node, device, process or thread. Searches the whole trace "
            "unless you pass start_ns/end_ns, so it finds instances wherever "
            "they ran; sort by duration to put the slowest first.",
            inst_params);

    jt::Json metrics_params = ObjectParams();
    AddParam(metrics_params, "name", "string",
             "Event name, exact or a unique substring, from get_summary or "
             "top_events. Empty lists every name the summary kept.");
    AddParam(metrics_params, "category", "string",
             "Event family the name belongs to. Defaults to kernel.");
    metrics_params["properties"]["category"]["enum"] =
        MakeStringEnum({ "kernel", "memory", "thread" });
    AddParam(metrics_params, "level", "string",
             "Summary scope, as in get_summary. Omit for the trace-wide summary.");
    metrics_params["properties"]["level"]["enum"] =
        MakeStringEnum({ "trace", "node", "processor", "process", "thread" });
    AddParam(metrics_params, "id", "integer",
             "Sub-metric id from a get_summary sub_metrics line, paired with level.");
    AddTraceParam(metrics_params);
    AddTool(tools, 3, "get_summary_event_metrics",
            "Return duration and call statistics for one kernel, memory operation "
            "or thread operation from the summary, at the trace or at one "
            "node/device/process/thread scope: invocations, total, average, min, "
            "max, and share of that category's time at that scope. No query is "
            "run. Only covers the names the summary kept at that scope; use "
            "top_events to rank the rest.",
            metrics_params);

    jt::Json tracks_params = ObjectParams();
    AddTraceParam(tracks_params);
    AddTool(tools, 4, "list_tracks",
            "List timeline tracks with ids, names, and event families. Use before goto "
            "if you need a track_id.",
            tracks_params);

    jt::Json goto_params = ObjectParams();
    AddParam(goto_params, "start_ns", "number",
             "Range start in nanoseconds. When you also pass an event, use that "
             "event's own start and end from its row, not a wider window around "
             "it: the timeline merges neighbouring events into one bar until it "
             "is zoomed in far enough, and a merged bar cannot be selected. "
             "Optional for an event whose row you read last or whose "
             "event_details you loaded: its own span is used instead.");
    AddParam(goto_params, "end_ns", "number", "Range end in nanoseconds.");
    AddParam(goto_params, "track_id", "integer",
             "__trackId of the event. Pass it whenever you pass event_uuid; without "
             "it the flow arrows cannot be drawn.");
    AddParam(goto_params, "event_uuid", "string",
             "__uuid of the event to select, copied digit for digit as a quoted "
             "string. These run to 19 digits and lose their low bits if sent as "
             "a number, which silently names a different event. Selecting it "
             "expands its flow arrows and call stack, the same as clicking it.");
    jt::Json goto_event_item = ObjectParams();
    AddParam(goto_event_item, "track_id", "integer", "Track the event lives on.");
    AddParam(goto_event_item, "event_uuid", "string",
             "__uuid of the event, as a quoted string.");
    goto_event_item["required"][0] = "event_uuid";
    AddParam(goto_params, "events", "array",
             "Events to light up on the timeline, from the __trackId and __uuid "
             "columns. They stay highlighted while the user reads, and the first "
             "one gets selected so its flow arrows and call stack expand.");
    goto_params["properties"]["events"]["items"] = goto_event_item;

    AddTool(tools, 5, "goto",
            "Point the UI at what you are talking about: move the timeline to a "
            "range, select the event behind your claim as the focal point, and "
            "highlight any others around it. Call this on your own whenever you "
            "name a window or an outlier, so the user sees exactly what you saw. "
            "A range on its own only scrolls the view - pass event_uuid and "
            "track_id, or nothing is selected and no arrows appear. The first "
            "event you name is the one that gets selected, so lead with the "
            "clearest example. Do not use it to pin notes or change other UI.",
            goto_params);

    jt::Json track_events_params = ObjectParams();
    AddScopeParams(track_events_params);
    AddQueryParams(track_events_params, true);
    AddTraceParam(track_events_params);
    AddTool(tools, 6, "track_events",
            "Read raw events off specific timeline tracks. This is the closest thing "
            "to querying the database: pick tracks with track_ids, a window with "
            "start_ns/end_ns, narrow rows with filters, then sort and page. Returns "
            "the same rows as the Event Table tab.",
            track_events_params);

    jt::Json track_samples_params = ObjectParams();
    AddScopeParams(track_samples_params);
    AddQueryParams(track_samples_params, true);
    AddTraceParam(track_samples_params);
    AddTool(tools, 7, "track_samples",
            "Read counter/PMC samples off specific counter tracks over a window. "
            "Use track_ids from list_tracks where type=Counter. Same filtering, "
            "sorting, and paging as track_events.",
            track_samples_params);

    jt::Json event_details_params = ObjectParams();
    AddParam(event_details_params, "event_uuid", "string",
             "Event uuid from the __uuid column of track_events, event_instances "
             "or search_events, copied digit for digit as a quoted string. These "
             "run to 19 digits and lose their low bits if sent as a number, which "
             "silently asks about a different event.");
    AddParam(event_details_params, "track_id", "integer",
             "Optional owning track id, which fills in the event name and duration.");
    AddTraceParam(event_details_params);
    event_details_params["required"][0] = "event_uuid";
    AddTool(tools, 8, "event_details",
            "Drill into one event: its arguments, extended data, flow links to and "
            "from other events, and its call stack. Use after event_instances, "
            "search_events or track_events gives you a __uuid.",
            event_details_params);

    jt::Json track_stats_params = ObjectParams();
    AddParam(track_stats_params, "track_id", "integer",
             "Queue track (returns utilization) or counter track (returns "
             "min/max/mean/stddev). From list_tracks.");
    AddParam(track_stats_params, "start_ns", "number",
             "Window start in nanoseconds. Defaults to the selection or whole trace.");
    AddParam(track_stats_params, "end_ns", "number", "Window end in nanoseconds.");
    AddTraceParam(track_stats_params);
    track_stats_params["required"][0] = "track_id";
    AddTool(tools, 9, "track_statistics",
            "Compute statistics for one track over a window: queue busy percentage "
            "for a queue track, or min/max/mean/standard deviation for a counter "
            "track. Answers \"how busy was this GPU\" and \"how hot did it get\".",
            track_stats_params);

    jt::Json search_params = ObjectParams();
    AddParam(search_params, "terms", "array",
             "Names to search for, e.g. [\"gemm\", \"memcpy\"].");
    search_params["properties"]["terms"]["items"]["type"] = "string";
    AddParam(search_params, "match", "string",
             "contains (default, substring) or equals (exact name).");
    search_params["properties"]["match"]["enum"] =
        MakeStringEnum({ "contains", "equals" });
    AddParam(search_params, "combine", "string",
             "all (default, an event must match every term) or any.");
    search_params["properties"]["combine"]["enum"] = MakeStringEnum({ "all", "any" });
    AddParam(search_params, "include_category", "boolean",
             "Also match against event category names. Default false.");
    AddParam(search_params, "categories", "array",
             "Limit to these event families. Defaults to all of them.");
    search_params["properties"]["categories"]["items"]["type"] = "string";
    search_params["properties"]["categories"]["items"]["enum"] =
        MakeStringEnum({ "dispatch", "memory_copy", "memory_alloc", "instrumented",
                         "sampled" });
    AddParam(search_params, "start_ns", "number",
             "Window start in nanoseconds. Defaults to the whole trace.");
    AddParam(search_params, "end_ns", "number", "Window end in nanoseconds.");
    AddQueryParams(search_params);
    AddTraceParam(search_params);
    search_params["required"][0] = "terms";
    AddTool(tools, 10, "search_events",
            "Search the whole trace by event name, the same as the search box in "
            "the toolbar. Use this when you know part of a name but not which track "
            "or when it ran. Returns matching events with track ids, timestamps, and "
            "__uuid values you can pass to goto or event_details.",
            search_params);

    jt::Json overview_params = ObjectParams();
    AddParam(overview_params, "track_id", "integer",
             "Optional: profile one track instead of the whole trace.");
    AddParam(overview_params, "bins", "integer",
             "Time buckets to report (default 32).");
    AddTraceParam(overview_params);
    AddTool(tools, 11, "trace_overview",
            "Preliminary analysis. Reads the timeline histogram and minimap that "
            "Optiq already built: where activity is concentrated in time, the "
            "busiest and quietest windows as real nanosecond ranges, total event "
            "count, and which tracks own the most events. Costs no database query. "
            "Call this FIRST so later tools can target a window and a track instead "
            "of scanning the whole trace.",
            overview_params);

    jt::Json panel_params = ObjectParams();
    AddParam(panel_params, "panel", "string",
             ("Which panel: " + OptiqActions::PanelNameList()).c_str());
    AddParam(panel_params, "visible", "boolean",
             "true to open, false to close. Defaults to true.");
    panel_params["required"][0] = "panel";
    AddTool(tools, 12, "show_panel",
            "Open or close one of Optiq's panels, the same as the View menu. Only "
            "call this when the user asked you to show or hide that panel.",
            panel_params);

    jt::Json tab_params = ObjectParams();
    AddParam(tab_params, "name", "string",
             "Tab to switch to. Use its tab_ ref when listed; a unique part of "
             "its name also works. Omit to list every tab that is available.");
    AddTool(tools, 13, "switch_tab",
            "Switch tabs among open traces or the details panel. Only call this "
            "when the user asked you to change tabs. Call with no name to list "
            "what is available.",
            tab_params);

    jt::Json flow_params = ObjectParams();
    AddParam(flow_params, "visible", "boolean",
             "Show or hide the flow arrows. Defaults to true.");
    AddParam(flow_params, "style", "string",
             "fan draws every link from the selected event; chain follows the "
             "sequence end to end.");
    flow_params["properties"]["style"]["enum"] = MakeStringEnum({ "fan", "chain" });
    AddTool(tools, 14, "flow_arrows",
            "Show, hide, or restyle the arrows that connect an event to the events "
            "it launched or waited on. Selecting an event with goto expands that "
            "event's arrows, but only while arrows are switched on, so pair this "
            "with goto using visible=true whenever you select an event - the user "
            "may have turned them off. Wait to be asked only before restyling them "
            "or switching them off.",
            flow_params);

    jt::Json note_params = ObjectParams();
    AddParam(note_params, "time_ns", "number",
             "Absolute timestamp to pin the note at, in nanoseconds. Take it "
             "from data you read this turn, not from an earlier window.");
    AddParam(note_params, "title", "string", "Short heading, a few words.");
    AddParam(note_params, "text", "string",
             "What you found here and why it matters.");
    AddParam(note_params, "track_id", "integer",
             "Optional track to attach the note to.");
    note_params["required"][0] = "time_ns";
    note_params["required"][1] = "title";
    note_params["required"][2] = "text";
    AddTool(tools, 15, "annotate",
            "Pin a sticky note on the timeline. Notes are saved with the project. "
            "Only call this when the user asked you to leave a note. A turn may "
            "pin at most five, and a long title or text is cut to fit.\n"
            "The note goes at an absolute timestamp, and the user can pan, zoom "
            "or change the selection between your turns - so a number you "
            "worked out earlier may no longer be where they are looking. The "
            "reply tells you where the note actually landed and whether that is "
            "outside the current selection; if it is, either say so plainly or "
            "call goto for that range and annotate again. Do not describe a "
            "note as marking the selected interval unless the reply confirms "
            "it does.",
            note_params);

    jt::Json bookmark_params = ObjectParams();
    AddParam(bookmark_params, "action", "string",
             "save the current view, go to a saved one, remove one, or list them.");
    bookmark_params["properties"]["action"]["enum"] =
        MakeStringEnum({ "save", "goto", "remove", "list" });
    AddParam(bookmark_params, "slot", "integer", "Bookmark slot, 0 to 9.");
    AddTool(tools, 16, "bookmark",
            "Save, jump to, remove, or list numbered zoom bookmarks. Only call "
            "this when the user asked you to work with bookmarks.",
            bookmark_params);

    jt::Json measure_params = ObjectParams();
    AddParam(measure_params, "start_ns", "number", "Span start in nanoseconds.");
    AddParam(measure_params, "end_ns", "number", "Span end in nanoseconds.");
    AddParam(measure_params, "clear", "boolean",
             "Set true to clear the measurement instead of taking one.");
    AddTool(tools, 17, "measure",
            "Drop the two measurement pins on a span so the toolbar shows its "
            "duration. Only call this when the user asked you to measure a span.",
            measure_params);

    jt::Json reset_params = ObjectParams();
    AddTool(tools, 18, "reset_view",
            "Zoom the timeline back out to the whole trace. Only call this when "
            "the user asked you to reset the view.",
            reset_params);

    jt::Json next_params = ObjectParams();
    AddParam(next_params, "steps", "array",
             "Two or three short follow-ups the user can click, most useful first. "
             "Each is a complete thing they would type, under 80 characters.");
    next_params["properties"]["steps"]["items"]["type"] = "string";
    next_params["required"][0] = "steps";
    AddTool(tools, 19, "offer_next_steps",
            "Puts stacked buttons under the chat for what to look at next. Call it "
            "as the last tool of an investigation, then write your answer in the "
            "response after it. Do not list those same options in the prose.\n"
            "The best follow-ups are the questions your answer raised but could "
            "not settle - the distribution behind a mean, whether a cadence is "
            "regular, how much two tracks really overlap, where a total actually "
            "goes. Offer those even when answering them would need a script: the "
            "user clicking one is exactly what makes writing it worthwhile, and a "
            "question you can already answer in one call is a weak thing to "
            "offer.",
            next_params);

    jt::Json counter_params = ObjectParams();
    AddParam(counter_params, "name", "string",
             "Counter name, exact or a substring. Omit to page through every "
             "counter.");
    AddParam(counter_params, "level", "string",
             "Summary scope, as in get_summary. Counters only exist at trace, node "
             "and processor scope. Omit for the trace-wide summary.");
    counter_params["properties"]["level"]["enum"] =
        MakeStringEnum({ "trace", "node", "processor" });
    AddParam(counter_params, "id", "integer",
             "Sub-metric id from a get_summary sub_metrics line, paired with level.");
    AddParam(counter_params, "limit", "integer",
             "Names to list when no name is given (default 20, max 200).");
    AddParam(counter_params, "offset", "integer",
             "Names to skip. Use with limit to page through a long counter list.");
    AddTraceParam(counter_params);
    AddTool(tools, 20, "get_summary_counter_stats",
            "Read the summarized hardware counters at the trace, one node or one "
            "device (GPU/CPU) - processes and threads have none: mean, min, max "
            "and std_dev over the "
            "trace, with units and whether it is a GPU or CPU counter. No query is "
            "run. Without a name it pages through every counter with its "
            "statistics, so one call both shows what exists and gives the "
            "numbers; pass a name to pick out specific counters. This is the "
            "summary statistic; for the raw samples over time use "
            "track_samples.",
            counter_params);

    jt::Json compare_params = ObjectParams();
    AddParam(compare_params, "with", "string",
             "Ref of the linked trace to compare against, from linked_traces. May be "
             "omitted when exactly one trace is linked.");
    AddParam(compare_params, "category", "string",
             "One event family to compare. Omit to compare all three.");
    compare_params["properties"]["category"]["enum"] =
        MakeStringEnum({ "kernel", "memory", "thread" });
    AddParam(compare_params, "limit", "integer",
             "Names to list per family, largest change first (default 10, max 50).");
    AddTool(tools, 21, "compare_traces",
            "Compare this trace with a linked run, baseline against target, from the two "
            "traces' summaries. No query is run. Returns each run's span and each event "
            "family's total, then the names whose time changed most with calls and "
            "totals for both runs, the time per call when the call counts differ, and "
            "names that are new in the target, gone from it, or hidden in one run's "
            "Others row so their change is unknown. The arithmetic is done for you: "
            "quote these figures rather than working out your own.",
            compare_params);

#ifdef ROCPROFVIS_ENABLE_SCRIPTING
    // This description is the only account the model gets of what a script may
    // use. Anything left out of it gets invented, so it names the whole surface
    // rather than summarizing it.
    jt::Json script_params = ObjectParams();
    AddParam(script_params, "script", "string",
             "Python source, shown to the user before it runs. Report findings "
             "with optiq.result.text(...); nothing else is returned.");
    script_params["required"][0] = "script";
    AddTool(tools, 22, "run_analysis_script",
            "Offer a Python script that analyses this trace. It does not run on "
            "its own: the editor opens with your source and the user presses Run "
            "or Reject. Once approved it runs inside Optiq with the user's own "
            "permissions, and they are told so, which makes their reading of it "
            "the safeguard - so write it to be read as well as executed: clear "
            "names, and a comment where the intent is not obvious. You get back "
            "what it computed, or that they declined. An offer that is declined "
            "or left unanswered is the last one that turn, and a script is not "
            "offered over the user's own unsaved work in the Script tab.\n"
            "Use it when the answer needs arithmetic across many rows - gaps "
            "between events, totals, percentiles, overlap between two tracks, "
            "per-name rollups, call-depth analysis - because one script costs a "
            "fraction of paging the same rows back through the other tools. For a "
            "single lookup the other tools are cheaper.\n"
            "Available inside the script, and nothing else: optiq.selection.tracks, "
            "optiq.selection.start, optiq.selection.end, optiq.trace.tracks, and "
            "optiq.result.text(str), which is the only way to report anything. A "
            "track has id, type, name, sub_name, min_time, max_time, num_entries, "
            "and events(start=None, end=None). An event has id, start, end, level "
            "(nesting depth, 0 on samples), name, category, and value (counter "
            "reading, None on interval events). optiq.table() opens a private query "
            "table whose only method is fetch, returning a list of dicts keyed by "
            "column name. Constants: optiq.TRACK_TYPE_EVENTS, "
            "optiq.TRACK_TYPE_SAMPLES, optiq.SORT_ASCENDING, "
            "optiq.SORT_DESCENDING.\n"
            "fetch takes twelve keyword arguments and nothing else. In order: "
            "tracks (list of Track), start (float), end (float), filter (str), "
            "group (str), group_columns (str), sort_column (int - a "
            "zero-based column index, NOT a column name), sort_order (int - use "
            "optiq.SORT_ASCENDING or optiq.SORT_DESCENDING), start_index (int), "
            "count (int), type ('events' or 'samples'), text (bool, default False). "
            "text=True returns every cell as str and does not raise ValueError. "
            "Always call it with "
            "keyword arguments: passing positionally shifts every later argument "
            "because filter and group_columns sit in the middle, and an int "
            "parameter that receives a string fails with 'an integer is "
            "required'. track.events takes only start and end.\n"
            "Exact types, because guessing these is what fails first. tracks= "
            "takes Track objects straight from optiq.trace.tracks or "
            "optiq.selection.tracks, never their ids - a list of ints raises "
            "TypeError. filter=, group= and sort_column= are single strings or "
            "None, never lists or dicts. fetch also drops any track whose type "
            "does not match type=, so passing sample tracks with type='events' "
            "ends in 'fetch requires at least one matching track'. Row values follow "
            "the declared column type: text is str, integer columns (start, end, "
            "duration, COUNT) are int, and floating-point columns (value, AVG, "
            "MIN, MAX, SUM) are float. An empty numeric cell is None. A non-empty "
            "value that is not a complete token of that type raises ValueError "
            "and stops the fetch - '12.5' in an integer column is an error, not "
            "12 and not a float. Skip None before arithmetic; do not wrap a "
            "numeric cell in int() or float(). track.name, track.sub_name, event.name "
            "and event.category are free-form strings that came out of this "
            "trace, and none of them is guaranteed to equal the label shown in "
            "the UI or the name list_tracks gave you. Never write a script whose "
            "first act is an equality test against a name you assumed: print the "
            "handful of names you can see, match loosely, and guard the result, "
            "because [t for t in optiq.trace.tracks if t.name == 'Queue 1'][0] is "
            "an IndexError the moment that guess is wrong, and an empty match "
            "looks exactly like a track with no events.\n"
            "One counting trap. The same GPU work is usually visible on more "
            "than one track, so walking every track and concatenating events "
            "counts each dispatch several times - a total that comes out a clean "
            "multiple of the expected one is this, not a discovery. Work on a "
            "single track, or deduplicate on event id, and check the total "
            "against get_summary or top_events before you report it: if a script "
            "disagrees with the aggregated tools, the script is wrong until you "
            "have shown otherwise.\n"
            "The Python is ordinary and most of it works: def, class, "
            "dataclasses, comprehensions, generators, lambda, f-strings, "
            "try/except, and print(...), which writes a line to the result just "
            "like optiq.result.text. math, statistics, json, re, itertools, "
            "functools, operator, collections, heapq, decimal, fractions, "
            "dataclasses, typing, enum, datetime, textwrap and string are "
            "already imported - use them without an import line.\n"
            "What is not there: open, os, sys, subprocess, pathlib, numpy, "
            "pandas, and any other third-party package; also eval, exec, "
            "getattr, globals, input and compile. Importing anything outside the "
            "list above raises ImportError. There is no file, network, or shell "
            "access of any kind, so do not write a script that saves, loads, or "
            "downloads - report the numbers instead.\n"
            "A script is stopped after 30 seconds, so narrow the window and "
            "compute rather than walking every event in the trace. If it raises, "
            "the traceback comes back to you naming the line: fix that line and "
            "offer it again.",
            script_params);
#endif

    if constexpr(ASSISTANT_REMOTE_PROFILING_ENABLED)
    {
        AddProfilingTools(tools);
    }
    return tools;
}

// Which workload and kernel a compute tool is talking about. Neither defaults
// to the toolbar's selection, which the combo sets on open whether or not the
// user chose it.
void
AddComputeScopeParams(jt::Json& params, bool with_kernel)
{
    AddParam(params, "workload_id", "integer",
             "Workload from compute_overview. Needed only when the trace has more "
             "than one; compute_overview with no arguments lists them.");
    if(!with_kernel)
    {
        return;
    }
    AddParam(params, "kernel_id", "integer",
             "Kernel id from compute_overview or list_kernels. Needed unless the "
             "workload has only one kernel - the toolbar selection is never used.");
    AddParam(params, "kernel_name", "string",
             "Alternative to kernel_id. An exact name, or a fragment that picks out "
             "exactly one kernel - an ambiguous fragment is refused rather than "
             "resolved, so prefer kernel_id when you have it.");
}

// Assembles the compute-trace schema. A compute trace is a set of workloads,
// each holding kernels with aggregate dispatch statistics and a catalogue of
// hardware metrics - there is no timeline, so none of these tools takes a time
// range and none returns an event. Compiled either way, but only ever built for
// a compute turn, which a build without compute support never pins.
jt::Json
MakeAssistantComputeToolsJson()
{
    jt::Json tools;

    jt::Json overview_params = ObjectParams();
    AddComputeScopeParams(overview_params, false);
    AddTool(tools, 0, "compute_overview",
            "Preliminary analysis, and the first thing to call. Reads what Optiq "
            "already loaded: the GPU and architecture from the workload's system "
            "info, how it was profiled, the kernel count, total kernel time, and "
            "the top kernels by total duration with their share of that time. "
            "Costs no database query.\n"
            "Hardware counters are NOT here. This tells you which kernel is worth "
            "looking at; kernel_triage then tells you why it is slow.",
            overview_params);

    jt::Json kernels_params = ObjectParams();
    AddComputeScopeParams(kernels_params, false);
    AddParam(kernels_params, "name_contains", "string",
             "Only kernels whose name contains this, case-insensitive.");
    AddParam(kernels_params, "sort_by", "string",
             "name, invocations, duration_total (default), duration_mean, "
             "duration_median, duration_min, or duration_max.");
    kernels_params["properties"]["sort_by"]["enum"] = MakeStringEnum(
        { "name", "invocations", "duration_total", "duration_mean", "duration_median",
          "duration_min", "duration_max" });
    AddParam(kernels_params, "sort_order", "string", "asc or desc (default desc).");
    kernels_params["properties"]["sort_order"]["enum"] = MakeStringEnum({ "asc", "desc" });
    AddParam(kernels_params, "limit", "integer", "Rows to return (default 20, max 200).");
    AddParam(kernels_params, "offset", "integer", "Rows to skip, for paging.");
    AddTool(tools, 1, "list_kernels",
            "Every kernel in the workload with its aggregate dispatch statistics: "
            "kernel_id, invocation count, and total, mean, median, min and max "
            "duration in nanoseconds. Costs no database query.\n"
            "These are aggregates over every dispatch of that kernel, not "
            "individual dispatches - a compute trace does not record them "
            "separately, so there is no 'when did this one run'. A max far above "
            "the mean still tells you the kernel is unstable.",
            kernels_params);

    jt::Json kernel_params = ObjectParams();
    AddComputeScopeParams(kernel_params, true);
    AddTool(tools, 2, "kernel_summary",
            "One kernel's full name - the other tools shorten long ones - its "
            "dispatch statistics, its share of total kernel time, and its roofline "
            "intensity points if the trace recorded them. Use it after "
            "compute_overview names a kernel worth chasing.",
            kernel_params);

    jt::Json metrics_list_params = ObjectParams();
    AddComputeScopeParams(metrics_list_params, false);
    AddParam(metrics_list_params, "search", "string",
             "Find metrics by word, case-insensitive against name and "
             "description. For example \"cache\", \"occupancy\", \"MFMA\", "
             "\"bandwidth\". Returns ids, names and units.");
    AddParam(metrics_list_params, "describe", "array",
             "Dotted ids to explain rather than values to read. Returns each "
             "one's full description. Use it only when a name is not enough.");
    metrics_list_params["properties"]["describe"]["items"]["type"] = "string";
    AddTool(tools, 3, "list_metrics",
            "What this workload actually recorded, and where to find it. Costs no "
            "database query. Three ways to call it, cheapest first:\n"
            "1. No arguments: the tables. Each line is a table id, its category "
            "and table name, how many metrics it holds, and the value names (Avg, "
            "Min, Max, Peak and so on) it reports each one under. Start here - it "
            "is a few dozen lines and it is usually enough to pick the table "
            "you want.\n"
            "2. search=\"word\": the individual metrics matching that word, with "
            "their ids and units.\n"
            "3. describe=[ids]: what those metrics measure, in the profiler's own "
            "words.\n"
            "Call this before get_metrics, because the ids are the only thing you "
            "cannot know without it: they come from this trace's own definitions "
            "and vary with the GPU and the profiling mode. The names, by contrast, "
            "are the standard ones, so you can usually read a metric without "
            "describing it. A metric absent from this catalogue does not exist in "
            "this trace, whatever the architecture normally records.",
            metrics_list_params);

    jt::Json roofline_params = ObjectParams();
    AddComputeScopeParams(roofline_params, true);
    AddTool(tools, 4, "kernel_roofline",
            "The workload's roofline ceilings - peak bandwidth per memory level "
            "(HBM, L2, L1, LDS, L0) and peak compute per instruction type (MFMA and "
            "VALU at each precision) - and, when a kernel is named, that kernel's "
            "arithmetic intensity and achieved performance at each memory level.\n"
            "This is how you settle memory-bound versus compute-bound: a kernel "
            "sitting under the sloped bandwidth roof is limited by data movement, "
            "one near the flat compute ceiling by arithmetic. Costs no database "
            "query. Some traces record no roofline at all.",
            roofline_params);

    jt::Json triage_params = ObjectParams();
    AddComputeScopeParams(triage_params, true);
    AddTool(tools, 5, "kernel_triage",
            "The standard diagnostic panel for one kernel, in a single query. Call "
            "it once on the kernel that owns the time, before any get_metrics.\n"
            "It returns the launch geometry and resource allocation (grid and "
            "workgroup size, VGPRs, SGPRs, LDS and scratch), the speed-of-light "
            "summary (CU utilization, occupancy, per-pipe utilization, active "
            "threads per wavefront, cache hit rates), the arithmetic rates split "
            "by precision, the instruction mix, vL1D coalescing and the LDS bank "
            "conflict rate.\n"
            "This is one database query instead of the dozen searches and fetches "
            "it would take to assemble the same picture, and it is the difference "
            "between finding the defect that is there and confirming the one you "
            "already suspected: scratch, coalescing and the precision split all "
            "arrive whether or not you thought to ask for them. Follow up with "
            "get_metrics only for what the panel leaves open.",
            triage_params);

    jt::Json get_metrics_params = ObjectParams();
    AddComputeScopeParams(get_metrics_params, true);
    AddParam(get_metrics_params, "metrics", "array",
             "Dotted metric ids from list_metrics. \"2\" is a whole category, "
             "\"2.1\" a whole table, \"2.1.4\" one entry. Prefer a table id over "
             "listing its entries. Names are not accepted - pass the ids.");
    get_metrics_params["properties"]["metrics"]["items"]["type"] = "string";
    AddParam(get_metrics_params, "scope", "string",
             "kernel (default) reads the kernel named by kernel_id or kernel_name. "
             "workload reads the workload's own values and takes no kernel_id or "
             "kernel_name.");
    get_metrics_params["properties"]["scope"]["enum"] =
        MakeStringEnum({ "kernel", "workload" });
    get_metrics_params["required"][0] = "metrics";
    AddTool(tools, 6, "get_metrics",
            "Read hardware metric values. Like kernel_triage, this queries the "
            "database, so scope it: name the table you want rather than a "
            "category, and one kernel rather than the workload.\n"
            "Pass scope=\"workload\" to read the workload's own values instead of "
            "one kernel's. Older compute traces do not carry workload-scope values "
            "at all, and come back empty rather than failing - that is a limitation "
            "of the trace, not an error to retry.\n"
            "Each value comes back under the value names its table defines, so a "
            "single metric may return an average and a peak. Report the one you "
            "actually mean.",
            get_metrics_params);

    jt::Json pc_params = ObjectParams();
    AddComputeScopeParams(pc_params, true);
    AddParam(pc_params, "limit", "integer",
             "Instructions to list, most-sampled first (default 10, max 30).");
    AddTool(tools, 7, "kernel_pc_samples",
            "Where one kernel's waves were when the profiler sampled them: the "
            "instructions holding the most PC samples, how many of those samples "
            "were issuing or stalled, the reasons the profiler recorded, and the "
            "source line each instruction maps to.\n"
            "PC sampling is a capture of its own - rocprof-compute cannot record it "
            "in the same pass as the hardware counters - so a trace usually has one "
            "or the other. When this trace has none the tool says so; that is the "
            "trace, not a failure, and not worth retrying. Call it when the workload "
            "records no metrics, or when the question is where inside a kernel the "
            "time goes. The first call on a kernel reads the database; later ones do "
            "not.",
            pc_params);

    jt::Json tab_params = ObjectParams();
    AddParam(tab_params, "name", "string",
             "Tab to switch to. Use its tab_ ref when listed; a unique part of "
             "its name also works. Omit to list every tab that is available.");
    AddTool(tools, 8, "switch_tab",
            "Switch between the open traces. Only call this when the user asked "
            "you to change tabs. Call with no name to list what is open.",
            tab_params);

    jt::Json next_params = ObjectParams();
    AddParam(next_params, "steps", "array",
             "Two or three short follow-ups the user can click, most useful first. "
             "Each is a complete thing they would type, under 80 characters.");
    next_params["properties"]["steps"]["items"]["type"] = "string";
    next_params["required"][0] = "steps";
    AddTool(tools, 9, "offer_next_steps",
            "Puts stacked buttons under the chat for what to look at next. Call it "
            "as the last tool of an investigation, then write your answer in the "
            "response after it. Do not list those same options in the prose.\n"
            "Every step must be answerable from THIS profile with the tools you "
            "have. You are looking at one workload and there is nothing to compare "
            "it against: you cannot open a second trace, re-run the code, profile a "
            "modified kernel, or read a system trace. So never offer to compare "
            "against a fixed, tiled, padded, coalesced or otherwise improved "
            "version, and never offer to measure what a change would do - clicking "
            "it only produces an apology. Offer another metric table, another "
            "kernel in this workload, or a different reading of what you already "
            "have.\n"
            "The best follow-ups are the questions your answer raised but could "
            "not settle - which cache is missing, whether occupancy is the limit, "
            "how another kernel in this same workload compares, what the "
            "instruction mix says. A question you can already answer in one call "
            "is a weak thing to offer.",
            next_params);

    if constexpr(ASSISTANT_REMOTE_PROFILING_ENABLED)
    {
        AddProfilingTools(tools);
    }
    return tools;
}

}  // namespace

// The schema goes out with every tools-on round and never varies, so each kind
// is assembled once instead of being rebuilt from several hundred literals on
// the worker thread each time. Function-local static initialisation is
// thread-safe, and the caller still gets its own copy to put in the request
// body.
jt::Json
BuildAssistantToolsJson(bool is_compute)
{
    if(is_compute)
    {
        static const jt::Json compute_tools = MakeAssistantComputeToolsJson();
        return compute_tools;
    }
    static const jt::Json tools = MakeAssistantToolsJson();
    return tools;
}

jt::Json
BuildAssistantRemoteSetupToolsJson()
{
    static const jt::Json setup_tools = [] {
        jt::Json tools;
        tools.setArray();
        if constexpr(ASSISTANT_REMOTE_PROFILING_ENABLED)
        {
            AddProfilingTools(tools);
        }
        return tools;
    }();
    return setup_tools;
}

// The line the panel shows under the transcript while a tool runs. Searches
// both sets: the panel labels whatever the model called, and a name means the
// same thing whichever trace is in front.
std::string
AssistantToolStatusLabel(const std::string& tool_name)
{
    if constexpr(ASSISTANT_REMOTE_PROFILING_ENABLED)
    {
        for(const AssistantToolLabel& label : ASSISTANT_PROFILING_TOOL_LABELS)
        {
            if(tool_name == label.name)
            {
                return label.status;
            }
        }
    }
    for(const AssistantToolLabel& label : ASSISTANT_TOOL_LABELS)
    {
        if(tool_name == label.name)
        {
            return label.status;
        }
    }
    for(const AssistantToolLabel& label : ASSISTANT_COMPUTE_TOOL_LABELS)
    {
        if(tool_name == label.name)
        {
            return label.status;
        }
    }
    return "Using " + tool_name + "...";
}

}  // namespace View
}  // namespace RocProfVis
