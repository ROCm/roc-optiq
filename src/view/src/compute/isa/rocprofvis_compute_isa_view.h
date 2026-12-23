// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <memory>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>

#include "compute/rocprofvis_compute_kernel_details_panes.h"
#include "compute/rocprofvis_compute_selection.h"
#include "rocprofvis_compute_code_widgets.h"
#include "widgets/rocprofvis_split_containers.h"

namespace RocProfVis
{
namespace View
{

class DataProvider;
enum class PcSamplingLayer : uint32_t;

// Source/ISA correlation with PC-sampling counts, shown as a pane of
// ComputeKernelDetailsView when the database has ISA lines.
class ComputeIsaView : public RocWidget
{
public:
    explicit ComputeIsaView(DataProvider& data_provider);
    ~ComputeIsaView() override;

    void Update() override;
    void Render() override;

    // The selection changed; shown whenever the view follows it.
    void SetSelectedWorkload(uint32_t workload_id);
    void SetSelectedKernel(uint32_t kernel_id);
    // Show this kernel (e.g. a compare target) instead of the selected one until
    // FollowSelection(). One view serves both: the data provider has a single
    // PC-sampling callback.
    void ShowKernel(uint32_t workload_id, uint32_t kernel_id);
    void FollowSelection();

    friend struct ComputeIsaViewTestPeer;

private:
    struct PcSamplingFetchState
    {
        bool          queued        = false;
        bool          in_flight     = false;
        uint64_t      request_token = 0;
        CodeLoadState status        = CodeLoadState::kNotLoaded;
    };

    struct IsaPane
    {
        PcSamplingFetchState fetch;
        uint64_t             code_object_uuid = ComputeSelection::INVALID_SELECTION_ID;
        std::shared_ptr<IsaCodeWidget> widget;

        void Reset()
        {
            fetch            = {};
            code_object_uuid = ComputeSelection::INVALID_SELECTION_ID;
        }
    };

    struct SourcePane
    {
        PcSamplingFetchState              fetch;
        uint64_t                          selected_uuid = 0;
        // Every file of the workload, and the ones the current kernel reaches.
        std::set<std::pair<std::string, uint64_t>> files_by_path;
        std::unordered_set<uint64_t>              kernel_file_uuids;
        SamplingStateRenderer::LoadState         sampling_state =
            SamplingStateRenderer::LoadState::kLoading;
        std::shared_ptr<SourceCodeWidget> widget;

        void Reset()
        {
            fetch         = {};
            selected_uuid = 0;
            files_by_path.clear();
            kernel_file_uuids.clear();
            sampling_state = SamplingStateRenderer::LoadState::kLoading;
        }
    };

    void RenderControlPanel();
    void RenderDevelopmentNotice(float button_width);
    void RenderSourceFileDropdown();
    // Lists the current kernel's files, or the files of other kernels.
    void RenderSourceFileItems(bool kernel_files);
    [[nodiscard]] bool IsKernelSourceFile(uint64_t source_file_uuid) const;
    // True once the source layer shows that no instruction of the kernel maps
    // to a source file. Unknown, and false, before that layer has loaded.
    [[nodiscard]] bool SourceMappingMissing() const;
    void               RenderSourceVisibilityButton();
#ifdef ROCPROFVIS_DEVELOPER_MODE
    // Developer-only switch of the source pane to the current kernel's
    // aggregation. Without it the pane always asks for the whole workload.
    void RenderSourceScopeToggle();
    void SetSourceScope(IsaDataBuilder::SourceSamplingScope scope);
#endif
    void SelectWorkload(uint32_t workload_id);
    void LoadData(uint32_t kernel_id);
    void ClearCodeData();
    void ClearSelectionData();
    void LoadSourceFileList(const PcSamplingData& data,
                            const WorkloadSourceSamplingData& workload_data);
    [[nodiscard]] bool IsSourceFileLoaded(uint64_t source_file_uuid) const;
    void SelectSourceFile(uint64_t source_file_uuid);
    void SelectSourceFileForScroll();
    void QueuePcSamplingFetch(PcSamplingLayer layer);
    void ClearPendingPcSamplingFetches();
    void CancelPcSamplingFetch(PcSamplingLayer layer);
    void CancelInFlightFetches();    
    void SubmitPcSamplingFetch(PcSamplingLayer layer);
    void FetchPendingPcSampling();
    void RefreshCodeWidgets(PcSamplingLayer layer);
    void RefreshSamplingWidgets(const PcSamplingData& data,
                                const WorkloadSourceSamplingData& workload_data);
    void RefreshSourceWidget();
    [[nodiscard]] SamplingStateRenderer::LoadState GetWorkloadSamplingLoadState() const;
    void UpdateWidgetLoadStates();
    void RetryFailedLayers();
    void NotifyLoadFailure(PcSamplingLayer layer);
    void OnWorkloadSourceSamplingReady(uint32_t workload_id);
    void OnPcSamplingReady(PcSamplingLayer layer, uint32_t kernel_id,
                                         uint64_t source_file_uuid, uint32_t generation,
                                         uint64_t request_token, rocprofvis_result_t result);

    [[nodiscard]] bool HasValidPcSamplingSelection() const;

    PcSamplingFetchState& FetchStateFor(PcSamplingLayer layer);

    SettingsManager& m_settings;
    DataProvider&    m_data_provider;

    LayoutItem::Ptr                  m_source_layout_item;
    std::shared_ptr<HSplitContainer> m_horizontal_split_container;

    uint32_t             m_current_kernel_id   = ComputeSelection::INVALID_SELECTION_ID;
    uint32_t             m_current_workload_id = ComputeSelection::INVALID_SELECTION_ID;
    // The selection as last announced, shown whenever the view follows it.
    uint32_t             m_selected_kernel_id   = ComputeSelection::INVALID_SELECTION_ID;
    uint32_t             m_selected_workload_id = ComputeSelection::INVALID_SELECTION_ID;
    bool                 m_follow_selection     = true;
    uint32_t             m_fetch_generation    = 0;
    uint64_t             m_next_request_token  = 0;
    IsaPane              m_isa;
    SourcePane           m_source;
    PcSamplingFetchState m_stalls;
    IsaDataBuilder::PreparedSamplingData m_sampling_data;
    bool                                 m_sample_counts_loaded = false;
#ifdef ROCPROFVIS_DEVELOPER_MODE
    // A view preference: kept across kernel selections, not saved with the project.
    IsaDataBuilder::SourceSamplingScope m_source_scope =
        IsaDataBuilder::SourceSamplingScope::kWorkload;
#endif

    LineSelection m_line_selection;

    float m_control_panel_height = 0.0f;
};

// The Kernel Details panel of the ISA of A or B: one view that shows B's
// kernel, since the data provider has a single PC-sampling callback.
class ComputeIsaPane : public ComputeSidedPane
{
public:
    ComputeIsaPane(const IKernelCompare& compare, DataProvider& data_provider,
                   bool has_isa_lines);

    const char* Title() const override;
    bool        IsAvailable() const override;
    const char* UnavailableMessage() const override;
    void        RenderBody() override;
    void        Update() override;
    void        OnWorkloadSelected(uint32_t workload_id) override;
    void        OnKernelSelected(uint32_t kernel_id) override;
    void        ApplyCompare(bool target_changed) override;

    friend struct ComputeKernelDetailsViewTestPeer;

private:
    // Null when the database has no ISA lines.
    std::shared_ptr<ComputeIsaView> m_isa_view;
};

}  // namespace View
}  // namespace RocProfVis
