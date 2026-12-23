// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_compute_isa_view.h"

#include <algorithm>
#include <utility>

#include "icons/rocprovfis_icon_defines.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_events.h"
#include "rocprofvis_font_manager.h"
#include "rocprofvis_requests.h"
#include "spdlog/spdlog.h"
#include "widgets/rocprofvis_gui_helpers.h"
#include "widgets/rocprofvis_notification_manager.h"
#include "widgets/rocprofvis_tab_container.h"

namespace RocProfVis
{
namespace View
{

constexpr PcSamplingLayer PC_SAMPLING_LAYERS[] = { PcSamplingLayer::kIsa,
                                                   PcSamplingLayer::kSource,
                                                   PcSamplingLayer::kStalls };

static uint64_t
pc_sampling_request_id(PcSamplingLayer layer)
{
    switch(layer)
    {
        case PcSamplingLayer::kIsa: return DataProvider::FETCH_PC_SAMPLING_ISA_REQUEST_ID;
        case PcSamplingLayer::kSource:
            return DataProvider::FETCH_PC_SAMPLING_SOURCE_REQUEST_ID;
        case PcSamplingLayer::kStalls:
            return DataProvider::FETCH_PC_SAMPLING_STALLS_REQUEST_ID;
    }
    ROCPROFVIS_ASSERT(false);
    return DataProvider::FETCH_PC_SAMPLING_ISA_REQUEST_ID;
}

constexpr const char* OTHER_KERNEL_FILES_LABEL = "Files from other kernels";
#ifdef ROCPROFVIS_DEVELOPER_MODE
constexpr const char* SOURCE_SCOPE_TOGGLE_LABEL = "Aggregated mode";
constexpr const char* SOURCE_SCOPE_TOGGLE_TOOLTIP =
    "Off: each source line shows its samples across the whole workload, as the "
    "profiler stored them.\n"
    "On: each source line shows the current kernel only, aggregated from its "
    "instructions.";
constexpr const char* SOURCE_SCOPE_UNAVAILABLE_TOOLTIP =
    "This database file stores no per-source-line sampling, so source lines show "
    "the current kernel's aggregated samples.";
constexpr const char* SOURCE_SCOPE_LOAD_FAILED_TOOLTIP =
    "Workload source sampling could not be loaded.";
#endif

constexpr const char* ISA_VIEW_DISABLED_TOOLTIP =
    "This database file has no ISA lines, so ISA View is inactive.";

TabItem
ComputeIsaView::CreateTabItem(DataProvider& data_provider)
{
    return RocWidget::CreateTabItem("ISA View", TAB_ID,
                                    std::make_shared<ComputeIsaView>(data_provider));
}

TabItem
ComputeIsaView::CreateTabItem(DataProvider& data_provider, bool has_isa_lines)
{
    if(has_isa_lines)
    {
        return CreateTabItem(data_provider);
    }

    TabItem tab            = RocWidget::CreateTabItem("ISA View", TAB_ID, nullptr);
    tab.m_enabled          = false;
    tab.m_disabled_tooltip = ISA_VIEW_DISABLED_TOOLTIP;
    return tab;
}

ComputeIsaView::ComputeIsaView(DataProvider& data_provider)
: RocWidget()
, m_settings(SettingsManager::GetInstance())
, m_data_provider(data_provider)
{
    m_isa.widget    = std::make_shared<IsaCodeWidget>(m_line_selection);
    m_source.widget = std::make_shared<SourceCodeWidget>(m_line_selection, [this] {
        m_data_provider.FetchWorkloadSourceSampling(m_current_workload_id);
    });

    auto isa_item           = LayoutItem::CreateFromWidget(m_isa.widget);
    isa_item->m_child_flags = ImGuiChildFlags_None;

    m_source_layout_item                = LayoutItem::CreateFromWidget(m_source.widget);
    m_source_layout_item->m_child_flags = ImGuiChildFlags_None;
    m_source_layout_item->m_visible     = true;

    m_horizontal_split_container =
        std::make_shared<HSplitContainer>(isa_item, m_source_layout_item);
    m_horizontal_split_container->SetSplit(0.5f);
    m_horizontal_split_container->ShowSplitter(true);

    SubscribeToEvents();

    m_data_provider.SetFetchPcSamplingCallback(
        [this](const std::string&, PcSamplingLayer layer, uint32_t kernel_id,
               uint64_t source_file_uuid, uint32_t generation, uint64_t request_token,
               rocprofvis_result_t result) {
            OnPcSamplingReady(layer, kernel_id, source_file_uuid, generation,
                              request_token, result);
        });
    m_data_provider.SetWorkloadSourceSamplingReadyCallback(
        [this](uint32_t workload_id) { OnWorkloadSourceSamplingReady(workload_id); });
}

ComputeIsaView::~ComputeIsaView()
{
    m_data_provider.SetFetchPcSamplingCallback(nullptr);
    m_data_provider.SetWorkloadSourceSamplingReadyCallback(nullptr);
    EventManager::GetInstance()->Unsubscribe(
        static_cast<int>(RocEvents::kComputeKernelSelectionChanged),
        m_kernel_selection_changed_token);
    EventManager::GetInstance()->Unsubscribe(
        static_cast<int>(RocEvents::kComputeWorkloadSelectionChanged),
        m_workload_selection_changed_token);
}

void
ComputeIsaView::SubscribeToEvents()
{
    auto workload_changed = [this](std::shared_ptr<RocEvent> e) {
        auto event = std::dynamic_pointer_cast<ComputeSelectionChangedEvent>(e);
        if(event && event->GetSourceId() == m_data_provider.GetTraceFilePath())
        {
            SelectWorkload(event->GetId());
        }
    };
    m_workload_selection_changed_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kComputeWorkloadSelectionChanged), workload_changed);

    auto kernel_changed = [this](std::shared_ptr<RocEvent> e) {
        auto event = std::dynamic_pointer_cast<ComputeSelectionChangedEvent>(e);
        if(event && event->GetSourceId() == m_data_provider.GetTraceFilePath())
        {
            LoadData(event->GetId());
        }
    };
    m_kernel_selection_changed_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kComputeKernelSelectionChanged), kernel_changed);
}

void
ComputeIsaView::SelectWorkload(uint32_t workload_id)
{
    m_current_workload_id = workload_id;
    if(workload_id != ComputeSelection::INVALID_SELECTION_ID)
    {
        m_data_provider.FetchWorkloadSourceSampling(workload_id);
    }
}

void
ComputeIsaView::LoadData(uint32_t kernel_id)
{
    m_current_kernel_id = kernel_id;

    const WorkloadInfo* workload =
        m_data_provider.ComputeModel().GetWorkload(m_current_workload_id);
    if(!workload || !workload->kernels.count(kernel_id))
    {
        m_current_workload_id = ComputeSelection::INVALID_SELECTION_ID;
        for(const WorkloadInfo* candidate :
            m_data_provider.ComputeModel().GetWorkloadList())
        {
            if(candidate->kernels.count(kernel_id))
            {
                m_current_workload_id = candidate->id;
                break;
            }
        }
    }
    if(m_current_workload_id == ComputeSelection::INVALID_SELECTION_ID)
    {
        CancelInFlightFetches();
        ClearSelectionData();
        return;
    }

    const KernelInfo* kernel_info =
        m_data_provider.ComputeModel().GetKernelInfo(m_current_workload_id, kernel_id);
    if(!kernel_info)
    {
        m_current_workload_id = ComputeSelection::INVALID_SELECTION_ID;
        CancelInFlightFetches();
        ClearSelectionData();
        return;
    }
    if(!kernel_info->has_isa_lines)
    {
        CancelInFlightFetches();
        ClearSelectionData();
        return;
    }

    CancelInFlightFetches();
    ClearSelectionData();
    ++m_fetch_generation;
    QueuePcSamplingFetch(PcSamplingLayer::kIsa);
    if(m_source_layout_item->m_visible)
    {
        QueuePcSamplingFetch(PcSamplingLayer::kSource);
    }
    QueuePcSamplingFetch(PcSamplingLayer::kStalls);
}

void
ComputeIsaView::ClearCodeData()
{
    m_source.widget->Load({}, {}, 0, m_sampling_data);
    m_isa.widget->Load({}, 0, m_sampling_data);
}

void
ComputeIsaView::ClearSelectionData()
{
    m_isa.Reset();
    m_source.Reset();
    m_stalls         = {};
    m_sampling_data  = {};
    m_sampling_status = {};
    m_line_selection = {};
    ClearCodeData();
}

ComputeIsaView::PcSamplingFetchState&
ComputeIsaView::FetchStateFor(PcSamplingLayer layer)
{
    switch(layer)
    {
        case PcSamplingLayer::kIsa: return m_isa.fetch;
        case PcSamplingLayer::kSource: return m_source.fetch;
        case PcSamplingLayer::kStalls: return m_stalls;
    }
    spdlog::error("FetchStateFor: unhandled PcSamplingLayer value {}",
                  static_cast<uint32_t>(layer));
    ROCPROFVIS_ASSERT(false);
    return m_isa.fetch;
}

void
ComputeIsaView::QueuePcSamplingFetch(PcSamplingLayer layer)
{
    PcSamplingFetchState& state = FetchStateFor(layer);
    state.queued                = true;
    state.request_token         = ++m_next_request_token;
    state.status                = CodeLoadState::kLoading;
    UpdateWidgetLoadStates();
}

void
ComputeIsaView::ClearPendingPcSamplingFetches()
{
    for(PcSamplingLayer layer : PC_SAMPLING_LAYERS)
    {
        FetchStateFor(layer).queued = false;
    }
}

bool
ComputeIsaView::HasValidPcSamplingSelection() const
{
    return m_current_kernel_id != ComputeSelection::INVALID_SELECTION_ID &&
           m_current_workload_id != ComputeSelection::INVALID_SELECTION_ID;
}

void
ComputeIsaView::CancelPcSamplingFetch(PcSamplingLayer layer)
{
    PcSamplingFetchState& state = FetchStateFor(layer);
    // Reject callbacks before asking the provider to cancel the active request.
    if(std::exchange(state.in_flight, false))
    {
        m_data_provider.CancelRequest(pc_sampling_request_id(layer));
    }
}

void
ComputeIsaView::CancelInFlightFetches()
{
    for(PcSamplingLayer layer : PC_SAMPLING_LAYERS)
    {
        CancelPcSamplingFetch(layer);
    }
}

void
ComputeIsaView::SubmitPcSamplingFetch(PcSamplingLayer layer)
{
    PcSamplingFetchState& state = FetchStateFor(layer);
    const uint64_t        source_file_uuid =
        layer == PcSamplingLayer::kSource ? m_source.selected_uuid : 0;
    const PcSamplingRequestParams params(layer, m_current_workload_id,
                                         m_current_kernel_id, source_file_uuid,
                                         m_fetch_generation, state.request_token);
    state.in_flight = m_data_provider.FetchPcSampling(params);
    if(!state.in_flight)
    {
        state.status = CodeLoadState::kFailed;
        if(layer == PcSamplingLayer::kStalls)
        {
            RefreshCodeWidgets(layer);
        }
        NotifyLoadFailure(layer);
    }
}

void
ComputeIsaView::FetchPendingPcSampling()
{
    if(!HasValidPcSamplingSelection())
    {
        ClearPendingPcSamplingFetches();
        CancelInFlightFetches();
        return;
    }

    for(PcSamplingLayer layer : PC_SAMPLING_LAYERS)
    {
        if(std::exchange(FetchStateFor(layer).queued, false))
        {
            SubmitPcSamplingFetch(layer);
        }
    }
}

void
ComputeIsaView::OnWorkloadSourceSamplingReady(uint32_t workload_id)
{
    if(workload_id != m_current_workload_id)
    {
        return;
    }

    const WorkloadInfo* workload = m_data_provider.ComputeModel().GetWorkload(workload_id);
    const KernelInfo* kernel =
        m_data_provider.ComputeModel().GetKernelInfo(workload_id, m_current_kernel_id);
    if(!workload || !kernel || !kernel->has_isa_lines)
    {
        return;
    }

    const WorkloadSourceSamplingData& workload_data = workload->source_sampling_data;
    if(m_source.fetch.status == CodeLoadState::kLoaded)
    {
        LoadSourceFileList(kernel->pc_sampling_data, workload_data);
    }
    if(m_stalls.status == CodeLoadState::kLoaded || m_stalls.status == CodeLoadState::kFailed)
    {
        m_sampling_data.workload_sampling = workload_data.prepared_sampling;
        m_source.widget->UpdateSampling(kernel->pc_sampling_data, workload_data.source_files,
                                        m_sampling_data);
    }
}

void
ComputeIsaView::OnPcSamplingReady(PcSamplingLayer layer, uint32_t kernel_id,
                                  uint64_t source_file_uuid, uint32_t generation,
                                  uint64_t request_token, rocprofvis_result_t result)
{
    if(generation != m_fetch_generation)
    {
        return;
    }

    PcSamplingFetchState& state = FetchStateFor(layer);
    if(request_token != state.request_token)
    {
        return;
    }
    if(kernel_id != m_current_kernel_id ||
       (layer == PcSamplingLayer::kSource && m_source.selected_uuid != 0 &&
        source_file_uuid != m_source.selected_uuid))
    {
        return;
    }
    if(!state.in_flight)
    {
        return;
    }
    state.in_flight = false;

    if(result == kRocProfVisResultCancelled)
    {
        state.status = CodeLoadState::kNotLoaded;
        UpdateWidgetLoadStates();
        return;
    }
    state.status = result == kRocProfVisResultSuccess ? CodeLoadState::kLoaded
                                                      : CodeLoadState::kFailed;
    if(result != kRocProfVisResultSuccess)
    {
        if(layer == PcSamplingLayer::kStalls)
        {
            RefreshCodeWidgets(layer);
        }
        UpdateWidgetLoadStates();
        NotifyLoadFailure(layer);
        return;
    }
    const KernelInfo* kernel_info = m_data_provider.ComputeModel().GetKernelInfo(
        m_current_workload_id, m_current_kernel_id);
    if(!kernel_info)
    {
        state.status = CodeLoadState::kFailed;
        UpdateWidgetLoadStates();
        NotifyLoadFailure(layer);
        return;
    }

    if(layer == PcSamplingLayer::kSource)
    {
        const WorkloadInfo* workload =
            m_data_provider.ComputeModel().GetWorkload(m_current_workload_id);
        if(!workload)
        {
            return;
        }
        const bool opened_by_default = m_source.selected_uuid == 0;
        m_source.selected_uuid       = source_file_uuid;
        LoadSourceFileList(kernel_info->pc_sampling_data, workload->source_sampling_data);
        if(opened_by_default && m_source.kernel_file_uuids.empty())
        {
            // The default file belongs to another kernel. Leave the pane on the
            // missing-mapping warning until the user picks a file.
            m_source.selected_uuid = 0;
        }
    }
    RefreshCodeWidgets(layer);
    if(layer == PcSamplingLayer::kStalls &&
       !m_sampling_status.IsComplete(PcSamplingData::INSTRUCTION_SAMPLES_ENABLED))
    {
        state.status = CodeLoadState::kFailed;
    }
    UpdateWidgetLoadStates();
    if(state.status == CodeLoadState::kFailed)
    {
        NotifyLoadFailure(layer);
    }
}

void
ComputeIsaView::NotifyLoadFailure(PcSamplingLayer layer)
{
    constexpr double NOTIFICATION_DURATION_SECONDS = 5.0;

    const char*       message = nullptr;
    NotificationLevel level  = NotificationLevel::Error;
    switch(layer)
    {
        case PcSamplingLayer::kIsa:
            message = "ISA instructions could not be loaded. Use Retry in the ISA pane.";
            break;
        case PcSamplingLayer::kSource:
            message = "Source code could not be loaded. Use Retry in the source pane.";
            break;
        case PcSamplingLayer::kStalls:
            if(!m_sampling_status.sample_states_loaded)
            {
                message = "Sampling data could not be loaded.";
            }
            else
            {
                level = NotificationLevel::Warning;
                if(PcSamplingData::INSTRUCTION_SAMPLES_ENABLED &&
                   !m_sampling_status.stall_details_loaded &&
                   !m_sampling_status.instruction_samples_loaded)
                {
                    message = "Stall details and issue-state counts could not be loaded. "
                              "Use Refetch sampling data in the column menu.";
                }
                else if(!m_sampling_status.stall_details_loaded)
                {
                    message =
                        "Stall details could not be loaded. Showing total samples only. "
                        "Use Refetch sampling data in the column menu.";
                }
                else if(PcSamplingData::INSTRUCTION_SAMPLES_ENABLED &&
                        !m_sampling_status.instruction_samples_loaded)
                {
                    message = "Issue-state counts could not be loaded. "
                              "Use Refetch sampling data in the column menu.";
                }
            }
            break;
    }
    if(message)
    {
        NotificationManager::GetInstance().Show(message, level,
                                                NOTIFICATION_DURATION_SECONDS);
    }
}

void
ComputeIsaView::LoadSourceFileList(const PcSamplingData& data,
                                   const WorkloadSourceSamplingData& workload_data)
{
    m_source.files_by_path.clear();
    for(const SourceFile& file : workload_data.source_files)
    {
        m_source.files_by_path.emplace(file.file_path, file.source_file_uuid);
    }
    for(const SourceFile& file : data.source_files)
    {
        m_source.files_by_path.emplace(file.file_path, file.source_file_uuid);
    }

    m_source.kernel_file_uuids = IsaDataBuilder::BuildKernelSourceFiles(data);

    const auto first = m_source.files_by_path.begin();
    const auto last  = m_source.files_by_path.end();
    if(std::none_of(first, last, [this](const auto& file) {
           return file.second == m_source.selected_uuid;
       }))
    {
        // Open on one of the kernel's own files. A kernel without any opens none.
        const auto kernel_file = std::find_if(first, last, [this](const auto& file) {
            return IsKernelSourceFile(file.second);
        });
        m_source.selected_uuid = kernel_file != last ? kernel_file->second : 0;
    }
}

bool
ComputeIsaView::SourceMappingMissing() const
{
    return m_source.fetch.status == CodeLoadState::kLoaded &&
           m_source.kernel_file_uuids.empty();
}

bool
ComputeIsaView::IsKernelSourceFile(uint64_t source_file_uuid) const
{
    return m_source.kernel_file_uuids.count(source_file_uuid) != 0;
}

bool
ComputeIsaView::IsSourceFileLoaded(uint64_t source_file_uuid) const
{
    const WorkloadInfo* workload =
        m_data_provider.ComputeModel().GetWorkload(m_current_workload_id);
    const SourceFile* file =
        workload ? workload->source_sampling_data.FindSourceFile(source_file_uuid) : nullptr;
    return file && file->source_lines_loaded;
}

void
ComputeIsaView::SelectSourceFile(uint64_t source_file_uuid)
{
    if(source_file_uuid == m_source.selected_uuid)
    {
        return;
    }

    m_source.selected_uuid = source_file_uuid;
    m_source.widget->Load({}, {}, 0, m_sampling_data);
    if(IsSourceFileLoaded(source_file_uuid))
    {
        m_source.fetch.queued        = false;
        m_source.fetch.request_token = ++m_next_request_token;
        CancelPcSamplingFetch(PcSamplingLayer::kSource);
        m_source.fetch.status = CodeLoadState::kLoaded;
        RefreshSourceWidget();
        UpdateWidgetLoadStates();
    }
    else
    {
        QueuePcSamplingFetch(PcSamplingLayer::kSource);
    }
}

void
ComputeIsaView::SelectSourceFileForScroll()
{
    const uint64_t source_file_uuid = m_line_selection.source_scroll_file;
    if(source_file_uuid == LineSelection::UNSELECTED)
    {
        return;
    }

    m_line_selection.source_scroll_file = LineSelection::UNSELECTED;
    const bool source_file_exists       = std::any_of(
        m_source.files_by_path.begin(), m_source.files_by_path.end(),
        [source_file_uuid](const auto& file) { return file.second == source_file_uuid; });
    if(!source_file_exists)
    {
        m_line_selection.source_scroll_line = LineSelection::UNSELECTED;
        return;
    }

    m_source_layout_item->m_visible = true;
    SelectSourceFile(source_file_uuid);
}

void
ComputeIsaView::RefreshCodeWidgets(PcSamplingLayer layer)
{
    const KernelInfo* kernel_info = m_data_provider.ComputeModel().GetKernelInfo(
        m_current_workload_id, m_current_kernel_id);
    if(!kernel_info)
    {
        return;
    }

    const PcSamplingData& data = kernel_info->pc_sampling_data;
    switch(layer)
    {
        case PcSamplingLayer::kIsa:
        {
            if(!data.code_objects.empty())
            {
                m_isa.code_object_uuid = data.code_objects[0].code_object_uuid;
            }
            m_isa.widget->Load(data, m_isa.code_object_uuid, m_sampling_data);
            break;
        }
        case PcSamplingLayer::kSource:
        {
            m_isa.widget->UpdateSourceLocations(data);
            RefreshSourceWidget();
            break;
        }
        case PcSamplingLayer::kStalls:
        {
            const WorkloadInfo* workload_info =
                m_data_provider.ComputeModel().GetWorkload(m_current_workload_id);
            if(!workload_info)
            {
                break;
            }
            RefreshSamplingWidgets(data, workload_info->source_sampling_data);
            break;
        }
    }
}

void
ComputeIsaView::RefreshSamplingWidgets(const PcSamplingData& data,
                                       const WorkloadSourceSamplingData& workload_data)
{
    m_sampling_status = { data.sample_states_loaded, data.stall_details_loaded,
                          data.instruction_samples_loaded };
    m_sampling_data        = IsaDataBuilder::PrepareSampling(data, workload_data.prepared_sampling);
    m_isa.widget->UpdateSampling(m_sampling_data);
    m_source.widget->UpdateSampling(data, workload_data.source_files, m_sampling_data);
}

void
ComputeIsaView::RefreshSourceWidget()
{
    const WorkloadInfo* workload_info =
        m_data_provider.ComputeModel().GetWorkload(m_current_workload_id);
    const KernelInfo* kernel_info = m_data_provider.ComputeModel().GetKernelInfo(
        m_current_workload_id, m_current_kernel_id);
    if(!workload_info || !kernel_info)
    {
        return;
    }
    const SourceFile* file =
        workload_info->source_sampling_data.FindSourceFile(m_source.selected_uuid);
    if(m_source_layout_item->m_visible && file && file->source_lines_loaded)
    {
        m_source.widget->Load(kernel_info->pc_sampling_data,
                              workload_info->source_sampling_data.source_files,
                              m_source.selected_uuid, m_sampling_data);
    }
}

SamplingStateRenderer::LoadState
ComputeIsaView::GetWorkloadSamplingLoadState() const
{
    using SamplingLoadState = SamplingStateRenderer::LoadState;

    if(m_data_provider.IsRequestPending(
           DataProvider::WorkloadSourceSamplingRequestId(m_current_workload_id)))
    {
        return SamplingLoadState::kLoading;
    }

    const WorkloadInfo* workload =
        m_data_provider.ComputeModel().GetWorkload(m_current_workload_id);
    if(!workload || workload->source_sampling_data.state == PcSamplingLayerState::kUnsupported)
    {
        return SamplingLoadState::kReady;
    }

    const WorkloadSourceSamplingData& data = workload->source_sampling_data;
    if(data.state == PcSamplingLayerState::kRead)
    {
        return SamplingLoadState::kReady;
    }
    return data.sample_states_loaded ? SamplingLoadState::kTotalsOnly
                                     : SamplingLoadState::kFailed;
}

void
ComputeIsaView::UpdateWidgetLoadStates()
{
    m_isa.widget->SetLoadState(m_isa.fetch.status);
    m_source.widget->SetLoadState(m_source.fetch.status);
    // A file of another kernel picked by the user replaces the warning.
    m_source.widget->SetSourceMappingMissing(SourceMappingMissing() &&
                                             m_source.selected_uuid == 0);

    const bool kernel_retry = m_stalls.status == CodeLoadState::kFailed;
    const SamplingLoadStates kernel_states =
        m_sampling_status.Resolve(m_stalls.status == CodeLoadState::kLoading, kernel_retry,
                                  PcSamplingData::INSTRUCTION_SAMPLES_ENABLED);
    m_isa.widget->SetSamplingLoadStates(kernel_states, kernel_retry);

    const SamplingLoadState workload_state = GetWorkloadSamplingLoadState();
    const bool sampling_pending =
        kernel_states.sampling == SamplingLoadState::kLoading ||
        kernel_states.sampling == SamplingLoadState::kLoadingDetails ||
        workload_state == SamplingLoadState::kLoading;
    const bool showing_kernel =
        m_source.widget->GetShownSamplingScope() == IsaDataBuilder::SourceSamplingScope::kKernel;
    m_source.sampling_state = sampling_pending
                                  ? SamplingLoadState::kLoading
                                  : (showing_kernel ? kernel_states.sampling : workload_state);
    const SamplingLoadState source_issue_state = showing_kernel
        ? kernel_states.issue_states
        : (sampling_pending ? SamplingLoadState::kLoading : SamplingLoadState::kReady);
    const bool source_retry =
        !sampling_pending && (kernel_retry || workload_state != SamplingLoadState::kReady);
    m_source.widget->SetSamplingLoadStates({ m_source.sampling_state, source_issue_state },
                                            source_retry);
}

void
ComputeIsaView::RetryFailedLayers()
{
    if(m_isa.widget->TakeCodeRetryRequest() &&
       m_isa.fetch.status == CodeLoadState::kFailed)
    {
        QueuePcSamplingFetch(PcSamplingLayer::kIsa);
    }
    if(m_source.widget->TakeCodeRetryRequest() &&
       m_source.fetch.status == CodeLoadState::kFailed)
    {
        QueuePcSamplingFetch(PcSamplingLayer::kSource);
    }
    const bool isa_retry    = m_isa.widget->TakeSamplingRetryRequest();
    const bool source_retry = m_source.widget->TakeSamplingRetryRequest();
    if((isa_retry || source_retry) && m_stalls.status == CodeLoadState::kFailed)
    {
        QueuePcSamplingFetch(PcSamplingLayer::kStalls);
    }
    if(source_retry)
    {
        m_data_provider.FetchWorkloadSourceSampling(m_current_workload_id);
    }
}

void
ComputeIsaView::Update()
{
    RetryFailedLayers();
    SelectSourceFileForScroll();
    FetchPendingPcSampling();
    UpdateWidgetLoadStates();
}

void
ComputeIsaView::Render()
{
    using SamplingLoadState                = SamplingStateRenderer::LoadState;
    const SamplingLoadState workload_state = GetWorkloadSamplingLoadState();
    m_source.widget->SetWorkloadSamplingRetryAvailable(
        workload_state == SamplingLoadState::kFailed ||
        workload_state == SamplingLoadState::kTotalsOnly);

    RenderControlPanel();

    ImGui::PushFont(m_settings.GetFontManager().GetFont(FontType::kCode), 0.0f);

    m_line_selection.hovered_this_frame = false;
    m_horizontal_split_container->Render();
    if(!m_line_selection.hovered_this_frame)
    {
        m_line_selection.hovered_line = LineSelection::UNSELECTED;
    }

    ImGui::PopFont();
}

void
ComputeIsaView::RenderControlPanel()
{
    const float fallback_height =
        ImGui::GetFrameHeight() + ImGui::GetStyle().WindowPadding.y * 2.0f;
    const float top_height =
        m_control_panel_height > 0.0f ? m_control_panel_height : fallback_height;

    ImGui::BeginChild("ControlPanel", ImVec2(0.0f, top_height), true);

    ImVec2 start = ImGui::GetCursorPos();

    ImGui::BeginGroup();

    RenderSourceFileDropdown();
#ifdef ROCPROFVIS_DEVELOPER_MODE
    RenderSourceScopeToggle();
#endif

    RenderSourceVisibilityButton();

    ImGui::EndGroup();

    const ImVec2 end       = ImGui::GetCursorPos();
    m_control_panel_height = end.y - start.y + ImGui::GetStyle().WindowPadding.y * 2.0f;

    ImGui::EndChild();
}

void
ComputeIsaView::RenderSourceVisibilityButton()
{
    constexpr const char* HIDE_SOURCE_CODE_LABEL = "Hide Source Code";
    constexpr const char* SHOW_SOURCE_CODE_LABEL = "Show Source Code";

    const ImGuiStyle& style = ImGui::GetStyle();
    // With the pane hidden its warning is out of sight, so flag it at the button.
    const bool  warn_hidden  = !m_source_layout_item->m_visible && SourceMappingMissing();
    const float button_width = std::max(ImGui::CalcTextSize(SHOW_SOURCE_CODE_LABEL).x,
                                        ImGui::CalcTextSize(HIDE_SOURCE_CODE_LABEL).x) +
                               style.FramePadding.x * 2.0f;
    const float warning_width =
        warn_hidden ? style.FontSizeBase + style.ItemInnerSpacing.x : 0.0f;
    RenderDevelopmentNotice(button_width + warning_width);

    if(warn_hidden)
    {
        ImGui::AlignTextToFramePadding();
        PanelIcon(ICON_INFORMATION, Colors::kTextWarning, &m_settings,
                  style.FontSizeBase);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        {
            SetTooltipStyled("%s\n%s", SourceCodeWidget::MAPPING_MISSING_TITLE,
                             SourceCodeWidget::MAPPING_MISSING_ADVICE);
        }
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    }
    if(ImGui::Button(m_source_layout_item->m_visible ? HIDE_SOURCE_CODE_LABEL
                                                     : SHOW_SOURCE_CODE_LABEL))
    {
        m_source_layout_item->m_visible = !m_source_layout_item->m_visible;
        if(!m_source_layout_item->m_visible)
        {
            m_source.fetch.queued = false;
        }
        else if(IsSourceFileLoaded(m_source.selected_uuid))
        {
            RefreshSourceWidget();
        }
        else if(!SourceMappingMissing())
        {
            // A kernel known to have no mapping has no file of its own to fetch.
            QueuePcSamplingFetch(PcSamplingLayer::kSource);
        }
    }
}

void
ComputeIsaView::RenderDevelopmentNotice(float button_width)
{
    const ImGuiStyle& style     = ImGui::GetStyle();
    const float       row_start = ImGui::GetCursorPosX();
    const float       row_end   = row_start + ImGui::GetContentRegionAvail().x;
    const float       button_x  = std::max(row_start, row_end - button_width);
    const bool        has_source_selector =
        m_source_layout_item->m_visible && !m_source.files_by_path.empty();

    if(has_source_selector)
    {
        ImGui::SameLine();
    }

    RenderTechPreview();

    // Show the unattributed-samples notice next to the tech-preview label
    // whenever the source pane is open and has samples with no line mapping.
    if(m_source_layout_item->m_visible &&
       (m_source.sampling_state == SamplingStateRenderer::LoadState::kReady ||
        m_source.sampling_state == SamplingStateRenderer::LoadState::kTotalsOnly))
    {
        ImGui::SameLine();
        m_source.widget->RenderUnattributedNotice();
    }

    // Leave the cursor ready for the right-aligned visibility button.
    const float notice_right = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
    if(notice_right + style.ItemSpacing.x <= button_x)
    {
        ImGui::SameLine();
    }
    ImGui::SetCursorPosX(button_x);
}

#ifdef ROCPROFVIS_DEVELOPER_MODE
void
ComputeIsaView::SetSourceScope(IsaDataBuilder::SourceSamplingScope scope)
{
    m_source_scope = scope;
    m_source.widget->SetSamplingScope(scope);
    const WorkloadInfo* workload_info =
        m_data_provider.ComputeModel().GetWorkload(m_current_workload_id);
    const KernelInfo* kernel_info = m_data_provider.ComputeModel().GetKernelInfo(
        m_current_workload_id, m_current_kernel_id);
    if(workload_info && kernel_info)
    {
        m_source.widget->UpdateSampling(kernel_info->pc_sampling_data,
                                        workload_info->source_sampling_data.source_files,
                                        m_sampling_data);
    }
    UpdateWidgetLoadStates();
}

void
ComputeIsaView::RenderSourceScopeToggle()
{
    using SourceSamplingScope = IsaDataBuilder::SourceSamplingScope;
    if(!m_source_layout_item->m_visible || m_source.files_by_path.empty())
    {
        return;
    }

    using SamplingLoadState = SamplingStateRenderer::LoadState;
    const bool sampling_pending = m_source.sampling_state == SamplingLoadState::kLoading;
    const bool scope_available = m_sampling_data.workload_sampling && !sampling_pending;
    const SourceSamplingScope shown_scope =
        sampling_pending ? m_source_scope : m_source.widget->GetShownSamplingScope();
    bool aggregated = shown_scope == SourceSamplingScope::kKernel;

    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::BeginDisabled(!scope_available);
    if(ToggleSwitch(SOURCE_SCOPE_TOGGLE_LABEL, &aggregated))
    {
        SetSourceScope(aggregated ? SourceSamplingScope::kKernel
                                  : SourceSamplingScope::kWorkload);
    }
    ImGui::EndDisabled();
    ImGui::EndGroup();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip |
                            ImGuiHoveredFlags_AllowWhenDisabled))
    {
        const bool scope_unavailable = !scope_available && !sampling_pending;
        if(scope_unavailable &&
           GetWorkloadSamplingLoadState() != SamplingLoadState::kReady)
        {
            const char* retry_hint = m_source.widget->HasDisplayableLines()
                                         ? "Right-click a source table column header and "
                                           "select Refetch sampling data."
                                         : "Click refetch in the source pane message.";
            SetTooltipStyled("%s\n%s", SOURCE_SCOPE_LOAD_FAILED_TOOLTIP, retry_hint);
        }
        else
        {
            SetTooltipStyled("%s", scope_unavailable ? SOURCE_SCOPE_UNAVAILABLE_TOOLTIP
                                                     : SOURCE_SCOPE_TOGGLE_TOOLTIP);
        }
    }
}
#endif

static const char*
source_file_name(const std::string& path)
{
    const size_t separator = path.find_last_of("/\\");
    return separator == std::string::npos ? path.c_str() : path.c_str() + separator + 1;
}

void
ComputeIsaView::RenderSourceFileItems(bool kernel_files)
{
    // Copy the selection: choosing an item changes it while the list is drawn.
    const uint64_t selected_uuid = m_source.selected_uuid;
    for(const auto& [path, id] : m_source.files_by_path)
    {
        if(IsKernelSourceFile(id) != kernel_files)
        {
            continue;
        }
        const std::string item_id = std::to_string(id);
        ImGui::PushID(item_id.c_str());
        const bool selected = (id == selected_uuid);
        if(ImGui::Selectable(source_file_name(path), selected) && !selected)
        {
            m_line_selection = {};
            SelectSourceFile(id);
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
        {
            SetTooltipStyled("%s", path.c_str());
        }
        if(selected)
        {
            ImGui::SetItemDefaultFocus();
        }
        ImGui::PopID();
    }
}

void
ComputeIsaView::RenderSourceFileDropdown()
{
    constexpr const float DROPDOWN_SIZE = 300.0f;
    if(!m_source_layout_item->m_visible || m_source.files_by_path.empty())
    {
        return;
    }

    const auto selected_file_it = std::find_if(
        m_source.files_by_path.begin(), m_source.files_by_path.end(),
        [this](const auto& pair) { return pair.second == m_source.selected_uuid; });

    const char* preview = selected_file_it != m_source.files_by_path.end()
                              ? source_file_name(selected_file_it->first)
                              : "<none>";

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Source file:");
    ImGui::SameLine();

    ImGui::SetNextItemWidth(DROPDOWN_SIZE);
    if(ImGui::BeginCombo("##source_file", preview))
    {
        RenderSourceFileItems(true);
        const bool has_other_files =
            std::any_of(m_source.files_by_path.begin(),
                        m_source.files_by_path.end(), [this](const auto& file) {
                            return !IsKernelSourceFile(file.second);
                        });
        if(has_other_files)
        {
            ImGui::SeparatorText(OTHER_KERNEL_FILES_LABEL);
            RenderSourceFileItems(false);
        }
        ImGui::EndCombo();
    }
    if(selected_file_it != m_source.files_by_path.end() &&
       ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
    {
        SetTooltipStyled("%s", selected_file_it->first.c_str());
    }
}

}  // namespace View
}  // namespace RocProfVis
