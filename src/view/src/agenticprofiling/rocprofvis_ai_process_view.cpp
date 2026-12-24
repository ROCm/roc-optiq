// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_process_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace RocProfVis
{
namespace View
{

namespace
{

// Up to this many scopes a name lists every scope's figures. Past it the
// smallest, median and largest stand in for them, so a large job still fits.
constexpr size_t SCOPE_FAMILY_LISTED_SCOPES = 8;

// Whole nanoseconds, the way every other tool result prints time.
std::string
format_ns(double value)
{
    const double clamped = value > 0.0 ? value : 0.0;
    return std::to_string(static_cast<uint64_t>(std::llround(clamped)));
}

// The factor between two figures, as "3.02x".
std::string
format_ratio(double ratio)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2fx", ratio);
    return std::string(buffer);
}

std::string
join_tags(const std::vector<std::string>& tags)
{
    std::string text;
    for(size_t i = 0; i < tags.size(); ++i)
    {
        if(i > 0)
        {
            text += ", ";
        }
        text += tags[i];
    }
    return text;
}

// Keep only the scopes that list a name. With disjoint top lists a dense
// name-by-scope grid otherwise grows quadratically with the number of ranks.
struct ScopeReading
{
    size_t   scope;
    uint64_t calls;
    uint64_t total_ns;
};

struct ScopeNameRow
{
    std::string_view          name;
    size_t                    first_seen;
    uint64_t                  busiest_ns;
    std::vector<ScopeReading> present;
};

// What a scope's Others row holds: the family's total less every listed name.
// A name a cut-short list leaves out can total no more than this.
uint64_t
remainder_ns(const RunCategoryFigures& family)
{
    uint64_t listed = 0;
    for(const RunEventFigures& event : family.events)
    {
        listed += event.total_ns;
    }
    return family.total_ns > listed ? family.total_ns - listed : 0;
}

std::string
cell_text(const ScopeReading& cell)
{
    return std::to_string(cell.calls) + "/" + std::to_string(cell.total_ns);
}

// " max/min=3.02x" for totals that are all known and above zero, else nothing.
std::string
spread_text(const std::vector<uint64_t>& totals)
{
    std::string text;
    if(totals.size() > 1)
    {
        const auto bounds = std::minmax_element(totals.begin(), totals.end());
        if(*bounds.first > 0)
        {
            text = " max/min=" + format_ratio(static_cast<double>(*bounds.second) /
                                              static_cast<double>(*bounds.first));
        }
    }
    return text;
}

// minmax_element picks the first minimum and last maximum, as a stable sort
// would. Save them before partitioning the scratch rows for the upper median.
std::string
range_text(std::vector<ScopeReading>& figures, const std::vector<std::string>& tags)
{
    if(figures.empty())
    {
        return {};
    }
    const auto by_total = [](const ScopeReading& a, const ScopeReading& b) {
        return a.total_ns < b.total_ns;
    };
    const auto bounds = std::minmax_element(figures.begin(), figures.end(), by_total);
    const ScopeReading smallest = *bounds.first;
    const ScopeReading largest  = *bounds.second;
    const auto median = figures.begin() + static_cast<ptrdiff_t>(figures.size() / 2);
    std::nth_element(figures.begin(), median, figures.end(), by_total);
    std::string text = " min=" + cell_text(smallest) + " (" + tags[smallest.scope] +
                       ") median_total_ns=" + std::to_string(median->total_ns) +
                       " max=" + cell_text(largest) + " (" + tags[largest.scope] + ")";
    if(figures.size() > 1 && smallest.total_ns > 0)
    {
        text += " max/min=" + format_ratio(static_cast<double>(largest.total_ns) /
                                           static_cast<double>(smallest.total_ns));
    }
    return text;
}

// Every scope's figures for one name, then whether they agree: the spread when
// every scope listed it, at least how large it is when some scopes only bound
// the name through their Others row, and which scopes have none when their
// lists were complete. Time per call is added when the call counts differ,
// because a total grows both with more calls and with slower ones.
std::string
listed_row_text(const ScopeNameRow& row, const std::vector<std::string>& tags,
                const std::vector<std::optional<uint64_t>>& remainders)
{
    std::string              text;
    std::vector<uint64_t>    totals;
    std::vector<double>      per_call;
    std::vector<std::string> missing;
    std::optional<uint64_t>  lowest_bound;
    bool                     calls_match = true;
    size_t                   next        = 0;
    totals.reserve(row.present.size());
    per_call.reserve(row.present.size());
    for(size_t s = 0; s < remainders.size(); ++s)
    {
        text += " " + tags[s] + "=";
        if(next < row.present.size() && row.present[next].scope == s)
        {
            const ScopeReading& cell = row.present[next++];
            text += cell_text(cell);
            calls_match = calls_match && cell.calls == row.present.front().calls;
            totals.push_back(cell.total_ns);
            if(cell.calls > 0)
            {
                per_call.push_back(static_cast<double>(cell.total_ns) /
                                   static_cast<double>(cell.calls));
            }
        }
        else if(remainders[s])
        {
            const uint64_t bound = *remainders[s];
            text += "<=" + std::to_string(bound);
            lowest_bound = std::min(lowest_bound.value_or(bound), bound);
        }
        else
        {
            text += "-";
            missing.push_back(tags[s]);
        }
    }

    if(!missing.empty())
    {
        text += "  none in " + join_tags(missing);
    }
    else if(lowest_bound)
    {
        // The smallest true total is at most the tightest Others bound or the
        // smallest listed scope, whichever is lower, so the spread is at least
        // the largest listed total over that upper bound.
        uint64_t upper_min = *lowest_bound;
        uint64_t largest   = 0;
        if(!totals.empty())
        {
            const auto bounds = std::minmax_element(totals.begin(), totals.end());
            upper_min         = std::min(upper_min, *bounds.first);
            largest           = *bounds.second;
        }
        if(upper_min > 0 && largest > upper_min)
        {
            text += " max/min>=" + format_ratio(static_cast<double>(largest) /
                                                static_cast<double>(upper_min));
        }
    }
    else
    {
        text += spread_text(totals);
        if(!calls_match && per_call.size() == totals.size() && per_call.size() > 1)
        {
            const auto bounds = std::minmax_element(per_call.begin(), per_call.end());
            if(*bounds.first > 0.0)
            {
                text +=
                    " per_call max/min=" + format_ratio(*bounds.second / *bounds.first);
            }
        }
    }
    return text;
}

// Distinct values of one id list across the processes.
size_t
count_distinct(const std::vector<ProcessPlacement>& processes,
               std::vector<uint64_t> ProcessPlacement::* ids)
{
    std::set<uint64_t> distinct;
    for(const ProcessPlacement& process : processes)
    {
        const std::vector<uint64_t>& values = process.*ids;
        distinct.insert(values.begin(), values.end());
    }
    return distinct.size();
}

// The processes that dispatched to each GPU. Processes rather than pids, since
// two containers on one host can hand out the same pid.
using gpu_users_t = std::unordered_map<uint64_t, std::vector<const ProcessPlacement*>>;

// Formats one process's line: host, GPUs (noting any other processes share),
// dispatch count, event span, and pre-dispatch start-up time.
void
append_process_placement_row(std::ostringstream& out, size_t index,
                             const ProcessPlacement& process,
                             const gpu_users_t&      gpu_users)
{
    out << "  " << (index + 1) << ". pid=" << process.pid << " node=" << process.node
        << " gpus=";
    if(process.gpus.empty())
    {
        out << "none";
    }
    for(size_t g = 0; g < process.gpus.size(); ++g)
    {
        const ProcessGpu& gpu = process.gpus[g];
        out << (g == 0 ? "" : ",") << gpu.label;
        const auto found = gpu_users.find(gpu.id);
        if(found == gpu_users.end())
        {
            continue;
        }
        bool shared = false;
        for(const ProcessPlacement* user : found->second)
        {
            if(user != &process)
            {
                out << (shared ? ", pid " : " (shared with pid ") << user->pid;
                shared = true;
            }
        }
        if(shared)
        {
            out << ")";
        }
    }
    out << " dispatches=" << process.dispatches;
    if(process.has_events)
    {
        out << " events_ns=" << format_ns(process.events_start_ns) << ".."
            << format_ns(process.events_end_ns);
    }
    if(process.has_dispatches)
    {
        out << " dispatch_window_ns=" << format_ns(process.dispatch_start_ns) << ".."
            << format_ns(process.dispatch_end_ns);
        if(process.has_events)
        {
            out << " before_first_dispatch_ns="
                << format_ns(process.dispatch_start_ns - process.events_start_ns);
        }
    }
    out << "\n";
}

// Appends the caveats that keep per-capture clocks, start-up windows, and
// GPU-level kernel roll-ups from being misread as skew or idle time. The clocks
// are re-based per capture and not per file, so a merged file needs the first too.
void
append_process_placement_notes(std::ostringstream& out, size_t captures,
                               bool any_dispatches)
{
    if(captures > 1)
    {
        out << "note: these processes come from " << captures
            << " separate captures, and each capture's timeline starts at its own first "
               "event, so their clocks are not lined up: the same timestamp in two "
               "captures is not the same instant, even on one node, and "
               "trace_duration_ns is the span of the longest single capture. Compare "
               "processes by durations, call counts and time per call. Never read an "
               "offset between their starts or ends as skew or waiting, and never pair a "
               "gap in one process with work in another by timestamp.\n";
    }
    if(any_dispatches)
    {
        out << "note: before_first_dispatch_ns is how long a process's record runs "
               "before "
               "its first recorded kernel: start-up, setup, or time the profiler was not "
               "recording, as when a capture is paused until a warm-up ends. Quiet "
               "histogram bins there are not evidence that a GPU was idle or waiting; "
               "judge how busy a GPU was inside its process's dispatch_window_ns.\n";
    }
    out << "note: kernel and copy time is summed per GPU, not per process. get_summary "
           "with level=processor and no id puts every GPU side by side, and "
           "level=process every process's CPU-side operations; a GPU that processes "
           "share holds their work combined.\n";
}

// Formats one name's compact summary row when too many scopes exist to list
// every scope inline: counts of listed, missing, and Others-bounded scopes.
void
append_compact_scope_row(std::ostringstream& out, ScopeNameRow& row,
                         const std::vector<std::string>&        tags,
                         const std::vector<RunCategoryFigures>& families, size_t scopes,
                         size_t truncated)
{
    // Only truncated scopes that did not list this name are unknown.
    size_t unknown = truncated;
    for(const ScopeReading& reading : row.present)
    {
        if(families[reading.scope].truncated)
        {
            --unknown;
        }
    }
    const size_t missing = scopes - row.present.size() - unknown;
    out << " listed by " << row.present.size() << " of " << scopes << " scopes;"
        << range_text(row.present, tags);
    if(missing > 0)
    {
        out << "  none in " << missing << " scopes";
    }
    if(unknown > 0)
    {
        out << "  unknown in " << unknown << " (inside Others)";
    }
}

// Whether tag already carries host as its name or "host:" prefix.
bool
tag_has_host_prefix(std::string_view tag, std::string_view host)
{
    return host.empty() || tag == host ||
           (tag.size() > host.size() && tag[host.size()] == ':' &&
            tag.compare(0, host.size(), host) == 0);
}

}  // namespace

std::string
format_process_totals(const std::vector<ProcessPlacement>& processes)
{
    std::set<std::string_view> nodes;
    for(const ProcessPlacement& process : processes)
    {
        nodes.insert(process.node);
    }
    const size_t files    = count_distinct(processes, &ProcessPlacement::files);
    const size_t captures = count_distinct(processes, &ProcessPlacement::captures);

    std::ostringstream out;
    out << "processes: " << processes.size() << " on " << nodes.size()
        << (nodes.size() == 1 ? " node" : " nodes");
    if(files > 0)
    {
        out << ", from " << files << (files == 1 ? " file" : " files");
        // One capture per file is the usual case and goes without saying.
        if(captures > files)
        {
            out << " holding " << captures << " captures";
        }
    }
    else if(captures > 0)
    {
        out << ", from " << captures << (captures == 1 ? " capture" : " captures");
    }
    return out.str();
}

std::string
format_process_placements(const std::vector<ProcessPlacement>& processes, size_t limit)
{
    struct NodeUsage
    {
        size_t             processes = 0;
        std::set<uint64_t> gpus;
    };
    // The display limit applies to the process list, not to the node counts
    // or the list of processes sharing a GPU. Preserve first-seen node order.
    std::vector<std::string_view>                   nodes;
    std::unordered_map<std::string_view, NodeUsage> usage;
    gpu_users_t                                     gpu_users;
    bool                                            any_dispatches = false;
    for(const ProcessPlacement& process : processes)
    {
        NodeUsage& node = usage[process.node];
        if(node.processes == 0)
        {
            nodes.push_back(process.node);
        }
        ++node.processes;
        for(const ProcessGpu& gpu : process.gpus)
        {
            node.gpus.insert(gpu.id);
            gpu_users[gpu.id].push_back(&process);
        }
        any_dispatches = any_dispatches || process.has_dispatches;
    }

    // Header summary and capped per-process lines.
    std::ostringstream out;
    out << format_process_totals(processes) << "\n";

    const size_t shown = std::min(processes.size(), limit);
    for(size_t i = 0; i < shown; ++i)
    {
        append_process_placement_row(out, i, processes[i], gpu_users);
    }
    if(processes.size() > shown)
    {
        out << "  ... " << (processes.size() - shown) << " more processes not listed\n";
    }

    // Per-node GPU-to-process roll-up and multi-file interpretation notes.
    out << "gpus_per_node:";
    for(size_t n = 0; n < nodes.size(); ++n)
    {
        const NodeUsage& node = usage[nodes[n]];
        out << (n == 0 ? " " : "; ") << nodes[n] << " " << node.gpus.size()
            << (node.gpus.size() == 1 ? " GPU" : " GPUs") << " for " << node.processes
            << (node.processes == 1 ? " process" : " processes");
    }
    out << "\n";

    append_process_placement_notes(
        out, count_distinct(processes, &ProcessPlacement::captures), any_dispatches);
    return out.str();
}

std::vector<std::string>
unique_scope_tags(std::vector<std::string> tags, const std::vector<std::string>& hosts)
{
    std::unordered_map<std::string, size_t> uses;
    for(const std::string& tag : tags)
    {
        ++uses[tag];
    }
    const size_t hosted = std::min(tags.size(), hosts.size());
    for(size_t i = 0; i < hosted; ++i)
    {
        if(uses[tags[i]] > 1 && !tag_has_host_prefix(tags[i], hosts[i]))
        {
            tags[i] = hosts[i] + ":" + tags[i];
        }
    }

    uses.clear();
    for(const std::string& tag : tags)
    {
        ++uses[tag];
    }
    std::unordered_map<std::string, size_t> numbered;
    for(std::string& tag : tags)
    {
        if(uses[tag] > 1)
        {
            const size_t ordinal = ++numbered[tag];
            tag += "#" + std::to_string(ordinal);
        }
    }
    return tags;
}

std::string
format_scope_family(const char* label, const std::vector<std::string>& tags,
                    const std::vector<RunCategoryFigures>& families, size_t limit)
{
    const size_t scopes = std::min(tags.size(), families.size());
    const bool   listed = scopes <= SCOPE_FAMILY_LISTED_SCOPES;
    // Names borrow from families, which outlives both the index and the rows.
    std::vector<ScopeNameRow>                    rows;
    std::unordered_map<std::string_view, size_t> row_of;
    size_t                                       truncated = 0;
    bool                                         any_total = false;
    for(size_t s = 0; s < scopes; ++s)
    {
        const RunCategoryFigures& family = families[s];
        any_total                        = any_total || family.total_ns > 0;
        if(family.truncated)
        {
            ++truncated;
        }
        for(const RunEventFigures& event : family.events)
        {
            const auto [it, inserted] = row_of.try_emplace(event.name, rows.size());
            if(inserted)
            {
                rows.push_back({ event.name, rows.size(), 0, {} });
                if(listed)
                {
                    rows.back().present.reserve(scopes);
                }
            }
            ScopeNameRow& row = rows[it->second];
            row.busiest_ns    = std::max(row.busiest_ns, event.total_ns);
            // As in a table, a repeated name in one scope replaces its cell.
            if(!row.present.empty() && row.present.back().scope == s)
            {
                row.present.back() = { s, event.calls, event.total_ns };
            }
            else
            {
                row.present.push_back({ s, event.calls, event.total_ns });
            }
        }
    }

    std::ostringstream out;
    if(rows.empty() && !any_total)
    {
        out << label << ": none at any of these scopes\n";
        return out.str();
    }
    // Rank only the top names we will print, breaking ties by first-seen order.
    const size_t shown = std::min(rows.size(), limit);
    std::partial_sort(rows.begin(), rows.begin() + static_cast<ptrdiff_t>(shown),
                      rows.end(), [](const ScopeNameRow& a, const ScopeNameRow& b) {
                          return a.busiest_ns != b.busiest_ns
                                     ? a.busiest_ns > b.busiest_ns
                                     : a.first_seen < b.first_seen;
                      });

    // Print family totals across scopes in either full-list or min/median/max mode.
    std::vector<std::optional<uint64_t>> remainders;
    out << label << " total_ns by scope:";
    if(listed)
    {
        std::vector<uint64_t> totals;
        totals.reserve(scopes);
        remainders.resize(scopes);
        for(size_t s = 0; s < scopes; ++s)
        {
            out << " " << tags[s] << "=" << families[s].total_ns;
            totals.push_back(families[s].total_ns);
            if(families[s].truncated)
            {
                remainders[s] = remainder_ns(families[s]);
            }
        }
        out << spread_text(totals) << "\n";
        out << "  calls/total_ns per scope; - none recorded; <=N not among that scope's "
               "top names, so at most N ns in all\n";
    }
    else
    {
        std::vector<ScopeReading> totals;
        totals.reserve(scopes);
        for(size_t s = 0; s < scopes; ++s)
        {
            totals.push_back({ s, families[s].calls, families[s].total_ns });
        }
        out << range_text(totals, tags) << " over " << scopes << " scopes\n";
        out << "  calls/total_ns at the smallest, median and largest scope that lists "
               "the name\n";
    }

    // Format each displayed name row.
    for(size_t r = 0; r < shown; ++r)
    {
        ScopeNameRow& row = rows[r];
        out << "  " << row.name << ":";
        if(listed)
        {
            out << listed_row_text(row, tags, remainders);
        }
        else
        {
            append_compact_scope_row(out, row, tags, families, scopes, truncated);
        }
        out << "\n";
    }
    if(rows.size() > shown)
    {
        out << "  ... " << (rows.size() - shown) << " more names not shown\n";
    }
    return out.str();
}

}  // namespace View
}  // namespace RocProfVis
