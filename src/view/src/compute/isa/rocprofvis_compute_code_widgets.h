// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "rocprofvis_compute_isa_data.h"
#include "rocprofvis_compute_sampling_state_renderer.h"
#include "rocprofvis_settings_manager.h"
#include "widgets/rocprofvis_widget.h"

namespace RocProfVis
{
namespace View
{

struct LineSelection
{
    static constexpr uint64_t UNSELECTED         = 0;
    uint64_t                  hovered_line       = UNSELECTED;
    uint64_t                  selected_line      = UNSELECTED;
    uint64_t                  source_scroll_line = UNSELECTED;
    uint64_t                  source_scroll_file = UNSELECTED;
    uint64_t                  isa_scroll_line    = UNSELECTED;
    bool                      hovered_this_frame = false;
};

enum class CodeLoadState : uint32_t
{
    kNotLoaded,
    kLoading,
    kLoaded,
    kFailed
};

class BaseCodeWidget : public RocWidget
{
public:
    explicit BaseCodeWidget(LineSelection& selection);
    ~BaseCodeWidget() override = default;

    virtual void Render() override = 0;

    void               SetLoadState(CodeLoadState state);
    void               SetSamplingLoadStates(const SamplingLoadStates& states)
    {
        SetSamplingLoadStates(states, states.CanRetry());
    }
    void               SetSamplingLoadStates(const SamplingLoadStates& states, bool can_retry);
    [[nodiscard]] bool TakeCodeRetryRequest();
    [[nodiscard]] bool TakeSamplingRetryRequest();

protected:
    uint64_t m_hottest_samples = 0;

    void               CalculateLineNumberWidth(size_t count);
    float              CalculateTableInnerWidth() const;
    void               UpdateTableInnerWidth(int code_column);
    void               RenderEmptyState(const char* data_name, const char* empty_message);
    void               RenderTableContextMenu();
    [[nodiscard]] bool BeginCodeRow(uint64_t row_id, uint64_t source_line_id);

    // Rebuilt only when rows or source correlations change; keep the first matching row.
    void RebuildRowIndex(size_t                                   row_count,
                         const std::function<uint64_t(uint32_t)>& source_line_of);
    // Consume unmatched requests as well, once the destination data is loaded.
    [[nodiscard]] std::optional<uint32_t> TakeScrollTarget(uint64_t& scroll_line) const;
    void RenderClippedRows(size_t row_count, std::optional<uint32_t> scroll_target,
                           const std::function<void(uint32_t)>& render_line);

    LineSelection& m_line_selection;
    float          m_line_num_width  = 0.0f;
    uint32_t       m_line_num_digits = 1;

    SettingsManager&      m_settings;
    SamplingStateRenderer m_sampling_renderer;
    ImGuiTableFlags       m_table_flags;

    ImVec4 m_line_num_color;

private:
    CodeLoadState m_load_state                        = CodeLoadState::kNotLoaded;
    bool          m_retry_code                        = false;
    bool          m_retry_sampling                    = false;
    float         m_minimum_table_width_in_characters = 0.0f;

    std::unordered_map<uint64_t, uint32_t> m_row_index_by_source_line;
};

class SourceCodeWidget : public BaseCodeWidget
{
public:
    SourceCodeWidget(LineSelection&        selection,
                     std::function<void()> retry_workload_sampling);
    void Render() override;

    void Load(const PcSamplingData& data, const std::vector<SourceFile>& source_files,
              uint64_t                                    source_file_uuid,
              const IsaDataBuilder::PreparedSamplingData& sampling);
    void UpdateSampling(const PcSamplingData&                       data,
                        const std::vector<SourceFile>&              source_files,
                        const IsaDataBuilder::PreparedSamplingData& sampling);
#ifdef ROCPROFVIS_DEVELOPER_MODE
    // Takes effect at the next Load or UpdateSampling.
    void SetSamplingScope(IsaDataBuilder::SourceSamplingScope scope);
#endif
    [[nodiscard]] IsaDataBuilder::SourceSamplingScope GetShownSamplingScope() const
    {
        return m_shown_scope;
    }
    [[nodiscard]] bool HasDisplayableLines() const { return !m_lines.empty(); }
    void               SetWorkloadSamplingRetryAvailable(bool available)
    {
        m_can_retry_workload_sampling = available;
    }
    // Replaces the empty state with a warning when the kernel's ISA has no
    // source mapping, so there is no file of its own to open.
    void SetSourceMappingMissing(bool missing);
    // Renders an inline "<N> samples not attributed" label with full details in
    // the tooltip. Called from the control panel row (not inside the source table).
    // Does nothing when the unattributed count is zero.
    void RenderUnattributedNotice();

    static constexpr const char* MAPPING_MISSING_TITLE =
        "No source mapping is available for this kernel's ISA.";
    static constexpr const char* MAPPING_MISSING_ADVICE =
        "Compile the kernel with debug symbols (for example -g) and profile again "
        "to see its source lines.";

private:
    enum class SourceColumn : int32_t
    {
        kLineNumber,
        kSamplingState,
        kWaveOccupancy,
        kActiveThreads,
        kIssueStateCounts,
        kSourceText,
        kCount
    };

    static constexpr int ColumnIndex(SourceColumn column)
    {
        return static_cast<int>(column);
    }

    void SetupColumns();
    void RenderHeaders();
    void RenderLine(uint32_t index);
    void RenderMappingWarning();
    void RenderWorkloadSamplingRetry();

    using SourceRow = IsaDataBuilder::SourceRow;

    using SourceSamplingScope = IsaDataBuilder::SourceSamplingScope;

    const std::function<void()> m_retry_workload_sampling;
    bool                        m_can_retry_workload_sampling = false;
    uint64_t                    m_source_file_uuid            = 0;
    uint64_t                    m_largest_line_number         = 0;
    // The requested scope, and the one the loaded sampling could provide.
    SourceSamplingScope m_sampling_scope = SourceSamplingScope::kWorkload;
    SourceSamplingScope m_shown_scope    = SourceSamplingScope::kKernel;
    bool                m_mapping_missing = false;
    IsaDataBuilder::SampleCounts m_unattributed_samples{ 0, 0, 0 };

    friend struct SourceCodeWidgetTestPeer;

    std::vector<SourceRow> m_lines;
};

class IsaCodeWidget : public BaseCodeWidget
{
public:
    explicit IsaCodeWidget(LineSelection& selection);
    void Render() override;

    void Load(const PcSamplingData& data, uint64_t code_object_uuid,
              const IsaDataBuilder::PreparedSamplingData& sampling);
    void UpdateSourceLocations(const PcSamplingData& data);
    void UpdateSampling(const IsaDataBuilder::PreparedSamplingData& sampling);

private:
    using IsaRow = IsaDataBuilder::IsaRow;

    enum class IsaColumn : int32_t
    {
        kLineNumber,
        kSamplingState,
        kWaveOccupancy,
        kActiveThreads,
        kIssueStateCounts,
        kOffset,
        kInstruction,
        kCount
    };

    static constexpr int ColumnIndex(IsaColumn column)
    {
        return static_cast<int>(column);
    }

    void SetupColumns();
    void RenderHeaders();

    void RenderLine(uint32_t index);

    std::vector<IsaRow> m_entries;
    uint64_t            m_largest_code_object_offset = 0;
};

}  // namespace View
}  // namespace RocProfVis
