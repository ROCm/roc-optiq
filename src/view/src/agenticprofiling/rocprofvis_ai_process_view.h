// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "rocprofvis_ai_trace_compare.h"

namespace RocProfVis
{
namespace View
{

/**
 * @brief The arithmetic behind the views of a trace that holds several
 * processes, kept free of the data model so it can be tested on its own.
 *
 * Those processes are usually the ranks of one job, often on several nodes,
 * and what matters is how they differ: which of them share a GPU, and how far
 * one name's figures move from one process to the next. Both are
 * cross-references a model gets wrong when it assembles them from separate
 * scopes, so they are worked out here.
 */

// A GPU a process dispatched kernels to.
struct ProcessGpu
{
    uint64_t    id = 0;  // topology id, unique across the trace
    std::string label;   // "GPU0", the summary's name for it
};

// Where one process ran and when, read off its tracks.
struct ProcessPlacement
{
    uint64_t                pid = 0;
    std::string             node;  // host name
    std::vector<ProcessGpu> gpus;
    std::vector<uint64_t>   files;  // source files its tracks were read from
    uint64_t                dispatches = 0;
    // First to last event on any of its tracks.
    bool   has_events      = false;
    double events_start_ns = 0.0;
    double events_end_ns   = 0.0;
    // First kernel dispatch to the end of its last.
    bool   has_dispatches    = false;
    double dispatch_start_ns = 0.0;
    double dispatch_end_ns   = 0.0;
};

// Distinct source files across the processes.
size_t
count_process_files(const std::vector<ProcessPlacement>& processes);

/*
 * The processes block of trace_overview: one line per process, at most limit of
 * them, how many GPUs each node's processes used, and the notes that keep
 * re-based clocks and start-up from being read as findings.
 */
std::string
format_process_placements(const std::vector<ProcessPlacement>& processes, size_t limit);

/*
 * One event family across several scopes - nodes, GPUs, processes or threads -
 * name by name, busiest first and at most limit names. Up to a handful of
 * scopes, every scope's calls and total are listed, "-" where a complete list
 * lacks the name and "<=N" where it may sit inside that scope's Others row,
 * which holds N ns in all, with how far the largest total is from the
 * smallest. Past that, each name gets the smallest, median and largest total
 * and the scopes they belong to. tags name the scopes in the order of
 * families.
 */
std::string
format_scope_family(const char* label, const std::vector<std::string>& tags,
                    const std::vector<RunCategoryFigures>& families, size_t limit);

}  // namespace View
}  // namespace RocProfVis
