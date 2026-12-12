// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_process_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <sstream>
#include <string>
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
FormatNs(double value)
{
    const double clamped = value > 0.0 ? value : 0.0;
    return std::to_string(static_cast<uint64_t>(std::llround(clamped)));
}

// The factor between two figures, as "3.02x".
std::string
FormatRatio(double ratio)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2fx", ratio);
    return std::string(buffer);
}

std::string
JoinPids(const std::vector<uint64_t>& pids)
{
    std::string text;
    for(size_t i = 0; i < pids.size(); ++i)
    {
        if(i > 0)
        {
            text += ", ";
        }
        text += "pid " + std::to_string(pids[i]);
    }
    return text;
}

std::string
JoinTags(const std::vector<std::string>& tags)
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

// One name across the scopes: its figures where a scope listed it, nullptr
// where it did not.
struct ScopeNameRow
{
    std::string                         name;
    std::vector<const RunEventFigures*> cells;
    uint64_t                            busiest_ns = 0;
};

// What a scope's Others row holds: the family's total less every listed name.
// A name a cut-short list leaves out can total no more than this.
uint64_t
RemainderNs(const RunCategoryFigures& family)
{
    uint64_t listed = 0;
    for(const RunEventFigures& event : family.events)
    {
        listed += event.total_ns;
    }
    return family.total_ns > listed ? family.total_ns - listed : 0;
}

std::string
CellText(const RunEventFigures* cell, const RunCategoryFigures& family)
{
    std::string text = "-";
    if(cell != nullptr)
    {
        text = std::to_string(cell->calls) + "/" + std::to_string(cell->total_ns);
    }
    else if(family.truncated)
    {
        text = "<=" + std::to_string(RemainderNs(family));
    }
    return text;
}

std::string
CellText(const RunEventFigures& cell)
{
    return std::to_string(cell.calls) + "/" + std::to_string(cell.total_ns);
}

// " max/min=3.02x" for totals that are all known and above zero, else nothing.
std::string
SpreadText(const std::vector<uint64_t>& totals)
{
    std::string text;
    if(totals.size() > 1)
    {
        const uint64_t smallest = *std::min_element(totals.begin(), totals.end());
        const uint64_t largest  = *std::max_element(totals.begin(), totals.end());
        if(smallest > 0)
        {
            text = " max/min=" +
                   FormatRatio(static_cast<double>(largest) / static_cast<double>(smallest));
        }
    }
    return text;
}

// The smallest, median and largest of figures named by tags, with who holds the
// two ends: what stands in for a full listing once there are too many scopes.
std::string
RangeText(const std::vector<std::pair<RunEventFigures, std::string>>& figures)
{
    std::vector<std::pair<RunEventFigures, std::string>> sorted = figures;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const std::pair<RunEventFigures, std::string>& a,
                        const std::pair<RunEventFigures, std::string>& b) {
                         return a.first.total_ns < b.first.total_ns;
                     });
    std::string text;
    if(!sorted.empty())
    {
        const std::pair<RunEventFigures, std::string>& smallest = sorted.front();
        const std::pair<RunEventFigures, std::string>& largest  = sorted.back();
        text = " min=" + CellText(smallest.first) + " (" + smallest.second + ")" +
               " median_total_ns=" + std::to_string(sorted[sorted.size() / 2].first.total_ns) +
               " max=" + CellText(largest.first) + " (" + largest.second + ")";
        if(sorted.size() > 1 && smallest.first.total_ns > 0)
        {
            text += " max/min=" + FormatRatio(static_cast<double>(largest.first.total_ns) /
                                              static_cast<double>(smallest.first.total_ns));
        }
    }
    return text;
}

// Every scope's figures for one name, then whether they agree: the spread when
// every scope listed it, at least how large it is when some scopes only bound
// the name through their Others row, and which scopes have none when their
// lists were complete. Time per call is added when the call counts differ,
// because a total grows both with more calls and with slower ones.
std::string
ListedRowText(const ScopeNameRow& row, const std::vector<std::string>& tags,
              const std::vector<RunCategoryFigures>& families)
{
    std::string              text;
    std::vector<uint64_t>    totals;
    std::vector<double>      per_call;
    std::vector<std::string> missing;
    const RunEventFigures*   first       = nullptr;
    bool                     unknown     = false;
    uint64_t                 lowest_bound = 0;
    bool                     calls_match = true;
    for(size_t s = 0; s < row.cells.size(); ++s)
    {
        const RunEventFigures* cell = row.cells[s];
        text += " " + tags[s] + "=" + CellText(cell, families[s]);
        if(cell != nullptr)
        {
            if(first == nullptr)
            {
                first = cell;
            }
            calls_match = calls_match && cell->calls == first->calls;
            totals.push_back(cell->total_ns);
            if(cell->calls > 0)
            {
                per_call.push_back(static_cast<double>(cell->total_ns) /
                                   static_cast<double>(cell->calls));
            }
        }
        else if(families[s].truncated)
        {
            const uint64_t bound = RemainderNs(families[s]);
            lowest_bound         = unknown ? std::min(lowest_bound, bound) : bound;
            unknown              = true;
        }
        else
        {
            missing.push_back(tags[s]);
        }
    }

    if(!missing.empty())
    {
        text += "  none in " + JoinTags(missing);
    }
    else if(unknown)
    {
        // The smallest true total is at most the tightest bound, so the spread
        // is at least the largest listed total over it.
        const uint64_t largest = totals.empty()
                                     ? 0
                                     : *std::max_element(totals.begin(), totals.end());
        if(lowest_bound > 0 && largest > lowest_bound)
        {
            text += " max/min>=" + FormatRatio(static_cast<double>(largest) /
                                               static_cast<double>(lowest_bound));
        }
    }
    else
    {
        text += SpreadText(totals);
        if(!calls_match && per_call.size() == totals.size() && per_call.size() > 1)
        {
            const double smallest = *std::min_element(per_call.begin(), per_call.end());
            const double largest  = *std::max_element(per_call.begin(), per_call.end());
            if(smallest > 0.0)
            {
                text += " per_call max/min=" + FormatRatio(largest / smallest);
            }
        }
    }
    return text;
}

}  // namespace

size_t
CountProcessFiles(const std::vector<ProcessPlacement>& processes)
{
    std::set<uint64_t> files;
    for(const ProcessPlacement& process : processes)
    {
        files.insert(process.files.begin(), process.files.end());
    }
    return files.size();
}

std::string
FormatProcessPlacements(const std::vector<ProcessPlacement>& processes, size_t limit)
{
    std::vector<std::string>                  nodes;
    std::map<uint64_t, std::vector<uint64_t>> pids_by_gpu;
    bool                                      any_dispatches = false;
    for(const ProcessPlacement& process : processes)
    {
        if(std::find(nodes.begin(), nodes.end(), process.node) == nodes.end())
        {
            nodes.push_back(process.node);
        }
        for(const ProcessGpu& gpu : process.gpus)
        {
            pids_by_gpu[gpu.id].push_back(process.pid);
        }
        any_dispatches = any_dispatches || process.has_dispatches;
    }
    const size_t files = CountProcessFiles(processes);

    std::ostringstream out;
    out << "processes: " << processes.size() << " on " << nodes.size()
        << (nodes.size() == 1 ? " node" : " nodes");
    if(files > 0)
    {
        out << ", from " << files << (files == 1 ? " file" : " files");
    }
    out << "\n";

    const size_t shown = std::min(processes.size(), limit);
    for(size_t i = 0; i < shown; ++i)
    {
        const ProcessPlacement& process = processes[i];
        out << "  " << (i + 1) << ". pid=" << process.pid << " node=" << process.node
            << " gpus=";
        if(process.gpus.empty())
        {
            out << "none";
        }
        for(size_t g = 0; g < process.gpus.size(); ++g)
        {
            const ProcessGpu&     gpu = process.gpus[g];
            std::vector<uint64_t> others;
            for(uint64_t pid : pids_by_gpu[gpu.id])
            {
                if(pid != process.pid)
                {
                    others.push_back(pid);
                }
            }
            out << (g == 0 ? "" : ",") << gpu.label;
            if(!others.empty())
            {
                out << " (shared with " << JoinPids(others) << ")";
            }
        }
        out << " dispatches=" << process.dispatches;
        if(process.has_events)
        {
            out << " events_ns=" << FormatNs(process.events_start_ns) << ".."
                << FormatNs(process.events_end_ns);
        }
        if(process.has_dispatches)
        {
            out << " dispatch_window_ns=" << FormatNs(process.dispatch_start_ns) << ".."
                << FormatNs(process.dispatch_end_ns);
            if(process.has_events)
            {
                out << " before_first_dispatch_ns="
                    << FormatNs(process.dispatch_start_ns - process.events_start_ns);
            }
        }
        out << "\n";
    }
    if(processes.size() > shown)
    {
        out << "  ... " << (processes.size() - shown) << " more processes not listed\n";
    }

    out << "gpus_per_node:";
    for(size_t n = 0; n < nodes.size(); ++n)
    {
        size_t             on_node = 0;
        std::set<uint64_t> gpus;
        for(const ProcessPlacement& process : processes)
        {
            if(process.node != nodes[n])
            {
                continue;
            }
            ++on_node;
            for(const ProcessGpu& gpu : process.gpus)
            {
                gpus.insert(gpu.id);
            }
        }
        out << (n == 0 ? " " : "; ") << nodes[n] << " " << gpus.size()
            << (gpus.size() == 1 ? " GPU" : " GPUs") << " for " << on_node
            << (on_node == 1 ? " process" : " processes");
    }
    out << "\n";

    if(files > 1)
    {
        out << "note: each file's timeline starts at that file's own first event, so the "
               "clocks of processes from different files are not lined up: the same "
               "timestamp in two files is not the same instant, even on one node, and "
               "trace_duration_ns is the span of the longest single file. Compare "
               "processes by durations, call counts and time per call. Never read an "
               "offset between their starts or ends as skew or waiting, and never pair a "
               "gap in one process with work in another by timestamp.\n";
    }
    if(any_dispatches)
    {
        out << "note: before_first_dispatch_ns is how long a process's record runs before "
               "its first recorded kernel: start-up, setup, or time the profiler was not "
               "recording, as when a capture is paused until a warm-up ends. Quiet "
               "histogram bins there are not evidence that a GPU was idle or waiting; "
               "judge how busy a GPU was inside its process's dispatch_window_ns.\n";
    }
    out << "note: kernel and copy time is summed per GPU, not per process. get_summary "
           "with level=processor and no id puts every GPU side by side, and "
           "level=process every process's CPU-side operations; a GPU that processes "
           "share holds their work combined.\n";
    return out.str();
}

std::string
FormatScopeFamily(const char* label, const std::vector<std::string>& tags,
                  const std::vector<RunCategoryFigures>& families, size_t limit)
{
    std::ostringstream out;
    const size_t       scopes = std::min(tags.size(), families.size());
    bool               any    = false;
    for(size_t s = 0; s < scopes; ++s)
    {
        any = any || families[s].total_ns > 0 || !families[s].events.empty();
    }
    if(!any)
    {
        out << label << ": none at any of these scopes\n";
        return out.str();
    }

    std::vector<ScopeNameRow>               rows;
    std::unordered_map<std::string, size_t> row_of;
    for(size_t s = 0; s < scopes; ++s)
    {
        for(const RunEventFigures& event : families[s].events)
        {
            const std::unordered_map<std::string, size_t>::const_iterator found =
                row_of.find(event.name);
            size_t index = rows.size();
            if(found == row_of.end())
            {
                row_of.emplace(event.name, index);
                ScopeNameRow row;
                row.name = event.name;
                row.cells.assign(scopes, nullptr);
                rows.push_back(row);
            }
            else
            {
                index = found->second;
            }
            rows[index].cells[s]   = &event;
            rows[index].busiest_ns = std::max(rows[index].busiest_ns, event.total_ns);
        }
    }
    std::stable_sort(rows.begin(), rows.end(),
                     [](const ScopeNameRow& a, const ScopeNameRow& b) {
                         return a.busiest_ns > b.busiest_ns;
                     });

    const bool listed = scopes <= SCOPE_FAMILY_LISTED_SCOPES;
    out << label << " total_ns by scope:";
    if(listed)
    {
        std::vector<uint64_t> totals;
        for(size_t s = 0; s < scopes; ++s)
        {
            out << " " << tags[s] << "=" << families[s].total_ns;
            totals.push_back(families[s].total_ns);
        }
        out << SpreadText(totals) << "\n";
        out << "  calls/total_ns per scope; - none recorded; <=N not among that scope's "
               "top names, so at most N ns in all\n";
    }
    else
    {
        std::vector<std::pair<RunEventFigures, std::string>> totals;
        for(size_t s = 0; s < scopes; ++s)
        {
            RunEventFigures total;
            total.total_ns = families[s].total_ns;
            total.calls    = families[s].calls;
            totals.emplace_back(total, tags[s]);
        }
        out << RangeText(totals) << " over " << scopes << " scopes\n";
        out << "  calls/total_ns at the smallest, median and largest scope that lists "
               "the name\n";
    }

    const size_t shown = std::min(rows.size(), limit);
    for(size_t r = 0; r < shown; ++r)
    {
        const ScopeNameRow& row = rows[r];
        out << "  " << row.name << ":";
        if(listed)
        {
            out << ListedRowText(row, tags, families);
        }
        else
        {
            std::vector<std::pair<RunEventFigures, std::string>> present;
            size_t                                               missing = 0;
            size_t                                               unknown = 0;
            for(size_t s = 0; s < scopes; ++s)
            {
                if(row.cells[s] != nullptr)
                {
                    present.emplace_back(*row.cells[s], tags[s]);
                }
                else if(families[s].truncated)
                {
                    ++unknown;
                }
                else
                {
                    ++missing;
                }
            }
            out << " listed by " << present.size() << " of " << scopes << " scopes;"
                << RangeText(present);
            if(missing > 0)
            {
                out << "  none in " << missing << " scopes";
            }
            if(unknown > 0)
            {
                out << "  unknown in " << unknown << " (inside Others)";
            }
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
