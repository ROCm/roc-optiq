// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_enums.h"
#include "rocprofvis_memory_chart_model.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <array>

namespace RocProfVis
{
namespace View
{

class ComputeTableRequestParams;
struct PreparedWorkloadSamplingData;

struct AvailableMetrics
{
    struct Entry
    {
        size_t      index = 0;
        // Handles the controller numbers this trace's categories, tables and
        // metrics by (see MetricId). They are not part of the metric's id.
        uint32_t    category_id = 0;
        uint32_t    table_id    = 0;
        uint32_t    id          = 0;
        std::string name;
        std::string description;
        std::string unit;
        // The database key of the metric, unique across its workloads.
        uint64_t    metric_uuid = 0;
        // The metric's id as the database has it, e.g. "11.2.3" or
        // "compute.salu_util". Show and compare it whole; its form carries no
        // meaning, and several metrics may share one.
        std::string metric_id;
        // Its metric library id; empty when the database has none.
        std::string library_id;
    };
    struct Table
    {
        uint32_t                             id;
        std::string                          name;
        std::unordered_map<uint32_t, Entry&> entries;
        std::vector<const Entry*>            ordered_entries;  // built from map values; never null
        std::vector<std::string>             value_names;
    };
    struct Category
    {
        uint32_t                            id;
        std::string                         name;
        std::unordered_map<uint32_t, Table> tables;
        std::vector<const Table*>           ordered_tables;   // built from map values; never null
    };
    std::vector<Entry>                     list;
    std::unordered_map<uint32_t, Category> tree;
    std::vector<const Category*>           ordered_categories;  // built from map values; never null
    std::unordered_map<uint64_t, const Entry*> by_uuid;         // built from list; never null
};

// The headline metrics' category, looked up by name.
constexpr const char* METRIC_CATEGORY_SPEED_OF_LIGHT = "System Speed-of-Light";

struct Point
{
    double x;
    double y;
    bool operator==(const Point& other) const
    {
        return x == other.x && y == other.y;
    }
};

// A state has one owner: an instruction of the kernel, or a source line whose
// counts cover the whole workload. The ID of the other owner stays 0.
struct PcSampleState
{
    uint64_t pc_sample_state_uuid = 0;
    uint64_t instruction_uuid     = 0;
    uint64_t total_count          = 0;
    std::optional<uint64_t> issue_count;
    std::optional<uint64_t> stall_count;
    // Captured percentages; unset is distinct from a measured zero.
    std::optional<double> wave_occupancy_percent;
    std::optional<double> active_thread_percent;
    // Last, so positional initialization of the fields above keeps its meaning.
    uint64_t source_line_uuid = 0;
};

struct PcSampleStallReason
{
    uint64_t pc_sample_state_uuid               = 0;
    uint64_t pc_sample_stall_reason_lookup_uuid = 0;
    uint64_t count                              = 0;
};

struct PcSampleStallReasonLookup
{
    uint64_t    pc_sample_stall_reason_lookup_uuid = 0;
    std::string text;
};

// One frame of an instruction's inline chain: frame_index 0 is where the code
// was written and the highest index is the line in the kernel.
struct InstructionSourceLine
{
    uint64_t instruction_uuid = 0;
    // Zero when the frame's line number is unknown; the file is still set.
    uint64_t source_line_uuid = 0;
    uint64_t source_file_uuid = 0;
    uint64_t frame_index      = 0;
};

struct InstructionLine
{
    uint64_t                instruction_uuid = 0;
    // Unset when the database type is NULL. Zero remains a real lookup id.
    std::optional<uint64_t> instruction_type_uuid;
    uint64_t                code_object_offset = 0;
    std::string             instruction;
};

struct KernelSymbol
{
    uint64_t                     kernel_symbol_uuid = 0;
    uint64_t                     code_object_uuid   = 0;
    std::vector<InstructionLine> instruction_lines;
};

struct CodeObjectStore
{
    uint64_t                  code_object_uuid = 0;
    std::vector<KernelSymbol> kernel_symbols;
};

struct SourceLine
{
    uint64_t    source_line_uuid = 0;
    uint64_t    line_number      = 0;
    std::string content;
};

struct SourceFile
{
    uint64_t                source_file_uuid = 0;
    std::string             file_path;
    std::vector<SourceLine> source_lines;
    bool                    source_lines_loaded = false;
};

// A sampling layer can return an empty result after a successful read.
enum class PcSamplingLayerState : uint32_t
{
    kNotRead,
    kRead,
    kFailed,
    // The trace's compute schema predates PC sampling, so there is nothing to
    // read and no point reading again.
    kUnsupported
};

struct WorkloadSourceSamplingData
{
    std::vector<SourceFile>                source_files;
    std::vector<PcSampleState>              source_line_sample_states;
    std::vector<PcSampleStallReason>        pc_sample_stall_reasons;
    std::vector<PcSampleStallReasonLookup>  pc_sample_stall_reason_lookups;
    PcSamplingLayerState                   state                = PcSamplingLayerState::kNotRead;
    bool                                   source_files_loaded  = false;
    bool                                   sample_states_loaded = false;
    bool                                   stall_details_loaded = false;
    std::shared_ptr<const PreparedWorkloadSamplingData> prepared_sampling;

    const SourceFile* FindSourceFile(uint64_t source_file_uuid) const
    {
        for(const SourceFile& file : source_files)
        {
            if(file.source_file_uuid == source_file_uuid)
            {
                return &file;
            }
        }
        return nullptr;
    }

    SourceFile* FindSourceFile(uint64_t source_file_uuid)
    {
        return const_cast<SourceFile*>(
            static_cast<const WorkloadSourceSamplingData&>(*this).FindSourceFile(source_file_uuid));
    }
};

struct PcSamplingData
{
    std::vector<CodeObjectStore>            code_objects;
    std::unordered_map<uint64_t, std::string> instruction_type_lookup_map;
    // Source files reached by this kernel's instructions.
    std::vector<SourceFile>                 source_files;
    std::vector<InstructionSourceLine>      instruction_source_lines;
    // States owned by an instruction of this kernel.
    std::vector<PcSampleState>              pc_sample_states;
    std::vector<PcSampleStallReason>        pc_sample_stall_reasons;
    std::vector<PcSampleStallReasonLookup>  pc_sample_stall_reason_lookups;
    // Completion is independent of row count: an empty successful query is loaded.
    bool sample_states_loaded = false;
    bool stall_details_loaded = false;
    PcSamplingLayerState isa_state    = PcSamplingLayerState::kNotRead;
    PcSamplingLayerState source_state = PcSamplingLayerState::kNotRead;
    PcSamplingLayerState stalls_state = PcSamplingLayerState::kNotRead;
    // Files a source read tried and did not bring back. kernel_pc_samples
    // clears this at the start of a call, so a failure is retried then rather
    // than on every re-entry of the same call.
    std::vector<uint64_t> source_files_failed;
};

struct KernelInfo
{
    enum DispatchMetric
    {
        InvocationCount,
        DurationTotal,
        DurationMin,
        DurationMax,
        DurationMean,
        DurationMedian,
        NumMetrics
    };
    struct Roofline
    {
        struct Intensity
        {
            rocprofvis_controller_roofline_kernel_intensity_type_t type;
            Point                                                  position;
        };
        std::unordered_map<rocprofvis_controller_roofline_kernel_intensity_type_t,
                           Intensity>
            intensities;
    };
    uint32_t                         id;
    std::string                      name;
    bool                             has_isa_lines = false;
    std::array<uint64_t, NumMetrics> dispatch_metrics;
    Roofline                         roofline;
    PcSamplingData                   pc_sampling_data;
};

struct WorkloadInfo
{
    struct Roofline
    {
        struct Line
        {
            Point p1;
            Point p2;
        };
        struct Ceiling
        {
            rocprofvis_controller_roofline_ceiling_bandwidth_type_t bandwidth_type;
            rocprofvis_controller_roofline_ceiling_compute_type_t   compute_type;
            Line                                                    position;
            double                                                  throughput;
        };
        std::unordered_map<
            rocprofvis_controller_roofline_ceiling_bandwidth_type_t,
            std::unordered_map<rocprofvis_controller_roofline_ceiling_compute_type_t,
                               Ceiling>>
            ceiling_bandwidth;
        std::unordered_map<
            rocprofvis_controller_roofline_ceiling_compute_type_t,
            std::unordered_map<rocprofvis_controller_roofline_ceiling_bandwidth_type_t,
                               Ceiling>>
              ceiling_compute;
    };
    uint32_t                                 id;
    std::string                              name;
    std::vector<std::vector<std::string>>    system_info;
    std::vector<std::vector<std::string>>    profiling_config;
    MemChartLayout                           memory_chart_layout;  // Parsed layout from the DB (empty blocks if absent).
    AvailableMetrics                         available_metrics;
    std::unordered_map<uint32_t, KernelInfo> kernels;
    std::vector<const KernelInfo*>           ordered_kernels;  // built from map values; never null
    Roofline                                 roofline;
    WorkloadSourceSamplingData               source_sampling_data;
};

// Trace-level compute_metadata describing the profiler that produced the database.
struct AnalysisInfo
{
    std::string profiler_version;
    std::string profiler_git_version;
    std::string schema_version;
};

struct MetricValue
{
    AvailableMetrics::Entry*                   entry;
    rocprofvis_controller_metric_source_type_t source_type;
    WorkloadInfo* workload;  // Valid when source_type is workload
    KernelInfo*   kernel;    // Valid when source_type is kernel
    std::unordered_map<std::string, double> values;
};

// Handles of a metric in this trace's tables, for lookups while it is open. They
// are not the metric's id and mean nothing in another trace, so do not show or
// save them: use AvailableMetrics::Entry's metric_id and library_id instead.
struct MetricId
{
    static constexpr unsigned table_bits    = 32;
    static constexpr uint64_t table_mask  = (1ull << table_bits) - 1;

    bool operator==(const MetricId& other) const noexcept
    {
        return category_id == other.category_id && table_id == other.table_id &&
               entry_id == other.entry_id;
    }

    bool operator<(const MetricId& other) const noexcept
    {
        if(category_id != other.category_id)
            return category_id < other.category_id;

        if(table_id != other.table_id)
            return table_id < other.table_id;

        return entry_id < other.entry_id;
    }

    static constexpr uint64_t GetTableKey(uint32_t category_id,
                                          uint32_t table_id) noexcept
    {
        return (static_cast<uint64_t>(category_id) << table_bits) |
               static_cast<uint64_t>(table_id);
    }

    constexpr uint64_t GetTableKey() const noexcept
    {
        return GetTableKey(category_id, table_id);
    }

    static constexpr uint32_t ExtractCategoryId(uint64_t key) noexcept
    {
        return static_cast<uint32_t>(key >> table_bits);
    }

    static constexpr uint32_t ExtractTableId(uint64_t key) noexcept
    {
        return static_cast<uint32_t>(key & table_mask);
    }

    uint32_t category_id = 0;
    uint32_t table_id    = 0;
    uint32_t entry_id    = 0;
};

struct MetricIdHash
{
    size_t operator()(const MetricId& id) const noexcept
    {
        uint64_t value = (static_cast<uint64_t>(id.category_id) << 48) ^
                         (static_cast<uint64_t>(id.table_id) << 16) ^
                         static_cast<uint64_t>(id.entry_id);

        return std::hash<uint64_t>{}(value);
    }
};

struct ComputeTableInfo
{
    std::shared_ptr<ComputeTableRequestParams>   table_params;
    std::vector<std::string>              table_header;
    std::vector<std::vector<std::string>> table_data;
};

}  // namespace View
}  // namespace RocProfVis
