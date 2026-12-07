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

struct AvailableMetrics
{
    struct Entry
    {
        size_t      index;
        uint32_t    category_id;
        uint32_t    table_id;
        uint32_t    id;
        std::string name;
        std::string description;
        std::string unit;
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
};

struct Point
{
    double x;
    double y;
    bool operator==(const Point& other) const
    {
        return x == other.x && y == other.y;
    }
};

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
    // Set instead of instruction_uuid on a state the database attributes to a
    // source line (PcSamplingData::source_line_sample_states). Declared last so
    // positional initialization of the fields above is unaffected.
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
    // False for a file of the workload that no instruction of the kernel reaches.
    bool                    in_kernel = true;
};

// Whether a kernel has sample states that the database attributes to source lines.
enum class PcSamplingSourceLineStates : uint32_t
{
    // Not read yet. Per-line values are unavailable.
    kNotLoaded,
    // The read ran but failed. Distinct from NotLoaded so the view can offer retry
    // and avoid falling back to instruction-derived values (which would differ).
    kFailed,
    // The database stores none, so per-line values are derived from instructions.
    kNotSupported,
    // PcSamplingData::source_line_sample_states holds them. The list can be empty.
    kLoaded
};

// How far one layer of a kernel's PC samples has got. A layer can come back
// empty, so emptiness alone cannot say whether it was ever read.
enum class PcSamplingLayerState : uint32_t
{
    kNotRead,
    kRead,
    kFailed,
    // The trace's compute schema predates PC sampling, so there is nothing to
    // read and no point reading again.
    kUnsupported
};

struct PcSamplingData
{
    std::vector<CodeObjectStore>            code_objects;
    std::unordered_map<uint64_t, std::string> instruction_type_lookup_map;
    std::vector<SourceFile>                 source_files;
    std::vector<InstructionSourceLine>      instruction_source_lines;
    std::vector<PcSampleState>              pc_sample_states;
    std::vector<PcSampleStallReason>        pc_sample_stall_reasons;
    std::vector<PcSampleStallReasonLookup>  pc_sample_stall_reason_lookups;
    // Completion is independent of row count: an empty successful query is loaded.
    bool sample_states_loaded = false;
    bool stall_details_loaded = false;
    // States and stall reasons the database stores per source line, with the line in
    // PcSampleState::source_line_uuid. They stay out of the instruction lists above,
    // which consumers add up into kernel totals: a source-line state counts every
    // instruction in the workload that touches its line. Their reasons load with the
    // stall details and use the same lookups.
    std::vector<PcSampleState>       source_line_sample_states;
    std::vector<PcSampleStallReason> source_line_stall_reasons;
    PcSamplingSourceLineStates       source_line_states =
        PcSamplingSourceLineStates::kNotLoaded;
    // Samples the database stores for a source file without a line number, by
    // source-file UUID. Workload-wide like the states above and filled only when
    // they are kLoaded. A file is listed only when the workload has samples in it
    // without a line number.
    std::unordered_map<uint64_t, uint64_t> unattributed_samples_by_file;
    PcSamplingLayerState isa_state    = PcSamplingLayerState::kNotRead;
    PcSamplingLayerState source_state = PcSamplingLayerState::kNotRead;
    PcSamplingLayerState stalls_state = PcSamplingLayerState::kNotRead;
    // Files whose line text a read brought back. The source layer brings one
    // file's lines per read. A failure is not recorded here: that would make a
    // later call skip the file and then print its instructions with no line.
    std::vector<uint64_t> source_files_read;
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

struct MetricId
{
    static constexpr unsigned table_bits    = 32;
    static constexpr uint64_t table_mask  = (1ull << table_bits) - 1;

    std::string ToString() const
    {
        return std::to_string(category_id) + "." + std::to_string(table_id) + "." +
               std::to_string(entry_id);
    }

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
