// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// Tools that read the trace, and the formatters that turn what they read into
// text. Request ids and result slots are shared with the normal UI, so every
// tool here checks IsRequestPending around its query (the table tools in
// FetchStartedResult) and reports whether it started the fetch; the panel
// needs that to know the rows are its own.
#include "rocprofvis_ai_tools_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "json.h"

#include "model/rocprofvis_analysis_model.h"
#include "model/rocprofvis_common_defs.h"
#include "model/rocprofvis_summary_model.h"
#include "model/rocprofvis_tables_model.h"
#include "model/rocprofvis_timeline_model.h"
#include "model/rocprofvis_topology_model.h"
#include "rocprofvis_ai_process_view.h"
#include "rocprofvis_ai_tool_query.h"
#include "rocprofvis_ai_tool_schema.h"
#include "rocprofvis_ai_trace_compare.h"
#include "rocprofvis_c_interface_types.h"
#include "rocprofvis_controller_enums.h"
#include "rocprofvis_core_string_utils.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_json_utils.h"
#include "rocprofvis_requests.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_timeline_selection.h"
#include "rocprofvis_utils.h"

namespace RocProfVis
{
namespace View
{

namespace
{

constexpr size_t   ASSISTANT_MAX_TRACKS       = 32;
constexpr size_t   ASSISTANT_MAX_LIST_TRACKS  = 80;
constexpr size_t   ASSISTANT_MAX_RESULT_CHARS = 20000;
constexpr size_t   ASSISTANT_MAX_CALL_STACK   = 40;
constexpr size_t   ASSISTANT_MAX_FLOW_ROWS    = 20;
constexpr size_t   ASSISTANT_MAX_EXT_ROWS     = 40;
constexpr size_t   ASSISTANT_MAX_EVENT_ARGS   = 40;
constexpr size_t   ASSISTANT_MAX_SEARCH_TERMS = 8;
constexpr size_t   ASSISTANT_OVERVIEW_BINS    = 32;
constexpr size_t   ASSISTANT_OVERVIEW_TRACKS  = 12;
constexpr double   ASSISTANT_OVERVIEW_SCALE   = 100.0;
// Processes, or scopes of one summary level, named one by one before the rest
// are only counted.
constexpr size_t   ASSISTANT_OVERVIEW_PROCESSES = 16;
// Names per event family when scopes are put side by side.
constexpr size_t   ASSISTANT_SIDE_BY_SIDE_NAMES = 12;
/*
 * Where the duration column sits in each table today.
 *
 * Only reached on the first query of a session: the column is resolved by name
 * first, but that reads the header off a table nothing has fetched into yet, so
 * the very first call has no header to search and lands here. A fallback that
 * names the wrong column does not fail - the controller sorts by whatever is at
 * that index - so AssistantFetchNeedsRerun has the read run again; getting it
 * right here saves that second query.
 *
 * COUNT EVERY COLUMN, INCLUDING THE ONES NOT PRINTED. These index the table's
 * own header, and FormatTableSnapshot drops the "__" service columns on the way
 * out - so the position a column appears at in a tool result is not its index
 * here. The kernel instance table carries __op at 0, which is why duration is
 * 16 and not the 15 it looks like in a printed row. Sorting by 15 asks for
 * "end", and descending "end" returns the last dispatch of the trace rather
 * than the longest: the slowest matvec came back as a 116 us instance that
 * happened to run last, while the true maximum was 12.77 ms.
 *
 * These are per table because the layouts differ. The instance layouts are
 * the select orders in RocprofDatabase::GetEventOperationQuery:
 *   top events       name Invocations DurationTotal DurationAvg ...
 *                    (no __op, so DurationTotal really is 2)
 *   kernel instances __op id __uuid category name stream queue node PID TID
 *                    AgentAbsoluteIndex AgentType AgentTypeIndex AgentName
 *                    start end duration ...
 *   memory instances the same through duration (allocations carry type and
 *                    copies name at 4; the merge appends the other at the
 *                    end, so duration stays 16)
 *   thread instances __op id __uuid category name node PID TID start end
 *                    duration ...
 */
constexpr uint64_t ASSISTANT_DURATION_COLUMN                  = 2;
constexpr uint64_t ASSISTANT_KERNEL_INSTANCE_DURATION_COLUMN  = 16;
constexpr uint64_t ASSISTANT_MEMORY_INSTANCE_DURATION_COLUMN  = 16;
constexpr uint64_t ASSISTANT_THREAD_INSTANCE_DURATION_COLUMN  = 10;

// Furthest a tool may page into a result set. limit is clamped too, but without
// a ceiling here the model could ask the database to skip billions of rows.
constexpr uint64_t ASSISTANT_MAX_OFFSET = 1000000;

// The summary's remainder row, which totals every name past its top list and
// is not an event of its own.
constexpr const char* ASSISTANT_SUMMARY_REMAINDER_NAME = "Others";

// What get_summary answers when the summary loaded with nothing in it.
constexpr const char* ASSISTANT_EMPTY_SUMMARY_REPLY =
    "The summary loaded and holds no kernel, memory or thread activity. Use "
    "top_events or track_events to see what this trace does hold.";

// Names compare_traces lists per event family when not told otherwise, and the
// most it will list. Every row is two runs' figures, so a page costs double.
constexpr int32_t ASSISTANT_COMPARE_DEFAULT_ROWS = 10;
constexpr int32_t ASSISTANT_COMPARE_MAX_ROWS     = 50;

// The categories top_events accepts. The model slot and request id are not
// per-category: the assistant waits on one table at a time, so its five
// categories share one of each, and neither is the tab's.
struct TopEventsSpec
{
    const char*                        key;
    rocprofvis_controller_table_type_t controller_type;
    rocprofvis_dm_event_operation_t    op;
};

const TopEventsSpec k_top_event_specs[] = {
    { "dispatch", kRPVControllerTableTypeDispatchEvents,
      kRocProfVisDmOperationDispatch },
    { "memory_copy", kRPVControllerTableTypeMemoryCopyEvents,
      kRocProfVisDmOperationMemoryCopy },
    { "memory_alloc", kRPVControllerTableTypeMemoryAllocationEvents,
      kRocProfVisDmOperationMemoryAllocate },
    { "instrumented", kRPVControllerTableTypeInstrumentedEvents,
      kRocProfVisDmOperationLaunch },
    { "sampled", kRPVControllerTableTypeSampledEvents,
      kRocProfVisDmOperationLaunchSample },
};

// Stamps a table read as the assistant's. That is what routes it to its own
// request id, its own controller table, and its own model slot, so asking a
// question never rewrites the rows, sort or row count a tab is showing.
// Every FetchTable call in this file goes through here.
template <typename Params>
Params
AsAssistantRead(Params params)
{
    params.m_client_id = DataProvider::ASSISTANT_CLIENT_ID;
    return params;
}

// Reports whether a column name is one of the model's internal "__" names.
bool
NameLooksInternal(const std::string& name)
{
    return name.size() >= 2 && name[0] == '_' && name[1] == '_';
}

// Keeps the internal ids the model must pass back to goto or event_details.
bool
KeepInternalColumn(const std::string& name)
{
    return name == "__uuid" || name == "__trackId" || name == "__streamTrackId";
}

// Reports whether a column must be quoted when it is written out for the model.
//
// A uuid packs an id, a node and an operation into 64 bits and prints as 19
// digits. Sent back as a JSON number it is parsed through a double, whose
// mantissa runs out at 2^53, so it returns rounded to the nearest multiple of
// 512 - a different event, answered about confidently. Quoting the value here
// is what makes the model quote it back, and a quoted id is read exactly.
bool
ColumnNeedsQuoting(const std::string& name)
{
    return name == "__uuid";
}

// Clamps a requested row count so one tool call cannot ask for the world.
size_t
ClampRowLimit(int32_t requested)
{
    if(requested <= 0)
    {
        return ASSISTANT_DEFAULT_ROW_LIMIT;
    }
    return std::min(static_cast<size_t>(requested), ASSISTANT_MAX_ROW_LIMIT);
}

// The "limit" argument every row-returning tool accepts, already clamped.
size_t
RowLimitFromArgs(const jt::Json& args)
{
    return ClampRowLimit(JsonUtils::GetInt(
        args, "limit", static_cast<int32_t>(ASSISTANT_DEFAULT_ROW_LIMIT)));
}

// Clamps how far a tool may page in, for the same reason as ClampRowLimit: the
// number comes from the model and reaches the database unchanged otherwise.
uint64_t
ClampOffset(uint64_t requested)
{
    return std::min(requested, ASSISTANT_MAX_OFFSET);
}

// The row offset a paging tool was asked for, bounded. Every table read goes
// through here so none of them can forget to clamp.
uint64_t
OffsetFromArgs(const jt::Json& args)
{
    return ClampOffset(JsonU64(args, "offset", 0));
}

// Formats a percentage to one decimal place, the way the UI shows it.
std::string
FormatPercent(float value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1f", static_cast<double>(value));
    return std::string(buffer);
}

// The get_summary spelling of an aggregation level.
const char*
SummaryLevelName(rocprofvis_analysis_summary_aggregation_level_t level)
{
    const char* name = "trace";
    switch(level)
    {
        case kRPVAnalysisSummaryAggregationLevelNode:
        {
            name = "node";
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelProcessor:
        {
            name = "processor";
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelProcess:
        {
            name = "process";
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelThread:
        {
            name = "thread";
            break;
        }
        default:
        {
            break;
        }
    }
    return name;
}

// Parses get_summary's level argument. __kRPVAnalysisSummaryAggregationLevelLast
// when it names no level.
rocprofvis_analysis_summary_aggregation_level_t
SummaryLevelFromName(const std::string& name)
{
    const std::string lowered = Core::String::to_lower_copy(name);
    rocprofvis_analysis_summary_aggregation_level_t level =
        __kRPVAnalysisSummaryAggregationLevelLast;
    if(lowered == "trace")
    {
        level = kRPVAnalysisSummaryAggregationLevelTrace;
    }
    else if(lowered == "node")
    {
        level = kRPVAnalysisSummaryAggregationLevelNode;
    }
    else if(lowered == "processor" || lowered == "device" || lowered == "gpu" ||
            lowered == "cpu")
    {
        level = kRPVAnalysisSummaryAggregationLevelProcessor;
    }
    else if(lowered == "process")
    {
        level = kRPVAnalysisSummaryAggregationLevelProcess;
    }
    else if(lowered == "thread")
    {
        level = kRPVAnalysisSummaryAggregationLevelThread;
    }
    return level;
}

// Parses get_summary_event_metrics' category argument.
// __kRPVAnalysisSummaryCategoryLast when it names no category.
rocprofvis_analysis_summary_category_t
SummaryCategoryFromName(const std::string& name)
{
    const std::string lowered = Core::String::to_lower_copy(name);
    rocprofvis_analysis_summary_category_t category = __kRPVAnalysisSummaryCategoryLast;
    if(lowered == "kernel" || lowered == "kernels" || lowered == "dispatch")
    {
        category = kRPVAnalysisSummaryCategoryKernel;
    }
    else if(lowered == "memory")
    {
        category = kRPVAnalysisSummaryCategoryMemory;
    }
    else if(lowered == "thread" || lowered == "threads" || lowered == "launch")
    {
        category = kRPVAnalysisSummaryCategoryThread;
    }
    return category;
}

// The top_events categories that rank every name of a summary category.
const char*
SummaryCategoryTopEvents(rocprofvis_analysis_summary_category_t category)
{
    const char* top_events = "dispatch";
    if(category == kRPVAnalysisSummaryCategoryMemory)
    {
        top_events = "memory_copy or memory_alloc";
    }
    else if(category == kRPVAnalysisSummaryCategoryThread)
    {
        top_events = "instrumented or sampled";
    }
    return top_events;
}

// The topology object a summary scope describes, nullptr at the trace level.
const TopologyNode*
SummaryScopeNode(const SummaryInfo::AggregateMetrics& metrics)
{
    const TopologyNode* node = nullptr;
    switch(metrics.type)
    {
        case kRPVAnalysisSummaryAggregationLevelNode:
        {
            node = metrics.info.node;
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelProcessor:
        {
            node = metrics.info.processor;
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelProcess:
        {
            node = metrics.info.process;
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelThread:
        {
            node = metrics.info.thread;
            break;
        }
        default:
        {
            break;
        }
    }
    return node;
}

// "GPU0", "CPU1", the way the Summary view numbers a processor.
std::string
processor_short_name(const ProcessorInfo& processor)
{
    return (processor.type == kRPVControllerProcessorTypeGPU   ? "GPU"
            : processor.type == kRPVControllerProcessorTypeCPU ? "CPU"
                                                               : "processor ") +
           std::to_string(processor.type_index);
}

// A readable name for a summary scope, matching how the Summary view labels it.
std::string
SummaryScopeLabel(const SummaryInfo::AggregateMetrics& metrics)
{
    std::string label = "trace (every node, device, process and thread)";
    switch(metrics.type)
    {
        case kRPVAnalysisSummaryAggregationLevelNode:
        {
            label = "node " + (metrics.info.node ? metrics.info.node->host_name
                                                 : std::string("?"));
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelProcessor:
        {
            if(metrics.info.processor)
            {
                label = processor_short_name(*metrics.info.processor) + ": " +
                        metrics.info.processor->product_name;
            }
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelProcess:
        {
            if(metrics.info.process)
            {
                label = "process " + std::to_string(metrics.info.process->pid) +
                        ": " + metrics.info.process->command;
            }
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelThread:
        {
            if(metrics.info.thread)
            {
                label = "thread " + metrics.info.thread->GetName();
            }
            break;
        }
        default:
        {
            break;
        }
    }
    return label;
}

// Total duration of one event category at a summary scope, 0 when it has none.
uint64_t
SummaryCategoryTotalNs(const SummaryModel&                    model,
                       const SummaryInfo::AggregateMetrics&   metrics,
                       rocprofvis_analysis_summary_category_t category)
{
    const SummaryInfo::TopOpEvents* events = model.TopOpEvents(metrics, category);
    return events
               ? events->metrics[kRPVAnalysisSummaryTopEventsMetricDurationSum]
                     .numeric.uint
               : 0;
}

// A topology id as a JSON string. Node hashes and second-file instance bits
// both sit above 2^53, where a JSON number loses its last digits, so every
// summary id goes out quoted like a __uuid.
std::string
quoted_id(uint64_t id)
{
    return "\"" + std::to_string(id) + "\"";
}

// The host a summary scope belongs to, empty at the trace level.
std::string
summary_scope_host(const SummaryInfo::AggregateMetrics& metrics)
{
    const TopologyNode* node = SummaryScopeNode(metrics);
    const TopologyNode* host = node == nullptr ? nullptr
                               : node->GetNodeType() == TopologyNodeType::kNode
                                   ? node
                                   : node->GetParent(TopologyNodeType::kNode);
    return host ? static_cast<const NodeInfo*>(host)->host_name : std::string();
}

// The short name a side-by-side summary puts on every row for a scope: the host,
// host:GPU0, the pid, or the tid.
std::string
summary_scope_tag(const SummaryInfo::AggregateMetrics& metrics)
{
    std::string tag = "trace";
    switch(metrics.type)
    {
        case kRPVAnalysisSummaryAggregationLevelNode:
        {
            tag = summary_scope_host(metrics);
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelProcessor:
        {
            if(metrics.info.processor)
            {
                const std::string host = summary_scope_host(metrics);
                const std::string name = processor_short_name(*metrics.info.processor);
                tag                    = host.empty() ? name : host + ":" + name;
            }
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelProcess:
        {
            if(metrics.info.process)
            {
                tag = std::to_string(metrics.info.process->pid);
            }
            break;
        }
        case kRPVAnalysisSummaryAggregationLevelThread:
        {
            if(metrics.info.thread)
            {
                tag = std::to_string(metrics.info.thread->tid);
            }
            break;
        }
        default:
        {
            break;
        }
    }
    return tag;
}

// The tags of several scopes put side by side, each naming only one of them.
std::vector<std::string>
summary_scope_tags(const std::vector<const SummaryInfo::AggregateMetrics*>& scopes)
{
    std::vector<std::string> tags;
    std::vector<std::string> hosts;
    tags.reserve(scopes.size());
    hosts.reserve(scopes.size());
    for(const SummaryInfo::AggregateMetrics* scope : scopes)
    {
        tags.push_back(summary_scope_tag(*scope));
        hosts.push_back(summary_scope_host(*scope));
    }
    return unique_scope_tags(std::move(tags), hosts);
}

// Whether a summary aggregation level can ever hold an event family.
bool
level_holds_category(rocprofvis_analysis_summary_aggregation_level_t level,
                     rocprofvis_analysis_summary_category_t          category)
{
    if(level == kRPVAnalysisSummaryAggregationLevelTrace ||
       level == kRPVAnalysisSummaryAggregationLevelNode)
    {
        return true;
    }
    if(category == kRPVAnalysisSummaryCategoryKernel ||
       category == kRPVAnalysisSummaryCategoryMemory)
    {
        return level == kRPVAnalysisSummaryAggregationLevelProcessor;
    }
    if(category == kRPVAnalysisSummaryCategoryThread)
    {
        return level == kRPVAnalysisSummaryAggregationLevelProcess ||
               level == kRPVAnalysisSummaryAggregationLevelThread;
    }
    return false;
}

// Whether a specific scope can hold an event family. A CPU runs no kernels, and
// its zero beside the GPUs would hide how far apart they are.
bool
scope_holds_category(const SummaryInfo::AggregateMetrics&   metrics,
                     rocprofvis_analysis_summary_category_t category)
{
    if(!level_holds_category(metrics.type, category))
    {
        return false;
    }
    return category != kRPVAnalysisSummaryCategoryKernel ||
           metrics.type != kRPVAnalysisSummaryAggregationLevelProcessor ||
           (metrics.info.processor != nullptr &&
            metrics.info.processor->type == kRPVControllerProcessorTypeGPU);
}

// Explains which summary levels hold an event family when asked at a level
// that carries none, so zeroed-out rows are never read as "none ran".
std::string
wrong_category_level_note(rocprofvis_analysis_summary_aggregation_level_t level,
                          rocprofvis_analysis_summary_category_t          category)
{
    if(category == kRPVAnalysisSummaryCategoryKernel)
    {
        return std::string("Kernels are summarized per GPU, not at ") +
               SummaryLevelName(level) +
               " scope. Use level=processor (on a GPU), level=node, or omit level "
               "for the trace-wide summary.\n";
    }
    if(category == kRPVAnalysisSummaryCategoryMemory)
    {
        return std::string("Memory operations are summarized per processor, not at ") +
               SummaryLevelName(level) +
               " scope. Use level=processor, level=node, or omit level for the "
               "trace-wide summary.\n";
    }
    return std::string("Thread operations are summarized per process and thread, not "
                       "at ") +
           SummaryLevelName(level) +
           " scope. Use level=process, level=thread, level=node, or omit level for "
           "the trace-wide summary.\n";
}

// One event family at a summary scope, as the figures the run and scope
// comparisons take: the "Others" remainder becomes the truncated flag it
// stands for.
RunCategoryFigures
summary_scope_figures(const SummaryModel&                    model,
                      const SummaryInfo::AggregateMetrics&   metrics,
                      rocprofvis_analysis_summary_category_t category)
{
    RunCategoryFigures              figures;
    const SummaryInfo::TopOpEvents* events = model.TopOpEvents(metrics, category);
    if(events == nullptr)
    {
        return figures;
    }
    figures.total_ns =
        events->metrics[kRPVAnalysisSummaryTopEventsMetricDurationSum].numeric.uint;
    figures.calls =
        events->metrics[kRPVAnalysisSummaryTopEventsMetricInvocations].numeric.uint;
    for(const SummaryInfo::TopOpEvents::Event& event : events->top)
    {
        if(event.name == ASSISTANT_SUMMARY_REMAINDER_NAME)
        {
            figures.truncated = true;
            continue;
        }
        RunEventFigures entry;
        entry.name = event.name;
        entry.total_ns =
            event.metrics[kRPVAnalysisSummaryTopEventMetricDurationSum].numeric.uint;
        entry.calls =
            event.metrics[kRPVAnalysisSummaryTopEventMetricInvocations].numeric.uint;
        figures.events.push_back(entry);
    }
    return figures;
}

// Every scope at one level of the summary tree, in the order the sub_metrics
// lists print them.
void
collect_summary_scopes(const SummaryInfo::AggregateMetrics&               metrics,
                       rocprofvis_analysis_summary_aggregation_level_t    level,
                       std::vector<const SummaryInfo::AggregateMetrics*>& scopes_out)
{
    if(metrics.type == level)
    {
        scopes_out.push_back(&metrics);
        return;
    }
    for(const SummaryInfo::AggregateMetrics& sub : metrics.sub_metrics)
    {
        collect_summary_scopes(sub, level, scopes_out);
    }
}

// Whether a level can be listed side by side: everything below the trace.
bool
is_side_by_side_level(rocprofvis_analysis_summary_aggregation_level_t level)
{
    return level == kRPVAnalysisSummaryAggregationLevelNode ||
           level == kRPVAnalysisSummaryAggregationLevelProcessor ||
           level == kRPVAnalysisSummaryAggregationLevelProcess ||
           level == kRPVAnalysisSummaryAggregationLevelThread;
}

// Writes one summary top event: its name, share, calls and total. With spread, also
// its average, min and max, which only get_summary_event_metrics reports.
void
AppendSummaryEvent(std::ostringstream& out, const SummaryInfo::TopOpEvents::Event& event,
                   bool spread)
{
    out << event.name << "  pct="
        << FormatPercent(
               event.metrics[kRPVAnalysisSummaryTopEventMetricDurationPct].numeric.flt *
               100.0f)
        << "  calls="
        << event.metrics[kRPVAnalysisSummaryTopEventMetricInvocations].numeric.uint
        << "  sum_ns="
        << nanosecond_to_str(static_cast<double>(
               event.metrics[kRPVAnalysisSummaryTopEventMetricDurationSum].numeric.uint));
    if(spread)
    {
        out << "  avg_ns="
            << nanosecond_to_str(
                   event.metrics[kRPVAnalysisSummaryTopEventMetricDurationAvg]
                       .numeric.dbl)
            << "  min_ns="
            << nanosecond_to_str(static_cast<double>(
                   event.metrics[kRPVAnalysisSummaryTopEventMetricDurationMin]
                       .numeric.uint))
            << "  max_ns="
            << nanosecond_to_str(static_cast<double>(
                   event.metrics[kRPVAnalysisSummaryTopEventMetricDurationMax]
                       .numeric.uint));
    }
}

// Writes one event category's top events at a summary scope, skipped when empty.
void
AppendSummaryTopEvents(std::ostringstream& out, const char* label,
                       const SummaryInfo::TopOpEvents* events)
{
    if(events &&
       events->metrics[kRPVAnalysisSummaryTopEventsMetricDurationSum].numeric.uint > 0)
    {
        out << label << ": total_ns="
            << nanosecond_to_str(static_cast<double>(
                   events->metrics[kRPVAnalysisSummaryTopEventsMetricDurationSum]
                       .numeric.uint))
            << " invocations="
            << events->metrics[kRPVAnalysisSummaryTopEventsMetricInvocations].numeric.uint
            << "\n";
        for(size_t i = 0; i < events->top.size(); ++i)
        {
            out << "  " << (i + 1) << ". ";
            AppendSummaryEvent(out, events->top[i], false);
            out << "\n";
        }
    }
}

// Writes one summary counter: its name, units, processor class, and its mean, min,
// max and standard deviation.
void
AppendSummaryCounter(std::ostringstream&                   out,
                     const SummaryInfo::Counters::Counter& counter,
                     const char*                           processor_class)
{
    out << counter.info->GetName();
    if(!counter.info->units.empty())
    {
        out << " [" << counter.info->units << "]";
    }
    out << " class=" << processor_class << " mean="
        << counter.metrics[kRPVAnalysisSummaryCounterMetricMean].numeric.dbl
        << " min=" << counter.metrics[kRPVAnalysisSummaryCounterMetricMin].numeric.dbl
        << " max=" << counter.metrics[kRPVAnalysisSummaryCounterMetricMax].numeric.dbl
        << " std_dev="
        << counter.metrics[kRPVAnalysisSummaryCounterMetricStdDev].numeric.dbl;
}

// Lists the sub-metrics of a summary scope, each with the level and id that
// get_summary takes to drill into it.
void
AppendSummarySubMetrics(std::ostringstream& out, const SummaryModel& model,
                        const SummaryInfo::AggregateMetrics& metrics)
{
    if(!metrics.sub_metrics.empty())
    {
        out << "sub_metrics:\n";
        for(const SummaryInfo::AggregateMetrics& sub : metrics.sub_metrics)
        {
            const TopologyNode* node = SummaryScopeNode(sub);
            const uint64_t      id   = node ? node->GetId() : 0;
            out << "  level=" << SummaryLevelName(sub.type) << " id=" << quoted_id(id)
                << " label=" << SummaryScopeLabel(sub) << " kernels_ns="
                << SummaryCategoryTotalNs(model, sub, kRPVAnalysisSummaryCategoryKernel)
                << " memory_ns="
                << SummaryCategoryTotalNs(model, sub, kRPVAnalysisSummaryCategoryMemory)
                << " thread_ns="
                << SummaryCategoryTotalNs(model, sub, kRPVAnalysisSummaryCategoryThread)
                << " counters="
                << sub.gpu.counters.list.size() + sub.cpu.counters.list.size() << "\n";
        }
        out << "note: the values above cover this scope only. Call get_summary with a "
               "sub-metric's level and id to see its own top events, or "
               "get_summary_counter_stats with them to read a node's or processor's "
               "counters.\n";
    }
}

// Renders one summary scope: its top kernels, memory and thread operations, how many
// counters it summarized, and the sub-metrics below it. The counters themselves are
// left to get_summary_counter_stats, since their number has no bound.
std::string
FormatSummaryScope(const SummaryModel&                  model,
                   const SummaryInfo::AggregateMetrics& metrics)
{
    std::ostringstream out;
    out << "scope: " << SummaryScopeLabel(metrics) << "\n";
    AppendSummaryTopEvents(out, "kernels",
                           model.TopOpEvents(metrics, kRPVAnalysisSummaryCategoryKernel));
    AppendSummaryTopEvents(out, "memory_ops",
                           model.TopOpEvents(metrics, kRPVAnalysisSummaryCategoryMemory));
    AppendSummaryTopEvents(out, "thread_ops",
                           model.TopOpEvents(metrics, kRPVAnalysisSummaryCategoryThread));
    if(SummaryCategoryTotalNs(model, metrics, kRPVAnalysisSummaryCategoryKernel) == 0 &&
       SummaryCategoryTotalNs(model, metrics, kRPVAnalysisSummaryCategoryMemory) == 0 &&
       SummaryCategoryTotalNs(model, metrics, kRPVAnalysisSummaryCategoryThread) == 0)
    {
        out << "note: no kernel, memory or thread activity at this scope. Call "
               "top_events category=dispatch, memory_copy, memory_alloc, instrumented "
               "or sampled to rank events directly.\n";
    }
    if(!metrics.gpu.counters.list.empty() || !metrics.cpu.counters.list.empty())
    {
        out << "counters: "
            << metrics.gpu.counters.list.size() + metrics.cpu.counters.list.size()
            << " - call get_summary_counter_stats to read them\n";
    }
    AppendSummarySubMetrics(out, model, metrics);
    return out.str();
}

// Depth-first search for the summary scope at level with topology id.
const SummaryInfo::AggregateMetrics*
FindSummaryScope(const SummaryInfo::AggregateMetrics&            metrics,
                 rocprofvis_analysis_summary_aggregation_level_t level, uint64_t id)
{
    const SummaryInfo::AggregateMetrics* found = nullptr;
    const TopologyNode*                  node  = SummaryScopeNode(metrics);
    if(metrics.type == level && node && node->GetId() == id)
    {
        found = &metrics;
    }
    for(size_t i = 0; i < metrics.sub_metrics.size() && found == nullptr; i++)
    {
        found = FindSummaryScope(metrics.sub_metrics[i], level, id);
    }
    return found;
}

// Caps a tool result so one big table cannot fill the model's context.
std::string
TrimResult(std::string text)
{
    return TrimAssistantText(std::move(text), ASSISTANT_MAX_RESULT_CHARS,
                             "\n... truncated ...\n");
}

// Maps a category name, plus the synonyms the model likes, to its table spec.
const TopEventsSpec*
FindTopEventsSpec(const std::string& category)
{
    const std::string lowered = Core::String::to_lower_copy(category);
    std::string       key     = lowered;
    if(key == "kernel" || key == "kernels" || key == "dispatch_events")
    {
        key = "dispatch";
    }
    else if(key == "copy" || key == "memcpy" || key == "memory-copy")
    {
        key = "memory_copy";
    }
    else if(key == "alloc" || key == "allocate" || key == "memory-alloc")
    {
        key = "memory_alloc";
    }
    else if(key == "cpu" || key == "thread" || key == "launch")
    {
        key = "instrumented";
    }
    else if(key == "sample" || key == "sampling")
    {
        key = "sampled";
    }

    for(const TopEventsSpec& spec : k_top_event_specs)
    {
        if(key == spec.key)
        {
            return &spec;
        }
    }
    return nullptr;
}

// The line that tells the model a read without track_ids did not cover every
// track, so it does not report a subset as the whole trace. Empty when it did.
std::string
TrackCapNote(size_t used, size_t total)
{
    if(total <= used)
    {
        return std::string();
    }
    return "tracks: first " + std::to_string(used) + " of " + std::to_string(total) +
           " - pass track_ids to read the others\n";
}

// The tracks: line for a read that took the timeline selection. A selection
// that holds every track with the operation narrows nothing, so only the cap
// can earn a line then.
std::string
SelectedTracksNote(size_t used, size_t selected, size_t total)
{
    if(selected >= total)
    {
        return TrackCapNote(used, total);
    }
    const std::string count = used < selected ? "the first " + std::to_string(used) +
                                                    " of the " + std::to_string(selected) +
                                                    " selected"
                                              : "the " + std::to_string(used) + " selected";
    return "tracks: " + count + ", of " + std::to_string(total) +
           " in all - pass track_ids to read the others\n";
}

// Prefers the selected tracks that carry an operation, else every such track.
// note_out is set when that leaves some of them out.
std::vector<uint64_t>
TracksForOperation(const AssistantToolContext&     context,
                   rocprofvis_dm_event_operation_t op, std::string& note_out)
{
    std::vector<uint64_t> selected;
    if(context.timeline_selection != nullptr)
    {
        context.timeline_selection->GetSelectedTracks(selected);
    }

    std::vector<uint64_t> matching;
    matching.reserve(ASSISTANT_MAX_TRACKS);
    for(uint64_t track_id : selected)
    {
        const TrackInfo* track =
            context.data_provider->DataModel().GetTimeline().GetTrack(track_id);
        if(track != nullptr && track->operation_types.count(op) > 0 &&
           track->track_type == kRPVControllerTrackTypeEvents)
        {
            matching.push_back(track_id);
        }
    }

    std::vector<uint64_t>               every;
    const std::vector<const TrackInfo*> tracks =
        context.data_provider->DataModel().GetTimeline().GetTrackList();
    for(const TrackInfo* track : tracks)
    {
        if(track == nullptr)
        {
            continue;
        }
        if(track->operation_types.count(op) == 0)
        {
            continue;
        }
        if(track->track_type != kRPVControllerTrackTypeEvents)
        {
            continue;
        }
        every.push_back(track->id);
    }

    // The cap is applied last, so the note can count the tracks it left out.
    const size_t total = every.size();
    if(matching.empty())
    {
        matching.swap(every);
    }
    const size_t candidates = matching.size();
    matching.resize(std::min(candidates, ASSISTANT_MAX_TRACKS));
    note_out = SelectedTracksNote(matching.size(), candidates, total);
    return matching;
}

// Lists the tracks of one kind, for a tool the model called without track ids.
// note_out is set when the cap left some of them out.
std::vector<uint64_t>
TracksOfType(const AssistantToolContext&        context,
             rocprofvis_controller_track_type_t wanted, std::string& note_out)
{
    std::vector<uint64_t>               tracks;
    const std::vector<const TrackInfo*> all =
        context.data_provider->DataModel().GetTimeline().GetTrackList();
    for(const TrackInfo* track : all)
    {
        if(track == nullptr || track->track_type != wanted)
        {
            continue;
        }
        tracks.push_back(track->id);
    }
    const size_t total = tracks.size();
    tracks.resize(std::min(total, ASSISTANT_MAX_TRACKS));
    note_out = TrackCapNote(tracks.size(), total);
    return tracks;
}

// Drops named tracks of the wrong kind, so counter and event reads stay apart.
std::vector<uint64_t>
KeepTracksOfType(const AssistantToolContext& context, const std::vector<uint64_t>& tracks,
                 rocprofvis_controller_track_type_t wanted)
{
    const TimelineModel&  timeline = context.data_provider->DataModel().GetTimeline();
    std::vector<uint64_t> kept;
    kept.reserve(tracks.size());
    for(uint64_t track_id : tracks)
    {
        const TrackInfo* track = timeline.GetTrack(track_id);
        if(track != nullptr && track->track_type == wanted)
        {
            kept.push_back(track_id);
        }
    }
    return kept;
}

// Explicit start_ns/end_ns win, else the user's selection, else the whole
// trace. Search passes prefer_selection false to match its "Whole Trace" default.
// Returns where the window came from, for WindowFromArgs to print.
std::string
TimeRangeFromArgs(const AssistantToolContext& context, const jt::Json& args,
                  double& start_ns, double& end_ns, bool prefer_selection = true)
{
    std::string source = "whole trace";
    if(prefer_selection)
    {
        SelectedOrFullTimeRange(context, start_ns, end_ns);
        if(context.timeline_selection != nullptr &&
           context.timeline_selection->HasValidTimeRangeSelection())
        {
            source = "timeline selection - goto sets this; pass start_ns/end_ns for "
                     "another window";
        }
    }
    else
    {
        const TimelineModel& timeline = context.data_provider->DataModel().GetTimeline();
        start_ns                      = timeline.GetStartTime();
        end_ns                        = timeline.GetEndTime();
    }

    // Appended up front; a window that is usable replaces the whole source.
    jt::Json& mutable_args = const_cast<jt::Json&>(args);
    if((mutable_args.contains("start_ns") && !mutable_args["start_ns"].isNull()) ||
       (mutable_args.contains("end_ns") && !mutable_args["end_ns"].isNull()))
    {
        source += " - the start_ns/end_ns you passed were incomplete or outside the "
                  "trace and were ignored";
    }

    const double requested_start = JsonUtils::GetDouble(args, "start_ns", -1.0);
    const double requested_end   = JsonUtils::GetDouble(args, "end_ns", -1.0);
    // std::isfinite rejects the infinities; NaN fails the comparisons below on
    // its own, since every comparison against NaN is false.
    if(!std::isfinite(requested_start) || !std::isfinite(requested_end) ||
       requested_start < 0.0 || requested_end <= requested_start)
    {
        return source;
    }

    // Keep the window inside the trace. A range the model invented out past the
    // end would otherwise come back empty and read as "nothing happened here"
    // rather than "you asked about time that was never recorded".
    const TimelineModel& timeline = context.data_provider->DataModel().GetTimeline();
    const double         trace_start = timeline.GetStartTime();
    const double         trace_end   = timeline.GetEndTime();
    const double clamped_start = std::max(requested_start, trace_start);
    const double clamped_end   = std::min(requested_end, trace_end);
    if(clamped_end <= clamped_start)
    {
        return source;
    }
    start_ns = clamped_start;
    end_ns   = clamped_end;
    return clamped_start != requested_start || clamped_end != requested_end
               ? "requested, clamped to the trace"
               : "requested";
}

// Resolves a read's window and returns the line that leads its result: the
// window in raw nanoseconds, as the rows are, and where it came from. A window
// that cannot be used is replaced rather than refused, and the selection may be
// one a goto left behind, so a result must name what it covered.
std::string
WindowFromArgs(const AssistantToolContext& context, const jt::Json& args,
               double& start_ns, double& end_ns, bool prefer_selection = true)
{
    const std::string source =
        TimeRangeFromArgs(context, args, start_ns, end_ns, prefer_selection);
    return "window_ns: " + nanosecond_to_str(start_ns) + " .. " +
           nanosecond_to_str(end_ns) + " (" + source + ")\n";
}

// Track ids named by the model, filtered to tracks that exist and carry the
// requested operation. Falls back to selection-or-all when none are named, and
// says so in note_out when that is not every track.
std::vector<uint64_t>
TracksFromArgs(const AssistantToolContext& context, const jt::Json& args,
               rocprofvis_dm_event_operation_t op, bool require_op,
               std::string& error_out, std::string& note_out)
{
    jt::Json&  mutable_args = const_cast<jt::Json&>(args);
    const bool present =
        mutable_args.contains("track_ids") && !mutable_args["track_ids"].isNull();
    // Present but not an array is a mistake, not "every track": reading them
    // all would be reported as a read of the track that was named.
    if(present && !mutable_args["track_ids"].isArray())
    {
        error_out = "track_ids must be an array of track ids from list_tracks.";
        return std::vector<uint64_t>();
    }
    // An empty array names no track, the same as leaving the argument out.
    if(!present || mutable_args["track_ids"].getArray().empty())
    {
        return require_op ? TracksForOperation(context, op, note_out)
                          : std::vector<uint64_t>();
    }

    std::vector<jt::Json>& entries = mutable_args["track_ids"].getArray();
    if(!CheckArrayLength(entries, "track_ids", error_out))
    {
        return std::vector<uint64_t>();
    }

    const TimelineModel&  timeline = context.data_provider->DataModel().GetTimeline();
    std::vector<uint64_t> tracks;
    tracks.reserve(std::min(entries.size(), ASSISTANT_MAX_TRACKS));
    for(size_t i = 0; i < entries.size(); ++i)
    {
        const uint64_t track_id = JsonU64Value(entries[i], INVALID_UINT64_INDEX);
        if(track_id == INVALID_UINT64_INDEX)
        {
            error_out =
                "Every track_ids entry must be a non-negative track id from list_tracks.";
            return std::vector<uint64_t>();
        }

        const TrackInfo* track = timeline.GetTrack(track_id);
        if(track == nullptr)
        {
            error_out = "Unknown track_id " + std::to_string(track_id) +
                        ". Call list_tracks first.";
            return std::vector<uint64_t>();
        }
        if(require_op && track->operation_types.count(op) == 0)
        {
            continue;
        }
        tracks.push_back(track_id);
        if(tracks.size() >= ASSISTANT_MAX_TRACKS)
        {
            // Ids past the cap are not read, so the result has to say so.
            if(i + 1 < entries.size())
            {
                note_out = TrackCapNote(tracks.size(), entries.size());
            }
            break;
        }
    }
    // Every named track lacked the operation. Reported as an error, because an
    // empty list reads to the caller as no track in the trace carrying it.
    if(tracks.empty())
    {
        error_out = "None of those track_ids carry that kind of event. list_tracks "
                    "shows each track's ops.";
    }
    return tracks;
}

// Renders a fetched table as named-value rows, hiding the internal columns.
std::string
FormatTableSnapshot(const TablesModel& tables, TableType type, size_t limit)
{
    const std::vector<std::string>&              header = tables.GetTableHeader(type);
    const std::vector<std::vector<std::string>>& data   = tables.GetTableData(type);
    if(header.empty() && data.empty())
    {
        return "No rows returned.";
    }

    std::vector<size_t> columns;
    std::ostringstream  out;
    out << "columns:";
    for(size_t i = 0; i < header.size(); ++i)
    {
        if(NameLooksInternal(header[i]) && !KeepInternalColumn(header[i]))
        {
            continue;
        }
        columns.push_back(i);
        out << " " << header[i];
    }
    out << "\n";

    // Rows are numbered by their place in the whole result. Counted from the
    // page, a read with an offset is told rows it has seen are still to come.
    const std::shared_ptr<TableRequestParams> params = tables.GetTableParams(type);
    const uint64_t offset    = params ? params->m_start_row : 0;
    const size_t   row_count = std::min(data.size(), limit);
    std::string    rows      = out.str();
    size_t         shown     = 0;
    for(size_t row = 0; row < row_count; ++row)
    {
        std::ostringstream line;
        line << (offset + row + 1) << ".";
        for(size_t column_index : columns)
        {
            if(column_index >= data[row].size())
            {
                continue;
            }
            const std::string& name  = header[column_index];
            const char*        quote = ColumnNeedsQuoting(name) ? "\"" : "";
            line << " " << name << "=" << quote << data[row][column_index] << quote;
        }
        line << "\n";
        const std::string text = line.str();
        // Wide rows fill the result before the row limit does, so stop on a
        // whole one. The first always prints, so paging by offset cannot stall.
        if(row > 0 && rows.size() + text.size() > ASSISTANT_MAX_RESULT_CHARS)
        {
            break;
        }
        rows += text;
        ++shown;
    }

    // Added after the trim, so it survives a first row too long to fit.
    const uint64_t     total = tables.GetTableTotalRowCount(type);
    const uint64_t     end   = offset + shown;
    const bool         more  = total > end || shown < row_count;
    std::ostringstream footer;
    if(shown == 0)
    {
        footer << "rows: 0";
        if(offset > 0)
        {
            footer << " at offset " << offset << ", which is past the end of the "
                   << total << " in this result";
        }
        footer << "\n";
    }
    else if(offset > 0 || more)
    {
        footer << "rows " << (offset + 1) << "-" << end << " of "
               << std::max<uint64_t>(total, offset + row_count);
        if(more)
        {
            footer << " - pass offset=" << end << " for the next page";
        }
        footer << "\n";
    }
    return TrimResult(std::move(rows)) + footer.str();
}

// For an empty read, names the filter columns the table does not have. Such a
// filter matches nothing, which would otherwise read as no row qualifying.
std::string
MissingFilterColumnsNote(const TablesModel& tables, TableType type,
                         const std::vector<std::string>& filter_columns)
{
    const std::vector<std::string>& header = tables.GetTableHeader(type);
    if(filter_columns.empty() || header.empty() || !tables.GetTableData(type).empty())
    {
        return std::string();
    }
    std::vector<std::string> missing;
    for(const std::string& column : filter_columns)
    {
        if(std::find(header.begin(), header.end(), column) == header.end() &&
           std::find(missing.begin(), missing.end(), column) == missing.end())
        {
            missing.push_back(column);
        }
    }
    if(missing.empty())
    {
        return std::string();
    }
    std::ostringstream out;
    out << "\nNo rows matched because this table has no ";
    for(size_t i = 0; i < missing.size(); ++i)
    {
        out << (i == 0 ? "" : i + 1 == missing.size() ? " or " : ", ") << missing[i];
    }
    out << " column. Filter on a column listed above instead.";
    return out.str();
}

// Says so when the sort_by the model passed is not a column of the rows that
// landed, so the first row is not reported as the largest of something the
// read was never sorted by.
std::string
UnknownSortColumnNote(const TablesModel& tables, const AssistantFetchState& fetch)
{
    const std::vector<std::string>& header = tables.GetTableHeader(fetch.table_type);
    if(fetch.sort_by.empty() || header.empty() ||
       ResolveAssistantSortColumn(tables, fetch.table_type, fetch.sort_by,
                                  ASSISTANT_SORT_COLUMN_UNKNOWN) !=
           ASSISTANT_SORT_COLUMN_UNKNOWN)
    {
        return std::string();
    }
    return "note: sort_by=\"" + fetch.sort_by +
           "\" is not a column of this result; rows are " +
           (fetch.sort_column < header.size()
                ? "sorted by " + header[static_cast<size_t>(fetch.sort_column)]
                : std::string("not sorted")) +
           "\n";
}

// Names a track type for the model, using the same words the UI does.
const char*
TrackTypeName(TrackInfo::TrackType type)
{
    switch(type)
    {
        case TrackInfo::Queue:              return "Queue";
        case TrackInfo::Stream:             return "Stream";
        case TrackInfo::InstrumentedThread: return "InstrumentedThread";
        case TrackInfo::SampledThread:      return "SampledThread";
        case TrackInfo::Counter:            return "Counter";
        default:                            return "Unknown";
    }
}

// An entry no reply filled. FetchEvent records one for any uuid it is asked
// about, so this is what a uuid the trace lacks looks like.
bool
EventEntryIsEmpty(const EventInfo& event)
{
    return event.basic_info.name.empty() && event.args.empty() &&
           event.ext_info.empty() && event.flow_info.empty() &&
           event.call_stack_info.empty();
}

// Says how many entries a capped list left out, so that a list cut short is
// not read as the whole of it.
void
AppendOmittedNote(std::ostringstream& out, size_t total, size_t cap)
{
    if(total > cap)
    {
        out << "  ... " << (total - cap) << " more not shown\n";
    }
}

// Renders one event's arguments, flow links, and call stack as text.
std::string
FormatEventDetails(const AssistantToolContext& context, uint64_t event_id)
{
    const EventInfo* event =
        context.data_provider->DataModel().GetEvents().GetEvent(event_id);
    // Gone altogether means a change of selection cleared it while it loaded,
    // more often than the panel was willing to ask again.
    if(event == nullptr)
    {
        return "The details were cleared before they could be read, because the "
               "selection changed while they loaded. That says nothing about the "
               "event - call event_details again.";
    }
    if(EventEntryIsEmpty(*event))
    {
        // Take the empty entry back out, or a later goto would read it as an
        // event at time zero. Not while it is selected: the events view holds
        // a pointer to a selected entry.
        if(context.timeline_selection == nullptr ||
           !context.timeline_selection->EventSelected(event_id))
        {
            context.data_provider->DataModel().GetEvents().RemoveEvent(event_id);
        }
        return "No details came back for that event_uuid. Check the __uuid value.";
    }

    std::ostringstream out;
    // Quoted like every uuid the model is expected to pass back as a string.
    out << "event_uuid: \"" << event_id << "\"\n";
    if(!event->basic_info.name.empty())
    {
        out << "name: " << event->basic_info.name << "\n";
        out << "start_ns: " << nanosecond_to_str(event->basic_info.start_ts) << "\n";
        out << "duration_ns: " << nanosecond_to_str(event->basic_info.duration) << "\n";
    }
    if(event->track_id != INVALID_UINT64_INDEX)
    {
        out << "track_id: " << event->track_id << "\n";
    }

    if(!event->args.empty())
    {
        out << "arguments:\n";
        size_t shown = 0;
        for(const EventArg& arg : event->args)
        {
            out << "  " << arg.name << "=" << arg.value;
            if(!arg.data_type.empty())
            {
                out << " (" << arg.data_type << ")";
            }
            out << "\n";
            if(++shown >= ASSISTANT_MAX_EVENT_ARGS)
            {
                break;
            }
        }
        AppendOmittedNote(out, event->args.size(), ASSISTANT_MAX_EVENT_ARGS);
    }

    if(!event->ext_info.empty())
    {
        out << "extended_data:\n";
        size_t shown = 0;
        for(const EventExtData& ext : event->ext_info)
        {
            out << "  " << ext.category << "." << ext.name << "=" << ext.value << "\n";
            if(++shown >= ASSISTANT_MAX_EXT_ROWS)
            {
                break;
            }
        }
        AppendOmittedNote(out, event->ext_info.size(), ASSISTANT_MAX_EXT_ROWS);
    }

    if(!event->flow_info.empty())
    {
        out << "flow:\n";
        size_t shown = 0;
        for(const EventFlowData& flow : event->flow_info)
        {
            out << "  uuid=\"" << flow.id.uuid << "\" track_id=" << flow.track_id
                << " start_ns=" << flow.start_timestamp
                << " end_ns=" << flow.end_timestamp << " name=\"" << flow.name << "\"\n";
            if(++shown >= ASSISTANT_MAX_FLOW_ROWS)
            {
                break;
            }
        }
        AppendOmittedNote(out, event->flow_info.size(), ASSISTANT_MAX_FLOW_ROWS);
    }

    if(!event->call_stack_info.empty())
    {
        out << "call_stack:\n";
        size_t shown = 0;
        for(const CallStackData& frame : event->call_stack_info)
        {
            out << "  " << (shown + 1) << ". " << frame.name;
            if(!frame.file.empty())
            {
                out << " (" << frame.file << ")";
            }
            out << "\n";
            if(++shown >= ASSISTANT_MAX_CALL_STACK)
            {
                break;
            }
        }
        AppendOmittedNote(out, event->call_stack_info.size(), ASSISTANT_MAX_CALL_STACK);
    }

    if(event->args.empty() && event->ext_info.empty() && event->flow_info.empty() &&
       event->call_stack_info.empty())
    {
        out << "This event has no arguments, flow links, or call stack recorded.\n";
    }
    return TrimResult(out.str());
}

// Widens a span to cover another, or starts it.
void
extend_span(bool& has_span, double& start_ns, double& end_ns, double from_ns,
            double to_ns)
{
    if(!has_span)
    {
        start_ns = from_ns;
        end_ns   = to_ns;
        has_span = true;
    }
    else
    {
        start_ns = std::min(start_ns, from_ns);
        end_ns   = std::max(end_ns, to_ns);
    }
}

// Adds an id to a short list that keeps each one once.
void
add_distinct(std::vector<uint64_t>& ids, uint64_t id)
{
    if(std::find(ids.begin(), ids.end(), id) == ids.end())
    {
        ids.push_back(id);
    }
}

// Every process in the topology with where it ran and when, read off its event
// tracks: all of them give its span, its dispatch queues give its kernel
// dispatches and the GPUs those went to. Nothing here queries the trace.
std::vector<ProcessPlacement>
collect_process_placements(const AssistantToolContext& context)
{
    const TopologyTree&  topology = context.data_provider->DataModel().GetTopology();
    const TimelineModel& timeline = context.data_provider->DataModel().GetTimeline();
    std::vector<ProcessPlacement>        processes;
    std::unordered_map<uint64_t, size_t> index_of;
    for(const TopologyNode* node : topology.GetNodes())
    {
        if(node == nullptr)
        {
            continue;
        }
        const NodeInfo& node_info = static_cast<const NodeInfo&>(*node);
        for(const TopologyNode* child : node_info.GetChildren(TopologyNodeType::kProcess))
        {
            if(child == nullptr)
            {
                continue;
            }
            ProcessPlacement placement;
            placement.pid  = static_cast<const ProcessInfo&>(*child).pid;
            placement.node = node_info.host_name;
            index_of.emplace(child->GetId(), processes.size());
            processes.push_back(placement);
        }
    }

    for(const TrackInfo* track : timeline.GetTrackList())
    {
        if(track == nullptr || track->num_entries == 0 ||
           track->track_type != kRPVControllerTrackTypeEvents)
        {
            continue;
        }
        const std::unordered_map<uint64_t, size_t>::const_iterator found =
            index_of.find(track->topology.process_id);
        if(found == index_of.end())
        {
            continue;
        }
        ProcessPlacement& placement = processes[found->second];
        add_distinct(placement.files, track->file_id);
        add_distinct(placement.captures, track->instance_id);
        extend_span(placement.has_events, placement.events_start_ns,
                    placement.events_end_ns, track->min_ts, track->max_ts);
        // Allocations, copies and HIP events sit on queue tracks of their own.
        // Taken for dispatches they would inflate the count, open the window at
        // the first allocation, and list the CPU they ran on among the GPUs.
        if(track->topology.type != TrackInfo::TrackType::Queue ||
           track->operation_types.count(kRocProfVisDmOperationDispatch) == 0)
        {
            continue;
        }
        placement.dispatches += track->num_entries;
        extend_span(placement.has_dispatches, placement.dispatch_start_ns,
                    placement.dispatch_end_ns, track->min_ts, track->max_ts);
        const ProcessorInfo* processor = topology.GetProcessor(track->topology.device_id);
        const bool           listed =
            std::find_if(placement.gpus.begin(), placement.gpus.end(),
                         [track](const ProcessGpu& gpu) {
                             return gpu.id == track->topology.device_id;
                         }) != placement.gpus.end();
        if(processor != nullptr && processor->type == kRPVControllerProcessorTypeGPU &&
           !listed)
        {
            ProcessGpu gpu;
            gpu.id    = track->topology.device_id;
            gpu.label = processor_short_name(*processor);
            placement.gpus.push_back(gpu);
        }
    }
    return processes;
}

// One minimap row reduced to a profile. The minimap holds event counts for
// event tracks and counter values for sample tracks, and is filled when the
// trace loads, so reading it costs no fetch.
struct OverviewProfile
{
    std::vector<double> bins;
    double              total     = 0.0;
    double              peak      = 0.0;
    size_t              peak_bin  = 0;
    double              min_value = 0.0;
    double              max_value = 0.0;
};

// Averages a minimap row down to at most bin_count buckets.
OverviewProfile
Downsample(const std::vector<double>& source, size_t bin_count)
{
    OverviewProfile profile;
    if(source.empty() || bin_count == 0)
    {
        return profile;
    }

    const size_t bins = std::min(bin_count, source.size());
    profile.bins.assign(bins, 0.0);
    std::vector<size_t> counts(bins, 0);
    for(size_t i = 0; i < source.size(); ++i)
    {
        const size_t bin = std::min(bins - 1, i * bins / source.size());
        profile.bins[bin] += source[i];
        ++counts[bin];
        profile.total += source[i];
    }

    bool seen = false;
    for(size_t i = 0; i < bins; ++i)
    {
        if(counts[i] > 0)
        {
            profile.bins[i] /= static_cast<double>(counts[i]);
        }
        if(profile.bins[i] > profile.peak)
        {
            profile.peak     = profile.bins[i];
            profile.peak_bin = i;
        }
        if(!seen || profile.bins[i] < profile.min_value)
        {
            profile.min_value = profile.bins[i];
        }
        if(!seen || profile.bins[i] > profile.max_value)
        {
            profile.max_value = profile.bins[i];
        }
        seen = true;
    }
    return profile;
}

// Writes a profile as small integers scaled to its own peak.
void
AppendBinRow(std::ostringstream& out, const OverviewProfile& profile)
{
    out << "activity_0_100:";
    for(size_t i = 0; i < profile.bins.size(); ++i)
    {
        const double scaled =
            profile.peak > 0.0 ? profile.bins[i] / profile.peak * ASSISTANT_OVERVIEW_SCALE
                               : 0.0;
        out << (i == 0 ? " " : ",") << static_cast<int>(scaled + 0.5);
    }
    out << "\n";
}

// Writes the nanosecond window one bin covers, so the model can cite it.
void
AppendBinWindow(std::ostringstream& out, const char* label, size_t bin, size_t bin_count,
                double start_ns, double span_ns)
{
    if(bin_count == 0)
    {
        return;
    }
    const double width = span_ns / static_cast<double>(bin_count);
    out << label << ": "
        << nanosecond_to_str(start_ns + width * static_cast<double>(bin)) << " .. "
        << nanosecond_to_str(start_ns + width * static_cast<double>(bin + 1)) << "\n";
}

// Sums the event rows of the minimap. This is exactly what the histogram strip
// above the timeline draws.
std::vector<double>
CombinedEventRow(const AssistantToolContext& context)
{
    const TimelineModel& timeline = context.data_provider->DataModel().GetTimeline();
    std::vector<double>  combined;
    for(const std::pair<const uint64_t, std::vector<double>>& row :
        timeline.GetMiniMap())
    {
        const TrackInfo* track = timeline.GetTrack(row.first);
        if(track == nullptr || track->track_type == kRPVControllerTrackTypeSamples)
        {
            continue;
        }
        if(combined.size() < row.second.size())
        {
            combined.resize(row.second.size(), 0.0);
        }
        for(size_t i = 0; i < row.second.size(); ++i)
        {
            combined[i] += row.second[i];
        }
    }
    return combined;
}

// Renders the minimap as an activity profile plus the busiest tracks.
std::string
FormatTraceOverview(const AssistantToolContext& context, size_t bin_count,
                    uint64_t single_track)
{
    const TimelineModel& timeline = context.data_provider->DataModel().GetTimeline();
    const std::map<uint64_t, std::vector<double>>& minimap = timeline.GetMiniMap();
    if(minimap.empty())
    {
        return "The timeline overview has not been built for this trace.";
    }

    const double start_ns = timeline.GetStartTime();
    const double end_ns   = timeline.GetEndTime();
    const double span_ns  = end_ns - start_ns;

    std::ostringstream out;
    out << "trace_start_ns: " << nanosecond_to_str(start_ns) << "\n";
    out << "trace_end_ns: " << nanosecond_to_str(end_ns) << "\n";
    out << "trace_duration_ns: " << nanosecond_to_str(span_ns) << "\n";

    if(single_track != INVALID_UINT64_INDEX)
    {
        const std::map<uint64_t, std::vector<double>>::const_iterator row =
            minimap.find(single_track);
        if(row == minimap.end())
        {
            return "That track has no overview row. Call list_tracks.";
        }
        const TrackInfo*      track   = timeline.GetTrack(single_track);
        const OverviewProfile profile = Downsample(row->second, bin_count);
        const bool            counter =
            track != nullptr && track->track_type == kRPVControllerTrackTypeSamples;

        out << "track_id: " << single_track << "\n";
        out << "track_name: "
            << context.data_provider->DataModel().BuildTrackName(single_track) << "\n";
        out << "bins: " << profile.bins.size() << "\n";
        AppendBinRow(out, profile);
        AppendBinWindow(out, "busiest_window_ns", profile.peak_bin, profile.bins.size(),
                        start_ns, span_ns);
        if(counter)
        {
            out << "counter_min: " << profile.min_value << "\n";
            out << "counter_max: " << profile.max_value << "\n";
            out << "note: activity_0_100, busiest_window_ns, counter_min "
                   "and counter_max come from per-bin averages, so short spikes "
                   "and dips are smoothed away. Use them to choose where to look and "
                   "do not report them as exact values; read the window with "
                   "track_samples for those.\n";
        }
        else if(track != nullptr)
        {
            out << "event_count: " << track->num_entries << "\n";
            out << "note: event_count is exact. activity_0_100 and busiest_window_ns "
                   "are estimates from the timeline histogram, which counts an event "
                   "in every bucket it overlaps. Use them to choose where to look and "
                   "do not report them as exact numbers; for an exact count in one "
                   "window, call track_events on that window and track.\n";
            if(track->topology.type == TrackInfo::TrackType::Stream)
            {
                out << "note: a stream track lists the same kernels and copies as the "
                       "queue tracks, grouped by HIP stream, so do not add this count to "
                       "theirs.\n";
            }
        }
        return TrimResult(out.str());
    }

    // Read before the histogram, because with several processes it changes what
    // the histogram means: every capture starts at its own zero, and a quiet
    // opening is start-up rather than idle time.
    if(assistant_trace_is_multi_process(context))
    {
        out << format_process_placements(collect_process_placements(context),
                                         ASSISTANT_OVERVIEW_PROCESSES);
    }

    std::vector<const TrackInfo*> event_tracks;
    size_t                        counter_count = 0;
    size_t                        stream_count  = 0;
    uint64_t                      stream_events = 0;
    uint64_t                      event_total   = 0;
    for(const std::pair<const uint64_t, std::vector<double>>& row : minimap)
    {
        const TrackInfo* track = timeline.GetTrack(row.first);
        if(track == nullptr)
        {
            continue;
        }
        if(track->track_type == kRPVControllerTrackTypeSamples)
        {
            ++counter_count;
            continue;
        }

        // A stream track re-lists kernels and copies that already sit on a queue
        // track, so totalling or ranking it would count that GPU work twice.
        if(track->topology.type == TrackInfo::TrackType::Stream)
        {
            ++stream_count;
            stream_events += track->num_entries;
        }
        else
        {
            event_tracks.push_back(track);
            event_total += track->num_entries;
        }
    }

    const OverviewProfile overall = Downsample(CombinedEventRow(context), bin_count);
    out << "bins: " << overall.bins.size() << "\n";
    if(!overall.bins.empty())
    {
        out << "bin_width_ns: "
            << nanosecond_to_str(span_ns / static_cast<double>(overall.bins.size()))
            << "\n";
    }
    AppendBinRow(out, overall);
    AppendBinWindow(out, "busiest_window_ns", overall.peak_bin, overall.bins.size(),
                    start_ns, span_ns);

    size_t quietest = 0;
    for(size_t i = 0; i < overall.bins.size(); ++i)
    {
        if(overall.bins[i] < overall.bins[quietest])
        {
            quietest = i;
        }
    }
    AppendBinWindow(out, "quietest_window_ns", quietest, overall.bins.size(), start_ns,
                    span_ns);
    out << "note: activity_0_100, busiest_window_ns and quietest_window_ns are "
           "estimates from the timeline histogram, which counts an event in every "
           "bucket it overlaps. Use them to choose where to look and do not report "
           "them as exact numbers. total_events and busiest_tracks are exact; for "
           "an exact count in one window, call track_events on that window with "
           "the track_ids you need.\n";
    out << "total_events: " << event_total << "\n";
    if(stream_count > 0)
    {
        out << "stream_tracks: " << stream_count << " tracks, " << stream_events
            << " events. These are the same kernels and copies as the queue tracks, "
               "grouped by HIP stream, so total_events and busiest_tracks leave them "
               "out. The histogram still includes them, so GPU work counts twice in "
               "activity_0_100 and both windows.\n";
    }

    std::sort(event_tracks.begin(), event_tracks.end(),
              [](const TrackInfo* a, const TrackInfo* b) {
                  return a->num_entries > b->num_entries;
              });

    out << "busiest_tracks:\n";
    const size_t shown = std::min(event_tracks.size(), ASSISTANT_OVERVIEW_TRACKS);
    for(size_t i = 0; i < shown; ++i)
    {
        const TrackInfo* track = event_tracks[i];
        out << "  " << (i + 1) << ". track_id=" << track->id
            << " events=" << track->num_entries;
        if(event_total > 0)
        {
            out << " share_pct="
                << FormatPercent(static_cast<float>(
                       static_cast<double>(track->num_entries) /
                       static_cast<double>(event_total) * 100.0));
        }
        out << " name=\""
            << context.data_provider->DataModel().BuildTrackName(track->id) << "\"\n";
    }
    if(event_tracks.size() > shown)
    {
        out << "  ... " << (event_tracks.size() - shown) << " more event tracks\n";
    }

    if(counter_count > 0)
    {
        out << "counter_tracks: " << counter_count
            << " (use track_samples or track_statistics)\n";
    }
    return TrimResult(out.str());
}

// Renders the statistics the analysis model computed for one track.
std::string
FormatTrackStatistics(const AssistantToolContext& context,
                      const AssistantFetchState&  fetch)
{
    const uint64_t   track_id = fetch.track_id;
    const TrackInfo* track =
        context.data_provider->DataModel().GetTimeline().GetTrack(track_id);
    if(track == nullptr)
    {
        return "That track is no longer loaded.";
    }
    const AnalysisTrackStatistics* stats =
        context.data_provider->DataModel().GetAnalysis().RegisterTrack(*track);
    if(stats == nullptr || stats->state != AnalysisTrackStatistics::kReady)
    {
        return "Track statistics are not ready yet. Try again.";
    }

    std::ostringstream out;
    out << "track_id: " << track_id << "\n";
    out << "track_name: " << context.data_provider->DataModel().BuildTrackName(track_id)
        << "\n";
    out << "track_type: " << TrackTypeName(track->topology.type) << "\n";
    for(const AnalysisTrackStatistics::Stat& stat : stats->stats)
    {
        out << stat.name << ": " << stat.FullValue() << "\n";
    }
    // The track's pill draws whatever this slot holds until the range next
    // changes. Stale makes a drawn track ask again for its own window.
    if(!fetch.covers_pill_window)
    {
        stats->state = AnalysisTrackStatistics::kStale;
    }
    return out.str();
}

// The summary scope a tool's level and id arguments name: the trace when no level is
// given. nullptr when nothing matches, with the reason and the trace's sub_metrics
// written to error_out.
const SummaryInfo::AggregateMetrics*
ResolveSummaryScope(const SummaryModel& model, const std::string& level_name, uint64_t id,
                    std::string& error_out)
{
    const SummaryInfo::AggregateMetrics& summary = model.GetSummaryData();
    const SummaryInfo::AggregateMetrics* scope   = &summary;
    if(!level_name.empty())
    {
        const rocprofvis_analysis_summary_aggregation_level_t level =
            SummaryLevelFromName(level_name);
        if(level == __kRPVAnalysisSummaryAggregationLevelLast)
        {
            scope = nullptr;
        }
        else if(level != kRPVAnalysisSummaryAggregationLevelTrace)
        {
            scope = FindSummaryScope(summary, level, id);
        }
        if(scope == nullptr)
        {
            std::ostringstream out;
            if(level == __kRPVAnalysisSummaryAggregationLevelLast)
            {
                out << "Unknown level '" << level_name
                    << "'. Use trace, node, processor, process or thread.\n";
            }
            else if(id == INVALID_UINT64_INDEX)
            {
                out << "level=" << level_name
                    << " needs the id from a sub_metrics line, passed as the quoted "
                       "string that line prints. A long id sent as a bare number loses "
                       "its last digits and matches nothing.\n";
            }
            else
            {
                out << "No summary sub-metric with level=" << level_name
                    << " id=" << quoted_id(id)
                    << ". Use a level and id from a sub_metrics list.\n";
            }
            AppendSummarySubMetrics(out, model, summary);
            error_out = out.str();
        }
    }
    return scope;
}

// The source filter the Summary view's instance tables apply for a scope: the
// node, plus the processor, process or thread inside it.
rocprofvis_dm_query_criteria_t
SummaryScopeCriteria(const SummaryInfo::AggregateMetrics& scope)
{
    rocprofvis_dm_query_criteria_t criteria;
    const TopologyNode*            node = SummaryScopeNode(scope);
    if(node)
    {
        const TopologyNode* host = node->GetNodeType() == TopologyNodeType::kNode
                                       ? node
                                       : node->GetParent(TopologyNodeType::kNode);
        if(host)
        {
            criteria.node_id = host->GetId();
        }
        switch(scope.type)
        {
            case kRPVAnalysisSummaryAggregationLevelProcessor:
            {
                criteria.agent_id = node->GetId();
                break;
            }
            case kRPVAnalysisSummaryAggregationLevelProcess:
            {
                criteria.process_id = node->GetId();
                break;
            }
            case kRPVAnalysisSummaryAggregationLevelThread:
            {
                const TopologyNode* process =
                    node->GetParent(TopologyNodeType::kProcess);
                if(process)
                {
                    criteria.process_id = process->GetId();
                }
                criteria.thread_id = node->GetId();
                break;
            }
            default:
            {
                break;
            }
        }
    }
    return criteria;
}

// One event family across the scopes that can hold it, as format_scope_family
// lays it out, or nothing when none of them has any.
std::string
summary_family_across(const SummaryModel&                                      model,
                      const std::vector<const SummaryInfo::AggregateMetrics*>& scopes,
                      const std::vector<std::string>& tags, const char* label,
                      rocprofvis_analysis_summary_category_t category)
{
    std::vector<RunCategoryFigures> families;
    std::vector<std::string>        family_tags;
    families.reserve(scopes.size());
    family_tags.reserve(scopes.size());
    bool any = false;
    for(size_t s = 0; s < scopes.size(); ++s)
    {
        if(!scope_holds_category(*scopes[s], category))
        {
            continue;
        }
        families.push_back(summary_scope_figures(model, *scopes[s], category));
        family_tags.push_back(tags[s]);
        any = any || families.back().total_ns > 0;
    }
    return any ? format_scope_family(label, family_tags, families,
                                     ASSISTANT_SIDE_BY_SIDE_NAMES)
               : std::string();
}

struct GpuUsage
{
    std::vector<uint64_t>                pids;
    const SummaryInfo::AggregateMetrics* scope = nullptr;
};

// Resolve all dispatching GPUs in one traversal. Match FindSummaryScope's
// first-match rule by keeping the first processor scope seen for each id.
void
resolve_gpu_scopes(const SummaryInfo::AggregateMetrics&    metrics,
                   std::unordered_map<uint64_t, GpuUsage>& usage)
{
    const TopologyNode* node = SummaryScopeNode(metrics);
    if(metrics.type == kRPVAnalysisSummaryAggregationLevelProcessor && node != nullptr)
    {
        const auto found = usage.find(node->GetId());
        if(found != usage.end() && found->second.scope == nullptr)
        {
            found->second.scope = &metrics;
        }
    }
    for(const SummaryInfo::AggregateMetrics& sub : metrics.sub_metrics)
    {
        resolve_gpu_scopes(sub, usage);
    }
}

// Appends a side-by-side GPU summary for the devices these processes
// dispatched to, since kernel and copy totals roll up per GPU rather than per
// process.
void
append_process_gpu_summary(std::ostringstream& out, const AssistantToolContext& context,
                           const SummaryModel&                  model,
                           const SummaryInfo::AggregateMetrics& summary)
{
    std::vector<uint64_t>                  gpu_ids;
    std::unordered_map<uint64_t, GpuUsage> usage;
    for(const ProcessPlacement& placement : collect_process_placements(context))
    {
        for(const ProcessGpu& gpu : placement.gpus)
        {
            GpuUsage& device = usage[gpu.id];
            if(device.pids.empty())
            {
                gpu_ids.push_back(gpu.id);
            }
            device.pids.push_back(placement.pid);
        }
    }
    if(!gpu_ids.empty())
    {
        resolve_gpu_scopes(summary, usage);
    }

    // Collect resolved GPU scopes in first-seen order and list their user PIDs.
    std::vector<const SummaryInfo::AggregateMetrics*> gpu_scopes;
    std::vector<uint64_t>                             scope_ids;
    for(uint64_t id : gpu_ids)
    {
        const auto found = usage.find(id);
        if(found != usage.end() && found->second.scope != nullptr)
        {
            gpu_scopes.push_back(found->second.scope);
            scope_ids.push_back(id);
        }
    }
    const std::vector<std::string> gpu_tags = summary_scope_tags(gpu_scopes);
    const size_t       listed = std::min(gpu_scopes.size(), ASSISTANT_OVERVIEW_PROCESSES);
    std::ostringstream users;
    for(size_t g = 0; g < listed; ++g)
    {
        users << "  " << gpu_tags[g] << ": id=" << quoted_id(scope_ids[g]) << " used by";
        const std::vector<uint64_t>& pids = usage[scope_ids[g]].pids;
        for(size_t p = 0; p < pids.size(); ++p)
        {
            users << (p == 0 ? " pid " : ", pid ") << pids[p];
        }
        users << "\n";
    }
    if(gpu_scopes.size() > listed)
    {
        users << "  ... " << (gpu_scopes.size() - listed)
              << " more, still counted in every row below\n";
    }
    if(!gpu_scopes.empty())
    {
        out << "gpu work of these processes, per GPU they dispatched to - kernels and "
               "copies are summed per GPU, so a GPU that processes share holds their "
               "work combined:\n"
            << users.str();
        out << summary_family_across(model, gpu_scopes, gpu_tags, "kernels",
                                     kRPVAnalysisSummaryCategoryKernel);
        out << summary_family_across(model, gpu_scopes, gpu_tags, "memory_ops",
                                     kRPVAnalysisSummaryCategoryMemory);
    }
}

// Every scope at one level of the summary, side by side: each scope's id and
// label, then every event family name by name across them. Kernels and copies
// are summed per GPU rather than per process, so a process list also reads the
// GPUs those processes dispatched to. Only a trace of several processes gets
// here, so its ids go out quoted.
std::string
format_summary_level(const AssistantToolContext&                     context,
                     rocprofvis_analysis_summary_aggregation_level_t level)
{
    const SummaryModel& model = context.data_provider->DataModel().GetSummary();
    const SummaryInfo::AggregateMetrics&              summary = model.GetSummaryData();
    std::vector<const SummaryInfo::AggregateMetrics*> scopes;
    collect_summary_scopes(summary, level, scopes);
    std::ostringstream out;
    if(scopes.empty())
    {
        out << "No " << SummaryLevelName(level) << " scopes in this summary.\n";
        AppendSummarySubMetrics(out, model, summary);
        return out.str();
    }

    // List each scope's short tag, quoted id, and label (capped for large jobs).
    out << "scope: every " << SummaryLevelName(level) << " side by side (" << scopes.size()
        << ")\n";
    const std::vector<std::string> tags = summary_scope_tags(scopes);
    const size_t listed = std::min(scopes.size(), ASSISTANT_OVERVIEW_PROCESSES);
    for(size_t i = 0; i < listed; ++i)
    {
        const TopologyNode* node = SummaryScopeNode(*scopes[i]);
        out << "  " << tags[i] << ": id=" << quoted_id(node ? node->GetId() : 0) << " "
            << SummaryScopeLabel(*scopes[i]);
        if(level != kRPVAnalysisSummaryAggregationLevelNode)
        {
            out << "  node=" << summary_scope_host(*scopes[i]);
        }
        out << "\n";
    }
    if(scopes.size() > listed)
    {
        out << "  ... " << (scopes.size() - listed)
            << " more, still counted in every row below\n";
    }

    // Compare each event family across all scopes at this level.
    out << summary_family_across(model, scopes, tags, "kernels",
                                 kRPVAnalysisSummaryCategoryKernel);
    out << summary_family_across(model, scopes, tags, "memory_ops",
                                 kRPVAnalysisSummaryCategoryMemory);
    out << summary_family_across(model, scopes, tags, "thread_ops",
                                 kRPVAnalysisSummaryCategoryThread);

    if(level == kRPVAnalysisSummaryAggregationLevelProcess)
    {
        append_process_gpu_summary(out, context, model, summary);
    }
    return out.str();
}

// Whether an id was passed but could not be read exactly, such as a long one sent
// as a bare number, which is told apart from one that was left out.
bool
summary_id_is_unreadable(const jt::Json& args, uint64_t id)
{
    jt::Json& mutable_args = const_cast<jt::Json&>(args);
    return id == INVALID_UINT64_INDEX && mutable_args.contains("id") &&
           !mutable_args["id"].isNull();
}

// Leads a side-by-side reading that stands in for the one scope asked for, or
// nothing when no id was passed.
std::string
unreadable_id_note(rocprofvis_analysis_summary_aggregation_level_t level,
                   bool                                            id_unreadable)
{
    return id_unreadable
               ? std::string("note: the id passed could not be read exactly, so this "
                             "lists every ") +
                     SummaryLevelName(level) +
                     " instead. Pass an id as the quoted string a sub_metrics line "
                     "prints.\n"
               : std::string();
}

// Renders the summary scope get_summary was asked for: the trace when no level is
// given, otherwise the sub-metric at that level and id. On a trace of several
// processes a level without an id puts every scope of that level side by side.
std::string
FormatRequestedSummary(const AssistantToolContext& context, const std::string& level_name,
                       uint64_t id, bool id_unreadable)
{
    const SummaryModel& model = context.data_provider->DataModel().GetSummary();
    const rocprofvis_analysis_summary_aggregation_level_t level =
        SummaryLevelFromName(level_name);
    const bool  multi_process = assistant_trace_is_multi_process(context);
    std::string text;
    if(multi_process && id == INVALID_UINT64_INDEX && is_side_by_side_level(level))
    {
        return unreadable_id_note(level, id_unreadable) +
               format_summary_level(context, level);
    }
    const SummaryInfo::AggregateMetrics* scope =
        ResolveSummaryScope(model, level_name, id, text);
    if(scope)
    {
        text = FormatSummaryScope(model, *scope);
    }
    return text;
}

// The event names a search means across several scopes: the exact name alone when
// any scope lists it, otherwise every distinct name containing it, in first-seen
// order. Settled for all the scopes at once, because matching each on its own
// could set one operation in one process beside a different one in the next.
std::vector<std::string>
matching_event_names(const SummaryModel&                                      model,
                     const std::vector<const SummaryInfo::AggregateMetrics*>& scopes,
                     rocprofvis_analysis_summary_category_t                   category,
                     const std::string&                                       name)
{
    const std::string        needle = Core::String::to_lower_copy(name);
    std::vector<std::string> names;
    for(const SummaryInfo::AggregateMetrics* scope : scopes)
    {
        const SummaryInfo::TopOpEvents* events = model.TopOpEvents(*scope, category);
        if(events == nullptr)
        {
            continue;
        }
        for(const SummaryInfo::TopOpEvents::Event& event : events->top)
        {
            const std::string lowered = Core::String::to_lower_copy(event.name);
            if(event.name == ASSISTANT_SUMMARY_REMAINDER_NAME ||
               lowered.find(needle) == std::string::npos)
            {
                continue;
            }
            if(lowered == needle)
            {
                return { event.name };
            }
            if(std::find(names.begin(), names.end(), event.name) == names.end())
            {
                names.push_back(event.name);
            }
        }
    }
    return names;
}

// One name's figures at every scope of a level, side by side, so one kernel or
// operation can be compared across nodes, GPUs, processes or threads in a call.
std::string
format_event_across_level(const SummaryModel&                             model,
                          rocprofvis_analysis_summary_aggregation_level_t level,
                          rocprofvis_analysis_summary_category_t          category,
                          const std::string& category_name, const std::string& name)
{
    if(!level_holds_category(level, category))
    {
        return wrong_category_level_note(level, category);
    }

    std::vector<const SummaryInfo::AggregateMetrics*> scopes;
    collect_summary_scopes(model.GetSummaryData(), level, scopes);
    scopes.erase(std::remove_if(scopes.begin(), scopes.end(),
                                [category](const SummaryInfo::AggregateMetrics* scope) {
                                    return !scope_holds_category(*scope, category);
                                }),
                 scopes.end());
    std::ostringstream out;
    out << "scope: every " << SummaryLevelName(level) << " side by side (" << scopes.size()
        << ")\n";
    out << "category: " << category_name << "\n";
    if(scopes.empty())
    {
        out << "No " << SummaryLevelName(level) << " scopes carry " << category_name
            << " events in this summary.\n";
        return out.str();
    }

    const std::vector<std::string> names =
        matching_event_names(model, scopes, category, name);
    if(names.size() > 1)
    {
        out << "Several events match '" << name << "'; pass one of these exactly:\n";
        const size_t shown = std::min(names.size(), ASSISTANT_SIDE_BY_SIDE_NAMES);
        for(size_t n = 0; n < shown; ++n)
        {
            out << "  " << names[n] << "\n";
        }
        AppendOmittedNote(out, names.size(), shown);
        return out.str();
    }

    if(names.empty())
    {
        out << "Not in any scope's top list. The summary keeps only the busiest names "
               "per scope; call top_events category="
            << SummaryCategoryTopEvents(category) << " to rank every name.\n";
    }

    const std::vector<std::string> tags = summary_scope_tags(scopes);
    std::ostringstream             rows;
    std::vector<double>            averages;
    for(size_t s = 0; s < scopes.size(); ++s)
    {
        const SummaryInfo::TopOpEvents* events = model.TopOpEvents(*scopes[s], category);
        const SummaryInfo::TopOpEvents::Event* match     = nullptr;
        bool                                   truncated = false;
        if(events != nullptr)
        {
            for(const SummaryInfo::TopOpEvents::Event& event : events->top)
            {
                if(event.name == ASSISTANT_SUMMARY_REMAINDER_NAME)
                {
                    truncated = true;
                }
                else if(!names.empty() && event.name == names.front())
                {
                    match = &event;
                }
            }
        }
        rows << "  " << tags[s] << ": ";
        if(match != nullptr)
        {
            AppendSummaryEvent(rows, *match, true);
            averages.push_back(
                match->metrics[kRPVAnalysisSummaryTopEventMetricDurationAvg].numeric.dbl);
        }
        else if(truncated)
        {
            rows << "not among this scope's top names - it may be inside its Others row";
        }
        else
        {
            rows << "none";
        }
        rows << "\n";
    }
    // Ahead of the rows, so a listing too long for one reply keeps it.
    if(averages.size() > 1)
    {
        const auto [smallest, largest] =
            std::minmax_element(averages.begin(), averages.end());
        if(*smallest > 0.0)
        {
            char buffer[48];
            std::snprintf(buffer, sizeof(buffer), "avg_ns max/min: %.2fx\n",
                          *largest / *smallest);
            out << buffer;
        }
    }
    out << rows.str();
    return out.str();
}

// Appends one operation name to a comma-separated list, if the track has it.
void
AppendOpName(std::ostringstream& out, bool& first, rocprofvis_dm_event_operation_t op,
             const TrackInfo& track)
{
    if(track.operation_types.count(op) == 0)
    {
        return;
    }
    if(!first)
    {
        out << ",";
    }
    first = false;
    switch(op)
    {
        case kRocProfVisDmOperationLaunch:         out << "instrumented"; break;
        case kRocProfVisDmOperationDispatch:       out << "dispatch"; break;
        case kRocProfVisDmOperationMemoryAllocate: out << "memory_alloc"; break;
        case kRocProfVisDmOperationMemoryCopy:     out << "memory_copy"; break;
        case kRocProfVisDmOperationLaunchSample:   out << "sampled"; break;
        default:                                   out << "other"; break;
    }
}

// Builds the state FinishAssistantFetch needs to format a table once it lands.
AssistantFetchState
TableFetch(AssistantFetchKind kind, TableType table_type, size_t row_limit)
{
    AssistantFetchState fetch;
    fetch.kind       = kind;
    fetch.table_type = table_type;
    fetch.row_limit  = row_limit;
    return fetch;
}

// Builds the result of a tool that is waiting on a set of requests to land.
AssistantToolStartResult
PendingResult(const std::vector<uint64_t>& request_ids, const AssistantFetchState& fetch,
              const std::string& status, bool started_fetch)
{
    AssistantToolStartResult result;
    result.pending       = true;
    result.started_fetch = started_fetch;
    result.owns_requests = started_fetch;
    result.request_ids   = request_ids;
    result.fetch         = fetch;
    result.status_line   = status;
    return result;
}

// Forwards the single-request case, which is what most tools have.
AssistantToolStartResult
PendingResult(uint64_t request_id, const AssistantFetchState& fetch,
              const std::string& status, bool started_fetch)
{
    return PendingResult(std::vector<uint64_t>{ request_id }, fetch, status,
                         started_fetch);
}

// Picks the column index a table read sorts by, and records what was asked for
// so AssistantFetchNeedsRerun can check that index once the header lands.
uint64_t
RecordSort(const TablesModel& tables, AssistantFetchState& fetch, const jt::Json& args,
           const char* default_name, uint64_t default_index)
{
    fetch.sort_by      = JsonUtils::GetString(args, "sort_by", "");
    fetch.sort_default = default_name;
    fetch.sort_column  = ResolveAssistantSortColumnNamed(
        tables, fetch.table_type, fetch.sort_by, fetch.sort_default, default_index);
    return fetch.sort_column;
}

// The tail every table-backed tool shares. A refused fetch is only a failure
// when nothing is in flight: otherwise a request the UI or another tool started
// answers this one too, and waiting on it beats issuing a duplicate that the
// shared request id would drop. The tools rely on this rather than checking
// first, so FetchTable must stay free of side effects when it refuses.
//
// scope leads the result with the window and tracks the read covered.
// serialized_type is for the track tables, which FetchTrackTable also refuses
// while the UI is loading a table of the same controller type under its own
// request id. That is busy, not failed, so the panel waits for that table.
AssistantToolStartResult
FetchStartedResult(const AssistantToolContext& context, uint64_t request_id,
                   const AssistantFetchState& fetch, const std::string& tool_name,
                   bool queued, const std::string& scope,
                   const rocprofvis_controller_table_type_t* serialized_type = nullptr)
{
    const bool own_busy  = context.data_provider->IsRequestPending(request_id);
    const bool type_busy = serialized_type != nullptr &&
                           context.data_provider->IsTableRequestPending(*serialized_type);
    if(!queued && !own_busy && !type_busy)
    {
        return DoneResult("Could not queue the " + tool_name + " fetch.", "Fetch failed");
    }
    AssistantToolStartResult result =
        PendingResult(request_id, fetch, AssistantToolStatusLabel(tool_name), queued);
    result.content = scope;
    if(queued)
    {
        // A fetch that fails leaves the slot as the previous call wrote it.
        // Dropping the params marks it unanswered until this one lands, and
        // keeps the header for the next call to resolve a sort_by against.
        context.data_provider->DataModel().GetTables().SetTableParams(fetch.table_type,
                                                                      nullptr);
    }
    else if(!own_busy)
    {
        result.fetch.waits_for_ui_table = true;
        result.fetch.ui_table_type      = *serialized_type;
    }
    return result;
}

}  // namespace

// True after a successful summary request even when the trace had no activity
// to put in it. That empty result must not be fetched again in a loop.
static bool
AssistantSummaryCurrent(const AssistantToolContext& context)
{
    const SummaryModel& model = context.data_provider->DataModel().GetSummary();
    return model.GetRevision() != 0 &&
           context.data_provider->DataModel().GetTopology().GetRevision() ==
               model.GetRevision();
}

// Builds the short trace description the model sees before it asks anything.
std::string
BuildAssistantBriefing(const AssistantToolContext& context)
{
    if(context.data_provider == nullptr)
    {
        return "No trace is open. Open a .db / .rpd file first.";
    }
    // A compute workload shares none of the vocabulary below - no topology, no
    // timeline selection, no GPU summary - so it is described next to the tools
    // that read it rather than here.
    if(context.is_compute)
    {
        return BuildAssistantComputeBriefing(context);
    }

    std::ostringstream out;
    out << "trace_name: " << context.trace_name << "\n";
    out << "kind: system_trace\n";
    const TopologyTree& topology = context.data_provider->DataModel().GetTopology();
    for(const TopologyNode* node : topology.GetNodes())
    {
        if(node == nullptr)
        {
            continue;
        }
        const NodeInfo& node_info = static_cast<const NodeInfo&>(*node);
        out << "node: " << node_info.host_name << "\n";
        for(const TopologyNode* processor :
            node_info.GetChildren(TopologyNodeType::kProcessor))
        {
            if(processor == nullptr)
            {
                continue;
            }
            out << "  device: "
                << static_cast<const ProcessorInfo&>(*processor).product_name << "\n";
        }
    }
    // Only the count: where each process ran is trace_overview's to say, but
    // knowing there are several changes how every timestamp reads.
    if(assistant_trace_is_multi_process(context))
    {
        out << format_process_totals(collect_process_placements(context))
            << ". trace_overview lists where each one ran and when.\n";
    }

    if(context.timeline_selection != nullptr)
    {
        double start_ns = 0.0;
        double end_ns   = 0.0;
        if(context.timeline_selection->GetSelectedTimeRange(start_ns, end_ns))
        {
            // Raw nanoseconds, like every tool argument and result, so the
            // model can pass the selection on without converting it.
            out << "selected_range_ns: " << nanosecond_to_str(start_ns) << " .. "
                << nanosecond_to_str(end_ns) << "\n";
        }
        std::vector<uint64_t> track_ids;
        if(context.timeline_selection->GetSelectedTracks(track_ids) && !track_ids.empty())
        {
            out << "selected_track_count: " << track_ids.size() << "\n";
        }
    }

    // Zero totals would read as a trace in which nothing ran, so they are only
    // printed for a summary that holds something. An empty one is still loaded.
    if(!AssistantSummaryLoaded(context))
    {
        out << (AssistantSummaryCurrent(context)
                    ? "summary: loaded, and it holds no kernel, memory or thread "
                      "activity. Use top_events or track_events to see what this "
                      "trace does hold.\n"
                    : "summary: not loaded yet, so this briefing has no totals. Call "
                      "get_summary, which loads it, before saying anything about how "
                      "much time the trace holds.\n");
        return out.str();
    }
    // Headline numbers only. The top events and counters are left out so the
    // model has to fetch them rather than answer from the briefing alone.
    const SummaryModel& model = context.data_provider->DataModel().GetSummary();
    const SummaryInfo::AggregateMetrics& summary = model.GetSummaryData();
    out << "summary:\n";
    out << "kernel_exec_time_total_ns: "
        << SummaryCategoryTotalNs(model, summary, kRPVAnalysisSummaryCategoryKernel)
        << "\n";
    out << "memory_op_time_total_ns: "
        << SummaryCategoryTotalNs(model, summary, kRPVAnalysisSummaryCategoryMemory)
        << "\n";
    out << "thread_op_time_total_ns: "
        << SummaryCategoryTotalNs(model, summary, kRPVAnalysisSummaryCategoryThread)
        << "\n";
    out << "summarized_counters: "
        << summary.gpu.counters.list.size() + summary.cpu.counters.list.size() << "\n";
    out << "sub_metrics: " << summary.sub_metrics.size() << "\n";
    out << "note: these are trace-wide totals. Top kernels, memory and thread "
           "operations, counter statistics, per node/device/process/thread "
           "breakdowns, and event rows are NOT in this briefing. Call get_summary, "
           "top_events, or track_events to see them.\n";
    return out.str();
}

bool
assistant_trace_is_multi_process(const AssistantToolContext& context)
{
    return context.data_provider != nullptr && !context.is_compute &&
           context.data_provider->DataModel().GetTopology().ProcessCount() > 1;
}

bool
AssistantSummaryLoaded(const AssistantToolContext& context)
{
    const SummaryModel& model = context.data_provider->DataModel().GetSummary();
    const SummaryInfo::AggregateMetrics& summary = model.GetSummaryData();
        return context.data_provider->DataModel().GetTopology().GetRevision() ==
               model.GetRevision() &&
           (!summary.sub_metrics.empty() ||
            SummaryCategoryTotalNs(model, summary, kRPVAnalysisSummaryCategoryKernel) >
                0 ||
            SummaryCategoryTotalNs(model, summary, kRPVAnalysisSummaryCategoryMemory) >
                0 ||
            SummaryCategoryTotalNs(model, summary, kRPVAnalysisSummaryCategoryThread) >
                0);
}

// Returns one track's activity, or the whole trace's, normalized to its peak.
std::vector<double>
GetAssistantActivityBins(const AssistantToolContext& context, uint64_t track_id,
                         size_t bin_count)
{
    if(context.data_provider == nullptr)
    {
        return std::vector<double>();
    }

    std::vector<double> source;
    if(track_id == INVALID_UINT64_INDEX)
    {
        source = CombinedEventRow(context);
    }
    else
    {
        const std::map<uint64_t, std::vector<double>>& minimap =
            context.data_provider->DataModel().GetTimeline().GetMiniMap();
        const std::map<uint64_t, std::vector<double>>::const_iterator row =
            minimap.find(track_id);
        if(row == minimap.end())
        {
            return std::vector<double>();
        }
        source = row->second;
    }

    const OverviewProfile profile = Downsample(source, bin_count);
    std::vector<double>   bins    = profile.bins;
    if(profile.peak > 0.0)
    {
        for(double& value : bins)
        {
            value /= profile.peak;
        }
    }
    return bins;
}

// The busiest tracks with their activity rows, for the panel's chart. Rows are
// scaled against the busiest bin of the whole set, not their own, so a quiet
// track reads as quiet instead of peaking at full brightness.
std::vector<AssistantActivityRow>
GetAssistantActivityRows(const AssistantToolContext& context, size_t bin_count,
                         size_t max_rows)
{
    std::vector<AssistantActivityRow> rows;
    if(context.data_provider == nullptr)
    {
        return rows;
    }

    const TimelineModel& timeline = context.data_provider->DataModel().GetTimeline();
    const std::map<uint64_t, std::vector<double>>& minimap = timeline.GetMiniMap();

    std::vector<std::pair<double, uint64_t>> ranked;
    for(const std::pair<const uint64_t, std::vector<double>>& row : minimap)
    {
        const TrackInfo* track = timeline.GetTrack(row.first);
        if(track == nullptr || track->track_type == kRPVControllerTrackTypeSamples)
        {
            continue;
        }
        double total = 0.0;
        for(double value : row.second)
        {
            total += value;
        }
        if(total > 0.0)
        {
            ranked.emplace_back(total, row.first);
        }
    }

    std::sort(ranked.begin(), ranked.end(),
              [](const std::pair<double, uint64_t>& a,
                 const std::pair<double, uint64_t>& b) { return a.first > b.first; });

    const size_t count = std::min(ranked.size(), max_rows);
    rows.reserve(count);
    double peak = 0.0;
    for(size_t i = 0; i < count; ++i)
    {
        const std::map<uint64_t, std::vector<double>>::const_iterator source =
            minimap.find(ranked[i].second);
        if(source == minimap.end())
        {
            continue;
        }

        const OverviewProfile profile = Downsample(source->second, bin_count);
        peak                          = std::max(peak, profile.peak);

        AssistantActivityRow entry;
        entry.track_id = ranked[i].second;
        entry.name = context.data_provider->DataModel().BuildTrackName(entry.track_id);
        entry.bins = profile.bins;
        rows.push_back(entry);
    }

    if(peak > 0.0)
    {
        for(AssistantActivityRow& row : rows)
        {
            for(double& value : row.bins)
            {
                value /= peak;
            }
        }
    }
    return rows;
}


namespace
{

AssistantToolStartResult
ToolTraceOverview(const AssistantToolContext& context, const jt::Json& args,
                  const std::string&)
{
    const int32_t requested_bins = JsonUtils::GetInt(
        args, "bins", static_cast<int32_t>(ASSISTANT_OVERVIEW_BINS));
    const size_t bins =
        requested_bins <= 0
            ? ASSISTANT_OVERVIEW_BINS
            : std::min(static_cast<size_t>(requested_bins), ASSISTANT_MAX_ROW_LIMIT);
    const uint64_t track_id = JsonU64(args, "track_id", INVALID_UINT64_INDEX);

    AssistantToolStartResult result =
        DoneResult(FormatTraceOverview(context, bins, track_id),
                   "Read the timeline overview");
    result.chart          = true;
    result.chart_track_id = track_id;
    return result;
}

AssistantToolStartResult
ToolGetSummary(const AssistantToolContext& context, const jt::Json& args,
               const std::string&)
{
    AssistantFetchState summary_fetch =
        TableFetch(AssistantFetchKind::kSummary, TableType::kSummaryKernelTable,
                   ASSISTANT_DEFAULT_ROW_LIMIT);
    summary_fetch.summary_level = JsonUtils::GetString(args, "level", "");
    summary_fetch.summary_id    = JsonU64(args, "id", INVALID_UINT64_INDEX);
    summary_fetch.summary_id_unreadable =
        summary_id_is_unreadable(args, summary_fetch.summary_id);
    if(context.data_provider->IsRequestPending(DataProvider::SUMMARY_REQUEST_ID))
    {
        return PendingResult(DataProvider::SUMMARY_REQUEST_ID, summary_fetch,
                             "Loading summary...", false);
    }
    if(AssistantSummaryLoaded(context))
    {
        return DoneResult(TrimResult(FormatRequestedSummary(
                              context, summary_fetch.summary_level,
                              summary_fetch.summary_id,
                              summary_fetch.summary_id_unreadable)),
                          "Read summary");
    }
    // Loaded with nothing in it: asking again would fetch the same nothing.
    if(AssistantSummaryCurrent(context))
    {
        return DoneResult(ASSISTANT_EMPTY_SUMMARY_REPLY, "Summary empty");
    }
    if(context.data_provider->FetchSummary())
    {
        return PendingResult(DataProvider::SUMMARY_REQUEST_ID, summary_fetch,
                             "Loading summary...", true);
    }
    // Refused with nothing in flight, which was checked on the way in. Formatting
    // the empty model would hand over zeroes that read like a measurement.
    return DoneResult("The summary could not be loaded for this trace. "
                      "Use top_events or track_events instead.",
                      "Summary unavailable");
}

AssistantToolStartResult
ToolListTracks(const AssistantToolContext& context, const jt::Json&, const std::string&)
{
    const std::vector<const TrackInfo*> tracks =
        context.data_provider->DataModel().GetTimeline().GetTrackList();
    std::ostringstream out;
    size_t             shown   = 0;
    size_t             omitted = 0;
    for(const TrackInfo* track : tracks)
    {
        if(track == nullptr)
        {
            continue;
        }
        if(track->topology.type != TrackInfo::Queue &&
           track->topology.type != TrackInfo::Stream &&
           track->topology.type != TrackInfo::InstrumentedThread &&
           track->topology.type != TrackInfo::SampledThread &&
           track->topology.type != TrackInfo::Counter)
        {
            continue;
        }
        // Counted past the cap, so the reply can say how much it left out.
        if(shown >= ASSISTANT_MAX_LIST_TRACKS)
        {
            ++omitted;
            continue;
        }
        out << "track_id=" << track->id << " type=" << TrackTypeName(track->topology.type)
            << " reads_with="
            << (track->track_type == kRPVControllerTrackTypeEvents ? "track_events"
                                                                  : "track_samples")
            << " name=\""
            << context.data_provider->DataModel().BuildTrackName(track->id) << "\"";
        out << " ops=";
        bool first = true;
        AppendOpName(out, first, kRocProfVisDmOperationDispatch, *track);
        AppendOpName(out, first, kRocProfVisDmOperationMemoryCopy, *track);
        AppendOpName(out, first, kRocProfVisDmOperationMemoryAllocate, *track);
        AppendOpName(out, first, kRocProfVisDmOperationLaunch, *track);
        AppendOpName(out, first, kRocProfVisDmOperationLaunchSample, *track);
        if(first)
        {
            out << "-";
        }
        out << "\n";
        ++shown;
    }
    if(shown == 0)
    {
        return DoneResult("No queue/thread tracks found.", "No tracks");
    }
    // Added after the trim, so a long listing cannot cut it off.
    std::string omitted_note;
    if(omitted > 0)
    {
        omitted_note = "... " + std::to_string(omitted) +
                       " more tracks not listed. trace_overview ranks the busiest "
                       "tracks, and rows from search_events carry the __trackId of the "
                       "track they sit on.\n";
    }
    return DoneResult(TrimResult(out.str()) + omitted_note, "Listed tracks");
}

AssistantToolStartResult
ToolTopEvents(const AssistantToolContext& context, const jt::Json& args,
              const std::string& tool_name)
{
    const std::string category = JsonUtils::GetString(args, "category", "dispatch");
    const TopEventsSpec* spec  = FindTopEventsSpec(category);
    if(spec == nullptr)
    {
        return DoneResult(
            "Unknown category. Use dispatch, memory_copy, memory_alloc, "
            "instrumented, or sampled.",
            "Bad category");
    }
    const size_t limit = RowLimitFromArgs(args);

    std::string track_error;
    std::string track_note;
    const std::vector<uint64_t> tracks =
        TracksFromArgs(context, args, spec->op, true, track_error, track_note);
    if(!track_error.empty())
    {
        return DoneResult(track_error, "Bad track_ids");
    }
    if(tracks.empty())
    {
        return DoneResult(
            std::string("No tracks contain ") + spec->key +
                " events. Call list_tracks or try another category.",
            "No matching tracks");
    }

    std::string       query_error;
    const std::string filter   = BuildAssistantFilterExpression(args, query_error);
    const std::string group_by = AssistantGroupByFromArgs(args, query_error);
    if(!query_error.empty())
    {
        return DoneResult(query_error, "Bad query argument");
    }

    double start_ns = 0.0;
    double end_ns   = 0.0;
    const std::string scope =
        WindowFromArgs(context, args, start_ns, end_ns) + track_note;

    const uint64_t request_id = DataProvider::ASSISTANT_TOP_EVENTS_TABLE_REQUEST_ID;
    AssistantFetchState fetch =
        TableFetch(AssistantFetchKind::kTopEvents, TableType::kAssistantTopEventsTable,
                   limit);

    const TablesModel& tables = context.data_provider->DataModel().GetTables();
    const bool queued = context.data_provider->FetchTable(AsAssistantRead(
        TrackTableRequestParams(
            spec->controller_type, tracks, start_ns, end_ns, nullptr, filter.c_str(),
            group_by.c_str(), "", OffsetFromArgs(args),
            static_cast<uint64_t>(limit),
            RecordSort(tables, fetch, args, "DurationTotal", ASSISTANT_DURATION_COLUMN),
            AssistantSortOrderFromArgs(args, kRPVControllerSortOrderDescending))));
    return FetchStartedResult(context, request_id, fetch, tool_name, queued, scope,
                              &spec->controller_type);
}

AssistantToolStartResult
ToolEventInstances(const AssistantToolContext& context, const jt::Json& args,
                   const std::string& tool_name)
{
    // kernel_name is what this tool took when it only covered kernels.
    const std::string name = JsonUtils::GetString(
        args, "name", JsonUtils::GetString(args, "kernel_name", ""));
    if(name.empty())
    {
        return DoneResult("event_instances needs name.", "Missing name");
    }
    const std::string category_name =
        JsonUtils::GetString(args, "category", "kernel");
    const rocprofvis_analysis_summary_category_t category =
        SummaryCategoryFromName(category_name);
    if(category == __kRPVAnalysisSummaryCategoryLast)
    {
        return DoneResult("Unknown category '" + category_name +
                              "'. Use kernel, memory or thread.",
                          "Bad category");
    }

    // The table, operations and model slot the Summary view's instance table of
    // this category uses.
    rocprofvis_controller_table_type_t table_type =
        kRPVControllerTableTypeSummaryKernelInstances;
    std::vector<rocprofvis_dm_event_operation_t> op_types = {
        kRocProfVisDmOperationDispatch
    };
    TableType slot            = TableType::kAssistantSummaryKernelTable;
    uint64_t  duration_column = ASSISTANT_KERNEL_INSTANCE_DURATION_COLUMN;
    if(category == kRPVAnalysisSummaryCategoryMemory)
    {
        table_type      = kRPVControllerTableTypeSummaryMemoryInstances;
        op_types        = { kRocProfVisDmOperationMemoryAllocate,
                            kRocProfVisDmOperationMemoryCopy };
        slot            = TableType::kAssistantSummaryMemoryTable;
        duration_column = ASSISTANT_MEMORY_INSTANCE_DURATION_COLUMN;
    }
    else if(category == kRPVAnalysisSummaryCategoryThread)
    {
        table_type      = kRPVControllerTableTypeSummaryThreadInstances;
        op_types        = { kRocProfVisDmOperationLaunch,
                            kRocProfVisDmOperationLaunchSample };
        slot            = TableType::kAssistantSummaryThreadTable;
        duration_column = ASSISTANT_THREAD_INSTANCE_DURATION_COLUMN;
    }

    // A summary level and id narrow the search to that node, device, process or
    // thread, the same way the Summary view's filters do.
    std::optional<rocprofvis_dm_query_criteria_t> criteria;
    if(!JsonUtils::GetString(args, "level", "").empty())
    {
        if(!AssistantSummaryLoaded(context))
        {
            return DoneResult("The summary is not loaded yet, so level and id cannot "
                              "be resolved. Call get_summary first.",
                              "Summary not loaded");
        }
        const SummaryModel& model = context.data_provider->DataModel().GetSummary();
        std::string         scope_error;
        const SummaryInfo::AggregateMetrics* scope =
            ResolveSummaryScope(model, JsonUtils::GetString(args, "level", ""),
                                JsonU64(args, "id", INVALID_UINT64_INDEX), scope_error);
        if(scope == nullptr)
        {
            return DoneResult(scope_error, "Unknown summary scope");
        }
        if(scope->type != kRPVAnalysisSummaryAggregationLevelTrace)
        {
            criteria = SummaryScopeCriteria(*scope);
        }
    }

    const size_t limit = RowLimitFromArgs(args);

    std::string       query_error;
    const std::string filter = BuildAssistantFilterExpression(args, query_error);
    if(!query_error.empty())
    {
        return DoneResult(query_error, "Bad query argument");
    }

    double start_ns = 0.0;
    double end_ns   = 0.0;
    // Whole trace unless the model asks for a window, the same as search_events
    // and for the same reason: this is a lookup by name, not a read of what is
    // on screen. Defaulting to the selection scoped it to whatever range the
    // last goto happened to leave behind, so asking for an event's instances
    // could return nothing while that event ran hundreds of times just outside
    // the window - indistinguishable, to the model, from an event that does not
    // exist.
    const std::string scope = WindowFromArgs(context, args, start_ns, end_ns, false);

    const uint64_t request_id = DataProvider::ASSISTANT_SUMMARY_INSTANCE_TABLE_REQUEST_ID;
    AssistantFetchState fetch =
        TableFetch(AssistantFetchKind::kEventInstances, slot, limit);
    fetch.filter_columns = AssistantFilterColumns(args);

    const TablesModel& tables = context.data_provider->DataModel().GetTables();
    EventSearchRequestParams params(
        table_type,
        // The true is include_substrings. Exact-match could not find a real
        // dispatch: the stored name is the full mangled signature, so
        // anything short of the whole
        // "ncclDevKernel_Generic(ncclDevKernelArgsStorage<4096ul>)" matched
        // nothing and came back as bare column headers with no rows. The
        // schema already promises "exact or unique name"; this is what makes
        // the second half of that true.
        op_types, start_ns, end_ns, criteria ? &criteria.value() : nullptr, true, false,
        false, { name }, OffsetFromArgs(args), static_cast<uint64_t>(limit),
        // Slowest first, like top_events. This tool is nearly always asked
        // "which run of this was the bad one", and the row the model points
        // the user at is whichever comes back first - so a default of column 0
        // ascending handed back an instance picked by name or id, with no
        // relation to duration, while the model described it as the outlier.
        RecordSort(tables, fetch, args, "duration", duration_column),
        AssistantSortOrderFromArgs(args, kRPVControllerSortOrderDescending));
    params.m_filter   = filter;
    const bool queued = context.data_provider->FetchTable(AsAssistantRead(params));
    return FetchStartedResult(context, request_id, fetch, tool_name, queued, scope);
}

AssistantToolStartResult
ToolSummaryEventMetrics(const AssistantToolContext& context, const jt::Json& args,
                        const std::string&)
{
    // kernel_name is what this tool took when it only covered kernels.
    const std::string name = JsonUtils::GetString(
        args, "name", JsonUtils::GetString(args, "kernel_name", ""));
    const std::string category_name =
        JsonUtils::GetString(args, "category", "kernel");
    const rocprofvis_analysis_summary_category_t category =
        SummaryCategoryFromName(category_name);
    const std::string level_name = JsonUtils::GetString(args, "level", "");
    const uint64_t    id         = JsonU64(args, "id", INVALID_UINT64_INDEX);
    const rocprofvis_analysis_summary_aggregation_level_t level =
        SummaryLevelFromName(level_name);
    const bool          multi_process = assistant_trace_is_multi_process(context);
    const SummaryModel& model = context.data_provider->DataModel().GetSummary();
    std::string         error;
    std::ostringstream  out;
    if(!AssistantSummaryLoaded(context))
    {
        out << "The summary is not loaded yet. Call get_summary first.";
    }
    else if(category == __kRPVAnalysisSummaryCategoryLast)
    {
        out << "Unknown category '" << category_name
            << "'. Use kernel, memory or thread.";
    }
    else if(multi_process && !name.empty() && id == INVALID_UINT64_INDEX &&
            is_side_by_side_level(level))
    {
        out << unreadable_id_note(level, summary_id_is_unreadable(args, id))
            << format_event_across_level(model, level, category, category_name, name);
    }
    else
    {
        const SummaryInfo::AggregateMetrics* scope =
            ResolveSummaryScope(model, level_name, id, error);
        if(scope == nullptr)
        {
            out << error;
        }
        else
        {
            const SummaryInfo::TopOpEvents* events = model.TopOpEvents(*scope, category);
            out << "scope: " << SummaryScopeLabel(*scope) << "\n";
            out << "category: " << category_name << "\n";
            if(!scope_holds_category(*scope, category))
            {
                out << wrong_category_level_note(scope->type, category);
            }
            else if(events == nullptr || events->top.empty())
            {
                out << "No " << category_name << " events at this scope.";
            }
            else
            {
                const std::string needle = Core::String::to_lower_copy(name);
                std::vector<const SummaryInfo::TopOpEvents::Event*> matches;
                const SummaryInfo::TopOpEvents::Event*              exact = nullptr;
                for(const SummaryInfo::TopOpEvents::Event& event : events->top)
                {
                    // "Others" is the summary's remainder bucket, not an event.
                    if(event.name != ASSISTANT_SUMMARY_REMAINDER_NAME)
                    {
                        const std::string lowered = Core::String::to_lower_copy(event.name);
                        if(name.empty() || lowered.find(needle) != std::string::npos)
                        {
                            matches.push_back(&event);
                        }
                        if(!name.empty() && exact == nullptr && lowered == needle)
                        {
                            exact = &event;
                        }
                    }
                }
                if(exact)
                {
                    matches.assign(1, exact);
                }
                else if(matches.size() > 1 && !name.empty())
                {
                    out << "Several events match '" << name
                        << "'; pass the exact name to read one.\n";
                }
                for(const SummaryInfo::TopOpEvents::Event* match : matches)
                {
                    out << "  ";
                    AppendSummaryEvent(out, *match, true);
                    out << "\n";
                }
                if(matches.empty())
                {
                    out << "Not in the summary at this scope. The summary keeps only "
                           "the busiest names per scope; call top_events category="
                        << SummaryCategoryTopEvents(category)
                        << " to rank every name, or get_summary to see the ones it "
                           "kept.";
                }
            }
        }
    }
    return DoneResult(TrimResult(out.str()), "Read event summary stats");
}

AssistantToolStartResult
ToolSummaryCounterStats(const AssistantToolContext& context, const jt::Json& args,
                        const std::string&)
{
    const std::string   name  = JsonUtils::GetString(args, "name", "");
    const SummaryModel& model = context.data_provider->DataModel().GetSummary();
    std::string         error;
    std::ostringstream  out;
    if(!AssistantSummaryLoaded(context))
    {
        out << "The summary is not loaded yet. Call get_summary first.\n";
    }
    else
    {
        const SummaryInfo::AggregateMetrics* scope =
            ResolveSummaryScope(model, JsonUtils::GetString(args, "level", ""),
                                JsonU64(args, "id", INVALID_UINT64_INDEX), error);
        if(scope == nullptr)
        {
            out << error;
        }
        else
        {
            // GPU counters first, then CPU, each with the class it came from.
            std::vector<std::pair<const SummaryInfo::Counters::Counter*, const char*>>
                counters;
            for(const SummaryInfo::Counters::Counter& counter : scope->gpu.counters.list)
            {
                if(counter.info)
                {
                    counters.emplace_back(&counter, "GPU");
                }
            }
            for(const SummaryInfo::Counters::Counter& counter : scope->cpu.counters.list)
            {
                if(counter.info)
                {
                    counters.emplace_back(&counter, "CPU");
                }
            }
            out << "scope: " << SummaryScopeLabel(*scope) << "\n";
            if(scope->type == kRPVAnalysisSummaryAggregationLevelProcess ||
               scope->type == kRPVAnalysisSummaryAggregationLevelThread)
            {
                out << "Processes and threads have no counters. Counters are only "
                       "summarized at trace, node and processor scope.\n";
            }
            else if(counters.empty())
            {
                out << "No counters were summarized at this scope.\n";
            }
            else if(name.empty())
            {
                // Every counter with its statistics, paged, so a long counter list
                // is read in pieces rather than truncated.
                const size_t first =
                    std::min(static_cast<size_t>(OffsetFromArgs(args)), counters.size());
                const size_t last =
                    std::min(first + RowLimitFromArgs(args), counters.size());
                for(size_t i = first; i < last; i++)
                {
                    out << "  ";
                    AppendSummaryCounter(out, *counters[i].first, counters[i].second);
                    out << "\n";
                }
                out << "showing " << first << "-" << last << " of " << counters.size()
                    << " counters";
                if(last < counters.size())
                {
                    out << "; call again with offset=" << last << " for more";
                }
                out << ". Pass a name to pick out specific counters.\n";
            }
            else
            {
                const std::string needle = Core::String::to_lower_copy(name);
                bool              found  = false;
                for(const std::pair<const SummaryInfo::Counters::Counter*, const char*>&
                        counter : counters)
                {
                    if(counter.first->info->GetName() == name ||
                       Core::String::to_lower_copy(counter.first->info->GetName())
                               .find(needle) != std::string::npos)
                    {
                        out << "  ";
                        AppendSummaryCounter(out, *counter.first, counter.second);
                        out << "\n";
                        found = true;
                    }
                }
                if(!found)
                {
                    out << "No counter named '" << name
                        << "' at this scope. Call get_summary_counter_stats without a "
                           "name to list them.\n";
                }
            }
        }
    }
    return DoneResult(TrimResult(out.str()), "Read counter summary stats");
}

// Implements track_events and track_samples, which differ only in which table
// they read; tool_name is what tells them apart.
AssistantToolStartResult
ToolTrackRows(const AssistantToolContext& context, const jt::Json& args,
                const std::string& tool_name)
{
    const bool      events = tool_name == "track_events";
    const TableType type   = events ? TableType::kAssistantEventTable
                                    : TableType::kAssistantSampleTable;
    const uint64_t request_id = events ? DataProvider::ASSISTANT_EVENT_TABLE_REQUEST_ID
                                       : DataProvider::ASSISTANT_SAMPLE_TABLE_REQUEST_ID;
    const rocprofvis_controller_track_type_t wanted =
        events ? kRPVControllerTrackTypeEvents : kRPVControllerTrackTypeSamples;
    const rocprofvis_controller_table_type_t table_type =
        events ? kRPVControllerTableTypeEvents : kRPVControllerTableTypeSamples;

    std::string           track_error;
    std::string           track_note;
    std::vector<uint64_t> tracks = TracksFromArgs(
        context, args, kRocProfVisDmOperationDispatch, false, track_error, track_note);
    if(!track_error.empty())
    {
        return DoneResult(track_error, "Bad track_ids");
    }
    if(tracks.empty())
    {
        tracks = TracksOfType(context, wanted, track_note);
    }
    else
    {
        tracks = KeepTracksOfType(context, tracks, wanted);
        if(tracks.empty())
        {
            return DoneResult(
                std::string("Those track_ids are not ") +
                    (events ? "event tracks. Use track_samples for counter tracks."
                            : "counter tracks. Use track_events for queue, stream, "
                              "and thread tracks."),
                "Wrong track kind");
        }
    }
    if(tracks.empty())
    {
        return DoneResult(std::string("No ") +
                              (events ? "event" : "counter") +
                              " tracks found. Call list_tracks.",
                          "No matching tracks");
    }

    std::string       query_error;
    const std::string filter   = BuildAssistantFilterExpression(args, query_error);
    const std::string group_by = AssistantGroupByFromArgs(args, query_error);
    if(!query_error.empty())
    {
        return DoneResult(query_error, "Bad query argument");
    }

    const size_t limit = RowLimitFromArgs(args);
    double start_ns = 0.0;
    double end_ns   = 0.0;
    const std::string scope =
        WindowFromArgs(context, args, start_ns, end_ns) + track_note;

    AssistantFetchState fetch = TableFetch(AssistantFetchKind::kDataTable, type, limit);
    const TablesModel& tables = context.data_provider->DataModel().GetTables();
    if(group_by.empty())
    {
        fetch.filter_columns = AssistantFilterColumns(args);
        // Ask for the column by name; the index is only a first guess for the
        // first query of a session, before any header has been read. A sample
        // table has no id and its first column (node) is the same on every
        // row, so samples go in time order.
        RecordSort(tables, fetch, args, events ? "id" : "start", events ? 0u : 1u);
    }
    else
    {
        // A grouped result leads with the group column whatever header the slot
        // held before, so only a sort_by the model named is looked up.
        fetch.sort_by      = JsonUtils::GetString(args, "sort_by", "");
        fetch.sort_default = group_by;
        fetch.sort_column  = ResolveAssistantSortColumn(tables, type, fetch.sort_by, 0);
    }

    const bool queued = context.data_provider->FetchTable(AsAssistantRead(
        TrackTableRequestParams(
            table_type,
            tracks, start_ns, end_ns, nullptr, filter.c_str(), group_by.c_str(), "",
            OffsetFromArgs(args), static_cast<uint64_t>(limit),
            fetch.sort_column,
            AssistantSortOrderFromArgs(args, kRPVControllerSortOrderAscending))));
    return FetchStartedResult(context, request_id, fetch, tool_name, queued, scope,
                              &table_type);
}

AssistantToolStartResult
ToolEventDetails(const AssistantToolContext& context, const jt::Json& args,
                 const std::string& tool_name)
{
    // __uuid is how the rows spell the column, so a call copied from one is
    // read rather than sent back for a rename.
    const uint64_t event_uuid = JsonU64(
        args, "event_uuid", JsonU64(args, "__uuid", JsonU64(args, "event_id", 0)));
    if(event_uuid == 0)
    {
        return DoneResult(
            "event_details needs event_uuid from the __uuid column, passed as a "
            "quoted string. A 19-digit uuid sent as a number is rejected rather "
            "than rounded, since rounding it would silently name another event.",
            "Missing event_uuid");
    }

    // Event fetches are keyed by event, so these are this event's ids. A fetch the
    // event panel already has in flight for it is reused, not duplicated.
    const std::vector<uint64_t> request_ids = {
        RequestIdBuilder::MakeEventDataRequestId(event_uuid,
                                                 RequestType::kFetchEventExtendedData),
        RequestIdBuilder::MakeEventDataRequestId(event_uuid,
                                                 RequestType::kFetchEventFlowDetails),
        RequestIdBuilder::MakeEventDataRequestId(event_uuid,
                                                 RequestType::kFetchEventCallStack)
    };

    const uint64_t track_id =
        JsonU64(args, "track_id", JsonU64(args, "__trackId", INVALID_UINT64_INDEX));
    // FetchEvent creates the event's model entry, which the flow and call stack
    // replies are dropped without, and chains the extended-data fetch that
    // carries the arguments. A track id only lets it seed the name and duration
    // from loaded track data; without one the extended data fills them in.
    const bool extended = context.data_provider->FetchEvent(track_id, event_uuid);
    const bool flow  = context.data_provider->FetchEventFlowDetails(event_uuid);
    const bool stack = context.data_provider->FetchEventCallStackData(event_uuid);
    if(!extended && !flow && !stack)
    {
        return DoneResult("Could not load details for that event.", "Fetch failed");
    }

    AssistantFetchState fetch;
    fetch.kind     = AssistantFetchKind::kEventDetails;
    fetch.event_id = event_uuid;
    fetch.track_id = track_id;
    return PendingResult(request_ids, fetch, AssistantToolStatusLabel(tool_name),
                         true);
}

AssistantToolStartResult
ToolTrackStatistics(const AssistantToolContext& context, const jt::Json& args,
                    const std::string& tool_name)
{
    const uint64_t track_id = JsonU64(args, "track_id", INVALID_UINT64_INDEX);
    const TrackInfo* track =
        context.data_provider->DataModel().GetTimeline().GetTrack(track_id);
    if(track == nullptr)
    {
        return DoneResult("Unknown track_id. Call list_tracks first.",
                          "Unknown track");
    }
    if(track->topology.type != TrackInfo::Queue &&
       track->topology.type != TrackInfo::Counter)
    {
        return DoneResult(
            "track_statistics only works on Queue and Counter tracks. Use "
            "track_events for thread and stream tracks.",
            "Wrong track type");
    }

    const AnalysisTrackStatistics* stats =
        context.data_provider->DataModel().GetAnalysis().RegisterTrack(*track);
    if(stats == nullptr)
    {
        return DoneResult("Statistics are not available for that track.",
                          "No statistics");
    }

    double      start_ns = 0.0;
    double      end_ns   = 0.0;
    std::string scope    = WindowFromArgs(context, args, start_ns, end_ns);
    // With several processes most of the trace span is time a queue's process
    // was still starting or had already finished - every capture begins at its own
    // zero and the trace runs as long as the longest - so a queue asked about
    // without a window is measured over its own events instead.
    jt::Json&  mutable_args = const_cast<jt::Json&>(args);
    const bool window_given =
        (mutable_args.contains("start_ns") && !mutable_args["start_ns"].isNull()) ||
        (mutable_args.contains("end_ns") && !mutable_args["end_ns"].isNull());
    const bool selected = context.timeline_selection != nullptr &&
                          context.timeline_selection->HasValidTimeRangeSelection();
    if(!window_given && !selected && assistant_trace_is_multi_process(context) &&
       track->topology.type == TrackInfo::Queue && track->num_entries > 0 &&
       track->max_ts > track->min_ts)
    {
        start_ns = track->min_ts;
        end_ns   = track->max_ts;
        scope    = "window_ns: " + nanosecond_to_str(start_ns) + " .. " +
                nanosecond_to_str(end_ns) +
                " (this queue's first to last event - pass start_ns/end_ns for another "
                "window)\n";
    }

    AssistantFetchState fetch;
    fetch.kind     = AssistantFetchKind::kTrackStatistics;
    fetch.track_id = track_id;
    // The pill asks for the selected range, and for the view when there is none.
    double selected_start = 0.0;
    double selected_end   = 0.0;
    fetch.covers_pill_window =
        context.timeline_selection != nullptr &&
        context.timeline_selection->GetSelectedTimeRange(selected_start, selected_end) &&
        selected_start == start_ns && selected_end == end_ns;

    const uint64_t request_id = RequestIdBuilder::MakeTrackDataRequestId(
        static_cast<uint32_t>(track_id), 0, 0,
        RequestType::kFetchAnalysisTrackStatistics);
    if(context.data_provider->IsRequestPending(request_id))
    {
        return PendingResult(request_id, fetch, AssistantToolStatusLabel(tool_name),
                             false);
    }

    const bool queued = context.data_provider->FetchAnalysisTrackStatistics(
        AnalysisTrackStatisticsRequestParams(track_id, start_ns, end_ns));
    stats->state = queued ? AnalysisTrackStatistics::kRequested
                          : AnalysisTrackStatistics::kPending;
    if(!queued)
    {
        return DoneResult("Could not queue the track statistics fetch.",
                          "Fetch failed");
    }
    AssistantToolStartResult result =
        PendingResult(request_id, fetch, AssistantToolStatusLabel(tool_name), true);
    result.content = scope;
    return result;
}

AssistantToolStartResult
ToolSearchEvents(const AssistantToolContext& context, const jt::Json& args,
                 const std::string& tool_name)
{
    std::vector<std::string> terms = JsonUtils::GetStringArray(args, "terms");
    const std::string        single = JsonUtils::GetString(args, "query", "");
    if(terms.empty() && !single.empty())
    {
        terms.push_back(single);
    }
    if(terms.empty())
    {
        return DoneResult(
            "search_events needs terms, e.g. {\"terms\":[\"gemm\"]}.",
            "Missing terms");
    }
    // Terms past the cap are not searched, which changes what matches, so the
    // result has to say so.
    std::string terms_note;
    if(terms.size() > ASSISTANT_MAX_SEARCH_TERMS)
    {
        terms_note = "terms: only the first " +
                     std::to_string(ASSISTANT_MAX_SEARCH_TERMS) + " of " +
                     std::to_string(terms.size()) + " were searched\n";
        terms.resize(ASSISTANT_MAX_SEARCH_TERMS);
    }

    std::vector<rocprofvis_dm_event_operation_t> ops;
    for(const std::string& category : JsonUtils::GetStringArray(args, "categories"))
    {
        const TopEventsSpec* spec = FindTopEventsSpec(category);
        if(spec == nullptr)
        {
            return DoneResult("Unknown category \"" + category +
                                  "\". Use dispatch, memory_copy, memory_alloc, "
                                  "instrumented, or sampled.",
                              "Bad category");
        }
        // Only a handful of categories exist, so a repeat is the model
        // being redundant rather than asking for more. Dropping duplicates
        // also bounds this list however long the argument was.
        if(std::find(ops.begin(), ops.end(), spec->op) == ops.end())
        {
            ops.push_back(spec->op);
        }
    }
    if(ops.empty())
    {
        ops = { kRocProfVisDmOperationLaunch, kRocProfVisDmOperationDispatch,
                kRocProfVisDmOperationMemoryCopy,
                kRocProfVisDmOperationMemoryAllocate,
                kRocProfVisDmOperationLaunchSample };
    }

    const bool contains =
        Core::String::to_lower_copy(JsonUtils::GetString(args, "match", "contains")) != "equals";
    const bool any_term =
        Core::String::to_lower_copy(JsonUtils::GetString(args, "combine", "all")) == "any";
    const bool include_category =
        JsonUtils::GetBool(args, "include_category", false);

    std::string       query_error;
    const std::string filter = BuildAssistantFilterExpression(args, query_error);
    if(!query_error.empty())
    {
        return DoneResult(query_error, "Bad query argument");
    }

    const size_t limit = RowLimitFromArgs(args);
    double start_ns = 0.0;
    double end_ns   = 0.0;
    const std::string scope =
        WindowFromArgs(context, args, start_ns, end_ns, false) + terms_note;

    const uint64_t      request_id = DataProvider::ASSISTANT_EVENT_SEARCH_REQUEST_ID;
    AssistantFetchState fetch      = TableFetch(
        AssistantFetchKind::kDataTable, TableType::kAssistantSearchTable, limit);
    fetch.filter_columns = AssistantFilterColumns(args);

    const TablesModel& tables = context.data_provider->DataModel().GetTables();
    EventSearchRequestParams params(
        kRPVControllerTableTypeSearchResults, ops, start_ns, end_ns, nullptr, contains,
        include_category, any_term, terms, OffsetFromArgs(args),
        static_cast<uint64_t>(limit),
        // "__uuid" is column 1 of the search table today - see the note on
        // track rows for why the name leads and the index only trails.
        RecordSort(tables, fetch, args, "__uuid", 1),
        AssistantSortOrderFromArgs(args, kRPVControllerSortOrderAscending));
    params.m_filter   = filter;
    const bool queued = context.data_provider->FetchTable(AsAssistantRead(params));
    return FetchStartedResult(context, request_id, fetch, tool_name, queued, scope);
}

// One run's figures for compare_traces: an event family's summary list, with
// the "Others" remainder turned into the truncated flag it stands for.
RunCategoryFigures
RunCategoryFromSummary(const AssistantToolContext&            context,
                       rocprofvis_analysis_summary_category_t category)
{
    const SummaryModel& model = context.data_provider->DataModel().GetSummary();
    return summary_scope_figures(model, model.GetSummaryData(), category);
}

// Wall-clock span of a loaded trace, in whole nanoseconds.
uint64_t
TraceSpanNs(const AssistantToolContext& context)
{
    const TimelineModel& timeline = context.data_provider->DataModel().GetTimeline();
    const double         span     = timeline.GetEndTime() - timeline.GetStartTime();
    return span > 0.0 ? static_cast<uint64_t>(span) : 0;
}

AssistantToolStartResult
ToolCompareTraces(const AssistantToolContext& context, const jt::Json& args,
                  const std::string& tool_name)
{
    TraceLink   link;
    std::string error;
    if(!ResolveAssistantLink(context, JsonUtils::GetString(args, "with", ""), link,
                             error))
    {
        return DoneResult(error, "Unknown link");
    }
    const AssistantToolContext linked  = MakeAssistantToolContext(link.other.path);
    const std::string          problem = LinkedTraceProblem(linked, link);
    if(!problem.empty())
    {
        return DoneResult(problem, "Linked trace unavailable");
    }

    const std::string category_name = JsonUtils::GetString(args, "category", "");
    rocprofvis_analysis_summary_category_t only = __kRPVAnalysisSummaryCategoryLast;
    if(!category_name.empty())
    {
        only = SummaryCategoryFromName(category_name);
        if(only == __kRPVAnalysisSummaryCategoryLast)
        {
            return DoneResult(
                "Unknown category '" + category_name +
                    "'. Use kernel, memory or thread, or omit it to compare "
                    "all three.",
                "Bad category");
        }
    }
    const int32_t requested =
        JsonUtils::GetInt(args, "limit", ASSISTANT_COMPARE_DEFAULT_ROWS);
    const size_t limit = static_cast<size_t>(
        requested <= 0 ? ASSISTANT_COMPARE_DEFAULT_ROWS
                       : std::min(requested, ASSISTANT_COMPARE_MAX_ROWS));

    // The roles come from the link, not from which tab the question was asked on.
    const bool self_is_baseline          = link.self.role == TRACE_LINK_ROLE_BASELINE;
    const AssistantToolContext& baseline = self_is_baseline ? context : linked;
    const AssistantToolContext& target   = self_is_baseline ? linked : context;

    // Each summary loads on its own provider and the panel parks on one wait at
    // a time, so wait for whichever is missing and run again once it lands.
    const AssistantToolContext* const sides[] = { &baseline, &target };
    for(const AssistantToolContext* side : sides)
    {
        if(AssistantSummaryLoaded(*side))
        {
            continue;
        }
        AssistantFetchState fetch;
        fetch.kind             = AssistantFetchKind::kCompareTraces;
        fetch.project_id       = side->project_id;
        DataProvider* provider = side->data_provider;
        if(AssistantSummaryCurrent(*side))
        {
            return DoneResult("The summary of " + side->trace_name +
                                  " loaded but contained no kernel, memory, or thread "
                                  "activity, so the runs cannot be compared through the "
                                  "summary. Use top_events on each trace instead.",
                              "Summary empty");
        }
        if(provider->IsRequestPending(DataProvider::SUMMARY_REQUEST_ID))
        {
            return PendingResult(DataProvider::SUMMARY_REQUEST_ID, fetch,
                                 AssistantToolStatusLabel(tool_name), false);
        }
        if(provider->FetchSummary())
        {
            // Owned, so a stopped turn cancels it, but not started_fetch: the
            // tool runs again once it lands instead of formatting it.
            AssistantToolStartResult waiting =
                PendingResult(DataProvider::SUMMARY_REQUEST_ID, fetch,
                              AssistantToolStatusLabel(tool_name), false);
            waiting.owns_requests = true;
            return waiting;
        }
        return DoneResult("The summary of " + side->trace_name +
                              " could not be loaded, so the runs cannot be compared. Use "
                              "top_events on each trace instead.",
                          "Summary unavailable");
    }

    const std::string  linked_name = " (" + link.group_id + ")";
    std::ostringstream out;
    out << "baseline: " << baseline.trace_name
        << (self_is_baseline ? std::string(" (this trace)") : linked_name) << "\n";
    out << "target: " << target.trace_name
        << (self_is_baseline ? linked_name : std::string(" (this trace)")) << "\n";
    if(!link.self.fingerprint.Matches(AssistantTraceFingerprint(context)))
    {
        out << "note: this trace changed since it was linked, so it may not be the "
               "capture the user linked.\n";
    }
    if(!link.other.fingerprint.Matches(AssistantTraceFingerprint(linked)))
    {
        out << "note: " << link.other.label
            << " changed since it was linked, so it may not be the capture the user "
               "linked.\n";
    }
    out << "span_ns: " << FormatRunChange(TraceSpanNs(baseline), TraceSpanNs(target))
        << "\n";

    struct CompareFamily
    {
        rocprofvis_analysis_summary_category_t category;
        const char*                            label;
    };
    const CompareFamily families[] = {
        { kRPVAnalysisSummaryCategoryKernel, "kernels" },
        { kRPVAnalysisSummaryCategoryMemory, "memory_ops" },
        { kRPVAnalysisSummaryCategoryThread, "thread_ops" }
    };
    for(const CompareFamily& family : families)
    {
        if(only != __kRPVAnalysisSummaryCategoryLast && family.category != only)
        {
            continue;
        }
        out << FormatRunCategory(family.label,
                                 RunCategoryFromSummary(baseline, family.category),
                                 RunCategoryFromSummary(target, family.category), limit);
    }
    out << "note: these are trace-wide summary totals from one capture of each run, so a "
           "change of a few percent can be run-to-run noise. Each summary keeps only its "
           "busiest names; for a full ranking call top_events on each trace (trace="
        << link.group_id << " reads the linked one).\n";
    return DoneResult(TrimResult(out.str()), "Compared runs");
}

const AssistantToolEntry k_data_tool_handlers[] = {
    { "trace_overview", ToolTraceOverview },
    { "get_summary", ToolGetSummary },
    { "list_tracks", ToolListTracks },
    { "top_events", ToolTopEvents },
    { "event_instances", ToolEventInstances },
    { "get_summary_event_metrics", ToolSummaryEventMetrics },
    { "get_summary_counter_stats", ToolSummaryCounterStats },
    { "track_events", ToolTrackRows },
    { "track_samples", ToolTrackRows },
    { "event_details", ToolEventDetails },
    { "track_statistics", ToolTrackStatistics },
    { "search_events", ToolSearchEvents },
    { "compare_traces", ToolCompareTraces },
};

}  // namespace

// The data half of the tool set, for StartAssistantTool to search.
AssistantToolTable
GetAssistantDataToolHandlers()
{
    AssistantToolTable table;
    table.entries = k_data_tool_handlers;
    table.count   = sizeof(k_data_tool_handlers) / sizeof(k_data_tool_handlers[0]);
    return table;
}

// Resolves the names the way the tool did, but against the header that landed,
// so a second run sends this same index and is not asked for a third.
bool
AssistantFetchNeedsRerun(const AssistantToolContext& context,
                         const AssistantFetchState&  fetch)
{
    // Only the table tools record a default sort column.
    if(context.data_provider == nullptr || fetch.sort_default.empty())
    {
        return false;
    }
    const TablesModel& tables = context.data_provider->DataModel().GetTables();
    // No params means the read failed and the header is an earlier call's.
    if(!tables.GetTableParams(fetch.table_type) ||
       tables.GetTableHeader(fetch.table_type).empty())
    {
        return false;
    }
    const uint64_t wanted = ResolveAssistantSortColumnNamed(
        tables, fetch.table_type, fetch.sort_by, fetch.sort_default,
        ASSISTANT_SORT_COLUMN_UNKNOWN);
    return wanted != ASSISTANT_SORT_COLUMN_UNKNOWN && wanted != fetch.sort_column;
}

// A change of selection or view marks every track stale. In flight that is
// already final: the reply is discarded, or a pill replaces the request. Once
// the request has cleared, anything short of ready means the reply was dropped.
bool
AssistantTrackStatisticsDropped(const AssistantToolContext& context, uint64_t track_id,
                                bool in_flight)
{
    if(context.data_provider == nullptr)
    {
        return false;
    }
    const TrackInfo* track =
        context.data_provider->DataModel().GetTimeline().GetTrack(track_id);
    if(track == nullptr)
    {
        return false;
    }
    const AnalysisTrackStatistics* stats =
        context.data_provider->DataModel().GetAnalysis().RegisterTrack(*track);
    return stats != nullptr &&
           (in_flight ? stats->state < AnalysisTrackStatistics::kRequested
                      : stats->state != AnalysisTrackStatistics::kReady);
}

// A cancelled request never lands, which would leave the slot waiting on it
// and the pill blank. Stale makes a drawn track ask again for its own window.
void
ReleaseAssistantTrackStatistics(const AssistantToolContext& context, uint64_t track_id)
{
    if(context.data_provider == nullptr)
    {
        return;
    }
    const TrackInfo* track =
        context.data_provider->DataModel().GetTimeline().GetTrack(track_id);
    if(track == nullptr)
    {
        return;
    }
    const AnalysisTrackStatistics* stats =
        context.data_provider->DataModel().GetAnalysis().RegisterTrack(*track);
    if(stats != nullptr)
    {
        stats->state = AnalysisTrackStatistics::kStale;
    }
}

// FetchEvent leaves an entry for every uuid it is asked about, so one that is
// gone once the replies have landed was cleared along with the selection.
bool
AssistantEventDetailsDropped(const AssistantToolContext& context,
                             const AssistantFetchState&  fetch)
{
    return fetch.kind == AssistantFetchKind::kEventDetails &&
           context.data_provider != nullptr &&
           context.data_provider->DataModel().GetEvents().GetEvent(fetch.event_id) ==
               nullptr;
}

AssistantEventSighting
FindAssistantEvent(const AssistantToolContext& context, uint64_t event_uuid)
{
    AssistantEventSighting sighting;
    if(context.data_provider == nullptr)
    {
        return sighting;
    }
    const EventInfo* event =
        context.data_provider->DataModel().GetEvents().GetEvent(event_uuid);
    if(event != nullptr && !EventEntryIsEmpty(*event))
    {
        sighting.seen     = true;
        sighting.start_ns = event->basic_info.start_ts;
        sighting.end_ns   = event->basic_info.start_ts + event->basic_info.duration;
        sighting.has_span = sighting.end_ns > sighting.start_ns;
        return sighting;
    }

    // The slots whose rows are events. Top events and samples carry no uuid.
    const TableType slots[] = { TableType::kAssistantEventTable,
                                TableType::kAssistantSearchTable,
                                TableType::kAssistantSummaryKernelTable,
                                TableType::kAssistantSummaryMemoryTable,
                                TableType::kAssistantSummaryThreadTable };
    const TablesModel& tables = context.data_provider->DataModel().GetTables();
    const std::string  wanted = std::to_string(event_uuid);
    for(const TableType slot : slots)
    {
        const std::vector<std::string>& header = tables.GetTableHeader(slot);
        const size_t uuid_column =
            static_cast<size_t>(std::find(header.begin(), header.end(), "__uuid") -
                                header.begin());
        // A grouped read, or a slot nothing has landed in, has no such column.
        if(uuid_column == header.size())
        {
            continue;
        }
        const size_t start_column = static_cast<size_t>(
            std::find(header.begin(), header.end(), "start") - header.begin());
        const size_t end_column = static_cast<size_t>(
            std::find(header.begin(), header.end(), "end") - header.begin());
        const bool has_span_columns =
            start_column < header.size() && end_column < header.size();
        for(const std::vector<std::string>& row : tables.GetTableData(slot))
        {
            if(uuid_column >= row.size() || row[uuid_column] != wanted)
            {
                continue;
            }
            sighting.seen = true;
            if(has_span_columns && start_column < row.size() && end_column < row.size())
            {
                sighting.start_ns = std::strtod(row[start_column].c_str(), nullptr);
                sighting.end_ns   = std::strtod(row[end_column].c_str(), nullptr);
                sighting.has_span = sighting.end_ns > sighting.start_ns;
            }
            return sighting;
        }
    }
    return sighting;
}

// Formats the rows of a fetch that has landed, by the kind of fetch it was.
std::string
FinishAssistantFetch(const AssistantToolContext& context,
                     const AssistantFetchState&  fetch)
{
    if(context.data_provider == nullptr)
    {
        return "No trace is open.";
    }
    const size_t limit =
        fetch.row_limit == 0 ? ASSISTANT_DEFAULT_ROW_LIMIT : fetch.row_limit;

    if(fetch.kind == AssistantFetchKind::kSummary)
    {
        if(!AssistantSummaryLoaded(context))
        {
            return AssistantSummaryCurrent(context)
                       ? ASSISTANT_EMPTY_SUMMARY_REPLY
                       : "The summary could not be loaded for this trace. "
                         "Use top_events or track_events instead.";
        }
        return TrimResult(FormatRequestedSummary(context, fetch.summary_level,
                                                 fetch.summary_id,
                                                 fetch.summary_id_unreadable));
    }
    // FetchStartedResult dropped the slot's params and only a reply that
    // succeeds puts them back, so a slot still without them holds an earlier
    // call's rows.
    if((fetch.kind == AssistantFetchKind::kTopEvents ||
        fetch.kind == AssistantFetchKind::kEventInstances ||
        fetch.kind == AssistantFetchKind::kDataTable) &&
       !context.data_provider->DataModel().GetTables().GetTableParams(fetch.table_type))
    {
        return "The query failed, so no rows were read. This is a failed read, not an "
               "empty result - try again or narrow the window.";
    }
    if(fetch.kind == AssistantFetchKind::kTopEvents)
    {
        // The assistant's slots all live in the main model, including this one.
        // The analysis model belongs to the Top Events tab.
        const TablesModel& tables = context.data_provider->DataModel().GetTables();
        if(tables.GetTableData(fetch.table_type).empty() &&
           tables.GetTableHeader(fetch.table_type).empty())
        {
            return "top_events returned no rows for that window and those tracks.";
        }
        return FormatTableSnapshot(tables, fetch.table_type, limit) +
               UnknownSortColumnNote(tables, fetch);
    }
    if(fetch.kind == AssistantFetchKind::kEventInstances ||
       fetch.kind == AssistantFetchKind::kDataTable)
    {
        const TablesModel& tables = context.data_provider->DataModel().GetTables();
        return FormatTableSnapshot(tables, fetch.table_type, limit) +
               UnknownSortColumnNote(tables, fetch) +
               MissingFilterColumnsNote(tables, fetch.table_type, fetch.filter_columns);
    }
    if(fetch.kind == AssistantFetchKind::kEventDetails)
    {
        return FormatEventDetails(context, fetch.event_id);
    }
    if(fetch.kind == AssistantFetchKind::kTrackStatistics)
    {
        return FormatTrackStatistics(context, fetch);
    }
    if(fetch.kind == AssistantFetchKind::kComputeMetrics)
    {
        return FinishAssistantComputeFetch(context, fetch);
    }
    if(fetch.kind == AssistantFetchKind::kScript)
    {
        return FinishAssistantScriptFetch(context);
    }
    // kernel_pc_samples answers by running again once each layer lands, so a
    // layer only gets here if a read set started_fetch.
    if(fetch.kind == AssistantFetchKind::kPcSampling)
    {
        ROCPROFVIS_ASSERT_MSG(false, "A PC sampling layer reached FinishAssistantFetch.");
        return "The PC samples were read but not formatted. Call kernel_pc_samples "
               "again to read them.";
    }
    return "Fetch finished with nothing to report.";
}

}  // namespace View
}  // namespace RocProfVis
