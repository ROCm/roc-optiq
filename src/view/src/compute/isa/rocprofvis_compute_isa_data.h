// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "model/compute/rocprofvis_compute_model_types.h"

namespace RocProfVis
{
namespace View
{

// Builds the ISA presentation data without depending on ImGui or settings.
class IsaDataBuilder
{
public:
    enum class SamplingAvailability : uint32_t
    {
        kMissing,
        kInvalid,
        kValid
    };

    enum class InstructionKind : uint32_t
    {
        kInternal,
        kMatrix,
        kScalar,
        kBranch,
        kValu,
        kFlat,
        kLds,
        kBarrier,
        kUnknown
    };

    struct InstructionTypeInfo
    {
        InstructionKind kind;
        const char*     name;
    };

    inline static constexpr InstructionTypeInfo INSTRUCTION_TYPES[] = {
        { InstructionKind::kInternal, "INTERNAL" },
        { InstructionKind::kMatrix, "MATRIX" },
        { InstructionKind::kScalar, "SCALAR" },
        { InstructionKind::kBranch, "BRANCH" },
        { InstructionKind::kValu, "VALU" },
        { InstructionKind::kFlat, "FLAT" },
        { InstructionKind::kLds, "LDS" },
        { InstructionKind::kBarrier, "BARRIER" }
    };

    enum class StallReasonKind : uint32_t
    {
        kInstructionFetch,
        kAluDependency,
        kWaitcnt,
        kInternalInstruction,
        kBarrier,
        kArbiter,
        kPipelineStall,
        kOtherWait,
        kSleeping,
        kUnknown
    };

    struct StallReasonInfo
    {
        StallReasonKind kind;
        const char*     name;
    };

    inline static constexpr StallReasonInfo STALL_REASONS[] = {
        { StallReasonKind::kInstructionFetch, "NO_INSTRUCTION_AVAILABLE" },
        { StallReasonKind::kAluDependency, "ALU_DEPENDENCY" },
        { StallReasonKind::kWaitcnt, "WAITCNT" },
        { StallReasonKind::kInternalInstruction, "INTERNAL_INSTRUCTION" },
        { StallReasonKind::kBarrier, "BARRIER_WAIT" },
        { StallReasonKind::kArbiter, "ARBITER_NOT_WIN" },
        { StallReasonKind::kPipelineStall, "ARBITER_WIN_EX_STALL" },
        { StallReasonKind::kOtherWait, "OTHER_WAIT" },
        { StallReasonKind::kSleeping, "SLEEP" }
    };

    struct SamplingSummary
    {
        // Missing counts differ from measured zero; invalid counts never yield shares.
        SamplingAvailability availability       = SamplingAvailability::kMissing;
        double               stall_percent      = 0.0;
        double               issue_percent      = 0.0;
        uint64_t             unclassified_count = 0;
    };

    struct StallReason
    {
        std::string     text;
        uint64_t        count = 0;
        StallReasonKind kind  = StallReasonKind::kUnknown;
        std::string     count_text;
        double          bar_share = 0.0;  // Fraction of the bounded reason bar.
    };

    struct SampleCounts
    {
        uint64_t                total_count = 0;
        std::optional<uint64_t> issue_count;
        std::optional<uint64_t> stall_count;
        // Carries malformed contributors and overflow through subsequent grouping.
        bool invalid_counts = false;
    };

    struct PercentageSummary
    {
        SamplingAvailability availability = SamplingAvailability::kMissing;
        double               percent      = 0.0;
    };

    struct SamplePercentage
    {
        // Retain unrounded numerators and weights through source-line grouping.
        double   weighted_sum = 0.0;
        uint64_t sample_count = 0;
        bool     missing      = false;
        bool     invalid      = false;
    };

    struct SampleMetrics
    {
        SamplePercentage wave_occupancy;
        SamplePercentage active_threads;
    };

    struct StallReasonCounts
    {
        std::unordered_map<uint64_t, uint64_t> by_lookup;
        uint64_t                               total_count = 0;
        bool                                   overflow    = false;
    };
    using GroupedStallReasonCounts = std::unordered_map<uint64_t, StallReasonCounts>;

    // Which samples a source line shows.
    enum class SourceSamplingScope : uint32_t
    {
        // States the trace stores per source line, covering the whole workload.
        kWorkload,
        // Instruction states of the current kernel, grouped by their highest frame.
        kKernel
    };

    struct IssueStateCounts
    {
        std::unordered_map<uint64_t, uint64_t> by_lookup;
        uint64_t                               total_count  = 0;
        uint64_t                               sample_count = 0;  // Expected PC samples.
        bool                                   missing      = false;
        bool                                   invalid      = false;
    };
    using GroupedIssueStateCounts = std::unordered_map<uint64_t, IssueStateCounts>;

    enum class IssueStateKind : uint32_t
    {
        kNoInstruction,
        kValu,
        kDualValu,
        kMatrix,
        kScalar,
        kTex,
        kFlat,
        kLds,
        kLdsDirect,
        kExport,
        kMessage,
        kBarrier,
        kBranchTaken,
        kBranchNotTaken,
        kJump,
        kOther,
        kUnknown
    };

    struct IssueStateInfo
    {
        IssueStateKind kind;
        const char*    name;
        const char*    label;
        const char*    description;

        [[nodiscard]] constexpr const char* GetLabel() const
        {
            return label != nullptr ? label : name;
        }
    };

    // SDK execution states used to interpret samples and describe the column.
    inline static constexpr IssueStateInfo ISSUE_STATES[] = {
        { IssueStateKind::kNoInstruction, "NO_INST", nullptr, "No instruction issued" },
        { IssueStateKind::kValu, "VALU", nullptr, "Vector arithmetic or logic" },
        { IssueStateKind::kDualValu, "DUAL_VALU", nullptr,
          "Two vector ALU operations issued together" },
        { IssueStateKind::kMatrix, "MATRIX", nullptr, "Matrix operation" },
        { IssueStateKind::kScalar, "SCALAR", nullptr, "Scalar ALU or memory operation" },
        { IssueStateKind::kTex, "TEX", nullptr, "Texture memory operation" },
        { IssueStateKind::kFlat, "FLAT", nullptr, "Flat-address memory operation" },
        { IssueStateKind::kLds, "LDS", nullptr, "Local data share access" },
        { IssueStateKind::kLdsDirect, "LDS_DIRECT", nullptr,
          "Direct local data share access" },
        { IssueStateKind::kExport, "EXPORT", nullptr, "Data export operation" },
        { IssueStateKind::kMessage, "MESSAGE", nullptr, "Hardware message operation" },
        { IssueStateKind::kBarrier, "BARRIER", nullptr, "Barrier synchronization" },
        { IssueStateKind::kBranchTaken, "BRANCH_TAKEN", "TAKEN",
          "Branch followed its target" },
        { IssueStateKind::kBranchNotTaken, "BRANCH_NOT_TAKEN", "NOT_TAKEN",
          "Branch fell through" },
        { IssueStateKind::kJump, "JUMP", nullptr, "Jump to a new instruction address" },
        { IssueStateKind::kOther, "OTHER", nullptr, "Other SDK-classified instruction" }
    };

    struct IssueState
    {
        uint64_t    lookup_uuid = 0;
        std::string text;
        IssueStateKind kind  = IssueStateKind::kUnknown;
        uint64_t    count = 0;
        std::string count_text;
        double      percent = 0.0;  // Share of all samples, independently of issued count.
    };

    struct IssueStateSummary
    {
        SamplingAvailability    availability = SamplingAvailability::kMissing;
        uint64_t                total_count  = 0;
        std::vector<IssueState> states;
        // Stable category order for bars; tooltip entries stay sorted by count.
        std::vector<size_t> bar_order;
        std::string         dominant_label;
    };

    // Owns normalized sampling independently of source/ISA layer arrival.
    struct PreparedSamplingData
    {
        std::unordered_map<uint64_t, SampleCounts>  counts_by_instruction;
        std::unordered_map<uint64_t, SampleMetrics> metrics_by_instruction;
        GroupedStallReasonCounts                    reasons_by_instruction;
        std::unordered_map<uint64_t, std::string>    reason_text;
        std::shared_ptr<const PreparedWorkloadSamplingData> workload_sampling;
        GroupedIssueStateCounts                   issue_states_by_instruction;
        std::unordered_map<uint64_t, std::string>  issue_state_text;
    };

    struct SamplingRow
    {
        uint64_t                 id = 0;
        SampleCounts             sample_counts;
        SamplingSummary          sampling;
        PercentageSummary        wave_occupancy;
        PercentageSummary        active_threads;
        IssueStateSummary        issue_states;
        uint64_t                 unclassified_stall_count = 0;
        std::string              unclassified_stall_count_text;
        uint64_t                 stall_reason_sample_count    = 0;
        bool                     stall_reason_counts_overflow = false;
        std::vector<StallReason> stall_reasons;
    };

    using SourceFrames              = std::vector<InstructionSourceLine>;
    using SourceFramesByInstruction = std::unordered_map<uint64_t, SourceFrames>;
    using HighestSourceFrames       = std::unordered_map<uint64_t, InstructionSourceLine>;

    struct IsaRow : SamplingRow
    {
        std::string     instruction;
        std::string     instruction_type_name;
        InstructionKind instruction_kind = InstructionKind::kUnknown;
        // Byte offsets remain valid when rows and their owning strings move.
        size_t       mnemonic_begin     = 0;
        size_t       mnemonic_end       = 0;
        uint64_t     code_object_offset = 0;
        SourceFrames source_frames;
    };

    struct SourceRow : SamplingRow
    {
        std::string content;
        uint64_t    line_number = 0;
    };

    [[nodiscard]] static std::vector<IsaRow> BuildInstructions(const PcSamplingData& data,
                                                               uint64_t code_object_uuid);
    // Own every recorded frame, ordered from innermost to outermost by frame_index.
    [[nodiscard]] static SourceFramesByInstruction BuildSourceLocations(
        const PcSamplingData& data);
    // Own only each instruction's highest frame, for callers that need no chain.
    [[nodiscard]] static HighestSourceFrames BuildHighestSourceFrames(
        const PcSamplingData& data);
    // Returned pointers refer to frames and remain valid until that vector changes.
    // Equal indices keep the first recorded mapping in every lookup. A highest
    // frame with an unknown line (source_line_uuid 0) leaves the instruction unmapped.
    [[nodiscard]] static const InstructionSourceLine* HighestSourceFrame(
        const SourceFrames& frames);
    [[nodiscard]] static const InstructionSourceLine* FindSourceFrame(
        const SourceFrames& frames, uint64_t frame_index);
    static void UpdateSourceLocations(std::vector<IsaRow>&  rows,
                                      const PcSamplingData& data);
    // Prepares the kernel's instruction sampling and shares the workload's snapshot.
    [[nodiscard]] static PreparedSamplingData PrepareSampling(
        const PcSamplingData& data,
        std::shared_ptr<const PreparedWorkloadSamplingData> workload_sampling = {});
    // Returns an empty pointer when the trace has no stored source-line states.
    [[nodiscard]] static std::shared_ptr<const PreparedWorkloadSamplingData>
    PrepareWorkloadSampling(const WorkloadSourceSamplingData& workload_data);
    // Updates row sampling and returns the largest usable instruction sample count.
    static uint64_t                             UpdateSampling(std::vector<IsaRow>&        rows,
                                                               const PreparedSamplingData& sampling);
    // Files the current kernel's instructions reach through any inline frame.
    [[nodiscard]] static std::unordered_set<uint64_t> BuildKernelSourceFiles(
        const PcSamplingData& data);
    [[nodiscard]] static std::vector<SourceRow> BuildSourceLines(
        const std::vector<SourceFile>& source_files, uint64_t source_file_uuid);
    // The scope the source pane can show: the workload scope needs stored
    // source-line states, so a trace without them falls back to the kernel scope.
    [[nodiscard]] static SourceSamplingScope ResolveSourceScope(
        const PreparedSamplingData& sampling, SourceSamplingScope requested);
    // Fills each line from the resolved scope: the stored whole-workload state,
    // or the current kernel's mapped instructions aggregated per line. Returns
    // the largest usable sample count.
    static uint64_t UpdateSourceSampling(
        std::vector<SourceRow>& rows, const PcSamplingData& data,
        uint64_t source_file_uuid, const PreparedSamplingData& sampling,
        SourceSamplingScope scope = SourceSamplingScope::kKernel);
    // Samples of the file that have no line number, in the resolved scope: the
    // stored states of its line-less rows, or the kernel's instructions whose
    // highest frame points into the file without a line. No source row shows them.
    [[nodiscard]] static SampleCounts SumUnattributedSourceSamples(
        const PcSamplingData& data, const std::vector<SourceFile>& source_files,
        uint64_t source_file_uuid,
        const PreparedSamplingData& sampling, SourceSamplingScope scope);
    [[nodiscard]] static SamplingSummary SummarizeSampling(const SampleCounts& counts);
    [[nodiscard]] static StallReasonKind ResolveStallReasonKind(std::string_view text);
    [[nodiscard]] static const char*     GetStallReasonName(StallReasonKind kind);
    [[nodiscard]] static const char*     GetInstructionTypeName(InstructionKind kind);
    [[nodiscard]] static double      CalculatePercentage(uint64_t value, uint64_t total);
    [[nodiscard]] static std::string FormatSampleCount(uint64_t value);
    [[nodiscard]] static std::string     FormatSamplePercentage(
            const PercentageSummary& value);

private:
    static constexpr double MAX_PERCENTAGE = 100.0;

    // The owner ID of a state: its instruction or its source line.
    using SampleStateOwner = uint64_t PcSampleState::*;

    struct SampleAggregation
    {
        std::unordered_map<uint64_t, SampleCounts>         counts_by_owner;
        std::unordered_map<uint64_t, SampleMetrics>        metrics_by_owner;
        std::unordered_map<uint64_t, const PcSampleState*> sample_state_by_uuid;
    };

    struct SourceSampling
    {
        SampleCounts      counts{ 0, 0, 0 };
        SampleMetrics     metrics;
        StallReasonCounts reasons;
        IssueStateCounts  issues;
        bool              has_samples = false;
    };
    using SourceSamplingByLine = std::unordered_map<uint64_t, SourceSampling>;

    static bool AddSampleCount(uint64_t& total, uint64_t count);
    static InstructionKind ResolveInstructionKind(std::string_view text);
    static IssueStateKind  ResolveIssueStateKind(std::string_view text);
    static void AccumulateSampleCounts(SampleCounts& total, const SampleCounts& counts);
    static SamplePercentage MakeSamplePercentage(uint64_t sample_count,
                                                 const std::optional<double>& percent);
    static void             AccumulateSamplePercentage(SamplePercentage&       total,
                                                       const SamplePercentage& value);
    static void AccumulateSampleMetrics(SampleMetrics& total, const SampleMetrics& value);
    static PercentageSummary SummarizePercentage(const SamplePercentage& value);
    static void AddStallReasonCount(StallReasonCounts& counts, uint64_t lookup_uuid,
                                    uint64_t count);
    static void MergeStallReasonCounts(StallReasonCounts&       total,
                                       const StallReasonCounts& counts);
    static void AddIssueStateCount(IssueStateCounts& counts, uint64_t lookup_uuid,
                                   uint64_t count);
    static void MergeIssueStateCounts(IssueStateCounts&       total,
                                      const IssueStateCounts& counts);
    static GroupedIssueStateCounts BuildIssueStateCounts(
        const PcSamplingData& data, const SampleAggregation& aggregation);
    static IssueStateSummary SummarizeIssueStates(
        const IssueStateCounts&                          counts,
        const std::unordered_map<uint64_t, std::string>& text_by_lookup);

    static void UpdateSamplingRow(SamplingRow& row, const SampleCounts& counts,
                                  const SampleMetrics& metrics,
                                  const StallReasonCounts& reasons,
                                  const IssueStateCounts& issues,
                                  const std::unordered_map<uint64_t, std::string>& reason_text,
                                  const std::unordered_map<uint64_t, std::string>& issue_state_text);

    static const CodeObjectStore* FindCodeObject(const PcSamplingData& data,
                                                 uint64_t              code_object_uuid);
    // The one frame ordering shared by chain sorting and highest-frame selection.
    static bool              IsLowerSourceFrame(const InstructionSourceLine& lhs,
                                                const InstructionSourceLine& rhs);
    static SampleAggregation AggregateSampleCounts(
        const std::vector<PcSampleState>& states, SampleStateOwner owner);
    static std::unordered_map<uint64_t, std::string> BuildStallReasonText(
        const std::vector<PcSampleStallReasonLookup>& lookups);
    static GroupedStallReasonCounts GroupStallReasonCountsBySampleState(
        const std::vector<PcSampleStallReason>& reasons, size_t state_count);
    static std::vector<uint64_t> FindOtherWaitLookupUuids(
        const std::unordered_map<uint64_t, std::string>& reason_text);
    static void RemoveIssuedSamplesFromOtherWait(
        const PcSampleState& state, const std::vector<uint64_t>& other_wait_lookup_uuids,
        StallReasonCounts& reason_counts);
    // Groups the reasons of the aggregated states by owner. States of the other
    // owner are absent from the aggregation and are skipped.
    static GroupedStallReasonCounts AggregateStallReasonCountsByOwner(
        const GroupedStallReasonCounts& counts_by_sample_state,
        const SampleAggregation& sample_aggregation, SampleStateOwner owner,
        const std::vector<uint64_t>& other_wait_lookup_uuids);
    static SourceSamplingByLine AggregateKernelSourceSampling(
        const std::vector<SourceRow>& rows, const PcSamplingData& data,
        uint64_t source_file_uuid, const PreparedSamplingData& prepared);
    static SourceSamplingByLine CollectWorkloadSourceSampling(
        const std::vector<SourceRow>& rows, const PreparedWorkloadSamplingData& prepared);
    static SampleCounts SumWorkloadUnattributedSamples(
        const std::vector<SourceFile>& source_files, uint64_t source_file_uuid,
        const PreparedWorkloadSamplingData& prepared);
    static SampleCounts SumKernelUnattributedSamples(
        const PcSamplingData& data, uint64_t source_file_uuid,
        const PreparedSamplingData& prepared);
    static uint64_t ApplySourceSampling(
        std::vector<SourceRow>& rows, const SourceSamplingByLine& sampling_by_line,
        const std::unordered_map<uint64_t, std::string>& reason_text,
        const std::unordered_map<uint64_t, std::string>& issue_state_text);
    static std::vector<StallReason> BuildStallReasons(
        const StallReasonCounts&                         reason_counts,
        const std::unordered_map<uint64_t, std::string>& reason_text);
    static std::string ResolveStallReasonText(
        const std::unordered_map<uint64_t, std::string>& reason_text,
        uint64_t                                         lookup_uuid);
};

// Source-line counts, metrics, and normalized reasons shared across kernels.
struct PreparedWorkloadSamplingData
{
    std::unordered_map<uint64_t, IsaDataBuilder::SampleCounts>  counts_by_source_line;
    std::unordered_map<uint64_t, IsaDataBuilder::SampleMetrics> metrics_by_source_line;
    IsaDataBuilder::GroupedStallReasonCounts                   reasons_by_source_line;
    std::unordered_map<uint64_t, std::string>                   reason_text;
};

}  // namespace View
}  // namespace RocProfVis
