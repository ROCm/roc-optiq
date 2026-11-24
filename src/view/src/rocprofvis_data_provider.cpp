// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_data_provider.h"
#include "compute/isa/rocprofvis_compute_isa_data.h"
#include "rocprofvis_common_defs.h"
#include "rocprofvis_controller.h"
#include "rocprofvis_controller_analysis.h"
#ifdef ROCPROFVIS_ENABLE_SCRIPTING
#include "rocprofvis_controller_script.h"
#endif
#include "rocprofvis_core_assert.h"

#include "spdlog/spdlog.h"

#include <algorithm>
#include <utility>

namespace RocProfVis
{
namespace View
{

const uint64_t DataProvider::EVENT_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchTrackEventTable);
const uint64_t DataProvider::SAMPLE_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchTrackSampleTable);
const uint64_t DataProvider::EVENT_SEARCH_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchEventSearchTable);
const uint64_t DataProvider::SAVE_TRIMMED_TRACE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kSaveTrimmedTrace);
const uint64_t DataProvider::CLEANUP_DATABASE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kCleanupDatabase);
const uint64_t DataProvider::TABLE_EXPORT_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kTableExport);
const uint64_t DataProvider::FETCH_SYSTEM_TRACE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchSystemTrace);
const uint64_t DataProvider::SUMMARY_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchSummary);
const uint64_t DataProvider::SUMMARY_KERNEL_INSTANCE_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchSummaryKernelInstanceTable);
const uint64_t DataProvider::SUMMARY_MEMORY_INSTANCE_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchSummaryMemoryInstanceTable);
const uint64_t DataProvider::SUMMARY_THREAD_INSTANCE_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchSummaryThreadInstanceTable);
const uint64_t DataProvider::ANALYSIS_TOP_INSTRUMENTED_EVENTS_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchAnalysisTopEventsTable);
const uint64_t DataProvider::ANALYSIS_TOP_DISPATCH_EVENTS_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchAnalysisTopDispatchEventsTable);
const uint64_t DataProvider::ANALYSIS_TOP_MEMORY_ALLOCATION_EVENTS_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(
        RequestType::kFetchAnalysisTopMemoryAllocationEventsTable);
const uint64_t DataProvider::ANALYSIS_TOP_MEMORY_COPY_EVENTS_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchAnalysisTopMemoryCopyEventsTable);
const uint64_t DataProvider::ANALYSIS_TOP_LAUNCH_SAMPLED_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(
        RequestType::kFetchAnalysisTopLaunchSampleEventsTable);
const uint64_t DataProvider::FETCH_COMPUTE_TRACE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchComputeTrace);
const uint64_t DataProvider::METRIC_PIVOT_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kFetchMetricPivotTable);
// Same request types as the UI ids above, tagged with a client id so the two
// are distinct keys in m_requests. One slot per kind is enough because a client
// waits on one table fetch at a time.
const uint64_t DataProvider::ASSISTANT_EVENT_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeClientRequestId(RequestType::kFetchTrackEventTable,
                                          DataProvider::ASSISTANT_CLIENT_ID);
const uint64_t DataProvider::ASSISTANT_SAMPLE_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeClientRequestId(RequestType::kFetchTrackSampleTable,
                                          DataProvider::ASSISTANT_CLIENT_ID);
const uint64_t DataProvider::ASSISTANT_EVENT_SEARCH_REQUEST_ID =
    RequestIdBuilder::MakeClientRequestId(RequestType::kFetchEventSearchTable,
                                          DataProvider::ASSISTANT_CLIENT_ID);
const uint64_t DataProvider::ASSISTANT_SUMMARY_INSTANCE_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeClientRequestId(RequestType::kFetchSummaryKernelInstanceTable,
                                          DataProvider::ASSISTANT_CLIENT_ID);
const uint64_t DataProvider::ASSISTANT_TOP_EVENTS_TABLE_REQUEST_ID =
    RequestIdBuilder::MakeClientRequestId(RequestType::kFetchAnalysisTopEventsTable,
                                          DataProvider::ASSISTANT_CLIENT_ID);
#ifdef ROCPROFVIS_ENABLE_SCRIPTING
const uint64_t DataProvider::EXECUTE_SCRIPT_REQUEST_ID =
    RequestIdBuilder::MakeRequestId(RequestType::kExecuteScript);
#endif
const uint64_t DataProvider::FETCH_PC_SAMPLING_ISA_REQUEST_ID =
    RequestIdBuilder::MakeClientRequestId(RequestType::kFetchPcSampling,
        static_cast<uint64_t>(PcSamplingLayer::kIsa));
const uint64_t DataProvider::FETCH_PC_SAMPLING_SOURCE_REQUEST_ID =
    RequestIdBuilder::MakeClientRequestId(RequestType::kFetchPcSampling,
        static_cast<uint64_t>(PcSamplingLayer::kSource));
const uint64_t DataProvider::FETCH_PC_SAMPLING_STALLS_REQUEST_ID =
    RequestIdBuilder::MakeClientRequestId(RequestType::kFetchPcSampling,
        static_cast<uint64_t>(PcSamplingLayer::kStalls));

DataProvider::DataProvider()
: m_state(ProviderState::kInit)
, m_trace_controller(nullptr)
, m_trace_timeline(nullptr)
, m_track_data_ready_callback(nullptr)
, m_trace_data_ready_callback(nullptr)
, m_track_metadata_changed_callback(nullptr)
, m_table_data_ready_callback(nullptr)
, m_summary_data_ready_callback(nullptr)
, m_save_trace_callback(nullptr)
, m_cleanup_database_callback(nullptr)
, m_table_export_callback(nullptr)
, m_progress_percent(0)
, m_model()
{}

DataProvider::~DataProvider()
{
    DataProviderCleanupWork cleanup_work = DetachCleanupWork();
    CleanupDetachedResources(std::move(cleanup_work));
}

void
DataProvider::CloseController()
{
    DataProviderCleanupWork cleanup_work = DetachCleanupWork();
    CleanupDetachedResources(std::move(cleanup_work));
}

void
DataProvider::SetSelectedState(const std::string& id)
{
    if(id == m_model.GetTraceFilePath())
    {
        rocprofvis_controller_set_uint64(m_trace_controller, kRPVControllerSystemNotifySelected,
                                         0, true);
    }
}

void
DataProvider::FreeRequests()
{
    DataProviderCleanupWork cleanup_work;
    cleanup_work.trace_file_path = m_model.GetTraceFilePath();
    cleanup_work.requests        = std::move(m_requests);
    m_requests.clear();
    m_pc_sampling_replacements.clear();

    CleanupDetachedResources(std::move(cleanup_work));
}

size_t
DataProvider::GetPendingRequestCount() const
{
    return m_requests.size();
}

namespace
{
// How long trace-close waits for work already in flight. Long enough that any
// real query or fetch finishes; short enough that a script refusing to stop
// does not hold the application open.
constexpr float CLEANUP_WAIT_SECONDS = 10.0f;
}  // namespace

DataProviderCleanupWork
DataProvider::DetachCleanupWork()
{
    DataProviderCleanupWork cleanup_work;
    cleanup_work.trace_file_path = m_model.GetTraceFilePath();
    cleanup_work.requests        = std::move(m_requests);
    cleanup_work.controller      = m_trace_controller;
    for(const auto& entry : m_client_tables)
    {
        cleanup_work.client_tables.push_back(entry.second);
    }
    m_client_tables.clear();

    m_requests.clear();
    m_pc_sampling_replacements.clear();
    m_trace_controller = nullptr;
    m_trace_timeline   = nullptr;
    m_model.Clear();
    m_progress_mesage.clear();
    m_progress_percent = 0;
    m_state            = ProviderState::kInit;

    return cleanup_work;
}

DataProviderCleanupResult
DataProvider::CleanupDetachedResources(DataProviderCleanupWork cleanup_work)
{
    DataProviderCleanupResult cleanup_result;
    cleanup_result.trace_file_path = cleanup_work.trace_file_path;
    cleanup_result.request_count   = cleanup_work.requests.size();
    // Set when something would not stop in time. Everything it still reads
    // through - its tables, its controller - has to outlive this cleanup.
    bool abandoned = false;

    for(auto& item : cleanup_work.requests)
    {
        RequestInfo& req = item.second;
        if(req.request_future)
        {
            spdlog::warn("DataProvider cleanup: cancelling request {} of type {}",
                         req.request_id, static_cast<int>(req.request_type));

#ifdef ROCPROFVIS_ENABLE_SCRIPTING
            if(req.request_type == RequestType::kExecuteScript)
            {
                // Interpreter interrupt only. future_cancel looks in the
                // JobSystem queue, which this job was never on.
                rocprofvis_script_cancel(req.request_future);
            }
            else
#endif
            {
                rocprofvis_result_t result =
                    rocprofvis_controller_future_cancel(req.request_future);
                if(result != kRocProfVisResultSuccess)
                {
                    spdlog::warn("Failed to cancel request {}: {}", req.request_id,
                                 static_cast<int>(result));
                }
            }
        }
    }
    for(auto& item : cleanup_work.requests)
    {
        RequestInfo& req = item.second;

        if(req.request_future)
        {
            // Bounded, because this runs on the way out and a script is the one
            // request that can refuse to stop: the watchdog raises
            // KeyboardInterrupt on an interval, but a bare `except:` in a loop
            // swallows every one of them, and waiting forever on that would
            // hang the exit. Everything else finishes well inside the budget.
            rocprofvis_result_t result = rocprofvis_controller_future_wait(
                req.request_future, CLEANUP_WAIT_SECONDS);
            if(result != kRocProfVisResultSuccess)
            {
                // The work is still running and still writing through these
                // handles, so freeing them now would be a use-after-free on
                // whichever thread owns it. Abandon them instead. This leaks a
                // future, its arguments and its result once for a run that
                // would not stop - bounded, and the alternative is a crash on
                // exit or an app that will not close.
                spdlog::error("Request {} of type {} did not stop within {}s; leaving "
                              "its handles allocated rather than freeing them under "
                              "the thread still using them",
                              req.request_id, static_cast<int>(req.request_type),
                              CLEANUP_WAIT_SECONDS);
                req.request_future     = nullptr;
                req.request_array      = nullptr;
                req.request_args       = nullptr;
                req.request_obj_handle = nullptr;
                abandoned              = true;
                continue;
            }

            rocprofvis_controller_future_free(req.request_future);
            req.request_future = nullptr;
        }
        // Free the request resources
        if(req.request_array)
        {
            rocprofvis_controller_array_free(req.request_array);
            req.request_array = nullptr;
        }
        if(req.request_args)
        {
            rocprofvis_controller_arguments_free(req.request_args);
            req.request_args = nullptr;
        }
        if(req.request_obj_handle)
        {
#ifdef ROCPROFVIS_ENABLE_SCRIPTING
            // Cleanup runs after the tab and its editor are already gone, so
            // ProcessExecuteScriptRequest never fires to free this.
            if(req.request_type == RequestType::kExecuteScript)
            {
                rocprofvis_script_result_free(
                    reinterpret_cast<rocprofvis_controller_script_result_t*>(
                        req.request_obj_handle));
            }
            else if(req.request_type == RequestType::kFetchSummary)
#else
            if(req.request_type == RequestType::kFetchSummary)
#endif
            {
                rocprofvis_controller_summary_metric_free(req.request_obj_handle);
            }
            req.request_obj_handle = nullptr;
        }
    }

    cleanup_work.requests.clear();

    if(abandoned)
    {
        // Whatever would not stop is still reading the trace through this
        // controller and these tables. Tearing them down now is the crash that
        // this whole path exists to avoid, so they outlive the trace instead.
        spdlog::error("Leaving the controller for {} allocated: work is still running "
                      "against it",
                      cleanup_work.trace_file_path);
        cleanup_work.client_tables.clear();
        cleanup_work.controller = nullptr;
        return cleanup_result;
    }

    // After the requests, because a fetch in flight reads through one of these,
    // and before the controller, because they are its tables.
    for(rocprofvis_handle_t* table : cleanup_work.client_tables)
    {
        rocprofvis_controller_table_free(
            reinterpret_cast<rocprofvis_controller_table_t*>(table));
    }
    cleanup_work.client_tables.clear();

    if(cleanup_work.controller)
    {
        rocprofvis_analysis_free_trace_data(cleanup_work.controller);
        rocprofvis_controller_free(cleanup_work.controller);
        cleanup_work.controller = nullptr;
    }

    return cleanup_result;
}

const std::string&
DataProvider::GetTraceFilePath()
{
    return m_model.GetTraceFilePath();
}

ProviderState
DataProvider::GetState()
{
    return m_state;
}

const char*
DataProvider::GetProgressMessage()
{
    return m_progress_mesage.c_str();
}

void
DataProvider::SetTrackMetadataChangedCallback(
    const std::function<void(const std::string&)>& callback)
{
    m_track_metadata_changed_callback = callback;
}

void
DataProvider::SetTableDataReadyCallback(
    const std::function<void(const std::string&, uint64_t, uint64_t, const std::string&)>&
        callback)
{
    m_table_data_ready_callback = callback;
}

void
DataProvider::SetTrackDataReadyCallback(
    const std::function<void(uint64_t, const std::string&, const RequestInfo&)>& callback)
{
    m_track_data_ready_callback = callback;
}

void
DataProvider::SetSummaryDataReadyCallback(const std::function<void(bool)>& callback)
{
    m_summary_data_ready_callback = callback;
}

void
DataProvider::SetTraceLoadedCallback(
    const std::function<void(const std::string&, uint64_t)>& callback)
{
    m_trace_data_ready_callback = callback;
}

void
DataProvider::SetSaveTraceCallback(const std::function<void(bool)>& callback)
{
    m_save_trace_callback = callback;
}

void
DataProvider::SetExportTableCallback(
    const std::function<void(const std::string&, bool)>& callback)
{
    m_table_export_callback = callback;
}

void
DataProvider::SetEventDataReadyCallback(
    const std::function<void(uint64_t, const std::string&, bool)>& callback)
{
    m_event_data_ready_callback = callback;
}

void
DataProvider::SetRequestProgressUpdateCallback(
    const std::function<void(const RequestInfo&, uint64_t, const std::string&)>& callback)
{
    m_request_progress_callback = callback;
}

bool
DataProvider::SetTrackIndex(const std::vector<uint64_t>& ordered_track_ids)
{
    if(m_state != ProviderState::kReady)
    {
        return false;
    }

    TimelineModel&                           tlm      = m_model.GetTimeline();
    std::unordered_map<uint64_t, TrackInfo>& metadata = tlm.GetMutableTrackMetadata();

    // Require a full permutation so no two tracks share an index.
    if(ordered_track_ids.size() != metadata.size())
    {
        spdlog::warn("SetTrackIndex ignored: expected {} track ids, got {}",
                     metadata.size(), ordered_track_ids.size());
        return false;
    }

    // Resolve every id up front so a bad order can't leave the metadata
    // half-reindexed (some tracks new indexes, the rest stale). We only mutate
    // once the whole order is confirmed valid.
    std::vector<TrackInfo*> ordered_metadata;
    ordered_metadata.reserve(ordered_track_ids.size());
    for(uint64_t track_id : ordered_track_ids)
    {
        auto it = metadata.find(track_id);
        if(it == metadata.end())
        {
            spdlog::warn("SetTrackIndex ignored: unknown track id {}", track_id);
            return false;
        }
        ordered_metadata.push_back(&it->second);
    }

    uint64_t index = 0;
    for(TrackInfo* info : ordered_metadata)
    {
        info->index = index++;
    }

    if(m_track_metadata_changed_callback)
    {
        m_track_metadata_changed_callback(m_model.GetTraceFilePath());
    }
    return true;
}

bool
DataProvider::FetchTrace(rocprofvis_controller_t* controller, const std::string& file_path)
{
    if(m_state == ProviderState::kLoading || m_state == ProviderState::kError)
    {
        spdlog::debug("Cannot fetch, provider busy or error, state: {}",
                      static_cast<int>(m_state));
        return false;
    }
    if(!controller)
    {
        spdlog::error("Cannot fetch, invalid controller");
        return false;
    }
    // free any previously acquired resources
    CloseController();
    m_model.SetTraceFilePath(file_path);
    m_trace_controller = controller;
    if(m_trace_controller)
    {
        rocprofvis_controller_object_type_t controller_type =
            kRPVControllerObjectTypeControllerSystem;
        rocprofvis_result_t result =
            rocprofvis_controller_get_object_type(m_trace_controller, &controller_type);
        if(result == kRocProfVisResultSuccess)
        {
            result = (controller_type == kRPVControllerObjectTypeControllerSystem ||
                      controller_type == kRPVControllerObjectTypeControllerCompute)
                         ? kRocProfVisResultSuccess
                         : kRocProfVisResultInvalidType;
        }
        if(result == kRocProfVisResultSuccess)
        {
            rocprofvis_controller_future_t* future = rocprofvis_controller_future_alloc();
            if(future)
            {
                result = rocprofvis_controller_load_async(m_trace_controller, future);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

                if(result == kRocProfVisResultSuccess)
                {
                    RequestInfo request_info;
                    request_info.request_array      = nullptr;
                    request_info.request_future     = future;
                    request_info.request_obj_handle = nullptr;
                    request_info.request_args       = nullptr;
                    request_info.loading_state      = RequestState::kLoading;
                    if(controller_type == kRPVControllerObjectTypeControllerSystem)
                    {
                        request_info.request_id   = FETCH_SYSTEM_TRACE_REQUEST_ID;
                        request_info.request_type = RequestType::kFetchSystemTrace;
                    }
                    else if(controller_type == kRPVControllerObjectTypeControllerCompute)
                    {
                        request_info.request_id   = FETCH_COMPUTE_TRACE_REQUEST_ID;
                        request_info.request_type = RequestType::kFetchComputeTrace;
                    }
                    m_requests.emplace(request_info.request_id, request_info);
                }
                else
                {
                    rocprofvis_controller_future_free(future);
                    future = nullptr;
                }
            }
        }
        if(result != kRocProfVisResultSuccess)
        {
            rocprofvis_controller_free(m_trace_controller);
            m_trace_controller = nullptr;
            return false;
        }

        m_state = ProviderState::kLoading;
        spdlog::debug("Provider load started, state: {}, controller: {}",
                      static_cast<int>(m_state),
                      reinterpret_cast<unsigned long long>(m_trace_controller));
    }

    return true;
}

void
DataProvider::Update()
{
    if(m_state == ProviderState::kLoading || m_state == ProviderState::kReady)
    {
        HandleRequests();
    }
}

void
DataProvider::ProcessLoadSystemTrace(RequestInfo& req)
{
    rocprofvis_result_t result = kRocProfVisResultSuccess;

    if(req.response_code != kRocProfVisResultSuccess)
    {
        spdlog::error("Failed to load trace file: {}, error code: {}",
                      m_model.GetTraceFilePath(), req.response_code);

        m_state = ProviderState::kError;
        if(m_trace_data_ready_callback)
        {
            m_trace_data_ready_callback(m_model.GetTraceFilePath(), req.response_code);
        }
        return;
    }

    // Load the system topology
    HandleLoadSystemTopology();

    result = rocprofvis_controller_get_object(
        m_trace_controller, kRPVControllerSystemTimeline, 0, &m_trace_timeline);

    // Minimap and histogram load
    uint64_t num_buckets = 0;
    result               = rocprofvis_controller_get_uint64(
        m_trace_controller, kRPVControllerSystemGetHistogramBucketsNumber, 0,
        &num_buckets);

    // Resize histogram in model
    TimelineModel& tlm = m_model.GetTimeline();
    tlm.ResizeHistogram(num_buckets);
    // Get reference to histogram in model for writing access
    std::vector<double>& histogram = tlm.GetHistogram();

    std::map<uint64_t, std::vector<double>> histogram_minimap;

    if(result == kRocProfVisResultSuccess && m_trace_timeline)
    {
        uint64_t num_graphs = 0;
        result              = rocprofvis_controller_get_uint64(
            m_trace_timeline, kRPVControllerTimelineNumGraphs, 0, &num_graphs);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        tlm.SetTrackCount(num_graphs);

        histogram.assign(num_buckets, 0.0);

        for(int graphs = 0; graphs < num_graphs; graphs++)
        {
            rocprofvis_handle_t* track;
            result = rocprofvis_controller_get_object(
                m_trace_controller, kRPVControllerSystemTrackIndexed, graphs, &track);
            std::vector<double> histogram_track(num_buckets, 0.0);

            uint64_t track_type = 0;
            result = rocprofvis_controller_get_uint64(track, kRPVControllerTrackType, 0,
                                                      &track_type);

            if(track_type == kRPVControllerTrackTypeSamples)
            {
                for(int bin_num = 0; bin_num < num_buckets; bin_num++)
                {
                    double binval;
                    result = rocprofvis_controller_get_double(
                        track, kRPVControllerTrackHistogramBucketValueIndexed, bin_num,
                        &binval);

                    histogram_track[bin_num] = binval;
                 }
            }
            else
            {
                for(int bin_num = 0; bin_num < num_buckets; bin_num++)
                {
                    uint64_t binval = 0;
                    result = rocprofvis_controller_get_uint64(
                        track, kRPVControllerTrackHistogramBucketDensityIndexed, bin_num,
                        &binval);

                    histogram_track[bin_num] = static_cast<double>(binval);
                    histogram[bin_num] += static_cast<double>(binval);
                }
            }

            histogram_minimap[graphs] = histogram_track;
        }
        tlm.SetMiniMap(std::move(histogram_minimap));

        // Normalize histogram to [0, 1]
        tlm.NormalizeHistogram();

        double min_ts = 0;
        result        = rocprofvis_controller_get_double(
            m_trace_timeline, kRPVControllerTimelineMinTimestamp, 0, &min_ts);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        double max_ts = 0;
        result        = rocprofvis_controller_get_double(
            m_trace_timeline, kRPVControllerTimelineMaxTimestamp, 0, &max_ts);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        tlm.SetTimeRange(min_ts, max_ts);
        spdlog::debug("Timeline parameters: tracks {} min ts {} max ts {}", num_graphs,
                      min_ts, max_ts);

        HandleLoadTrackMetaData();
        ApplyTrackOrderRanking();
    }
    else
    {
        spdlog::error("Failed to get timeline object from controller");
        m_state = ProviderState::kError;
        if(m_trace_data_ready_callback)
        {
            m_trace_data_ready_callback(m_model.GetTraceFilePath(),
                                        result == kRocProfVisResultSuccess
                                            ? kRocProfVisResultUnknownError
                                            : result);
        }
    }
    m_state = ProviderState::kReady;
    // fire callback
    if(m_trace_data_ready_callback)
    {
        m_trace_data_ready_callback(m_model.GetTraceFilePath(), kRocProfVisResultSuccess);
    }
}


void
DataProvider::HandleLoadSystemTopology()
{
    TopologyTree& topology = m_model.GetTopology();
    topology.Clear();
    m_pending_stream_links.clear();

    uint64_t            num_nodes = 0;
    rocprofvis_result_t result    = rocprofvis_controller_get_uint64(
        m_trace_controller, kRPVControllerSystemNumNodes, 0, &num_nodes);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    for(uint64_t i = 0; i < num_nodes; i++)
    {
        rocprofvis_handle_t* node_handle = nullptr;
        result                           = rocprofvis_controller_get_object(
            m_trace_controller, kRPVControllerSystemNodeIndexed, i, &node_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && node_handle);

        uint64_t node_id = 0;
        result = rocprofvis_controller_get_uint64(node_handle, kRPVControllerNodeId, 0,
                                                  &node_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        NodeInfo* node = topology.AddNode(node_id);
        ParseNodeData(node_handle, *node);
        LoadProcessors(node_handle, *node);
        LoadProcesses(node_handle, *node);
    }

    // Streams reference processors and queues that only exist once every node
    // has been walked, so the second edges are wired in a follow-up pass.
    LinkStreamTopology();
    topology.Finalize();

    // Dumping the tree walks every node and builds a string for it, so skip the
    // work entirely rather than handing spdlog a message it would discard.
    if(spdlog::should_log(spdlog::level::debug))
    {
        spdlog::debug("\n{}", topology.ToString());
    }
}

void
DataProvider::LoadProcessors(rocprofvis_handle_t* node_handle, NodeInfo& node)
{
    TopologyTree& topology       = m_model.GetTopology();
    uint64_t      num_processors = 0;
    rocprofvis_result_t result   = rocprofvis_controller_get_uint64(
        node_handle, kRPVControllerNodeNumProcessors, 0, &num_processors);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    for(uint64_t i = 0; i < num_processors; i++)
    {
        rocprofvis_handle_t* processor_handle = nullptr;
        result = rocprofvis_controller_get_object(
            node_handle, kRPVControllerNodeProcessorIndexed, i, &processor_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && processor_handle);

        TopologyId processor_id = {};
        result = rocprofvis_controller_get_uint64(processor_handle,
                                                  kRPVControllerProcessorId, 0,
                                                  &processor_id.value);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        ProcessorInfo* processor = topology.AddProcessor(&node, processor_id);
        ParseProcessorData(processor_handle, *processor);
        LoadQueues(processor_handle, *processor);
        LoadCounters(processor_handle, *processor);
    }
}

void
DataProvider::LoadQueues(rocprofvis_handle_t* processor_handle, ProcessorInfo& processor)
{
    TopologyTree& topology   = m_model.GetTopology();
    uint64_t      num_queues = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        processor_handle, kRPVControllerProcessorNumQueues, 0, &num_queues);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    for(uint64_t i = 0; i < num_queues; i++)
    {
        rocprofvis_handle_t* queue_handle = nullptr;
        result = rocprofvis_controller_get_object(
            processor_handle, kRPVControllerProcessorQueueIndexed, i, &queue_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && queue_handle);

        uint64_t queue_id = 0;
        result = rocprofvis_controller_get_uint64(queue_handle, kRPVControllerQueueId, 0,
                                                  &queue_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        uint64_t track_id = 0;
        if(!GetTopologyTrackId(queue_handle, kRPVControllerQueueTrack, track_id))
        {
            spdlog::debug("Topology: queue {} has no track, not added", queue_id);
            continue;
        }

        QueueInfo* queue = topology.AddQueue(&processor, queue_id);
        queue->SetName(GetString(queue_handle, kRPVControllerQueueName, 0));
        topology.BindTrack(queue, track_id);
    }
}

void
DataProvider::LoadCounters(rocprofvis_handle_t* processor_handle,
                           ProcessorInfo&       processor)
{
    TopologyTree& topology     = m_model.GetTopology();
    uint64_t      num_counters = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        processor_handle, kRPVControllerProcessorNumCounters, 0, &num_counters);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    for(uint64_t i = 0; i < num_counters; i++)
    {
        rocprofvis_handle_t* counter_handle = nullptr;
        result = rocprofvis_controller_get_object(
            processor_handle, kRPVControllerProcessorCounterIndexed, i, &counter_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && counter_handle);

        uint64_t counter_id = 0;
        result = rocprofvis_controller_get_uint64(counter_handle,
                                                  kRPVControllerCounterId, 0, &counter_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        uint64_t track_id = 0;
        if(!GetTopologyTrackId(counter_handle, kRPVControllerCounterTrack, track_id))
        {
            spdlog::debug("Topology: counter {} has no track, not added", counter_id);
            continue;
        }

        CounterInfo* counter = topology.AddCounter(&processor, counter_id);
        ParseCounterData(counter_handle, *counter);
        topology.BindTrack(counter, track_id);
    }
}

void
DataProvider::LoadProcesses(rocprofvis_handle_t* node_handle, NodeInfo& node)
{
    TopologyTree& topology      = m_model.GetTopology();
    uint64_t      num_processes = 0;
    rocprofvis_result_t result  = rocprofvis_controller_get_uint64(
        node_handle, kRPVControllerNodeNumProcesses, 0, &num_processes);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    for(uint64_t i = 0; i < num_processes; i++)
    {
        rocprofvis_handle_t* process_handle = nullptr;
        result = rocprofvis_controller_get_object(
            node_handle, kRPVControllerNodeProcessIndexed, i, &process_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && process_handle);

        uint64_t process_id = 0;
        result = rocprofvis_controller_get_uint64(process_handle, kRPVControllerProcessId,
                                                  0, &process_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        ProcessInfo* process = topology.AddProcess(&node, process_id);
        ParseProcessData(process_handle, *process);
        LoadThreads(process_handle, *process);
        LoadStreams(process_handle, *process);
    }
}

void
DataProvider::LoadThreads(rocprofvis_handle_t* process_handle, ProcessInfo& process)
{
    TopologyTree& topology    = m_model.GetTopology();
    uint64_t      num_threads = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        process_handle, kRPVControllerProcessNumThreads, 0, &num_threads);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    for(uint64_t i = 0; i < num_threads; i++)
    {
        rocprofvis_handle_t* thread_handle = nullptr;
        result = rocprofvis_controller_get_object(
            process_handle, kRPVControllerProcessThreadIndexed, i, &thread_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && thread_handle);

        uint64_t thread_type = kRPVControllerThreadTypeUndefined;
        result = rocprofvis_controller_get_uint64(thread_handle, kRPVControllerThreadType,
                                                  0, &thread_type);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        if(thread_type != kRPVControllerThreadTypeInstrumented &&
           thread_type != kRPVControllerThreadTypeSampled)
        {
            continue;
        }

        uint64_t thread_id = 0;
        result = rocprofvis_controller_get_uint64(thread_handle, kRPVControllerThreadId, 0,
                                                  &thread_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        uint64_t track_id = 0;
        if(!GetTopologyTrackId(thread_handle, kRPVControllerThreadTrack, track_id))
        {
            spdlog::debug("Topology: thread {} has no track, not added", thread_id);
            continue;
        }

        const ThreadInfo::Kind kind = thread_type == kRPVControllerThreadTypeInstrumented
                                          ? ThreadInfo::Kind::kInstrumented
                                          : ThreadInfo::Kind::kSampled;
        ThreadInfo* thread = topology.AddThread(&process, thread_id, kind);
        ParseThreadData(thread_handle, *thread);
        topology.BindTrack(thread, track_id);
    }
}

void
DataProvider::LoadStreams(rocprofvis_handle_t* process_handle, ProcessInfo& process)
{
    TopologyTree& topology    = m_model.GetTopology();
    uint64_t      num_streams = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        process_handle, kRPVControllerProcessNumStreams, 0, &num_streams);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    for(uint64_t i = 0; i < num_streams; i++)
    {
        rocprofvis_handle_t* stream_handle = nullptr;
        result = rocprofvis_controller_get_object(
            process_handle, kRPVControllerProcessStreamIndexed, i, &stream_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && stream_handle);

        uint64_t stream_id = 0;
        result = rocprofvis_controller_get_uint64(stream_handle, kRPVControllerStreamId, 0,
                                                  &stream_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        uint64_t track_id = 0;
        if(!GetTopologyTrackId(stream_handle, kRPVControllerStreamTrack, track_id))
        {
            spdlog::debug("Topology: stream {} has no track, not added", stream_id);
            continue;
        }

        StreamInfo* stream = topology.AddStream(&process, stream_id);
        stream->SetName(GetString(stream_handle, kRPVControllerStreamName, 0));
        topology.BindTrack(stream, track_id);
        m_pending_stream_links.push_back({ stream, stream_handle });
    }
}

/*
 * The controller repeats a stream's processors and queues as a subtree of the
 * stream. They are the same nodes already in the tree under their own node, so
 * resolve them by id and record a second edge instead of duplicating them.
 */
void
DataProvider::LinkStreamTopology()
{
    TopologyTree& topology = m_model.GetTopology();

    for(const PendingStreamLink& pending : m_pending_stream_links)
    {
        uint64_t            num_processors = 0;
        rocprofvis_result_t result         = rocprofvis_controller_get_uint64(
            pending.handle, kRPVControllerStreamNumProcessors, 0, &num_processors);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        for(uint64_t i = 0; i < num_processors; i++)
        {
            rocprofvis_handle_t* processor_handle = nullptr;
            result = rocprofvis_controller_get_object(
                pending.handle, kRPVControllerStreamProcessorIndexed, i,
                &processor_handle);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && processor_handle);

            uint64_t processor_id = 0;
            result = rocprofvis_controller_get_uint64(
                processor_handle, kRPVControllerProcessorId, 0, &processor_id);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            ProcessorInfo* processor = topology.GetProcessorMutable(processor_id);
            if(!processor)
            {
                spdlog::warn("Topology: stream {} references processor {} that is not "
                             "indexed under any node; the stream will render without "
                             "its inline queue rows",
                             pending.stream->GetId(), processor_id);
                continue;
            }
            topology.LinkStreamProcessor(pending.stream, processor);

            uint64_t num_queues = 0;
            result              = rocprofvis_controller_get_uint64(
                processor_handle, kRPVControllerProcessorNumQueues, 0, &num_queues);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            for(uint64_t j = 0; j < num_queues; j++)
            {
                rocprofvis_handle_t* queue_handle = nullptr;
                result = rocprofvis_controller_get_object(
                    processor_handle, kRPVControllerProcessorQueueIndexed, j,
                    &queue_handle);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && queue_handle);

                uint64_t queue_id = 0;
                result = rocprofvis_controller_get_uint64(queue_handle,
                                                          kRPVControllerQueueId, 0,
                                                          &queue_id);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

                topology.LinkStreamQueue(pending.stream,
                                         topology.GetQueueMutable(queue_id, processor_id));
            }
        }
    }
    m_pending_stream_links.clear();
}

bool
DataProvider::GetTopologyTrackId(rocprofvis_handle_t*  topology_handle,
                                 rocprofvis_property_t track_property,
                                 uint64_t&             track_id)
{
    rocprofvis_handle_t* track  = nullptr;
    rocprofvis_result_t  result = rocprofvis_controller_get_object(
        topology_handle, track_property, 0, &track);
    if(result != kRocProfVisResultSuccess || !track)
    {
        return false;
    }
    result = rocprofvis_controller_get_uint64(track, kRPVControllerTrackId, 0, &track_id);
    return result == kRocProfVisResultSuccess;
}

void
DataProvider::ParseNodeData(rocprofvis_handle_t* node_handle, NodeInfo& node_info)
{
    node_info.host_name  = GetString(node_handle, kRPVControllerNodeHostName, 0);
    node_info.os_name    = GetString(node_handle, kRPVControllerNodeOSName, 0);
    node_info.os_release = GetString(node_handle, kRPVControllerNodeOSRelease, 0);
    node_info.os_version = GetString(node_handle, kRPVControllerNodeOSVersion, 0);
    node_info.SetName(node_info.host_name);
}

void
DataProvider::ParseProcessorData(rocprofvis_handle_t* processor_handle,
                                 ProcessorInfo&       processor_info)
{
    processor_info.product_name =
        GetString(processor_handle, kRPVControllerProcessorProductName, 0);
    processor_info.SetName(processor_info.product_name);

    uint64_t            processor_type = 0;
    rocprofvis_result_t result         = rocprofvis_controller_get_uint64(
        processor_handle, kRPVControllerProcessorType, 0, &processor_type);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    processor_info.type =
        static_cast<rocprofvis_controller_processor_type_t>(processor_type);

    result = rocprofvis_controller_get_uint64(processor_handle,
                                              kRPVControllerProcessorTypeIndex, 0,
                                              &processor_info.type_index);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    // "[0] GPU0: AMD Instinct MI300X"
    processor_info.SetHeader(
        "[" + std::to_string(processor_info.GetTopologyId().fields.id) + "] " +
        TopologyTree::GetProcessorTypeName(processor_info.type) +
        std::to_string(processor_info.type_index) + ": " + processor_info.product_name);
}

void
DataProvider::ParseProcessData(rocprofvis_handle_t* process_handle,
                               ProcessInfo&         process_info)
{
    rocprofvis_result_t result = rocprofvis_controller_get_double(
        process_handle, kRPVControllerProcessStartTime, 0, &process_info.start_time);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    result = rocprofvis_controller_get_double(
        process_handle, kRPVControllerProcessEndTime, 0, &process_info.end_time);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    result = rocprofvis_controller_get_uint64(process_handle, kRPVControllerProcessPid, 0,
                                              &process_info.pid);
    if(result != kRocProfVisResultSuccess)
    {
        process_info.pid = process_info.GetId() & TOPOLOGY_ID_MASK;
    }
    process_info.command = GetString(process_handle, kRPVControllerProcessCommand, 0);
    process_info.environment =
        GetString(process_handle, kRPVControllerProcessEnvironment, 0);
    process_info.SetName(process_info.command);
    process_info.SetHeader(process_info.command + " (" +
                           std::to_string(process_info.pid) + ")");
}

void
DataProvider::ParseThreadData(rocprofvis_handle_t* thread_handle,
                              ThreadInfo&          thread_info)
{
    thread_info.SetName(GetString(thread_handle, kRPVControllerThreadName, 0));

    rocprofvis_result_t result = rocprofvis_controller_get_double(
        thread_handle, kRPVControllerThreadStartTime, 0, &thread_info.start_time);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    result = rocprofvis_controller_get_double(thread_handle, kRPVControllerThreadEndTime,
                                              0, &thread_info.end_time);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    result = rocprofvis_controller_get_uint64(thread_handle, kRPVControllerThreadTid, 0,
                                              &thread_info.tid);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
}

void
DataProvider::ParseCounterData(rocprofvis_handle_t* counter_handle,
                               CounterInfo&         counter_info)
{
    counter_info.SetName(GetString(counter_handle, kRPVControllerCounterName, 0));
    counter_info.description =
        GetString(counter_handle, kRPVControllerCounterDescription, 0);
    counter_info.units = GetString(counter_handle, kRPVControllerCounterUnits, 0);
    counter_info.value_type =
        GetString(counter_handle, kRPVControllerCounterValueType, 0);
}

void
DataProvider::HandleLoadTrackMetaData()
{
    TimelineModel& tlm = m_model.GetTimeline();
    tlm.ClearTrackMetaData();
    tlm.FreeAllTrackData();
    uint64_t num_graphs = tlm.GetTrackCount();

    for(uint64_t i = 0; i < num_graphs; i++)
    {
        rocprofvis_handle_t* graph  = nullptr;
        rocprofvis_result_t  result = rocprofvis_controller_get_object(
            m_trace_timeline, kRPVControllerTimelineGraphIndexed, i, &graph);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && graph);

        rocprofvis_handle_t* track = nullptr;
        result =
            rocprofvis_controller_get_object(graph, kRPVControllerGraphTrack, 0, &track);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && track);

        if(result == kRocProfVisResultSuccess)
        {
            TrackInfo track_info = {};

            track_info.graph_handle = graph;

            track_info.index = i;
            result = rocprofvis_controller_get_uint64(track, kRPVControllerTrackId, 0,
                                                      &track_info.id);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            uint64_t track_type = 0;
            result = rocprofvis_controller_get_uint64(track, kRPVControllerTrackType, 0,
                                                      &track_type);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess &&
                              (track_type == kRPVControllerTrackTypeEvents ||
                               track_type == kRPVControllerTrackTypeSamples));
            track_info.track_type = track_type == kRPVControllerTrackTypeSamples
                                        ? kRPVControllerTrackTypeSamples
                                        : kRPVControllerTrackTypeEvents;

            result = GetString(track, kRPVControllerTrackCategory, 0, track_info.category);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            uint64_t operation_type_count = 0;
            result = rocprofvis_controller_get_uint64(
                track, kRPVControllerTrackNumberOfOperationTypes, 0,
                &operation_type_count);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            for(uint64_t k = 0; k < operation_type_count; k++)
            {
                uint64_t operation_type = 0;
                result = rocprofvis_controller_get_uint64(
                    track, kRPVControllerTrackOperationTypeIndexed, k, &operation_type);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                track_info.operation_types.insert(
                    (rocprofvis_dm_event_operation_t)operation_type);
            }

            result = GetString(track, kRPVControllerTrackMainName, 0,
                               track_info.main_name);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = GetString(track, kRPVControllerTrackSubName, 0,
                               track_info.sub_name);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_double(
                track, kRPVControllerTrackMinTimestamp, 0, &track_info.min_ts);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_double(
                track, kRPVControllerTrackMaxTimestamp, 0, &track_info.max_ts);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_uint64(
                track, kRPVControllerTrackNumberOfEntries, 0, &track_info.num_entries);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_uint64(
                track, kRPVControllerTrackInstanceId, 0, &track_info.instance_id);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_uint64(
                track, kRPVControllerTrackFileId, 0, &track_info.file_id);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_uint64(
                track, kRPVControllerTrackOrderRanking, 0, &track_info.order_rank);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_uint64(
                track, kRPVControllerTrackAgentIdOrPid, 0, &track_info.agent_or_pid);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_uint64(
                track, kRPVControllerTrackQueueIdOrTid, 0, &track_info.queue_id_or_tid);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_double(track, kRPVControllerTrackMinValue,
                                                      0, &track_info.min_value);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_get_double(track, kRPVControllerTrackMaxValue,
                                                      0, &track_info.max_value);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            // Determine queue/thread/counter that this track represents.
            rocprofvis_handle_t* queue = nullptr;
            result = rocprofvis_controller_get_object(track, kRPVControllerTrackQueue, 0,
                                                      &queue);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            rocprofvis_handle_t* stream = nullptr;
            result = rocprofvis_controller_get_object(track, kRPVControllerTrackStream, 0,
                                                      &stream);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            rocprofvis_handle_t* thread = nullptr;
            result = rocprofvis_controller_get_object(track, kRPVControllerTrackThread, 0,
                                                      &thread);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            rocprofvis_handle_t* counter = nullptr;
            result = rocprofvis_controller_get_object(track, kRPVControllerTrackCounter,
                                                      0, &counter);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            rocprofvis_handle_t* process   = nullptr;
            rocprofvis_handle_t* node      = nullptr;
            rocprofvis_handle_t* processor = nullptr;
            if(queue)
            {
                result = rocprofvis_controller_get_uint64(queue, kRPVControllerQueueId, 0,
                                                          &track_info.topology.id.value);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    queue, kRPVControllerQueueProcess, 0, &process);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(queue, kRPVControllerQueueNode,
                                                          0, &node);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    queue, kRPVControllerQueueProcessor, 0, &processor);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                track_info.topology.type = TrackInfo::TrackType::Queue;
            }
            else if(stream)
            {
                result = rocprofvis_controller_get_uint64(stream, kRPVControllerStreamId,
                                                          0, &track_info.topology.id.value);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    stream, kRPVControllerStreamProcess, 0, &process);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    stream, kRPVControllerStreamNode, 0, &node);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    stream, kRPVControllerStreamProcessor, 0, &processor);
                if (result != kRocProfVisResultSuccess)
                {
                    processor = nullptr;
                }
                track_info.topology.type = TrackInfo::TrackType::Stream;
            }
            else if(thread)
            {
                result = rocprofvis_controller_get_uint64(thread, kRPVControllerThreadId,
                                                          0, &track_info.topology.id.value);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    thread, kRPVControllerThreadProcess, 0, &process);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    thread, kRPVControllerThreadNode, 0, &node);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                uint64_t type;
                result = rocprofvis_controller_get_uint64(
                    thread, kRPVControllerThreadType, 0, &type);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess &&
                                  type != kRPVControllerThreadTypeUndefined);
                track_info.topology.type = type == kRPVControllerThreadTypeInstrumented
                                               ? TrackInfo::TrackType::InstrumentedThread
                                               : TrackInfo::TrackType::SampledThread;
            }
            else if(counter)
            {
                result = rocprofvis_controller_get_uint64(
                    counter, kRPVControllerCounterId, 0, &track_info.topology.id.value);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    counter, kRPVControllerCounterProcess, 0, &process);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    counter, kRPVControllerCounterNode, 0, &node);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                result = rocprofvis_controller_get_object(
                    counter, kRPVControllerCounterProcessor, 0, &processor);
                track_info.topology.type = TrackInfo::TrackType::Counter;
            }
            else
            {
                track_info.topology.type = TrackInfo::TrackType::Unknown;
                spdlog::warn("No thread/queue/counter binding found for track {}",
                             track_info.id);
            }
            // Determine process, device, node this track belongs to.
            if(process)
            {
                result = rocprofvis_controller_get_uint64(
                    process, kRPVControllerProcessId, 0, &track_info.topology.process_id);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            }
            if(node)
            {
                result = rocprofvis_controller_get_uint64(node, kRPVControllerNodeId, 0,
                                                          &track_info.topology.node_id);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            }
            if(processor)
            {
                result =
                    rocprofvis_controller_get_uint64(processor, kRPVControllerProcessorId,
                                                     0, &track_info.topology.device_id);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            }

            if(const CompareSourceInfo* source =
                   m_model.GetCompareSource(track_info.file_id))
            {
                track_info.compare_source = *source;
            }

            // Todo:
            // kRPVControllerTrackDescription = 0x30000007,
            // kRPVControllerTrackNode = 0x3000000A,
            // kRPVControllerTrackProcessor = 0x3000000B,

            tlm.AddTrackMetaData(track_info.id, std::move(track_info));
        }
        else
        {
            spdlog::warn("Error getting track meta data for track at index: {}", i);
        }
    }

    spdlog::debug("Track meta data loaded");
}

void
DataProvider::ApplyTrackOrderRanking()
{
    // Only reorder compare traces. Normal single-file traces keep their natural load
    // order; the ranking is what makes counterpart tracks from each compared file (A,
    // B, ...) sit next to each other on the timeline.
    if(!m_model.HasCompareSources())
    {
        return;
    }

    TimelineModel&                           tlm      = m_model.GetTimeline();
    std::unordered_map<uint64_t, TrackInfo>& metadata = tlm.GetMutableTrackMetadata();

    std::vector<const TrackInfo*> ordered;
    ordered.reserve(metadata.size());
    for(const auto& [id, info] : metadata)
    {
        ordered.push_back(&info);
    }

    // Sort by the precomputed order ranking; tie-break on track id for determinism.
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const TrackInfo* a, const TrackInfo* b) {
                         if(a->order_rank != b->order_rank)
                         {
                             return a->order_rank < b->order_rank;
                         }
                         return a->id < b->id;
                     });

    // Apply the new order to the controller timeline (move-to-index semantics) and
    // resync each track's display index so graph building picks up the new order.
    for(size_t i = 0; i < ordered.size(); i++)
    {
        rocprofvis_result_t result = rocprofvis_controller_set_object(
            m_trace_timeline, kRPVControllerTimelineGraphIndexed, i,
            ordered[i]->graph_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        metadata[ordered[i]->id].index = i;
    }

    spdlog::debug("Applied compare track order ranking to {} tracks", ordered.size());
}

bool
DataProvider::SaveTrimmedTrace(const std::string& path, double start_ns, double end_ns)
{
    spdlog::debug("Saving trimmed trace to path: {}, start: {}, end: {}", path, start_ns,
                  end_ns);

    if(m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot save, provider not ready or error, state: {}",
                      static_cast<int>(m_state));
        return false;
    }

    if(m_requests.find(SAVE_TRIMMED_TRACE_REQUEST_ID) != m_requests.end())
    {
        spdlog::debug("Save request already pending");
        return false;
    }

    rocprofvis_handle_t* trim_future = rocprofvis_controller_future_alloc();
    ROCPROFVIS_ASSERT(trim_future);

    rocprofvis_result_t result = rocprofvis_controller_save_trimmed_trace(
        m_trace_controller, start_ns, end_ns, path.c_str(), trim_future);

    if(result == kRocProfVisResultSuccess && trim_future)
    {
        spdlog::debug("Trimmed trace save request submitted successfully");
        RequestInfo request_info;
        request_info.request_array      = nullptr;
        request_info.request_future     = trim_future;
        request_info.request_obj_handle = nullptr;
        request_info.request_args       = nullptr;
        request_info.request_id         = SAVE_TRIMMED_TRACE_REQUEST_ID;
        request_info.loading_state      = RequestState::kLoading;
        request_info.request_type       = RequestType::kSaveTrimmedTrace;
        m_requests.emplace(request_info.request_id, request_info);
        return true;
    }
    else
    {
        spdlog::error("Failed to submit trimmed trace save request, result: {}",
                      static_cast<int>(result));
        rocprofvis_controller_future_free(trim_future);
    }

    return false;
}

bool
DataProvider::CleanupDatabase(bool rebuild)
{
    spdlog::debug("Database cleanup requested, rebuild: {}", rebuild);

    if(m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot cleanup, provider not ready, state: {}",
                      static_cast<int>(m_state));
        return false;
    }

    if(m_requests.find(CLEANUP_DATABASE_REQUEST_ID) != m_requests.end())
    {
        spdlog::debug("Cleanup request already pending");
        return false;
    }

    rocprofvis_handle_t* cleanup_future = rocprofvis_controller_future_alloc();
    ROCPROFVIS_ASSERT(cleanup_future);

    rocprofvis_result_t result = rocprofvis_controller_cleanup_trace_database(
        m_trace_controller, rebuild, cleanup_future);

    if(result == kRocProfVisResultSuccess && cleanup_future)
    {
        spdlog::debug("Database cleanup request submitted successfully");
        RequestInfo request_info;
        request_info.request_array      = nullptr;
        request_info.request_future     = cleanup_future;
        request_info.request_obj_handle = nullptr;
        request_info.request_args       = nullptr;
        request_info.request_id         = CLEANUP_DATABASE_REQUEST_ID;
        request_info.loading_state      = RequestState::kLoading;
        request_info.request_type       = RequestType::kCleanupDatabase;
        m_requests.emplace(request_info.request_id, request_info);
        return true;
    }
    else
    {
        spdlog::error("Failed to submit database cleanup request, result: {}",
                      static_cast<int>(result));
        rocprofvis_controller_future_free(cleanup_future);
    }

    return false;
}

void
DataProvider::SetCleanupDatabaseCallback(const std::function<void(bool)>& callback)
{
    m_cleanup_database_callback = callback;
}

bool
DataProvider::FetchWholeTrack(uint32_t track_id, double start_ts, double end_ts,
                              uint32_t horz_pixel_range, uint8_t group_id,
                              uint16_t chunk_index, size_t chunk_count)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot fetch, provider not ready or error, state: {}",
                      static_cast<int>(m_state));
        return false;
    }

    uint64_t request_id = RequestIdBuilder::MakeTrackDataRequestId(
        track_id, chunk_index, group_id, RequestType::kFetchTrack);

    const TrackInfo* metadata = m_model.GetTimeline().GetTrack(track_id);
    if(metadata)
    {
        auto it = m_requests.find(request_id);
        // only allow load if a request for this id (track) is not pending
        if(it == m_requests.end())
        {
            rocprofvis_handle_t* track_future = rocprofvis_controller_future_alloc();
            rocprofvis_controller_array_t* track_array =
                rocprofvis_controller_array_alloc(
                    static_cast<uint32_t>(metadata->num_entries));
            rocprofvis_handle_t* track_handle = nullptr;
            rocprofvis_result_t  result       = rocprofvis_controller_get_object(
                m_trace_controller, kRPVControllerSystemTrackById, track_id, &track_handle);

            if(result == kRocProfVisResultSuccess && track_handle && track_future &&
               track_array)
            {
                result = rocprofvis_controller_track_fetch_async(
                    m_trace_controller, (rocprofvis_controller_track_t*) track_handle,
                    start_ts, end_ts, track_future, track_array);

                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

                RequestInfo request_info;
                request_info.request_array      = track_array;
                request_info.request_future     = track_future;
                request_info.request_obj_handle = track_handle;
                request_info.request_args       = nullptr;
                request_info.request_id         = request_id;
                request_info.loading_state      = RequestState::kLoading;
                request_info.request_type       = RequestType::kFetchTrack;

                auto params = std::make_shared<TrackRequestParams>(
                    track_id, start_ts, end_ts, horz_pixel_range, group_id, chunk_index,
                    chunk_count);
                request_info.custom_params = params;

                request_info.request_time = std::chrono::steady_clock::now();
                m_requests.emplace(request_info.request_id, request_info);

                spdlog::debug("Fetching track graph data {}", track_id);
                return true;
            }
            else
            {
                rocprofvis_controller_array_free(track_array);
                rocprofvis_controller_future_free(track_future);
                spdlog::warn("Failed to fetch track graph data {}, result: {}", track_id,
                              static_cast<int>(result));
            }
        }
        else
        {
            // request for item already exists
            spdlog::debug("Request for this track, index {}, is already pending",
                          track_id);
        }
    }
    else
    {
        spdlog::debug("Cannot fetch Track index {} is out of range", track_id);
    }
    return false;
}

std::pair<bool, uint64_t>
DataProvider::FetchTrack(uint32_t track_id, double start_ts, double end_ts,
                         uint32_t horz_pixel_range, uint8_t group_id,
                         uint16_t chunk_index, size_t chunk_count)
{
    TrackRequestParams request_params(track_id, start_ts, end_ts, horz_pixel_range,
                                      group_id, chunk_index, chunk_count);
    return FetchTrack(request_params);
}

std::pair<bool, uint64_t>
DataProvider::FetchTrack(const TrackRequestParams& request_params)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot fetch, provider not ready or error, state: {}",
                      static_cast<int>(m_state));
        return { false, 0 };
    }

    uint64_t request_id = RequestIdBuilder::MakeTrackDataRequestId(
        request_params.m_track_id, request_params.m_chunk_index,
        request_params.m_data_group_id, RequestType::kFetchGraph);

    if(m_model.GetTimeline().GetTrack(request_params.m_track_id))
    {
        auto it = m_requests.find(request_id);
        // only allow load if a request for this id (track chunk) is not pending
        if(it == m_requests.end())
        {
            rocprofvis_handle_t* graph_future = rocprofvis_controller_future_alloc();
            rocprofvis_controller_array_t* graph_array =
                rocprofvis_controller_array_alloc(32);
            rocprofvis_handle_t* graph_obj = nullptr;

            rocprofvis_result_t result = rocprofvis_controller_get_object(
                m_trace_timeline, kRPVControllerTimelineGraphById,
                request_params.m_track_id, &graph_obj);

            if(result == kRocProfVisResultSuccess && graph_obj && graph_future &&
               graph_array)
            {
                result = rocprofvis_controller_graph_fetch_async(
                    m_trace_controller, graph_obj, request_params.m_start_ts,
                    request_params.m_end_ts, request_params.m_horz_pixel_range,
                    graph_future, graph_array);

                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

                RequestInfo request_info;
                request_info.request_array      = graph_array;
                request_info.request_future     = graph_future;
                request_info.request_obj_handle = graph_obj;
                request_info.request_args       = nullptr;
                request_info.request_id         = request_id;
                request_info.loading_state      = RequestState::kLoading;
                request_info.request_type       = RequestType::kFetchGraph;

                auto params = std::make_shared<TrackRequestParams>(request_params);
                request_info.custom_params = params;

                request_info.request_time = std::chrono::steady_clock::now();
                m_requests.emplace(request_info.request_id, request_info);

                return { true, request_id };
            }
            else
            {
                rocprofvis_controller_array_free(graph_array);
                rocprofvis_controller_future_free(graph_future);
                spdlog::warn("Failed to fetch track graph data {}, result: {}",
                              request_params.m_track_id, static_cast<int>(result));
            }
        }
        else
        {
            // request for item already exists
            spdlog::debug("Request for this track, id {}, is already pending",
                          request_params.m_track_id);
        }
    }
    else
    {
        spdlog::debug("Cannot fetch Track id {} is invalid", request_params.m_track_id);
    }
    return { false, 0 };
}

bool
DataProvider::SetupCommonTableArguments(rocprofvis_controller_arguments_t* args,
                                        const TableRequestParams&          table_params)
{
    ROCPROFVIS_ASSERT(args != nullptr);

    rocprofvis_result_t result = rocprofvis_controller_set_uint64(
        args, kRPVControllerTableArgsType, 0, table_params.m_table_type);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    result = rocprofvis_controller_set_double(args, kRPVControllerTableArgsStartTime, 0,
                                              table_params.m_start_ts);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    result = rocprofvis_controller_set_double(args, kRPVControllerTableArgsEndTime, 0,
                                              table_params.m_end_ts);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    result = rocprofvis_controller_set_uint64(args, kRPVControllerTableArgsSortColumn, 0,
                                              table_params.m_sort_column_index);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    result = rocprofvis_controller_set_uint64(args, kRPVControllerTableArgsSortOrder, 0,
                                              table_params.m_sort_order);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    if(table_params.m_source_filter.has_value())
    {
        const rocprofvis_dm_query_criteria_t& source_filter =
            table_params.m_source_filter.value();
        if(source_filter.node_id.has_value)
        {
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerTableArgsNodeId, 0, source_filter.node_id.value);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        }
        if(source_filter.agent_id.has_value)
        {
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerTableArgsAgentId, 0, source_filter.agent_id.value);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        }
        if(source_filter.process_id.has_value)
        {
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerTableArgsProcessId, 0,
                source_filter.process_id.value);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        }
        if(source_filter.thread_id.has_value)
        {
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerTableArgsThreadId, 0, source_filter.thread_id.value);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        }
    }

    result = rocprofvis_controller_set_string(args, kRPVControllerTableArgsFilter, 0,
                                              table_params.m_filter.data());
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    result = rocprofvis_controller_set_string(args, kRPVControllerTableArgsGroup, 0,
                                              table_params.m_group.data());
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    result = rocprofvis_controller_set_string(args, kRPVControllerTableArgsGroupColumns,
                                              0, table_params.m_group_columns.data());
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    if(table_params.m_start_row != -1)
    {
        result = rocprofvis_controller_set_uint64(args, kRPVControllerTableArgsStartIndex,
                                                  0, table_params.m_start_row);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    }

    if(table_params.m_req_row_count != -1)
    {
        result = rocprofvis_controller_set_uint64(args, kRPVControllerTableArgsStartCount,
                                                  0, table_params.m_req_row_count);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    }
    return true;
}

bool
DataProvider::FetchSingleTrackSampleTable(uint64_t track_id, double start_ts,
                                          double end_ts, char const* filter,
                                          uint64_t start_row, uint64_t req_row_count,
                                          uint64_t sort_column_index,
                                          rocprofvis_controller_sort_order_t sort_order)
{
    return FetchTable(TrackTableRequestParams(
        kRPVControllerTableTypeSamples, { track_id }, start_ts, end_ts, nullptr, filter, "",
        "", start_row, req_row_count, sort_column_index, sort_order));
}

bool
DataProvider::FetchSingleTrackEventTable(uint64_t track_id, double start_ts,
                                         double end_ts, char const* filter,
                                         char const* group, char const* group_cols,
                                         uint64_t start_row, uint64_t req_row_count,
                                         uint64_t sort_column_index,
                                         rocprofvis_controller_sort_order_t sort_order)
{
    return FetchTable(TrackTableRequestParams(
        kRPVControllerTableTypeEvents, { track_id }, start_ts, end_ts, nullptr, filter, group,
        group_cols, start_row, req_row_count, sort_column_index, sort_order));
}

bool
DataProvider::FetchMultiTrackSampleTable(const std::vector<uint64_t>& track_ids,
                                         double start_ts, double end_ts,
                                         char const* filter, uint64_t start_row,
                                         uint64_t req_row_count,
                                         uint64_t sort_column_index,
                                         rocprofvis_controller_sort_order_t sort_order)
{
    return FetchTable(TrackTableRequestParams(
        kRPVControllerTableTypeSamples, track_ids, start_ts, end_ts, nullptr, filter, "", "",
        start_row, req_row_count, sort_column_index, sort_order));
}

bool
DataProvider::FetchMultiTrackEventTable(const std::vector<uint64_t>& track_ids,
                                        double start_ts, double end_ts,
                                        char const* filter, char const* group,
                                        char const* group_cols, uint64_t start_row,
                                        uint64_t req_row_count,
                                        uint64_t sort_column_index,
                                        rocprofvis_controller_sort_order_t sort_order)

{
    return FetchTable(TrackTableRequestParams(
        kRPVControllerTableTypeEvents, track_ids, start_ts, end_ts, nullptr, filter, group,
        group_cols, start_row, req_row_count, sort_column_index, sort_order));
}

bool
DataProvider::FetchTable(const TableRequestParams& table_params)
{
    if(table_params.m_table_type == kRPVControllerTableTypeSearchResults ||
       table_params.m_table_type == kRPVControllerTableTypeSummaryKernelInstances ||
       table_params.m_table_type == kRPVControllerTableTypeSummaryMemoryInstances ||
       table_params.m_table_type == kRPVControllerTableTypeSummaryThreadInstances)
    {
        return FetchEventSearch(
            static_cast<const EventSearchRequestParams&>(table_params));
    }
    else
    {
        return FetchTrackTable(static_cast<const TrackTableRequestParams&>(table_params));
    }
}

namespace
{

// The operation an analysis table is filtered to. Only meaningful for the five
// top-events types; everything else allocates a plain table.
rocprofvis_dm_event_operation_t
AnalysisOperationFor(rocprofvis_controller_table_type_t table_type)
{
    switch(table_type)
    {
        case kRPVControllerTableTypeInstrumentedEvents: return kRocProfVisDmOperationLaunch;
        case kRPVControllerTableTypeDispatchEvents: return kRocProfVisDmOperationDispatch;
        case kRPVControllerTableTypeMemoryAllocationEvents:
            return kRocProfVisDmOperationMemoryAllocate;
        case kRPVControllerTableTypeMemoryCopyEvents:
            return kRocProfVisDmOperationMemoryCopy;
        case kRPVControllerTableTypeSampledEvents:
            return kRocProfVisDmOperationLaunchSample;
        default: return kRocProfVisDmOperationNoOp;
    }
}

}  // namespace

// Which request id a fetch occupies. Client 0 is the UI and keeps the shared
// ids; anything else gets its own so a tab loading does not block it, and it
// does not block a tab.
uint64_t
DataProvider::ClientTableRequestId(const TableRequestParams& table_params) const
{
    if(table_params.m_client_id == 0)
    {
        return 0;  // Caller falls back to the shared id for this table type.
    }
    ROCPROFVIS_ASSERT(table_params.m_client_id == ASSISTANT_CLIENT_ID);
    switch(table_params.m_table_type)
    {
        case kRPVControllerTableTypeEvents: return ASSISTANT_EVENT_TABLE_REQUEST_ID;
        case kRPVControllerTableTypeSamples: return ASSISTANT_SAMPLE_TABLE_REQUEST_ID;
        case kRPVControllerTableTypeSearchResults:
            return ASSISTANT_EVENT_SEARCH_REQUEST_ID;
        case kRPVControllerTableTypeSummaryKernelInstances:
        case kRPVControllerTableTypeSummaryMemoryInstances:
        case kRPVControllerTableTypeSummaryThreadInstances:
            return ASSISTANT_SUMMARY_INSTANCE_TABLE_REQUEST_ID;
        default: return ASSISTANT_TOP_EVENTS_TABLE_REQUEST_ID;
    }
}

// The controller table a non-UI client fetches through. Allocated on first use
// and kept until the controller goes, so repeated questions reuse one table
// rather than churning a row cache.
rocprofvis_handle_t*
DataProvider::ClientTableHandle(const TableRequestParams& table_params)
{
    const rocprofvis_dm_event_operation_t op =
        AnalysisOperationFor(table_params.m_table_type);
    const auto key = std::make_tuple(table_params.m_client_id,
                                     static_cast<uint64_t>(table_params.m_table_type),
                                     static_cast<uint64_t>(op));
    auto it = m_client_tables.find(key);
    if(it != m_client_tables.end())
    {
        return it->second;
    }

    rocprofvis_handle_t* handle = nullptr;
    if(op != kRocProfVisDmOperationNoOp)
    {
        if(rocprofvis_analysis_events_table_alloc(op, &handle) !=
           kRocProfVisResultSuccess)
        {
            handle = nullptr;
        }
    }
    else if(table_params.m_table_type == kRPVControllerTableTypeSearchResults ||
            table_params.m_table_type == kRPVControllerTableTypeSummaryKernelInstances ||
            table_params.m_table_type == kRPVControllerTableTypeSummaryMemoryInstances ||
            table_params.m_table_type == kRPVControllerTableTypeSummaryThreadInstances)
    {
        handle = reinterpret_cast<rocprofvis_handle_t*>(
            rocprofvis_controller_search_table_alloc());
    }
    else
    {
        handle =
            reinterpret_cast<rocprofvis_handle_t*>(rocprofvis_controller_table_alloc());
    }

    if(!handle)
    {
        spdlog::error("Could not allocate a private table for client {}",
                      table_params.m_client_id);
        return nullptr;
    }
    m_client_tables.emplace(key, handle);
    return handle;
}

// Which model slot the finished rows land in. The assistant's slots exist so
// that a tab never re-renders because a background reader asked something.
std::pair<TablesModel*, TableType>
DataProvider::ClientTableSlot(rocprofvis_controller_table_type_t table_type,
                              uint64_t                           client_id)
{
    if(client_id != 0)
    {
        switch(table_type)
        {
            case kRPVControllerTableTypeEvents:
                return { &m_model.GetTables(), TableType::kAssistantEventTable };
            case kRPVControllerTableTypeSamples:
                return { &m_model.GetTables(), TableType::kAssistantSampleTable };
            case kRPVControllerTableTypeSearchResults:
                return { &m_model.GetTables(), TableType::kAssistantSearchTable };
            case kRPVControllerTableTypeSummaryKernelInstances:
                return { &m_model.GetTables(), TableType::kAssistantSummaryKernelTable };
            case kRPVControllerTableTypeSummaryMemoryInstances:
                return { &m_model.GetTables(), TableType::kAssistantSummaryMemoryTable };
            case kRPVControllerTableTypeSummaryThreadInstances:
                return { &m_model.GetTables(), TableType::kAssistantSummaryThreadTable };
            default: return { &m_model.GetTables(), TableType::kAssistantTopEventsTable };
        }
    }

    switch(table_type)
    {
        case kRPVControllerTableTypeEvents:
            return { &m_model.GetTables(), TableType::kEventTable };
        case kRPVControllerTableTypeSamples:
            return { &m_model.GetTables(), TableType::kSampleTable };
        case kRPVControllerTableTypeSearchResults:
            return { &m_model.GetTables(), TableType::kEventSearchTable };
        case kRPVControllerTableTypeSummaryKernelInstances:
            return { &m_model.GetSummary().GetTables(), TableType::kSummaryKernelTable };
        case kRPVControllerTableTypeSummaryMemoryInstances:
            return { &m_model.GetSummary().GetTables(), TableType::kSummaryMemoryTable };
        case kRPVControllerTableTypeSummaryThreadInstances:
            return { &m_model.GetSummary().GetTables(), TableType::kSummaryThreadTable };
        case kRPVControllerTableTypeInstrumentedEvents:
            return { &m_model.GetAnalysis().GetTables(),
                     TableType::kAnalysisTopInstrumentedEventsTable };
        case kRPVControllerTableTypeDispatchEvents:
            return { &m_model.GetAnalysis().GetTables(),
                     TableType::kAnalysisTopDispatchEventsTable };
        case kRPVControllerTableTypeMemoryAllocationEvents:
            return { &m_model.GetAnalysis().GetTables(),
                     TableType::kAnalysisTopMemoryAllocationEventsTable };
        case kRPVControllerTableTypeMemoryCopyEvents:
            return { &m_model.GetAnalysis().GetTables(),
                     TableType::kAnalysisTopMemoryCopyEventsTable };
        case kRPVControllerTableTypeSampledEvents:
            return { &m_model.GetAnalysis().GetTables(),
                     TableType::kAnalysisTopSampledEventsTable };
        default: return { nullptr, TableType::__kTableTypeCount };
    }
}

bool
DataProvider::FetchTrackTable(const TrackTableRequestParams& table_params)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::warn("Cannot fetch, provider not ready or error, state: {}",
                     static_cast<int>(m_state));
        return false;
    }

    bool     export_to_file = !table_params.m_export_to_file_path.empty();
    uint64_t request_id;
    if(export_to_file)
    {
        request_id = TABLE_EXPORT_REQUEST_ID;
    }
    else if(table_params.m_client_id != 0)
    {
        request_id = ClientTableRequestId(table_params);
    }
    else if(table_params.m_request_id != TableRequestParams::INFER_REQUEST_ID)
    {
        request_id = table_params.m_request_id;
    }
    else
    {
        switch(table_params.m_table_type)
        {
            case kRPVControllerTableTypeEvents:
            {
                request_id = EVENT_TABLE_REQUEST_ID;
                break;
            }
            case kRPVControllerTableTypeSamples:
            {
                request_id = SAMPLE_TABLE_REQUEST_ID;
                break;
            }
            case kRPVControllerTableTypeInstrumentedEvents:
            {
                request_id = ANALYSIS_TOP_INSTRUMENTED_EVENTS_TABLE_REQUEST_ID;
                break;
            }
            case kRPVControllerTableTypeDispatchEvents:
            {
                request_id = ANALYSIS_TOP_DISPATCH_EVENTS_TABLE_REQUEST_ID;
                break;
            }
            case kRPVControllerTableTypeMemoryAllocationEvents:
            {
                request_id = ANALYSIS_TOP_MEMORY_ALLOCATION_EVENTS_TABLE_REQUEST_ID;
                break;
            }
            case kRPVControllerTableTypeMemoryCopyEvents:
            {
                request_id = ANALYSIS_TOP_MEMORY_COPY_EVENTS_TABLE_REQUEST_ID;
                break;
            }
            case kRPVControllerTableTypeSampledEvents:
            {
                request_id = ANALYSIS_TOP_LAUNCH_SAMPLED_TABLE_REQUEST_ID;
                break;
            }
            default:
            {
                spdlog::error("Unsupported table type: {}",
                              static_cast<int>(table_params.m_table_type));
                return false;
            }
        }
    }

    // System tables are mutable controller objects. Keep requests targeting the same
    // table type serialized so one source cannot replace the table metadata while the
    // other source's response is being copied into its view model.
    if(IsTableRequestPending(table_params.m_table_type))
    {
        return false;
    }

    auto it = m_requests.find(request_id);
    // only allow load if a request for a table of this type is not pending
    if(it == m_requests.end())
    {
        // setup arguments for event table request
        rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
        ROCPROFVIS_ASSERT(args != nullptr);
        rocprofvis_result_t   result       = kRocProfVisResultUnknownError;
        rocprofvis_handle_t*  table_handle = nullptr;
        std::vector<uint64_t> filtered_track_ids;
        if(SetupCommonTableArguments(args, table_params))
        {
            // get the table handle. A non-UI client reads through its own so
            // that its rows and the tab's cannot overwrite each other.
            if(table_params.m_client_id != 0)
            {
                table_handle = ClientTableHandle(table_params);
                result       = table_handle ? kRocProfVisResultSuccess
                                            : kRocProfVisResultUnknownError;
            }
            else
            {
                switch(table_params.m_table_type)
                {
                case kRPVControllerTableTypeEvents:
                    result = rocprofvis_controller_get_object(
                        m_trace_controller, kRPVControllerSystemEventTable, 0,
                        &table_handle);
                    break;
                case kRPVControllerTableTypeSamples:
                    result = rocprofvis_controller_get_object(
                        m_trace_controller, kRPVControllerSystemSampleTable, 0,
                        &table_handle);
                    break;
                case kRPVControllerTableTypeInstrumentedEvents:
                    result = rocprofvis_analysis_get_instrumented_events_table(
                        m_trace_controller, &table_handle);
                    break;
                case kRPVControllerTableTypeDispatchEvents:
                    result = rocprofvis_analysis_get_dispatch_events_table(
                        m_trace_controller, &table_handle);
                    break;
                case kRPVControllerTableTypeMemoryAllocationEvents:
                    result = rocprofvis_analysis_get_memory_allocation_events_table(
                        m_trace_controller, &table_handle);
                    break;
                case kRPVControllerTableTypeMemoryCopyEvents:
                    result = rocprofvis_analysis_get_memory_copy_events_table(
                        m_trace_controller, &table_handle);
                    break;
                case kRPVControllerTableTypeSampledEvents:
                    result = rocprofvis_analysis_get_sampled_events_table(
                        m_trace_controller, &table_handle);
                    break;
                default: break;
                }
            }
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            ROCPROFVIS_ASSERT(table_handle);
            for(const auto& track_id : table_params.m_track_ids)
            {
                const TrackInfo* metadata = m_model.GetTimeline().GetTrack(track_id);
                // skip track if id is invalid
                if(!metadata)
                {
                    spdlog::warn("Cannot fetch table, track id {} is invalid", track_id);
                    continue;
                }

                // check if track is an event track
                if((table_params.m_table_type == kRPVControllerTableTypeEvents ||
                    table_params.m_table_type ==
                        kRPVControllerTableTypeInstrumentedEvents ||
                    table_params.m_table_type == kRPVControllerTableTypeDispatchEvents ||
                    table_params.m_table_type ==
                        kRPVControllerTableTypeMemoryAllocationEvents ||
                    table_params.m_table_type ==
                        kRPVControllerTableTypeMemoryCopyEvents ||
                    table_params.m_table_type == kRPVControllerTableTypeSampledEvents) &&
                   metadata->track_type != kRPVControllerTrackTypeEvents)
                {
                    spdlog::warn("Cannot fetch event table, track id {} is not a "
                                 "event track",
                                 track_id);
                    continue;
                }

                // check if track is a sample track
                if(table_params.m_table_type == kRPVControllerTableTypeSamples &&
                   metadata->track_type != kRPVControllerTrackTypeSamples)
                {
                    spdlog::warn("Cannot fetch sample table, track id {} is not an "
                                 "sample track",
                                 track_id);
                    continue;
                }

                // get the track handle
                rocprofvis_handle_t* track_handle = nullptr;
                result                            = rocprofvis_controller_get_object(
                    metadata->graph_handle, kRPVControllerGraphTrack, 0, &track_handle);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                ROCPROFVIS_ASSERT(track_handle != nullptr);

                result = rocprofvis_controller_set_object(
                    args, kRPVControllerTableArgsTracksIndexed, filtered_track_ids.size(),
                    track_handle);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

                filtered_track_ids.push_back(track_id);
                spdlog::debug("Adding track id {} to table request", track_id);
            }
            if(filtered_track_ids.empty())
            {
                spdlog::debug("No valid tracks found for table request, aborting");
                // free the args
                rocprofvis_controller_arguments_free(args);
                return false;
            }
            else
            {
                // set the number of tracks in the request
                result = rocprofvis_controller_set_uint64(
                    args, kRPVControllerTableArgsNumTracks, 0, filtered_track_ids.size());
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            }
        }
        else
        {
            spdlog::error("Failed to setup table common arguments");
            // free the args
            rocprofvis_controller_arguments_free(args);
            return false;
        }
        // prepare to fetch the table
        rocprofvis_controller_array_t*  array  = nullptr;
        rocprofvis_controller_future_t* future = rocprofvis_controller_future_alloc();
        ROCPROFVIS_ASSERT(future != nullptr);
        if(export_to_file)
        {
            if(table_params.m_table_type == kRPVControllerTableTypeInstrumentedEvents ||
               table_params.m_table_type == kRPVControllerTableTypeDispatchEvents ||
               table_params.m_table_type ==
                   kRPVControllerTableTypeMemoryAllocationEvents ||
               table_params.m_table_type == kRPVControllerTableTypeMemoryCopyEvents ||
               table_params.m_table_type == kRPVControllerTableTypeSampledEvents)
            {
                result = rocprofvis_analysis_table_export_csv(
                    m_trace_controller, table_handle, args, future,
                    table_params.m_export_to_file_path.c_str());
            }
            else
            {
                result = rocprofvis_controller_table_export_csv(
                    m_trace_controller, table_handle, args, future,
                    table_params.m_export_to_file_path.c_str());
            }
        }
        else
        {
            array = rocprofvis_controller_array_alloc(0);
            ROCPROFVIS_ASSERT(array != nullptr);
            if(table_params.m_table_type == kRPVControllerTableTypeEvents ||
               table_params.m_table_type == kRPVControllerTableTypeSamples)
            {
                result = rocprofvis_controller_table_fetch_async(
                    m_trace_controller, table_handle, args, future, array);
            }
            else
            {
                result = rocprofvis_analysis_fetch_table(m_trace_controller, table_handle,
                                                         args, future, array);
            }
        }
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        // create the request info
        RequestInfo request_info;
        request_info.request_array      = array;
        request_info.request_future     = future;
        request_info.request_obj_handle = nullptr;
        request_info.request_args       = args;
        request_info.request_id         = request_id;
        request_info.loading_state      = RequestState::kLoading;
        if(export_to_file)
        {
            request_info.request_type = RequestType::kTableExport;
        }
        else
        {
            switch(table_params.m_table_type)
            {
                case kRPVControllerTableTypeEvents:
                {
                    request_info.request_type = RequestType::kFetchTrackEventTable;
                    break;
                }
                case kRPVControllerTableTypeSamples:
                {
                    request_info.request_type = RequestType::kFetchTrackSampleTable;
                    break;
                }
                case kRPVControllerTableTypeInstrumentedEvents:
                {
                    request_info.request_type = RequestType::kFetchAnalysisTopEventsTable;
                    break;
                }
                case kRPVControllerTableTypeDispatchEvents:
                {
                    request_info.request_type =
                        RequestType::kFetchAnalysisTopDispatchEventsTable;
                    break;
                }
                case kRPVControllerTableTypeMemoryAllocationEvents:
                {
                    request_info.request_type =
                        RequestType::kFetchAnalysisTopMemoryAllocationEventsTable;
                    break;
                }
                case kRPVControllerTableTypeMemoryCopyEvents:
                {
                    request_info.request_type =
                        RequestType::kFetchAnalysisTopMemoryCopyEventsTable;
                    break;
                }
                case kRPVControllerTableTypeSampledEvents:
                {
                    request_info.request_type =
                        RequestType::kFetchAnalysisTopLaunchSampleEventsTable;
                    break;
                }
            }
        }

        auto params         = std::make_shared<TrackTableRequestParams>(table_params);
        params->m_track_ids = std::move(filtered_track_ids);
        request_info.custom_params = params;

        m_requests.emplace(request_id, request_info);

        if(export_to_file)
        {
            spdlog::debug("Exporting table data");
        }
        else
        {
            switch(table_params.m_table_type)
            {
                case kRPVControllerTableTypeEvents:
                {
                    spdlog::debug("Fetching event table data");
                    break;
                }
                case kRPVControllerTableTypeSamples:
                {
                    spdlog::debug("Fetching sample table data");
                    break;
                }
                case kRPVControllerTableTypeInstrumentedEvents:
                {
                    spdlog::debug("Fetching analysis top events table data");
                    break;
                }
                case kRPVControllerTableTypeDispatchEvents:
                {
                    spdlog::debug("Fetching analysis top dispatch events table data");
                    break;
                }
                case kRPVControllerTableTypeMemoryAllocationEvents:
                {
                    spdlog::debug(
                        "Fetching analysis top memory allocation events table data");
                    break;
                }
                case kRPVControllerTableTypeMemoryCopyEvents:
                {
                    spdlog::debug("Fetching analysis top memory copy events table data");
                    break;
                }
                case kRPVControllerTableTypeSampledEvents:
                {
                    spdlog::debug(
                        "Fetching analysis top launch sample events table data");
                    break;
                }
            }
        }

        return true;
    }
    else
    {
        // request for item already exists
        spdlog::debug("Request for this table, type {}, is already pending",
                      static_cast<uint64_t>(table_params.m_table_type));
        return false;
    }
}

bool
DataProvider::FetchEventSearch(const EventSearchRequestParams& table_params)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::warn("Cannot fetch, provider not ready or error, state: {}",
                     static_cast<int>(m_state));
        return false;
    }

    bool     export_to_file = !table_params.m_export_to_file_path.empty();
    uint64_t request_id;
    if(export_to_file)
    {
        request_id = TABLE_EXPORT_REQUEST_ID;
    }
    else if(table_params.m_client_id != 0)
    {
        request_id = ClientTableRequestId(table_params);
    }
    else
    {
        switch(table_params.m_table_type)
        {
            case kRPVControllerTableTypeSearchResults:
            {
                request_id = EVENT_SEARCH_REQUEST_ID;
                break;
            }
            case kRPVControllerTableTypeSummaryKernelInstances:
            {
                request_id = SUMMARY_KERNEL_INSTANCE_TABLE_REQUEST_ID;
                break;
            }
            case kRPVControllerTableTypeSummaryMemoryInstances:
            {
                request_id = SUMMARY_MEMORY_INSTANCE_TABLE_REQUEST_ID;
                break;
            }
            case kRPVControllerTableTypeSummaryThreadInstances:
            {
                request_id = SUMMARY_THREAD_INSTANCE_TABLE_REQUEST_ID;
                break;
            }
            default:
            {
                spdlog::error("Unsupported table type: {}",
                              static_cast<int>(table_params.m_table_type));
                return false;
            }
        }
    }

    auto it = m_requests.find(request_id);
    // only allow load if a request for a table of this type is not pending
    if(it == m_requests.end())
    {
        // setup arguments for event table request
        rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
        ROCPROFVIS_ASSERT(args != nullptr);
        rocprofvis_result_t  result       = kRocProfVisResultUnknownError;
        rocprofvis_handle_t* table_handle = nullptr;
        std::vector<rocprofvis_dm_event_operation_t> filtered_op_types;
        if(SetupCommonTableArguments(args, table_params))
        {
            // get the table handle. A non-UI client reads through its own so
            // that its rows and the tab's cannot overwrite each other.
            if(table_params.m_client_id != 0)
            {
                table_handle = ClientTableHandle(table_params);
                result       = table_handle ? kRocProfVisResultSuccess
                                            : kRocProfVisResultUnknownError;
            }
            else if(table_params.m_table_type == kRPVControllerTableTypeSearchResults)
            {
                result = rocprofvis_controller_get_object(
                    m_trace_controller, kRPVControllerSystemSearchResultsTable, 0,
                    &table_handle);
            }
            else if(table_params.m_table_type ==
                    kRPVControllerTableTypeSummaryMemoryInstances)
            {
                result = rocprofvis_analysis_get_summary_memory_instance_table(
                    m_trace_controller, &table_handle);
            }
            else if(table_params.m_table_type ==
                    kRPVControllerTableTypeSummaryThreadInstances)
            {
                result = rocprofvis_analysis_get_summary_thread_instance_table(
                    m_trace_controller, &table_handle);
            }
            else
            {
                result = rocprofvis_analysis_get_summary_kernel_instance_table(
                    m_trace_controller, &table_handle);
            }
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            ROCPROFVIS_ASSERT(table_handle);
            for(const rocprofvis_dm_event_operation_t& op : table_params.m_op_types)
            {
                result = rocprofvis_controller_set_uint64(
                    args, kRPVControllerTableArgsOpTypesIndexed, filtered_op_types.size(),
                    op);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                filtered_op_types.push_back(op);
            }

            // set the number of op types in the request
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerTableArgsNumOpTypes, 0, filtered_op_types.size());
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            // set the number of string filters in request
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerTableArgsNumStringTableFilters, 0,
                table_params.m_string_table_filters.size());
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            // set the string filters in request
            for(int i = 0; i < table_params.m_string_table_filters.size(); i++)
            {
                result = rocprofvis_controller_set_string(
                    args, kRPVControllerTableArgsStringTableFiltersIndexed, i,
                    table_params.m_string_table_filters[i].data());
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            }

            // set matching behavior in request...
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerTableArgsStringTableFiltersIncludeSubstrings, 0,
                table_params.m_include_substrings ? 1 : 0);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerTableArgsStringTableFiltersIncludeCategory, 0,
                table_params.m_include_category ? 1 : 0);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerTableArgsStringTableFiltersPartialMatching, 0,
                table_params.m_partial_matching ? 1 : 0);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        }
        else
        {
            spdlog::error("Failed to setup table common arguments");
            // free the args
            rocprofvis_controller_arguments_free(args);
            return false;
        }
        // prepare to fetch the table
        rocprofvis_controller_array_t*  array  = nullptr;
        rocprofvis_controller_future_t* future = rocprofvis_controller_future_alloc();
        ROCPROFVIS_ASSERT(future != nullptr);
        if(export_to_file)
        {
            result = rocprofvis_controller_table_export_csv(
                m_trace_controller, table_handle, args, future,
                table_params.m_export_to_file_path.c_str());
        }
        else
        {
            array = rocprofvis_controller_array_alloc(0);
            ROCPROFVIS_ASSERT(array != nullptr);
            result = rocprofvis_controller_table_fetch_async(
                m_trace_controller, table_handle, args, future, array);
        }
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        // create the request info
        RequestInfo request_info;
        request_info.request_array      = array;
        request_info.request_future     = future;
        request_info.request_obj_handle = nullptr;
        request_info.request_args       = args;
        request_info.request_id         = request_id;
        request_info.loading_state      = RequestState::kLoading;
        if(export_to_file)
        {
            request_info.request_type = RequestType::kTableExport;
        }
        else if(table_params.m_table_type == kRPVControllerTableTypeSearchResults)
        {
            request_info.request_type = RequestType::kFetchEventSearchTable;
        }
        else if(table_params.m_table_type ==
                kRPVControllerTableTypeSummaryMemoryInstances)
        {
            request_info.request_type = RequestType::kFetchSummaryMemoryInstanceTable;
        }
        else if(table_params.m_table_type ==
                kRPVControllerTableTypeSummaryThreadInstances)
        {
            request_info.request_type = RequestType::kFetchSummaryThreadInstanceTable;
        }
        else
        {
            request_info.request_type = RequestType::kFetchSummaryKernelInstanceTable;
        }

        auto params        = std::make_shared<EventSearchRequestParams>(table_params);
        params->m_op_types = std::move(filtered_op_types);
        request_info.custom_params = params;

        m_requests.emplace(request_id, request_info);

        if(export_to_file)
        {
            spdlog::debug("Exporting table data");
        }
        else if(table_params.m_table_type == kRPVControllerTableTypeSearchResults)
        {
            spdlog::debug("Fetching search table data");
        }
        else
        {
            spdlog::debug("Fetching summary table data");
        }
        return true;
    }
    else
    {
        // request for item already exists
        spdlog::debug("Request for this table, type {}, is already pending",
                      static_cast<uint64_t>(table_params.m_table_type));
        return false;
    }
}

bool
DataProvider::FetchSummary()
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::warn("Cannot fetch, provider not ready or error, state: {}",
                     static_cast<int>(m_state));
        return false;
    }
    auto it = m_requests.find(SUMMARY_REQUEST_ID);
    if(it == m_requests.end())
    {
        rocprofvis_result_t                result = kRocProfVisResultUnknownError;
        rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
        ROCPROFVIS_ASSERT(args != nullptr);
        result = rocprofvis_controller_set_double(
            args, kRPVAnalysisSummaryArgsStartTimestamp, 0,
            m_model.GetTimeline().GetStartTime());
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        result = rocprofvis_controller_set_double(
            args, kRPVAnalysisSummaryArgsEndTimestamp, 0,
            m_model.GetTimeline().GetEndTime());
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        rocprofvis_controller_summary_metrics_t* metrics =
            rocprofvis_controller_summary_metrics_alloc();
        ROCPROFVIS_ASSERT(metrics);
        rocprofvis_controller_future_t* future = rocprofvis_controller_future_alloc();
        ROCPROFVIS_ASSERT(future);
        result = rocprofvis_analysis_fetch_summary(m_trace_controller, args, future, metrics);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        m_requests.emplace(SUMMARY_REQUEST_ID,
                           RequestInfo{ SUMMARY_REQUEST_ID, future, nullptr, metrics,
                                        args, RequestState::kLoading,
                                        RequestType::kFetchSummary });
        spdlog::debug("Fetching summary data");
        return true;
    }
    else
    {
        spdlog::debug("Request for summary is already pending");
        return false;
    }
}

bool
DataProvider::FetchAnalysisTrackStatistics(
    const AnalysisTrackStatisticsRequestParams& params)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::warn("Cannot fetch, provider not ready or error, state: {}",
                     static_cast<int>(m_state));
        return false;
    }
    else
    {
        uint64_t request_id = RequestIdBuilder::MakeTrackDataRequestId(
            static_cast<uint32_t>(params.m_track_id), 0, 0,
            RequestType::kFetchAnalysisTrackStatistics);
        auto it = m_requests.find(request_id);
        if(it != m_requests.end())
        {
            spdlog::debug("Track statistics request for track {} is already pending",
                          params.m_track_id);
            return false;
        }
        else
        {
            const TrackInfo* metadata = m_model.GetTimeline().GetTrack(params.m_track_id);
            ROCPROFVIS_ASSERT(metadata);
            rocprofvis_controller_track_t* track_handle = nullptr;
            rocprofvis_result_t            result = rocprofvis_controller_get_object(
                metadata->graph_handle, kRPVControllerGraphTrack, 0, &track_handle);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && track_handle);
            rocprofvis_controller_future_t* future = rocprofvis_controller_future_alloc();
            ROCPROFVIS_ASSERT(future);
            std::shared_ptr<AnalysisTrackStatisticsRequestParams> stored_params =
                std::make_shared<AnalysisTrackStatisticsRequestParams>(params);
            m_requests.emplace(request_id,
                               RequestInfo{ request_id, future, nullptr, nullptr, nullptr,
                                            RequestState::kLoading,
                                            RequestType::kFetchAnalysisTrackStatistics,
                                            stored_params });
            switch(metadata->topology.type)
            {
                case TrackInfo::TrackType::Queue:
                {
                    result = rocprofvis_analysis_fetch_queue_utilization(
                        m_trace_controller, track_handle, stored_params->m_start_ts,
                        stored_params->m_end_ts, future,
                        &stored_params->m_output.queue_util);
                    break;
                }
                case TrackInfo::TrackType::Counter:
                {
                    result = rocprofvis_analysis_fetch_counter_statistics(
                        m_trace_controller, track_handle, stored_params->m_start_ts,
                        stored_params->m_end_ts, future,
                        &stored_params->m_output.counter_stats);
                    break;
                }
                default:
                {
                    result = kRocProfVisResultNotSupported;
                    break;
                }
            }

            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            spdlog::debug("Fetching track statistics for track {}",
                          stored_params->m_track_id);
            return true;
        }
    }
}

bool
DataProvider::IsRequestPending(uint64_t request_id) const
{
    auto it = m_requests.find(request_id);
    if(it != m_requests.end())
    {
        return true;
    }
    return false;
}

bool
DataProvider::IsTableRequestPending(rocprofvis_controller_table_type_t table_type) const
{
    for(const std::pair<const int64_t, RequestInfo>& item : m_requests)
    {
        std::shared_ptr<TableRequestParams> params =
            std::dynamic_pointer_cast<TableRequestParams>(item.second.custom_params);
        if(params && params->m_table_type == table_type)
        {
            return true;
        }
    }
    return false;
}


bool
DataProvider::CancelRequest(uint64_t request_id)
{
    // Discard any queued replacement so it is not submitted after the active
    // future completes — otherwise a stale selection can be re-launched.
    m_pc_sampling_replacements.erase(request_id);

    auto it = m_requests.find(request_id);
    if(it != m_requests.end())
    {
        spdlog::debug("Cancelling request id: {}", request_id);
        RequestInfo& request_info = it->second;
        rocprofvis_result_t result =
            rocprofvis_controller_future_cancel(request_info.request_future);
        if(result == kRocProfVisResultSuccess)
        {
            return true;
        }
        else
        {
            spdlog::debug("Failed to cancel request id: {}, result: {}", request_id,
                          static_cast<int>(result));
        }
    }
    else
    {
        spdlog::debug("Cannot cancel request, invalid id: {}", request_id);
    }
    return false;
}

void
DataProvider::HandleRequests()
{
    if(m_requests.size() > 0)
    {
        for(auto it = m_requests.begin(); it != m_requests.end();)
        {
            RequestInfo&        req = it->second;
            rocprofvis_result_t result =
                rocprofvis_controller_future_wait(req.request_future, 0);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess ||
                              result == kRocProfVisResultTimeout);
            UpdateRequestProgress(req);
            // the response is ready
            if(result == kRocProfVisResultSuccess)
            {
                req.loading_state = RequestState::kReady;
                req.response_code = kRocProfVisResultSuccess;
                result            = rocprofvis_controller_get_uint64(req.request_future,
                                                                     kRPVControllerFutureResult, 0,
                                                                     &req.response_code);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                GetString(req.request_future, kRPVControllerFutureLastErrorMessage, 0,
                          req.error_message);

                rocprofvis_controller_future_free(req.request_future);
                req.request_future = nullptr;
                const uint64_t    erased_id   = req.request_id;
                const RequestType erased_type = req.request_type;
                // Keep the replacement marker visible while processing so a
                // superseded PC sampling completion cannot update the model or UI.
                ProcessRequest(req);
                // remove request from processing container
                it = m_requests.erase(it);
                // If a PC sampling replacement was queued while this layer was
                // in-flight, submit it now that the slot is free.
                if(erased_type == RequestType::kFetchPcSampling)
                {
                    auto replacement = m_pc_sampling_replacements.find(erased_id);
                    if(replacement != m_pc_sampling_replacements.end())
                    {
                        PcSamplingRequestParams pending = std::move(replacement->second);
                        m_pc_sampling_replacements.erase(replacement);
                        if(!FetchPcSampling(pending) && m_pc_sampling_fetch_callback)
                        {
                            m_pc_sampling_fetch_callback(
                                m_model.GetTraceFilePath(), pending.m_layer,
                                pending.m_kernel_id, pending.m_source_file_uuid,
                                pending.m_generation, pending.m_request_token,
                                kRocProfVisResultUnknownError);
                        }
                    }
                }
            }
            else
            {
                ++it;
            }
        }
    }
}

void
DataProvider::UpdateRequestProgress(RequestInfo& req)
{
    uint64_t percentage = 0;
    switch(req.request_type)
    {
        case RequestType::kSaveTrimmedTrace:
        case RequestType::kTableExport:
        case RequestType::kExecuteScript:
        case RequestType::kFetchSummary:
        {
            if(m_request_progress_callback && req.request_future &&
               kRocProfVisResultSuccess == rocprofvis_controller_get_uint64(
                                               req.request_future,
                                               kRPVControllerFutureProgressPercentage, 0,
                                               &percentage))
            {
                if(percentage != req.request_progress)
                {
                    req.request_progress = percentage;
                    m_request_progress_callback(
                        req, percentage,
                        GetString(req.request_future, kRPVControllerFutureProgressMessage,
                                  0));
                }
            }
            break;
        }
        case RequestType::kFetchSystemTrace:
        case RequestType::kFetchComputeTrace:
        {
            if(req.request_future &&
               kRocProfVisResultSuccess == rocprofvis_controller_get_uint64(
                                               req.request_future,
                                               kRPVControllerFutureProgressPercentage, 0,
                                               &percentage))
            {
                if(percentage != m_progress_percent)
                {
                    GetString(req.request_future, kRPVControllerFutureProgressMessage, 0,
                              m_progress_mesage);
                }
                m_progress_percent = percentage;
            }
            break;
        }
    }
}

void
DataProvider::ProcessEventCallStackRequest(RequestInfo& req)
{
    if(!req.request_array)
    {
        spdlog::error("Call stack request array is null");
        return;
    }

    uint64_t            prop_count = 0;
    rocprofvis_result_t result     = rocprofvis_controller_get_uint64(
        req.request_array, kRPVControllerArrayNumEntries, 0, &prop_count);
    if(result != kRocProfVisResultSuccess)
    {
        spdlog::error("Failed to get call stack array entry count, result: {}",
                      static_cast<int>(result));
        rocprofvis_controller_array_free(req.request_array);
        return;
    }

    spdlog::debug("Event {} has {} call stack properties", req.request_id, prop_count);

    std::shared_ptr<EventRequestParams> event_params =
        std::dynamic_pointer_cast<EventRequestParams>(req.custom_params);
    if(event_params && req.response_code == kRocProfVisResultSuccess)
    {
        EventInfo* event_info = const_cast<EventInfo*>(
            m_model.GetEvents().GetEvent(event_params->m_event_id));
        if(event_info)
        {
            event_info->call_stack_info.clear();
            event_info->call_stack_info.resize(prop_count);

            // TODO: have the controller emit the full TraceEventId per
            // call stack frame (currently only the region_id is provided via
            // kRPVControllerCallstackRegionId) so this synthesis can go away.
            const TraceEventId owner_id = event_info->basic_info.id;

            for(uint64_t i = 0; i < prop_count; i++)
            {
                rocprofvis_handle_t* callstack_handle = nullptr;
                result = rocprofvis_controller_get_object(req.request_array,
                                                          kRPVControllerArrayEntryIndexed,
                                                          i, &callstack_handle);
                if(result != kRocProfVisResultSuccess || !callstack_handle)
                {
                    spdlog::warn("Failed to get call stack handle for entry {}", i);
                    continue;
                }

                CallStackData& frame = event_info->call_stack_info[i];
                frame.file =
                    GetString(callstack_handle, kRPVControllerCallstackFile, i);
                frame.pc =
                    GetString(callstack_handle, kRPVControllerCallstackPc, i);
                frame.name =
                    GetString(callstack_handle, kRPVControllerCallstackName, i);
                frame.address =
                    GetString(callstack_handle, kRPVControllerCallstackLineAddress, i);

                uint64_t region_id = 0;
                if(rocprofvis_controller_get_uint64(callstack_handle,
                                                    kRPVControllerCallstackRegionId, i,
                                                    &region_id) == kRocProfVisResultSuccess)
                {
                    frame.id.bitfield.event_id   = region_id;
                    frame.id.bitfield.event_op   = owner_id.bitfield.event_op;
                    frame.id.bitfield.event_node = owner_id.bitfield.event_node;
                }

                const uint64_t uuid = frame.id.uuid;
                spdlog::debug(
                    "Call stack entry {}: file: {}, pc: {}, name: {}, address: {}, "
                    "region_id: {}, uuid: {}",
                    i, frame.file, frame.pc, frame.name, frame.address,
                    region_id, uuid);
            }
        }
    }

    rocprofvis_controller_array_free(req.request_array);
    req.request_array = nullptr;
}

void
DataProvider::ProcessEventExtendedRequest(RequestInfo& req)
{
    if(!req.request_array)
    {
        spdlog::error("Event extended data request array is null");
        return;
    }

    uint64_t            prop_count = 0;
    rocprofvis_result_t result     = rocprofvis_controller_get_uint64(
        req.request_array, kRPVControllerArrayNumEntries, 0, &prop_count);
    if(result != kRocProfVisResultSuccess)
    {
        spdlog::error("Failed to get extended data array entry count, result: {}",
                      static_cast<int>(result));
        rocprofvis_controller_array_free(req.request_array);
        return;
    }

    std::shared_ptr<EventRequestParams> event_params =
        std::dynamic_pointer_cast<EventRequestParams>(req.custom_params);

    uint64_t event_id = event_params ? event_params->m_event_id : INVALID_UINT64_INDEX;
    bool success = false;
    if(event_params && req.response_code == kRocProfVisResultSuccess &&
       m_model.GetEvents().EventCount() > 0)
    {
        EventInfo* event_info = m_model.GetEvents().GetEvent(event_params->m_event_id);
        if(event_info)
        {
            event_info->ext_info.clear();
            event_info->args.clear();

            for(uint64_t j = 0; j < prop_count; j++)
            {
                rocprofvis_handle_t* ext_data_handle = nullptr;
                result = rocprofvis_controller_get_object(req.request_array,
                                                          kRPVControllerArrayEntryIndexed,
                                                          j, &ext_data_handle);
                if(result != kRocProfVisResultSuccess || !ext_data_handle)
                {
                    spdlog::warn("Failed to get extended data handle for entry {}", j);
                    continue;
                }

                uint64_t data_type = 0;  // rocprofvis_controller_primitive_type_t
                uint64_t data_enum = 0;  // rocprofvis_event_data_category_enum_t
                result = rocprofvis_controller_get_uint64(ext_data_handle,
                                                          kRPVControllerExtDataType, 0,
                                                          (uint64_t*) &data_type);
                result = rocprofvis_controller_get_uint64(
                    ext_data_handle, kRPVControllerExtDataCategoryEnum, 0,
                    (uint64_t*) &data_enum);
                if(result != kRocProfVisResultSuccess)
                {
                    spdlog::warn("Failed to get extended data category for entry {}", j);
                    continue;
                }

                // skip this item if it is argument data, it will be handled below
                if(data_enum != kRocProfVisEventArgumentData)
                {
                    EventExtData& ext_data = event_info->ext_info.emplace_back();
                    ext_data.category =
                        GetString(ext_data_handle, kRPVControllerExtDataCategory, 0);
                    ext_data.name =
                        GetString(ext_data_handle, kRPVControllerExtDataName, 0);
                    ext_data.value =
                        GetString(ext_data_handle, kRPVControllerExtDataValue, 0);
                    ext_data.category_enum = data_enum;
                }

                // For debugging purposes, append data type and enum to value to see what
                // they are
                // {
                //     event_info->ext_info[j].value += " (" + std::to_string(data_type) +
                //     ","
                //     +
                //                                     std::to_string(data_enum) + ")";
                // }

                // populate basic info section
                switch(data_enum)
                {
                    case kRocProfVisEventEssentialDataName:
                        event_info->basic_info.name = event_info->ext_info.back().value;
                        break;
                    case kRocProfVisEventEssentialDataStart:
                    {
                        uint64_t tmp_val = 0;
                        ROCPROFVIS_ASSERT(data_type == kRPVControllerPrimitiveTypeUInt64);
                        result = rocprofvis_controller_get_uint64(
                            ext_data_handle, kRPVControllerExtDataValue, 0, &tmp_val);
                        if(result == kRocProfVisResultSuccess)
                        {
                            event_info->basic_info.start_ts =
                                static_cast<double>(tmp_val);
                        }
                    }
                    break;
                    case kRocProfVisEventEssentialDataDuration:
                    {
                        uint64_t tmp_val = 0;
                        ROCPROFVIS_ASSERT(data_type == kRPVControllerPrimitiveTypeUInt64);
                        result = rocprofvis_controller_get_uint64(
                            ext_data_handle, kRPVControllerExtDataValue, 0, &tmp_val);
                        if(result == kRocProfVisResultSuccess)
                        {
                            event_info->basic_info.duration =
                                static_cast<double>(tmp_val);
                        }
                    }
                    break;
                    case kRocProfVisEventEssentialDataLevel:
                    {
                        uint64_t tmp_val = 0;
                        ROCPROFVIS_ASSERT(data_type == kRPVControllerPrimitiveTypeUInt64);
                        result = rocprofvis_controller_get_uint64(
                            ext_data_handle, kRPVControllerExtDataValue, 0, &tmp_val);
                        if(result == kRocProfVisResultSuccess)
                        {
                            event_info->basic_info.level =
                                static_cast<uint32_t>(tmp_val);
                        }
                    }
                    break;
                    case kRocProfVisEventEssentialDataStreamLevel:
                    {
                        uint64_t tmp_val = 0;
                        ROCPROFVIS_ASSERT(data_type == kRPVControllerPrimitiveTypeUInt64);
                        result = rocprofvis_controller_get_uint64(
                            ext_data_handle, kRPVControllerExtDataValue, 0, &tmp_val);
                        if(result == kRocProfVisResultSuccess)
                        {
                            event_info->basic_info.stream_level =
                                static_cast<uint32_t>(tmp_val);
                        }
                    }
                    break;
                    case kRocProfVisEventEssentialDataTrack:
                    {
                        uint64_t tmp_val = 0;
                        ROCPROFVIS_ASSERT(data_type == kRPVControllerPrimitiveTypeUInt64);
                        result = rocprofvis_controller_get_uint64(
                            ext_data_handle, kRPVControllerExtDataValue, 0, &tmp_val);
                        if(result == kRocProfVisResultSuccess)
                        {
                            event_info->track_id =
                                static_cast<uint64_t>(tmp_val);
                        }
                    }
                    break;
                    case kRocProfVisEventArgumentData:
                    {
                        // read argument data
                        EventArg& arg     = event_info->args.emplace_back();
                        uint64_t  tmp_val = 0;

                        result = rocprofvis_controller_get_uint64(
                            ext_data_handle, kRPVControllerEventArgumentPosition, 0,
                            &tmp_val);
                        if(result != kRocProfVisResultSuccess)
                        {
                            spdlog::debug("Failed to get argument position for event {}, "
                                         "argument index {}",
                                         event_params->m_event_id, j);
                        }
                        arg.position = static_cast<uint16_t>(tmp_val);

                        result = GetString(ext_data_handle, kRPVControllerExtDataName, 0, arg.name);
                        if(result != kRocProfVisResultSuccess)
                        {
                            spdlog::debug("Failed to get argument name for event {}, "
                                         "argument index {}",
                                         event_params->m_event_id, j);
                        }

                        result = GetString(ext_data_handle, kRPVControllerExtDataValue, 0, arg.value);
                        if(result != kRocProfVisResultSuccess)
                        {
                            spdlog::debug("Failed to get argument value for event {}, "
                                         "argument index {}",
                                         event_params->m_event_id, j);
                        }

                        result = GetString(ext_data_handle, kRPVControllerEventArgumentType, 0, arg.data_type);
                        if(result != kRocProfVisResultSuccess)
                        {
                            spdlog::debug("Failed to get argument data type for event {}, "
                                         "argument index {}",
                                         event_params->m_event_id, j);
                        }

                    }
                    break;

                    default: break;
                }
            }

            success = true;
        }
    }

    rocprofvis_controller_array_free(req.request_array);
    req.request_array = nullptr;

    // call callback indicating that event is ready
    if(m_event_data_ready_callback)
    {
        m_event_data_ready_callback(event_id, m_model.GetTraceFilePath(), success);
    }
}

void
DataProvider::ProcessEventFlowDetailsRequest(RequestInfo& req)
{
    if(!req.request_array)
    {
        spdlog::error("Event flow details request array is null");
        return;
    }

    uint64_t            prop_count = 0;
    rocprofvis_result_t result     = rocprofvis_controller_get_uint64(
        req.request_array, kRPVControllerArrayNumEntries, 0, &prop_count);
    if(result != kRocProfVisResultSuccess)
    {
        spdlog::error("Failed to get flow details array entry count, result: {}",
                      static_cast<int>(result));
        rocprofvis_controller_array_free(req.request_array);
        return;
    }

    std::shared_ptr<EventRequestParams> event_params =
        std::dynamic_pointer_cast<EventRequestParams>(req.custom_params);

    if(event_params && req.response_code == kRocProfVisResultSuccess)
    {
        EventInfo* event_info = m_model.GetEvents().GetEvent(event_params->m_event_id);
        if(event_info)
        {
            event_info->flow_info.clear();
            event_info->flow_info.resize(prop_count);

            for(uint64_t j = 0; j < prop_count; j++)
            {
                rocprofvis_handle_t* flow_control_handle = nullptr;
                result = rocprofvis_controller_get_object(req.request_array,
                                                          kRPVControllerArrayEntryIndexed,
                                                          j, &flow_control_handle);
                if(result != kRocProfVisResultSuccess || !flow_control_handle)
                {
                    spdlog::warn("Failed to get flow control handle for entry {}", j);
                    continue;
                }

                uint64_t data = 0;
                result        = rocprofvis_controller_get_uint64(
                    flow_control_handle, kRPVControllerFlowControltId, 0, &data);
                if(result == kRocProfVisResultSuccess)
                {
                    event_info->flow_info[j].id.uuid = data;
                }

                data   = 0;
                result = rocprofvis_controller_get_uint64(
                    flow_control_handle, kRPVControllerFlowControlTimestamp, 0, &data);
                if(result == kRocProfVisResultSuccess)
                {
                    event_info->flow_info[j].start_timestamp = data;
                }

                data   = 0;
                result = rocprofvis_controller_get_uint64(
                    flow_control_handle, kRPVControllerFlowControlEndTimestamp, 0, &data);
                if(result == kRocProfVisResultSuccess)
                {
                    event_info->flow_info[j].end_timestamp = data;
                }

                data   = 0;
                result = rocprofvis_controller_get_uint64(
                    flow_control_handle, kRPVControllerFlowControlTrackId, 0, &data);
                if(result == kRocProfVisResultSuccess)
                {
                    event_info->flow_info[j].track_id = data;
                }

                data   = 0;
                result = rocprofvis_controller_get_uint64(
                    flow_control_handle, kRPVControllerFlowControlDirection, 0, &data);
                if(result == kRocProfVisResultSuccess)
                {
                    event_info->flow_info[j].direction = data;
                }

                data   = 0;
                result = rocprofvis_controller_get_uint64(
                    flow_control_handle, kRPVControllerFlowControlLevel, 0, &data);
                if(result == kRocProfVisResultSuccess)
                {
                    event_info->flow_info[j].level = data;
                }

                event_info->flow_info[j].name =
                    GetString(flow_control_handle, kRPVControllerFlowControlName, 0);
            }

            // Add the event itself as part of the flow and sort by timestamp
            if(prop_count > 0)
            {
                // TODO: basic info might not be ready yet as some fields may
                // come from extended data, need to ensure that is handled properly
                EventFlowData flow;
                flow.direction       = 0;  // TODO: fix direction for RPD traces
                flow.id              = event_info->basic_info.id;
                flow.level           = event_info->basic_info.level;
                flow.name            = event_info->basic_info.name;
                flow.start_timestamp = static_cast<uint64_t>(
                    event_info->basic_info.start_ts);
                flow.track_id      = event_info->track_id;
                flow.end_timestamp = static_cast<uint64_t>(
                    event_info->basic_info.start_ts +
                    event_info->basic_info.duration);
                event_info->flow_info.push_back(flow);

                std::sort(event_info->flow_info.begin(), event_info->flow_info.end(),
                          [](const EventFlowData& a, const EventFlowData& b) {
                              return a.start_timestamp < b.start_timestamp;
                          });
            }
        }
    }

    rocprofvis_controller_array_free(req.request_array);
    req.request_array = nullptr;
}

void
DataProvider::ProcessRequest(RequestInfo& req)
{
    switch(req.request_type)
    {
        case RequestType::kFetchGraph:
        {
            ProcessGraphRequest(req);
            break;
        }
        case RequestType::kFetchTrack:
        {
            ProcessTrackRequest(req);
            break;
        }
        case RequestType::kFetchEventExtendedData:
        {
            ProcessEventExtendedRequest(req);
            break;
        }
        case RequestType::kFetchEventCallStack:
        {
            ProcessEventCallStackRequest(req);
            break;
        }
        case RequestType::kFetchEventFlowDetails:
        {
            ProcessEventFlowDetailsRequest(req);
            break;
        }
        case RequestType::kFetchTrackEventTable:
        case RequestType::kFetchTrackSampleTable:
        case RequestType::kFetchEventSearchTable:
        case RequestType::kFetchSummaryKernelInstanceTable:
        case RequestType::kFetchSummaryMemoryInstanceTable:
        case RequestType::kFetchSummaryThreadInstanceTable:
        case RequestType::kFetchAnalysisTopEventsTable:
        case RequestType::kFetchAnalysisTopDispatchEventsTable:
        case RequestType::kFetchAnalysisTopMemoryAllocationEventsTable:
        case RequestType::kFetchAnalysisTopMemoryCopyEventsTable:
        case RequestType::kFetchAnalysisTopLaunchSampleEventsTable:
        {
            spdlog::debug("Processing table data {}", req.request_id);
            ProcessTableRequest(req);
            break;
        }
        case RequestType::kTableExport:
        {
            ProcessTableExportRequest(req);
            break;
        }
        case RequestType::kSaveTrimmedTrace:
        {
            ProcessSaveTrimmedTraceRequest(req);
            break;
        }
#ifdef ROCPROFVIS_ENABLE_SCRIPTING
        case RequestType::kExecuteScript:
        {
            ProcessExecuteScriptRequest(req);
            break;
        }
#endif
        case RequestType::kCleanupDatabase:
        {
            ProcessCleanupDatabaseRequest(req);
            break;
        }
        case RequestType::kFetchSystemTrace:
        {
            ProcessLoadSystemTrace(req);
            break;
        }
        case RequestType::kFetchSummary:
        {
            ProcessSummaryRequest(req);
            break;
        }
        case RequestType::kFetchAnalysisTrackStatistics:
        {
            ProcessAnalysisTrackStatisticsRequest(req);
            break;
        }
        case RequestType::kFetchComputeTrace:
        {
            ProcessLoadComputeTrace(req);
            break;
        }
        case RequestType::kFetchMetrics:
        {
            ProcessMetricsRequest(req);
            break;
        }
        case RequestType::kFetchMetricPivotTable:
        {
            ProcessMetricPivotTable(req);
            break;
        }
        case RequestType::kFetchPcSampling:
        {
            ProcessPcSamplingRequest(req);
            break;
        }
        case RequestType::kFetchWorkloadSourceSampling:
        {
            ProcessWorkloadSourceSamplingRequest(req);
            break;
        }
        default:
        {
            spdlog::debug("Unknown request type {}", static_cast<int>(req.request_type));
            return;
        }
    }
}

void
DataProvider::ProcessSaveTrimmedTraceRequest(RequestInfo& req)
{
    spdlog::debug("Save trimmed trace request complete with result: {}",
                  req.response_code);

    // call the trim complete callback
    if(m_save_trace_callback)
    {
        m_save_trace_callback(req.response_code == kRocProfVisResultSuccess);
    }
}

void
DataProvider::ProcessCleanupDatabaseRequest(RequestInfo& req)
{
    spdlog::debug("Database cleanup request complete with result: {}",
                  req.response_code);

    if(m_cleanup_database_callback)
    {
        m_cleanup_database_callback(req.response_code == kRocProfVisResultSuccess);
    }
}

void
DataProvider::ProcessSummaryRequest(RequestInfo& req)
{
    const bool succeeded = req.response_code == kRocProfVisResultSuccess;
    if(req.request_args)
    {
        rocprofvis_controller_arguments_free(req.request_args);
        req.request_args = nullptr;
    }
    if(req.request_obj_handle)
    {
        rocprofvis_controller_summary_metrics_t* metrics_handle = req.request_obj_handle;
        if(succeeded)
        {
            m_model.GetSummary().Clear();
            m_model.GetSummary().SetRevision(m_model.GetTopology().GetRevision());
            std::vector<size_t> scratch;
            CreateSummaryData(metrics_handle, scratch);
            m_model.GetSummary().UpdateValueStrings();
        }
        else if(req.response_code == kRocProfVisResultCancelled)
        {
            spdlog::debug("Summary request cancelled");
        }
        else
        {
            spdlog::warn("Summary request failed with code {}", req.response_code);
        }
        rocprofvis_controller_summary_metric_free(metrics_handle);
        req.request_obj_handle = nullptr;
    }
    if(m_summary_data_ready_callback)
    {
        m_summary_data_ready_callback(succeeded);
    }
}

void
DataProvider::ProcessAnalysisTrackStatisticsRequest(RequestInfo& req)
{
    std::shared_ptr<AnalysisTrackStatisticsRequestParams> params =
        std::dynamic_pointer_cast<AnalysisTrackStatisticsRequestParams>(
            req.custom_params);
    if(!params)
    {
        spdlog::error("Track statistics params missing or invalid");
    }
    else if(req.response_code != kRocProfVisResultSuccess)
    {
        spdlog::warn("Track statistics request for track {} failed with code {}",
                      params->m_track_id, req.response_code);
    }
    else
    {
        const TrackInfo* metadata = m_model.GetTimeline().GetTrack(params->m_track_id);
        ROCPROFVIS_ASSERT(metadata);
        switch(metadata->topology.type)
        {
            case TrackInfo::TrackType::Queue:
            {
                m_model.GetAnalysis().SetQueueUtilization(params->m_track_id,
                                                          params->m_output.queue_util);
                break;
            }
            case TrackInfo::TrackType::Counter:
            {
                m_model.GetAnalysis().SetCounterStatistics(
                    params->m_track_id, params->m_output.counter_stats);
                break;
            }
        }
    }
}

void
DataProvider::CreateSummaryData(rocprofvis_handle_t* metrics_handle,
                                std::vector<size_t>& sub_metrics_idx)
{
    if(metrics_handle)
    {
        rocprofvis_result_t            result             = kRocProfVisResultUnknownError;
        uint64_t                       uint64_data        = 0;
        SummaryInfo::AggregateMetrics* output_ptr         = nullptr;
        rocprofvis_handle_t*           sub_metrics_handle = nullptr;
        result = rocprofvis_controller_get_uint64(
            metrics_handle, kRPVAnalysisSummaryMetricPropertyAggregationLevel, 0,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        rocprofvis_analysis_summary_aggregation_level_t aggregation_level =
            static_cast<rocprofvis_analysis_summary_aggregation_level_t>(uint64_data);

        // Get reference to model's summary for modification
        SummaryInfo::AggregateMetrics& root_summary =
            m_model.GetSummary().GetSummaryData();

        if(aggregation_level == __kRPVAnalysisSummaryAggregationLevelFirst)
        {
            output_ptr = &root_summary;
        }
        else if(!sub_metrics_idx.empty())
        {
            output_ptr = &root_summary.sub_metrics[sub_metrics_idx[0]];
            for(size_t i = 1; i < sub_metrics_idx.size(); i++)
            {
                output_ptr = &output_ptr->sub_metrics[sub_metrics_idx[i]];
            }
        }
        if(output_ptr)
        {
            SummaryInfo::AggregateMetrics& output = *output_ptr;
            output.type                           = aggregation_level;
            output.info.node                      = nullptr;
            rocprofvis_handle_t* metadata_handle  = nullptr;
            result                                = rocprofvis_controller_get_object(
                metrics_handle, kRPVAnalysisSummaryMetricPropertyMetadata, 0,
                &metadata_handle);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && metadata_handle);
            switch(aggregation_level)
            {
                case kRPVAnalysisSummaryAggregationLevelTrace:
                {
                    CreateSummaryTraceNodeData(metrics_handle, output);
                    break;
                }
                case kRPVAnalysisSummaryAggregationLevelNode:
                {
                    result = rocprofvis_controller_get_uint64(
                        metadata_handle, kRPVControllerNodeId, 0, &uint64_data);
                    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                    output.info.node = m_model.GetTopology().GetNode(uint64_data);
                    ROCPROFVIS_ASSERT(output.info.node);
                    CreateSummaryTraceNodeData(metrics_handle, output);
                    break;
                }
                case kRPVAnalysisSummaryAggregationLevelProcessor:
                {
                    result = rocprofvis_controller_get_uint64(
                        metadata_handle, kRPVControllerProcessorId, 0, &uint64_data);
                    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                    output.info.processor =
                        m_model.GetTopology().GetProcessor(uint64_data);
                    ROCPROFVIS_ASSERT(output.info.processor);
                    if(output.info.processor->type == kRPVControllerProcessorTypeGPU)
                    {
                        CreateSummaryGPUData(metrics_handle, output.gpu);
                    }
                    else if(output.info.processor->type == kRPVControllerProcessorTypeCPU)
                    {
                        CreateSummaryCPUData(metrics_handle, output.cpu);
                    }
                    break;
                }
                case kRPVAnalysisSummaryAggregationLevelProcess:
                {
                    result = rocprofvis_controller_get_uint64(
                        metadata_handle, kRPVControllerProcessId, 0, &uint64_data);
                    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                    output.info.process = m_model.GetTopology().GetProcess(uint64_data);
                    ROCPROFVIS_ASSERT(output.info.process);
                    CreateSummaryProcessThreadData(metrics_handle, output);
                    break;
                }
                case kRPVAnalysisSummaryAggregationLevelThread:
                {
                    uint64_t thread_type = kRPVControllerThreadTypeUndefined;
                    result               = rocprofvis_controller_get_uint64(
                        metadata_handle, kRPVControllerThreadType, 0, &thread_type);
                    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                    result = rocprofvis_controller_get_uint64(
                        metadata_handle, kRPVControllerThreadId, 0, &uint64_data);
                    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                    output.info.thread = m_model.GetTopology().GetThread(
                        uint64_data, thread_type == kRPVControllerThreadTypeInstrumented
                                         ? ThreadInfo::Kind::kInstrumented
                                         : ThreadInfo::Kind::kSampled);
                    ROCPROFVIS_ASSERT(output.info.thread);
                    CreateSummaryProcessThreadData(metrics_handle, output);
                    break;
                }
                default:
                {
                    break;
                }
            }
            result = rocprofvis_controller_get_uint64(
                metrics_handle, kRPVAnalysisSummaryMetricPropertyNumSubMetrics, 0,
                &uint64_data);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            output.sub_metrics.resize(uint64_data);
            for(size_t j = 0; j < output.sub_metrics.size(); j++)
            {
                sub_metrics_idx.push_back(j);
                result = rocprofvis_controller_get_object(
                    metrics_handle, kRPVAnalysisSummaryMetricPropertySubMetricsIndexed,
                    j, &sub_metrics_handle);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                CreateSummaryData(sub_metrics_handle, sub_metrics_idx);
                sub_metrics_idx.pop_back();
            }
        }
    }
}

void
DataProvider::CreateSummaryGPUData(rocprofvis_handle_t* metrics_handle,
                                   SummaryInfo::GPU&    output)
{
    CreateSummaryTopOpEventsData(
        metrics_handle,
        { kRPVAnalysisSummaryGpuPropertyNumTopDispatchEvents,
          kRPVAnalysisSummaryGpuPropertyDispatchEventsInvocationsTotal,
          kRPVAnalysisSummaryGpuPropertyDispatchEventsDurationTotal },
        { kRPVAnalysisSummaryGpuPropertyTopDispatchEventInvocationsIndexed,
          kRPVAnalysisSummaryGpuPropertyTopDispatchEventDurationSumIndexed,
          kRPVAnalysisSummaryGpuPropertyTopDispatchEventDurationMinIndexed,
          kRPVAnalysisSummaryGpuPropertyTopDispatchEventDurationMaxIndexed,
          kRPVAnalysisSummaryGpuPropertyTopDispatchEventDurationPctIndexed,
          kRPVAnalysisSummaryGpuPropertyTopDispatchEventDurationAvgIndexed },
        kRPVAnalysisSummaryGpuPropertyTopDispatchEventNameIndexed, output.dispatch);
    CreateSummaryTopOpEventsData(
        metrics_handle,
        { kRPVAnalysisSummaryGpuPropertyNumTopMemoryEvents,
          kRPVAnalysisSummaryGpuPropertyMemoryEventsInvocationsTotal,
          kRPVAnalysisSummaryGpuPropertyMemoryEventsDurationTotal },
        { kRPVAnalysisSummaryGpuPropertyTopMemoryEventInvocationsIndexed,
          kRPVAnalysisSummaryGpuPropertyTopMemoryEventDurationSumIndexed,
          kRPVAnalysisSummaryGpuPropertyTopMemoryEventDurationMinIndexed,
          kRPVAnalysisSummaryGpuPropertyTopMemoryEventDurationMaxIndexed,
          kRPVAnalysisSummaryGpuPropertyTopMemoryEventDurationPctIndexed,
          kRPVAnalysisSummaryGpuPropertyTopMemoryEventDurationAvgIndexed },
        kRPVAnalysisSummaryGpuPropertyTopMemoryEventNameIndexed, output.memory);
    CreateSummaryCountersData(metrics_handle, kRPVAnalysisSummaryGpuPropertyNumCounters,
                              kRPVAnalysisSummaryGpuPropertyCounterIndexed,
                              { kRPVAnalysisSummaryGpuPropertyCounterMinIndexed,
                                kRPVAnalysisSummaryGpuPropertyCounterMaxIndexed,
                                kRPVAnalysisSummaryGpuPropertyCounterMeanIndexed,
                                kRPVAnalysisSummaryGpuPropertyCounterStdDevIndexed },
                              output.counters);
}

void
DataProvider::CreateSummaryCPUData(rocprofvis_handle_t* metrics_handle,
                                   SummaryInfo::CPU&    output)
{
    CreateSummaryTopOpEventsData(
        metrics_handle,
        { kRPVAnalysisSummaryCpuPropertyNumTopMemoryEvents,
          kRPVAnalysisSummaryCpuPropertyMemoryEventsInvocationsTotal,
          kRPVAnalysisSummaryCpuPropertyMemoryEventsDurationTotal },
        { kRPVAnalysisSummaryCpuPropertyTopMemoryEventInvocationsIndexed,
          kRPVAnalysisSummaryCpuPropertyTopMemoryEventDurationSumIndexed,
          kRPVAnalysisSummaryCpuPropertyTopMemoryEventDurationMinIndexed,
          kRPVAnalysisSummaryCpuPropertyTopMemoryEventDurationMaxIndexed,
          kRPVAnalysisSummaryCpuPropertyTopMemoryEventDurationPctIndexed,
          kRPVAnalysisSummaryCpuPropertyTopMemoryEventDurationAvgIndexed },
        kRPVAnalysisSummaryCpuPropertyTopMemoryEventNameIndexed, output.memory);
    CreateSummaryCountersData(metrics_handle, kRPVAnalysisSummaryCpuPropertyNumCounters,
                              kRPVAnalysisSummaryCpuPropertyCounterIndexed,
                              { kRPVAnalysisSummaryCpuPropertyCounterMinIndexed,
                                kRPVAnalysisSummaryCpuPropertyCounterMaxIndexed,
                                kRPVAnalysisSummaryCpuPropertyCounterMeanIndexed,
                                kRPVAnalysisSummaryCpuPropertyCounterStdDevIndexed },
                              output.counters);
}

void
DataProvider::CreateSummaryProcessThreadData(rocprofvis_handle_t* metrics_handle,
                                             SummaryInfo::AggregateMetrics& output)
{
    CreateSummaryTopOpEventsData(
        metrics_handle,
        { kRPVAnalysisSummaryProcessThreadPropertyNumTopLaunchEvents,
          kRPVAnalysisSummaryProcessThreadPropertyLaunchEventsInvocationsTotal,
          kRPVAnalysisSummaryProcessThreadPropertyLaunchEventsDurationTotal },
        { kRPVAnalysisSummaryProcessThreadPropertyTopLaunchEventInvocationsIndexed,
          kRPVAnalysisSummaryProcessThreadPropertyTopLaunchEventDurationSumIndexed,
          kRPVAnalysisSummaryProcessThreadPropertyTopLaunchEventDurationMinIndexed,
          kRPVAnalysisSummaryProcessThreadPropertyTopLaunchEventDurationMaxIndexed,
          kRPVAnalysisSummaryProcessThreadPropertyTopLaunchEventDurationPctIndexed,
          kRPVAnalysisSummaryProcessThreadPropertyTopLaunchEventDurationAvgIndexed },
        kRPVAnalysisSummaryProcessThreadPropertyTopLaunchEventNameIndexed,
        output.thread);
}

void
DataProvider::CreateSummaryTraceNodeData(rocprofvis_handle_t*           metrics_handle,
                                         SummaryInfo::AggregateMetrics& output)
{
    CreateSummaryTopOpEventsData(
        metrics_handle,
        { kRPVAnalysisSummaryTraceNodePropertyNumTopMemoryEvents,
          kRPVAnalysisSummaryTraceNodePropertyMemoryEventsInvocationsTotal,
          kRPVAnalysisSummaryTraceNodePropertyMemoryEventsDurationTotal },
        { kRPVAnalysisSummaryTraceNodePropertyTopMemoryEventInvocationsIndexed,
          kRPVAnalysisSummaryTraceNodePropertyTopMemoryEventDurationSumIndexed,
          kRPVAnalysisSummaryTraceNodePropertyTopMemoryEventDurationMinIndexed,
          kRPVAnalysisSummaryTraceNodePropertyTopMemoryEventDurationMaxIndexed,
          kRPVAnalysisSummaryTraceNodePropertyTopMemoryEventDurationPctIndexed,
          kRPVAnalysisSummaryTraceNodePropertyTopMemoryEventDurationAvgIndexed },
        kRPVAnalysisSummaryTraceNodePropertyTopMemoryEventNameIndexed, output.memory);
    CreateSummaryGPUData(metrics_handle, output.gpu);
    CreateSummaryCPUData(metrics_handle, output.cpu);
    CreateSummaryProcessThreadData(metrics_handle, output);
}

void
DataProvider::CreateSummaryTopOpEventsData(
    rocprofvis_handle_t* metrics_handle,
    std::array<rocprofvis_property_t, __kRPVAnalysisSummaryTopEventsMetricLast>
        op_properties,
    std::array<rocprofvis_property_t, __kRPVAnalysisSummaryTopEventMetricLast>
                          event_properties,
    rocprofvis_property_t event_name_property, SummaryInfo::TopOpEvents& output)
{
    rocprofvis_result_t result      = kRocProfVisResultUnknownError;
    uint64_t            uint64_data = 0;
    double              double_data = 0.0;
    std::string         str_data;
    result = rocprofvis_controller_get_uint64(
        metrics_handle, op_properties[kRPVAnalysisSummaryTopEventsMetricNumTopEvents], 0,
        &uint64_data);
    if(result == kRocProfVisResultSuccess)
    {
        output.top.resize(uint64_data);
        output.metrics[kRPVAnalysisSummaryTopEventsMetricNumTopEvents].numeric.uint =
            uint64_data;
        output.metrics[kRPVAnalysisSummaryTopEventsMetricNumTopEvents].type =
            SummaryInfo::Value::Type::UInt;
        m_model.GetSummary().RegisterEventValue(
            output.metrics[kRPVAnalysisSummaryTopEventsMetricNumTopEvents]);
    }
    result = rocprofvis_controller_get_uint64(
        metrics_handle, op_properties[kRPVAnalysisSummaryTopEventsMetricInvocations], 0,
        &uint64_data);
    if(result == kRocProfVisResultSuccess)
    {
        output.metrics[kRPVAnalysisSummaryTopEventsMetricInvocations].numeric.uint =
            uint64_data;
        output.metrics[kRPVAnalysisSummaryTopEventsMetricInvocations].type =
            SummaryInfo::Value::Type::UInt;
        m_model.GetSummary().RegisterEventValue(
            output.metrics[kRPVAnalysisSummaryTopEventsMetricInvocations]);
    }
    result = rocprofvis_controller_get_uint64(
        metrics_handle, op_properties[kRPVAnalysisSummaryTopEventsMetricDurationSum], 0,
        &uint64_data);
    if(result == kRocProfVisResultSuccess)
    {
        output.metrics[kRPVAnalysisSummaryTopEventsMetricDurationSum].numeric.uint =
            uint64_data;
        output.metrics[kRPVAnalysisSummaryTopEventsMetricDurationSum].type =
            SummaryInfo::Value::Type::UInt;
        m_model.GetSummary().RegisterTimeunitValue(
            output.metrics[kRPVAnalysisSummaryTopEventsMetricDurationSum]);
    }
    for(size_t i = 0; i < output.top.size(); i++)
    {
        SummaryInfo::TopOpEvents::Event& event = output.top[i];
        result = GetString(metrics_handle, event_name_property, i, str_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        event.name = str_data;
        result     = rocprofvis_controller_get_uint64(
            metrics_handle,
            event_properties[kRPVAnalysisSummaryTopEventMetricInvocations], i,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        event.metrics[kRPVAnalysisSummaryTopEventMetricInvocations].numeric.uint =
            uint64_data;
        event.metrics[kRPVAnalysisSummaryTopEventMetricInvocations].type =
            SummaryInfo::Value::Type::UInt;
        m_model.GetSummary().RegisterEventValue(
            event.metrics[kRPVAnalysisSummaryTopEventMetricInvocations]);
        result = rocprofvis_controller_get_uint64(
            metrics_handle,
            event_properties[kRPVAnalysisSummaryTopEventMetricDurationSum], i,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationSum].numeric.uint =
            uint64_data;
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationSum].type =
            SummaryInfo::Value::Type::UInt;
        m_model.GetSummary().RegisterTimeunitValue(
            event.metrics[kRPVAnalysisSummaryTopEventMetricDurationSum]);
        result = rocprofvis_controller_get_uint64(
            metrics_handle,
            event_properties[kRPVAnalysisSummaryTopEventMetricDurationMin], i,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationMin].numeric.uint =
            uint64_data;
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationMin].type =
            SummaryInfo::Value::Type::UInt;
        m_model.GetSummary().RegisterTimeunitValue(
            event.metrics[kRPVAnalysisSummaryTopEventMetricDurationMin]);
        result = rocprofvis_controller_get_uint64(
            metrics_handle,
            event_properties[kRPVAnalysisSummaryTopEventMetricDurationMax], i,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationMax].numeric.uint =
            uint64_data;
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationMax].type =
            SummaryInfo::Value::Type::UInt;
        m_model.GetSummary().RegisterTimeunitValue(
            event.metrics[kRPVAnalysisSummaryTopEventMetricDurationMax]);
        result = rocprofvis_controller_get_double(
            metrics_handle,
            event_properties[kRPVAnalysisSummaryTopEventMetricDurationPct], i,
            &double_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationPct].numeric.flt =
            static_cast<float>(double_data);
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationPct].type =
            SummaryInfo::Value::Type::Float;
        m_model.GetSummary().RegisterEventValue(
            event.metrics[kRPVAnalysisSummaryTopEventMetricDurationPct]);
        result = rocprofvis_controller_get_double(
            metrics_handle,
            event_properties[kRPVAnalysisSummaryTopEventMetricDurationAvg], i,
            &double_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationAvg].numeric.dbl =
            double_data;
        event.metrics[kRPVAnalysisSummaryTopEventMetricDurationAvg].type =
            SummaryInfo::Value::Type::Double;
        m_model.GetSummary().RegisterTimeunitValue(
            event.metrics[kRPVAnalysisSummaryTopEventMetricDurationAvg]);
    }
}

void
DataProvider::CreateSummaryCountersData(
    rocprofvis_handle_t* metrics_handle, rocprofvis_property_t num_counters_property,
    rocprofvis_property_t counter_handle_property,
    std::array<rocprofvis_property_t, __kRPVAnalysisSummaryCounterMetricLast>
                           counter_properties,
    SummaryInfo::Counters& output)
{
    rocprofvis_result_t result      = kRocProfVisResultUnknownError;
    uint64_t            uint64_data = 0;
    result = rocprofvis_controller_get_uint64(metrics_handle, num_counters_property, 0,
                                              &uint64_data);
    if(result == kRocProfVisResultSuccess)
    {
        output.list.resize(uint64_data);
    }
    for(size_t i = 0; i < output.list.size(); i++)
    {
        SummaryInfo::Counters::Counter& counter        = output.list[i];
        rocprofvis_handle_t*            counter_handle = nullptr;
        result = rocprofvis_controller_get_object(metrics_handle, counter_handle_property,
                                                  i, &counter_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        result = rocprofvis_controller_get_uint64(counter_handle, kRPVControllerCounterId,
                                                  0, &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        counter.info = m_model.GetTopology().GetCounter(uint64_data);
        ROCPROFVIS_ASSERT(counter.info);
        for(size_t j = 0; j < __kRPVAnalysisSummaryCounterMetricLast; j++)
        {
            result =
                rocprofvis_controller_get_double(metrics_handle, counter_properties[j], i,
                                                 &counter.metrics[j].numeric.dbl);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            counter.metrics[j].type = SummaryInfo::Value::Type::Double;
            m_model.GetSummary().RegisterCounterValue(counter.metrics[j]);
        }
    }
}

void
DataProvider::ProcessTableRequest(RequestInfo& req)
{
    // free arguments
    if(req.request_args)
    {
        rocprofvis_controller_arguments_free(req.request_args);
        req.request_args = nullptr;
    }

    if(!req.request_array)
    {
        spdlog::debug("Cannot process table data, request array is null");
        return;
    }

    if(req.response_code == kRocProfVisResultSuccess)
    {
        rocprofvis_controller_table_type_t table_type;
        switch(req.request_type)
        {
            case RequestType::kFetchTrackEventTable:
            {
                table_type = kRPVControllerTableTypeEvents;
                break;
            }
            case RequestType::kFetchTrackSampleTable:
            {
                table_type = kRPVControllerTableTypeSamples;
                break;
            }
            case RequestType::kFetchEventSearchTable:
            {
                table_type = kRPVControllerTableTypeSearchResults;
                break;
            }
            case RequestType::kFetchSummaryKernelInstanceTable:
            {
                table_type = kRPVControllerTableTypeSummaryKernelInstances;
                break;
            }
            case RequestType::kFetchSummaryMemoryInstanceTable:
            {
                table_type = kRPVControllerTableTypeSummaryMemoryInstances;
                break;
            }
            case RequestType::kFetchSummaryThreadInstanceTable:
            {
                table_type = kRPVControllerTableTypeSummaryThreadInstances;
                break;
            }
            case RequestType::kFetchAnalysisTopEventsTable:
            {
                table_type = kRPVControllerTableTypeInstrumentedEvents;
                break;
            }
            case RequestType::kFetchAnalysisTopDispatchEventsTable:
            {
                table_type = kRPVControllerTableTypeDispatchEvents;
                break;
            }
            case RequestType::kFetchAnalysisTopMemoryAllocationEventsTable:
            {
                table_type = kRPVControllerTableTypeMemoryAllocationEvents;
                break;
            }
            case RequestType::kFetchAnalysisTopMemoryCopyEventsTable:
            {
                table_type = kRPVControllerTableTypeMemoryCopyEvents;
                break;
            }
            case RequestType::kFetchAnalysisTopLaunchSampleEventsTable:
            {
                table_type = kRPVControllerTableTypeSampledEvents;
                break;
            }
            default:
            {
                spdlog::error("Invalid table request type: {}",
                              static_cast<int>(req.request_type));
                return;
            }
        }

        rocprofvis_handle_t* table_handle = nullptr;
        rocprofvis_result_t  result       = kRocProfVisResultUnknownError;

        std::shared_ptr<TableRequestParams> table_params =
            std::dynamic_pointer_cast<TableRequestParams>(req.custom_params);
        if(!table_params)
        {
            spdlog::warn("Table request params are not set or invalid");
        }

        // Read back through the table the request was issued against. A non-UI
        // client queried its own, so resolving the shared one here would take
        // the column list off a table nobody ran this query on - which reads as
        // zero columns, and turns a page of real rows into blank cells.
        const bool client_table = table_params && table_params->m_client_id != 0;
        if(client_table)
        {
            table_handle = ClientTableHandle(*table_params);
            result       = table_handle ? kRocProfVisResultSuccess
                                        : kRocProfVisResultUnknownError;
        }
        else
        {
            switch(table_type)
            {
                case kRPVControllerTableTypeEvents:
                {
                    result = rocprofvis_controller_get_object(
                        m_trace_controller, kRPVControllerSystemEventTable, 0,
                        &table_handle);
                    break;
                }
                case kRPVControllerTableTypeSamples:
                {
                    result = rocprofvis_controller_get_object(
                        m_trace_controller, kRPVControllerSystemSampleTable, 0,
                        &table_handle);
                    break;
                }
                case kRPVControllerTableTypeSearchResults:
                {
                    result = rocprofvis_controller_get_object(
                        m_trace_controller, kRPVControllerSystemSearchResultsTable, 0,
                        &table_handle);
                    break;
                }
                case kRPVControllerTableTypeSummaryKernelInstances:
                {
                    result = rocprofvis_analysis_get_summary_kernel_instance_table(
                        m_trace_controller, &table_handle);
                    break;
                }
                case kRPVControllerTableTypeSummaryMemoryInstances:
                {
                    result = rocprofvis_analysis_get_summary_memory_instance_table(
                        m_trace_controller, &table_handle);
                    break;
                }
                case kRPVControllerTableTypeSummaryThreadInstances:
                {
                    result = rocprofvis_analysis_get_summary_thread_instance_table(
                        m_trace_controller, &table_handle);
                    break;
                }
                case kRPVControllerTableTypeInstrumentedEvents:
                {
                    result = rocprofvis_analysis_get_instrumented_events_table(
                        m_trace_controller, &table_handle);
                    break;
                }
                case kRPVControllerTableTypeDispatchEvents:
                {
                    result = rocprofvis_analysis_get_dispatch_events_table(
                        m_trace_controller, &table_handle);
                    break;
                }
                case kRPVControllerTableTypeMemoryAllocationEvents:
                {
                    result = rocprofvis_analysis_get_memory_allocation_events_table(
                        m_trace_controller, &table_handle);
                    break;
                }
                case kRPVControllerTableTypeMemoryCopyEvents:
                {
                    result = rocprofvis_analysis_get_memory_copy_events_table(
                        m_trace_controller, &table_handle);
                    break;
                }
                case kRPVControllerTableTypeSampledEvents:
                {
                    result = rocprofvis_analysis_get_sampled_events_table(
                        m_trace_controller, &table_handle);
                    break;
                }
                default:
                {
                    spdlog::error("Unsupported table type: {}",
                                  static_cast<int>(table_type));
                    return;
                }
            }
        }

        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        ROCPROFVIS_ASSERT(table_handle);

        uint64_t num_columns    = 0;
        uint64_t total_num_rows = 0;

        // get the number of columns and rows in the table
        result = rocprofvis_controller_get_uint64(
            table_handle, kRPVControllerTableNumColumns, 0, &num_columns);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        result = rocprofvis_controller_get_uint64(
            table_handle, kRPVControllerTableNumRows, 0, &total_num_rows);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        // get the column names and types
        std::vector<std::string>                            column_names;
        std::vector<rocprofvis_controller_primitive_type_t> column_types;
        column_names.reserve(num_columns);
        column_types.reserve(num_columns);
        for(int i = 0; i < num_columns; i++)
        {
            column_names.emplace_back(
                GetString(table_handle, kRPVControllerTableColumnHeaderIndexed, i));
            uint64_t column_type;
            result = rocprofvis_controller_get_uint64(
                table_handle, kRPVControllerTableColumnTypeIndexed, i, &column_type);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            column_types.emplace_back(
                static_cast<rocprofvis_controller_primitive_type_t>(column_type));
        }

        uint64_t num_rows = 0;
        ROCPROFVIS_ASSERT(req.request_array);

        result = rocprofvis_controller_get_uint64(
            req.request_array, kRPVControllerArrayNumEntries, 0, &num_rows);
        spdlog::debug("Table request returned {0} rows", num_rows);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        // get row data
        std::vector<std::vector<std::string>> table_data;
        table_data.reserve(num_rows);
        for(uint32_t i = 0; i < num_rows; i++)
        {
            // get the row data, for now all data will be stored as strings
            std::vector<std::string> row_data;
            row_data.reserve(num_columns);

            rocprofvis_handle_t* row_array = nullptr;
            result                         = rocprofvis_controller_get_object(
                req.request_array, kRPVControllerArrayEntryIndexed, i, &row_array);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            ROCPROFVIS_ASSERT(row_array);
            for(uint32_t j = 0; j < num_columns; j++)
            {
                uint64_t column_type = 0;
                result               = rocprofvis_controller_get_uint64(
                    row_array, kRPVControllerArrayEntryTypeIndexed, j, &column_type);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                std::string column_value = "";
                switch(column_type)
                {
                    case kRPVControllerPrimitiveTypeUInt64:
                    {
                        uint64_t value = 0;
                        result         = rocprofvis_controller_get_uint64(
                            row_array, kRPVControllerArrayEntryIndexed, j, &value);
                        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

                        column_value = std::to_string(value);
                        break;
                    }
                    case kRPVControllerPrimitiveTypeDouble:
                    {
                        double value = 0;
                        result       = rocprofvis_controller_get_double(
                            row_array, kRPVControllerArrayEntryIndexed, j, &value);
                        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

                        column_value = std::to_string(value);
                        break;
                    }
                    case kRPVControllerPrimitiveTypeString:
                    {
                        column_value =
                            GetString(row_array, kRPVControllerArrayEntryIndexed, j);
                        break;
                    }
                    case kRPVControllerPrimitiveTypeObject:
                    default:
                    {
                        // skip columns with object types for now
                        spdlog::debug("Skipping column {} with object type", j);
                        break;
                    }
                }
                row_data.push_back(std::move(column_value));
            }
            table_data.push_back(std::move(row_data));
        }

        // The client that asked decides where the rows land: the UI writes the
        // slots the tabs render, and anything else writes its own.
        const uint64_t client_id = table_params ? table_params->m_client_id : 0;
        std::pair<TablesModel*, TableType> slot = ClientTableSlot(table_type, client_id);
        TablesModel*                       table_model     = slot.first;
        TableType                          table_type_enum = slot.second;
        if(table_type_enum == TableType::__kTableTypeCount)
        {
            spdlog::error("Unsupported table type: {}", static_cast<int>(table_type));
            return;
        }
        // Compare mode feeds one controller table type into two view slots, so the
        // request says which of them its rows belong to. Both slots live in the
        // model the controller table type already picked above. Only the UI names
        // a slot this way; a non-UI client keeps the private one picked for it.
        if(client_id == 0 && table_params &&
           table_params->m_view_table_type != TableType::__kTableTypeCount)
        {
            table_type_enum = table_params->m_view_table_type;
        }
        ROCPROFVIS_ASSERT(table_model);
        TablesModel& tables = *table_model;
        tables.SetTableData(table_type_enum, std::move(table_data));
        tables.SetTableParams(table_type_enum, table_params);
        tables.SetTableTotalRowCount(table_type_enum, total_num_rows);
        tables.SetTableHeader(table_type_enum, std::move(column_names));
        tables.SetTableColumnTypes(table_type_enum, std::move(column_types));
    }
    else
    {
        if(req.response_code != kRocProfVisResultCancelled)
        {
            spdlog::warn("Table request failed with code {}", req.response_code);
        }
        else
        {
            spdlog::debug("Table request cancelled, code {}", req.response_code);
        }
    }

    // free the array
    if(req.request_array)
    {
        rocprofvis_controller_array_free(req.request_array);
        req.request_array = nullptr;
    }

    if(m_table_data_ready_callback)
    {
        m_table_data_ready_callback(m_model.GetTraceFilePath(), req.request_id,
                                    req.response_code, req.error_message);
    }
}

void
DataProvider::ProcessTableExportRequest(RequestInfo& req)
{
    if(req.request_args)
    {
        rocprofvis_controller_arguments_free(req.request_args);
        req.request_args = nullptr;
    }
    if(m_table_export_callback)
    {
        std::shared_ptr<TableRequestParams> table_params =
            std::dynamic_pointer_cast<TableRequestParams>(req.custom_params);
        ROCPROFVIS_ASSERT(table_params);
        m_table_export_callback(table_params->m_export_to_file_path,
                                req.response_code == kRocProfVisResultSuccess);
    }
}

void
DataProvider::ProcessTrackRequest(RequestInfo& req)
{
    spdlog::debug("Processing track data {}", req.request_id);

    auto track_params = std::dynamic_pointer_cast<TrackRequestParams>(req.custom_params);
    if(!track_params)
    {
        spdlog::error("Track request params are not set or invalid");
        return;
    }

    // use the track type to determine what type of data is present in the graph array
    const TrackInfo* metadata = m_model.GetTimeline().GetTrack(track_params->m_track_id);
    ROCPROFVIS_ASSERT(metadata);
    switch(metadata->track_type)
    {
        case kRPVControllerTrackTypeEvents:
        {
            CreateRawEventData(*track_params, req);
            break;
        }
        case kRPVControllerTrackTypeSamples:
        {
            CreateRawSampleData(*track_params, req);
            break;
        }
        default:
        {
            spdlog::debug("Unknown track type for track id {}, skipping",
                          track_params->m_track_id);
            break;
        }
    }

    // free the array
    if(req.request_array)
    {
        rocprofvis_controller_array_free(req.request_array);
        req.request_array = nullptr;
    }

    // call the new data ready callback
    if(m_track_data_ready_callback)
    {
        m_track_data_ready_callback(track_params->m_track_id, m_model.GetTraceFilePath(), req);
    }
}

void
DataProvider::ProcessGraphRequest(RequestInfo& req)
{
    spdlog::debug("Processing graph data {}", req.request_id);

    auto track_params = std::dynamic_pointer_cast<TrackRequestParams>(req.custom_params);
    if(!track_params)
    {
        // Note: if this is a real response to a fetch request then the UI track item will not
        // be updated. (loading icon will remain spinning).
        spdlog::error("Track request params are not set or invalid, cannot process data!");
        rocprofvis_controller_array_free(req.request_array);
        req.request_array = nullptr;

        // call the new data ready callback with INVALID_INDEX to indicate an error
        if(m_track_data_ready_callback)
        {
            m_track_data_ready_callback(INVALID_INDEX, m_model.GetTraceFilePath(), req);
        }

        return;
    }

    if(req.response_code == kRocProfVisResultSuccess)
    {
        uint64_t graph_type = 0;
        auto     graph      = req.request_obj_handle;

        rocprofvis_result_t result = rocprofvis_controller_get_uint64(
            graph, kRPVControllerGraphType, 0, &graph_type);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        double min_ts = 0;
        result        = rocprofvis_controller_get_double(
            graph, kRPVControllerGraphStartTimestamp, 0, &min_ts);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        double max_ts = 0;
        result = rocprofvis_controller_get_double(graph, kRPVControllerGraphEndTimestamp,
                                                  0, &max_ts);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        uint64_t item_count = 0;
        result = rocprofvis_controller_get_uint64(graph, kRPVControllerGraphNumEntries, 0,
                                                  &item_count);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        spdlog::debug("{} Graph item count {} min ts {} max ts {}",
                      track_params->m_track_id, item_count, min_ts, max_ts);
    }
    else
    { 
        // Silence out of range warnings as they are shown for empty areas of the track.
        if(req.response_code != kRocProfVisResultOutOfRange)
        {
            spdlog::warn("Graph request failed with code {}", req.response_code);
        }
    }

    // use the track type to determine what type of data is present in the graph array
    const TrackInfo* metadata = m_model.GetTimeline().GetTrack(track_params->m_track_id);
    ROCPROFVIS_ASSERT(metadata);

    if(metadata)
    {
        switch(metadata->track_type)
        {
            case kRPVControllerTrackTypeEvents:
            {
                CreateRawEventData(*track_params, req);
                break;
            }
            case kRPVControllerTrackTypeSamples:
            {
                CreateRawSampleData(*track_params, req);
                break;
            }
            default:
            {
                spdlog::error("Unknown track type for track id {}, cannot process data!",
                              track_params->m_track_id);
                break;
            }
        }
    }
    else
    {
        spdlog::error("Track metadata not found for track id {}, cannot process data!",
                      track_params->m_track_id);
    }

    // free the array
    if(req.request_array)
    {
        rocprofvis_controller_array_free(req.request_array);
        req.request_array = nullptr;
    }

    // call the new data ready callback
    if(m_track_data_ready_callback)
    {
        m_track_data_ready_callback(track_params->m_track_id, m_model.GetTraceFilePath(), req);
    }
}

void
DataProvider::CreateRawSampleData(const TrackRequestParams& params,
                                  const RequestInfo&        req)
{
    rocprofvis_controller_array_t*               track_data   = req.request_array;
    const std::chrono::steady_clock::time_point& request_time = req.request_time;
    bool response_valid = (req.response_code == kRocProfVisResultSuccess);

    uint64_t count = 0;

    if(response_valid)
    {
        rocprofvis_result_t result = rocprofvis_controller_get_uint64(
            track_data, kRPVControllerArrayNumEntries, 0, &count);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    }
    else
    {
        // Silence out of range warnings as they are shown for empty areas of the track.         
        if(req.response_code != kRocProfVisResultOutOfRange)
        {
            spdlog::warn("Sample track data request failed with code {}", req.response_code);
        }
        count = 0;
    }

    RawTrackSampleData* raw_sample_data   = nullptr;
    const RawTrackData* existing_raw_data = m_model.GetTimeline().GetTrackData(params.m_track_id);

    // If group id matches, reuse existing raw data
    if(existing_raw_data && existing_raw_data->GetDataGroupID() == params.m_data_group_id)
    {
        raw_sample_data = const_cast<RawTrackSampleData*>(
            dynamic_cast<const RawTrackSampleData*>(existing_raw_data));
    }
    // If group id does not match ...
    else if(existing_raw_data)
    {
        auto existing_timepoint = existing_raw_data->GetDataRequestTimePoint();

        // check if the existing data is newer than the request time of this response
        if(existing_timepoint > request_time)
        {
            spdlog::debug("Skipping track data with id {} for group {}, existing data is "
                          "part of newer group ({})",
                          params.m_track_id, params.m_data_group_id,
                          existing_raw_data->GetDataGroupID());
            return;
        }

        spdlog::debug(
            "Replacing existing track data from group {} with group {} for id {}",
            existing_raw_data->GetDataGroupID(), params.m_data_group_id,
            params.m_track_id);
        if(!m_model.GetTimeline().FreeTrackData(params.m_track_id, true))
        {
            spdlog::warn("Failed to free existing track data with id {}", params.m_track_id);
        }
    }

    if(!raw_sample_data)
    {
        // The track was unloaded and its requests cancelled. Creating an empty
        // object here would make the track look loaded and block a refetch.
        if(req.response_code == kRocProfVisResultCancelled)
        {
            spdlog::debug("Dropping cancelled response for sample track {}",
                          params.m_track_id);
            return;
        }

        spdlog::debug("Create sample track {} data with {} entries", params.m_track_id,
                      count);
        raw_sample_data =
            new RawTrackSampleData(params.m_track_id, params.m_start_ts, params.m_end_ts,
                                   params.m_data_group_id, params.m_chunk_count);
    }

    std::vector<TraceCounter> buffer;
    buffer.reserve(count);

    std::unordered_set<double>&     timepoint_set = raw_sample_data->GetWritableIdSet();
    rocprofvis_controller_sample_t* sample        = nullptr;
    for(uint64_t i = 0; i < count; i++)
    {
        rocprofvis_result_t result = rocprofvis_controller_get_object(
            track_data, kRPVControllerArrayEntryIndexed, i, &sample);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && sample);

        double start_ts = 0;
        result = rocprofvis_controller_get_double(sample, kRPVControllerSampleTimestamp,
                                                  0, &start_ts);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        auto [_, inserted] = timepoint_set.insert(start_ts);
        if(!inserted)
        {
            spdlog::debug("Skipping duplicate sample timepoint {} on track {}", start_ts,
                          params.m_track_id);
            continue;  // skip duplicate samples
        }

        // Construct TraceCounter item in-place
        buffer.emplace_back();
        TraceCounter& trace_counter = buffer.back();

        double value = 0;
        result = rocprofvis_controller_get_double(sample, kRPVControllerSampleValue, 0,
                                                  &value);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        double end_ts = 0;
        result        = rocprofvis_controller_get_double(
            sample, kRPVControllerSampleEndTimestamp, 0, &end_ts);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        trace_counter.m_start_ts = start_ts;
        trace_counter.m_end_ts   = end_ts;
        trace_counter.m_value    = value;
    }

    raw_sample_data->AddChunk(params.m_chunk_index, std::move(buffer));

    m_model.GetTimeline().SetTrackData(params.m_track_id, raw_sample_data);
}

void
DataProvider::CreateRawEventData(const TrackRequestParams& params, const RequestInfo& req)
{
    rocprofvis_controller_array_t*               track_data   = req.request_array;
    const std::chrono::steady_clock::time_point& request_time = req.request_time;
    bool response_valid = (req.response_code == kRocProfVisResultSuccess);

    uint64_t count = 0;

    if(response_valid)
    {
        rocprofvis_result_t result = rocprofvis_controller_get_uint64(
            track_data, kRPVControllerArrayNumEntries, 0, &count);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    }
    else
    {
        // Silence out of range warnings as they are shown for empty areas of the track.         
        if(req.response_code != kRocProfVisResultOutOfRange)
        {
            spdlog::warn("Event track data request failed with code {}", req.response_code);
        }
        count = 0;
    }

    RawTrackEventData*  raw_event_data    = nullptr;
    const RawTrackData* existing_raw_data = m_model.GetTimeline().GetTrackData(params.m_track_id);

    // If group id matches, reuse existing raw data
    if(existing_raw_data && existing_raw_data->GetDataGroupID() == params.m_data_group_id)
    {
        raw_event_data = const_cast<RawTrackEventData*>(
            dynamic_cast<const RawTrackEventData*>(existing_raw_data));
    }
    // If group id does not match ...
    else if(existing_raw_data)
    {
        auto existing_timepoint = existing_raw_data->GetDataRequestTimePoint();

        // check if the existing data is newer than the request time of this response
        if(existing_timepoint > request_time)
        {
            spdlog::debug("Skipping track data with id {} for group {}, existing data is "
                          "part of newer group ({})",
                          params.m_track_id, params.m_data_group_id,
                          existing_raw_data->GetDataGroupID());
            return;
        }

        spdlog::debug(
            "Replacing existing track data from group {} with group {} for id {}",
            existing_raw_data->GetDataGroupID(), params.m_data_group_id,
            params.m_track_id);
        if(!m_model.GetTimeline().FreeTrackData(params.m_track_id, true))
        {
            spdlog::warn("Failed to free existing track data with id {}", params.m_track_id);
        }
    }

    if(!raw_event_data)
    {
        // The track was unloaded and its requests cancelled. Creating an empty
        // object here would make the track look loaded and block a refetch.
        if(req.response_code == kRocProfVisResultCancelled)
        {
            spdlog::debug("Dropping cancelled response for event track {}",
                          params.m_track_id);
            return;
        }

        spdlog::debug("Creating event track {} data with {} entries", params.m_track_id,
                      count);
        raw_event_data =
            new RawTrackEventData(params.m_track_id, params.m_start_ts, params.m_end_ts,
                                  params.m_data_group_id, params.m_chunk_count);
    }

    std::vector<TraceEvent> buffer;
    buffer.reserve(count);

    std::unordered_set<uint64_t>& event_set = raw_event_data->GetWritableIdSet();

    size_t real_count = 0;
    for(uint64_t i = 0; i < count; i++)
    {
        rocprofvis_controller_event_t* event  = nullptr;
        rocprofvis_result_t            result = rocprofvis_controller_get_object(
            track_data, kRPVControllerArrayEntryIndexed, i, &event);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && event);

        uint64_t id = 0;
        result = rocprofvis_controller_get_uint64(event, kRPVControllerEventId, 0, &id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        auto [_, inserted] = event_set.insert(id);
        if(!inserted)
        {
            spdlog::debug("Skipping duplicate event id {} on track {}", id,
                          params.m_track_id);
            continue;  // skip duplicate events
        }

        // Construct TraceEvent item in-place
        buffer.emplace_back();
        TraceEvent& trace_event = buffer.back();
        trace_event.m_id.uuid     = id;

        double start_ts = 0;
        result          = rocprofvis_controller_get_double(
            event, kRPVControllerEventStartTimestamp, 0, &start_ts);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        trace_event.m_start_ts = start_ts;

        double end_ts = 0;
        result = rocprofvis_controller_get_double(event, kRPVControllerEventEndTimestamp,
                                                  0, &end_ts);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        trace_event.m_duration = end_ts - start_ts;

        uint64_t level = 0;
        result =
            rocprofvis_controller_get_uint64(event, kRPVControllerEventLevel, 0, &level);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        trace_event.m_level = static_cast<uint32_t>(level);

        uint64_t child_count = 0;
        result = rocprofvis_controller_get_uint64(event, kRPVControllerEventNumChildren,
                                                  0, &child_count);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        trace_event.m_child_count = static_cast<uint32_t>(child_count);

        // get event name
        result = GetString(event, kRPVControllerEventName, 0, trace_event.m_name);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        if(trace_event.m_child_count > 1)
        {
            result = GetString(event, kRPVControllerEventTopCombinedName, 0,
                               trace_event.m_top_combined_name);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        }

        real_count++;
    }

    // Add the buffer to the raw event data
    spdlog::debug("Adding {} event entries to track id {}", real_count,
                  params.m_track_id);
    raw_event_data->AddChunk(params.m_chunk_index, std::move(buffer));
    m_model.GetTimeline().SetTrackData(params.m_track_id, raw_event_data);
}

bool
DataProvider::FetchEvent(uint64_t track_id, uint64_t event_id)
{
    EventInfo event_info{};
    event_info.track_id = INVALID_UINT64_INDEX;
    // The caller already knows which event this is, so record it before looking
    // anything up. The scan below only finds the event when its track chunk is
    // loaded, and the extended-data fetch that follows fills in the name and
    // timestamps but never the id - so an event reached by uuid alone used to
    // keep the zero it was constructed with while every other field came out
    // right. That zero reaches the flow list, which copies basic_info.id into
    // the entry standing for the event itself, the call stack frames, which are
    // synthesised against it as owner, and the "Event ID" the events view puts
    // on screen.
    event_info.basic_info.id.uuid = event_id;
    const RawTrackEventData* event_track =
        dynamic_cast<const RawTrackEventData*>(m_model.GetTimeline().GetTrackData(track_id));
    if(event_track)
    {
        for(const TraceEvent& event : event_track->GetData())
        {
            if(event.m_id.uuid == event_id)
            {
                event_info.basic_info.start_ts = event.m_start_ts;
                // only set values below if this is single event, not a combined event
                if(event.m_child_count == 1)
                {
                    event_info.basic_info.duration = event.m_duration;
                    event_info.basic_info.level    = event.m_level;
                    event_info.basic_info.name     = event.m_name;
                }
                break;
            }
        }
    }
    m_model.GetEvents().AddEvent(event_id, std::move(event_info));
    return FetchEventExtData(event_id);
}

bool
DataProvider::IsPendingEventFetch(const RequestInfo& pending, uint64_t event_id) const
{
    std::shared_ptr<EventRequestParams> pending_params =
        std::dynamic_pointer_cast<EventRequestParams>(pending.custom_params);
    const bool same_event = pending_params && pending_params->m_event_id == event_id;
    if(!same_event)
    {
        spdlog::warn("Event {} shares request id {:x} with an in-flight fetch", event_id,
                     pending.request_id);
    }
    return same_event;
}

bool
DataProvider::FetchEventExtData(uint64_t event_id)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot fetch, provider not ready or error, state: {}",
                      static_cast<int>(m_state));
        return false;
    }
    const uint64_t request_id = RequestIdBuilder::MakeEventDataRequestId(
        event_id, RequestType::kFetchEventExtendedData);
    auto pending = m_requests.find(request_id);
    if(pending != m_requests.end())
    {
        return IsPendingEventFetch(pending->second, event_id);
    }

    auto future   = rocprofvis_controller_future_alloc();
    auto outArray = rocprofvis_controller_array_alloc(0);
    ROCPROFVIS_ASSERT(future != nullptr);
    ROCPROFVIS_ASSERT(outArray != nullptr);

    rocprofvis_result_t result = rocprofvis_controller_get_indexed_property_async(
        m_trace_controller, m_trace_controller, kRPVControllerSystemEventDataExtDataIndexed,
        event_id, 1, future, outArray);

    if(result == kRocProfVisResultSuccess)
    {
        RequestInfo request_info;
        request_info.request_array      = outArray;
        request_info.request_future     = future;
        request_info.request_obj_handle = nullptr;
        request_info.request_args       = nullptr;
        request_info.request_id         = request_id;
        request_info.loading_state      = RequestState::kLoading;
        request_info.request_type       = RequestType::kFetchEventExtendedData;
        request_info.custom_params      = std::make_shared<EventRequestParams>(event_id);

        m_requests.emplace(request_info.request_id, request_info);
        return true;
    }
    else
    {
        spdlog::error("Failed to fetch event details for event id {}, result: {}",
                      event_id, static_cast<int>(result));
        rocprofvis_controller_future_free(future);
        rocprofvis_controller_array_free(outArray);
        return false;
    }
}

bool
DataProvider::FetchEventFlowDetails(uint64_t event_id)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot fetch, provider not ready or error, state: {}",
                      static_cast<int>(m_state));
        return false;
    }
    const uint64_t request_id = RequestIdBuilder::MakeEventDataRequestId(
        event_id, RequestType::kFetchEventFlowDetails);
    auto pending = m_requests.find(request_id);
    if(pending != m_requests.end())
    {
        return IsPendingEventFetch(pending->second, event_id);
    }

    auto future   = rocprofvis_controller_future_alloc();
    auto outArray = rocprofvis_controller_array_alloc(0);
    ROCPROFVIS_ASSERT(future != nullptr);
    ROCPROFVIS_ASSERT(outArray != nullptr);

    rocprofvis_result_t result = rocprofvis_controller_get_indexed_property_async(
        m_trace_controller, m_trace_controller, kRPVControllerSystemEventDataFlowControlIndexed,
        event_id, 1, future, outArray);

    if(result == kRocProfVisResultSuccess)
    {
        RequestInfo request_info;
        request_info.request_array      = outArray;
        request_info.request_future     = future;
        request_info.request_obj_handle = nullptr;
        request_info.request_args       = nullptr;
        request_info.request_id         = request_id;
        request_info.loading_state      = RequestState::kLoading;
        request_info.request_type       = RequestType::kFetchEventFlowDetails;
        request_info.custom_params      = std::make_shared<EventRequestParams>(event_id);

        m_requests.emplace(request_info.request_id, request_info);
        return true;
    }
    else
    {
        spdlog::error("Failed to fetch event flow details for event id {}, result: {}",
                      event_id, static_cast<int>(result));
        rocprofvis_controller_future_free(future);
        rocprofvis_controller_array_free(outArray);
        return false;
    }
}

bool
DataProvider::FetchEventCallStackData(uint64_t event_id)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot fetch, provider not ready or error, state: {}",
                      static_cast<int>(m_state));
        return false;
    }
    const uint64_t request_id = RequestIdBuilder::MakeEventDataRequestId(
        event_id, RequestType::kFetchEventCallStack);
    auto pending = m_requests.find(request_id);
    if(pending != m_requests.end())
    {
        return IsPendingEventFetch(pending->second, event_id);
    }

    auto future   = rocprofvis_controller_future_alloc();
    auto outArray = rocprofvis_controller_array_alloc(0);
    ROCPROFVIS_ASSERT(future != nullptr);
    ROCPROFVIS_ASSERT(outArray != nullptr);

    rocprofvis_result_t result = rocprofvis_controller_get_indexed_property_async(
        m_trace_controller, m_trace_controller, kRPVControllerSystemEventDataCallStackIndexed,
        event_id, 1, future, outArray);

    if(result == kRocProfVisResultSuccess)
    {
        RequestInfo request_info;
        request_info.request_array      = outArray;
        request_info.request_future     = future;
        request_info.request_obj_handle = nullptr;
        request_info.request_args       = nullptr;
        request_info.request_id         = request_id;
        request_info.loading_state      = RequestState::kLoading;
        request_info.request_type       = RequestType::kFetchEventCallStack;
        request_info.custom_params      = std::make_shared<EventRequestParams>(event_id);

        m_requests.emplace(request_info.request_id, request_info);
        return true;
    }
    else
    {
        spdlog::error("Failed to fetch event call stack data for event id {}, result: {}",
                      event_id, static_cast<int>(result));
        rocprofvis_controller_future_free(future);
        rocprofvis_controller_array_free(outArray);
        return false;
    }
}

rocprofvis_result_t
DataProvider::GetString(rocprofvis_handle_t* handle, rocprofvis_property_t property,
                        uint64_t index, std::string& out_string)
{
    uint32_t length = 0;
    out_string.clear();

    rocprofvis_result_t result =
        rocprofvis_controller_get_string(handle, property, index, nullptr, &length);
    if(result != kRocProfVisResultSuccess || length == 0)
    {
        return result;
    }

    out_string.resize(length);
    result = rocprofvis_controller_get_string(
        handle, property, index, const_cast<char*>(out_string.c_str()), &length);
    return result;
}

std::string
DataProvider::GetString(rocprofvis_handle_t* handle, rocprofvis_property_t property,
                        uint64_t index)
{
    std::string         str;
    rocprofvis_result_t result = GetString(handle, property, index, str);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    return str;
}

ComputeDataModel&
DataProvider::ComputeModel()
{
    return m_compute_model;
}

bool
DataProvider::FetchMetrics(const MetricsRequestParams& metrics_params)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot fetch, provider not ready or error, state: {}",
                      static_cast<int>(m_state));
        return false;
    }
    uint64_t request_id = RequestIdBuilder::MakeClientRequestId(RequestType::kFetchMetrics, metrics_params.m_client_id);
    auto it = m_requests.find(request_id);
    if(it == m_requests.end())
    {
        rocprofvis_controller_future_t*    future = rocprofvis_controller_future_alloc();
        rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
        rocprofvis_controller_metrics_container_t* output =
            rocprofvis_controller_metrics_container_alloc();
        ROCPROFVIS_ASSERT(future && args && output);
        rocprofvis_result_t result = rocprofvis_controller_set_uint64(
            args, kRPVControllerMetricArgsWorkloadId, 0, metrics_params.m_workload_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        for(size_t i = 0; i < metrics_params.m_kernel_ids.size(); i++)
        {
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerMetricArgsKernelIdIndexed, i,
                static_cast<uint64_t>(metrics_params.m_kernel_ids[i]));
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        }
        result =
            rocprofvis_controller_set_uint64(args, kRPVControllerMetricArgsNumKernels, 0,
                                             metrics_params.m_kernel_ids.size());
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        result =
            rocprofvis_controller_set_uint64(args, kRPVControllerMetricArgsNumMetrics, 0,
                                             metrics_params.m_metric_ids.size());
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        for(size_t i = 0; i < metrics_params.m_metric_ids.size(); i++)
        {
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerMetricArgsMetricCategoryIdIndexed, i,
                static_cast<uint64_t>(metrics_params.m_metric_ids[i].category_id));
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            if(metrics_params.m_metric_ids[i].table_id)
            {
                result = rocprofvis_controller_set_uint64(
                    args, kRPVControllerMetricArgsMetricTableIdIndexed, i,
                    static_cast<uint64_t>(
                        metrics_params.m_metric_ids[i].table_id.value()));
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            }
            if(metrics_params.m_metric_ids[i].entry_id)
            {
                result = rocprofvis_controller_set_uint64(
                    args, kRPVControllerMetricArgsMetricEntryIdIndexed, i,
                    static_cast<uint64_t>(
                        metrics_params.m_metric_ids[i].entry_id.value()));
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            }
        }
        result = rocprofvis_controller_metric_fetch_async(m_trace_controller, args,
                                                          future, output);
        if(result == kRocProfVisResultSuccess)
        {
            m_requests.emplace(
                request_id,
                RequestInfo{ request_id, future, nullptr, output, args,
                             RequestState::kLoading, RequestType::kFetchMetrics,
                             std::make_shared<MetricsRequestParams>(metrics_params) });
            return true;
        }
        else
        {
            spdlog::error("Failed to fetch metrics, result: {}",
                          static_cast<int>(result));
            rocprofvis_controller_future_free(future);
            rocprofvis_controller_arguments_free(args);
            rocprofvis_controller_metrics_container_free(output);
            return false;
        }
    }
    else
    {
        spdlog::debug("Request for metrics is already pending");
    }
    return false;
}

bool
DataProvider::LastMetricsFetchSucceeded(uint64_t client_id) const
{
    auto it = m_metrics_fetch_succeeded.find(client_id);
    return it != m_metrics_fetch_succeeded.end() && it->second;
}

bool
DataProvider::FetchMetricPivotTable(const ComputeTableRequestParams& params)
{
    if (m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot fetch pivot table, provider not ready or error, state: {}",
                      static_cast<int>(m_state));
        return false;
    }

    auto it = m_requests.find(METRIC_PIVOT_TABLE_REQUEST_ID);
    if (it == m_requests.end())
    {
        // Get the table handle
        rocprofvis_handle_t* table_handle = nullptr;
        rocprofvis_result_t  result       = rocprofvis_controller_get_object(
            m_trace_controller, kRPVControllerKernelMetricTable, 0, &table_handle);

        ROCPROFVIS_ASSERT(table_handle);

        // Allocate arguments
        rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
        ROCPROFVIS_ASSERT(args);

        // Set workload ID
        result = rocprofvis_controller_set_uint64(
            (rocprofvis_handle_t*)args,
            kRPVControllerCPTArgsWorkloadId,
            0,
            params.m_workload_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        // Set number of metric selectors
        result = rocprofvis_controller_set_uint64(
            (rocprofvis_handle_t*)args,
            kRPVControllerCPTArgsNumMetricSelectors,
            0,
            params.m_metric_selectors.size());
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        // Set metric selectors (indexed)
        for (size_t i = 0; i < params.m_metric_selectors.size(); i++)
        {
            result = rocprofvis_controller_set_string(
                (rocprofvis_handle_t*)args,
                kRPVControllerCPTArgsMetricSelectorIndexed,
                i,
                params.m_metric_selectors[i].c_str());
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        }

        // Set sort column index
        result = rocprofvis_controller_set_uint64(
            (rocprofvis_handle_t*)args,
            kRPVControllerCPTArgsSortColumnIndex,
            0,
            params.m_sort_column_index);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        // Set sort order
        result = rocprofvis_controller_set_uint64(
            (rocprofvis_handle_t*)args,
            kRPVControllerCPTArgsSortOrder,
            0,
            static_cast<uint64_t>(params.m_sort_order));
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        // Set number of column filters
        result = rocprofvis_controller_set_uint64(
            (rocprofvis_handle_t*)args,
            kRPVControllerCPTArgsNumColumnFilters,
            0,
            params.m_column_filters.size());
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        // Set column filters (indexed)
        uint64_t filter_idx = 0;
        for (const auto& [column_index, filter_expr] : params.m_column_filters)
        {
            result = rocprofvis_controller_set_uint64(
                (rocprofvis_handle_t*)args,
                kRPVControllerCPTArgsFilterColumnIndexIndexed,
                filter_idx,
                column_index);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_set_string(
                (rocprofvis_handle_t*)args,
                kRPVControllerCPTArgsFilterExpressionIndexed,
                filter_idx,
                filter_expr.c_str());
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            filter_idx++;
        }

        // Allocate future and array
        rocprofvis_controller_future_t* future = rocprofvis_controller_future_alloc();
        ROCPROFVIS_ASSERT(future);

        rocprofvis_controller_array_t* array = rocprofvis_controller_array_alloc(0);
        ROCPROFVIS_ASSERT(array);

        // Fetch table asynchronously
        result = rocprofvis_controller_table_fetch_async(
            m_trace_controller, table_handle, args, future, array);

        if (result == kRocProfVisResultSuccess)
        {
            m_requests.emplace(
                METRIC_PIVOT_TABLE_REQUEST_ID,
                RequestInfo{METRIC_PIVOT_TABLE_REQUEST_ID, future, array, table_handle, args,
                           RequestState::kLoading, RequestType::kFetchMetricPivotTable,
                           std::make_shared<ComputeTableRequestParams>(params)});
            return true;
        }
        else
        {
            spdlog::error("Failed to fetch metric pivot table, result: {}",
                         static_cast<int>(result));
            rocprofvis_controller_future_free(future);
            rocprofvis_controller_array_free(array);
            rocprofvis_controller_arguments_free(args);
            return false;
        }
    }
    else
    {
        spdlog::debug("Request for metric pivot table is already pending");
    }
    return false;
}

void DataProvider::SetFetchMetricsCallback(
    const std::function<void(const std::string&, uint64_t, bool)>& callback)
{
    m_metrics_fetch_callback = callback;
}

void
DataProvider::SetFetchPcSamplingCallback(
    const std::function<void(const std::string&, PcSamplingLayer, uint32_t,
                             uint64_t, uint32_t, uint64_t,
                             rocprofvis_result_t)>& callback)
{
    m_pc_sampling_fetch_callback = callback;
}

bool
DataProvider::FetchPcSampling(const PcSamplingRequestParams& params)
{
    if(m_state != ProviderState::kReady)
    {
        spdlog::debug("Cannot fetch PC sampling, provider not ready, state: {}",
                      static_cast<int>(m_state));
        return false;
    }

    const uint64_t request_id =
        RequestIdBuilder::MakeClientRequestId(RequestType::kFetchPcSampling,
            static_cast<uint64_t>(params.m_layer));

    if(m_requests.count(request_id))
    {
        // A same-layer request is still in flight (or being cancelled). Store the
        // new params as a replacement — HandleRequests will submit it automatically
        // once the old future clears, eliminating the retry loop in the view.
        rocprofvis_controller_future_cancel(m_requests.at(request_id).request_future);
        m_pc_sampling_replacements.insert_or_assign(request_id, params);
        spdlog::debug("PC sampling {} request queued as replacement",
                      static_cast<uint32_t>(params.m_layer));
        return true;
    }

    rocprofvis_controller_future_t*    future = rocprofvis_controller_future_alloc();
    rocprofvis_controller_arguments_t* args   = rocprofvis_controller_arguments_alloc();

    rocprofvis_handle_t* workload_handle = nullptr;
    rocprofvis_handle_t* kernel_handle   = nullptr;
    rocprofvis_handle_t* pc_handle       = nullptr;

    rocprofvis_controller_get_object(
        m_trace_controller, kRPVControllerWorkloadById, params.m_workload_id, &workload_handle);
    if(workload_handle)
        rocprofvis_controller_get_object(
            workload_handle, kRPVControllerWorkloadKernelById, params.m_kernel_id, &kernel_handle);
    if(kernel_handle)
        rocprofvis_controller_get_object(
            kernel_handle, kRPVControllerKernelPcSampling, 0, &pc_handle);

    if(!future || !args || !pc_handle)
    {
        if(future) rocprofvis_controller_future_free(future);
        if(args) rocprofvis_controller_arguments_free(args);
        return false;
    }

    rocprofvis_controller_set_uint64(args, kRPVControllerPcSamplingArgsKernelId, 0,
                                     params.m_kernel_id);
    rocprofvis_controller_set_uint64(args, kRPVControllerPcSamplingArgsSourceFileUuid, 0,
                                     params.m_source_file_uuid);

    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(params.m_layer)
    {
        case PcSamplingLayer::kIsa:
            result = rocprofvis_controller_pc_sampling_fetch_isa_lines_async(
                m_trace_controller, args, future, pc_handle);
            break;
        case PcSamplingLayer::kSource:
            result = rocprofvis_controller_set_uint64(
                args, kRPVControllerPcSamplingArgsWorkloadId, 0, params.m_workload_id);
            if(result == kRocProfVisResultSuccess)
            {
                result = rocprofvis_controller_pc_sampling_fetch_source_async(
                    m_trace_controller, args, future, pc_handle);
            }
            break;
        case PcSamplingLayer::kStalls:
            rocprofvis_controller_set_uint64(
                args, kRPVControllerPcSamplingArgsIncludeInstructionSamples, 0,
                PcSamplingData::INSTRUCTION_SAMPLES_ENABLED ? 1 : 0);
            result = rocprofvis_controller_pc_sampling_fetch_stalls_async(
                m_trace_controller, args, future, pc_handle);
            break;
    }

    if(result == kRocProfVisResultSuccess)
    {
        m_requests.emplace(
            request_id,
            RequestInfo{ request_id, future, nullptr, pc_handle, args,
                         RequestState::kLoading, RequestType::kFetchPcSampling,
                         std::make_shared<PcSamplingRequestParams>(params) });
        return true;
    }

    rocprofvis_controller_future_free(future);
    rocprofvis_controller_arguments_free(args);
    spdlog::error("Failed to fetch PC sampling, result: {}", static_cast<int>(result));
    return false;
}

rocprofvis_handle_t*
DataProvider::GetWorkloadSourceSamplingHandle(uint32_t workload_id) const
{
    rocprofvis_handle_t* workload_handle = nullptr;
    rocprofvis_handle_t* sampling_handle = nullptr;
    if(rocprofvis_controller_get_object(m_trace_controller, kRPVControllerWorkloadById,
                                        workload_id, &workload_handle) ==
       kRocProfVisResultSuccess)
    {
        rocprofvis_controller_get_object(workload_handle, kRPVControllerWorkloadSourceSampling,
                                          0, &sampling_handle);
    }
    return sampling_handle;
}

uint64_t
DataProvider::WorkloadSourceSamplingRequestId(uint32_t workload_id)
{
    return RequestIdBuilder::MakeClientRequestId(RequestType::kFetchWorkloadSourceSampling,
                                                 workload_id);
}

void
DataProvider::SetWorkloadSourceSamplingReadyCallback(
    const std::function<void(uint32_t)>& callback)
{
    m_workload_source_sampling_ready_callback = callback;
}

bool
DataProvider::FetchWorkloadSourceSampling(uint32_t workload_id)
{
    const WorkloadInfo* workload = m_compute_model.GetWorkload(workload_id);
    if(m_state != ProviderState::kReady || !workload)
    {
        return false;
    }

    const uint64_t request_id = WorkloadSourceSamplingRequestId(workload_id);
    const PcSamplingLayerState state = workload->source_sampling_data.state;
    if(state == PcSamplingLayerState::kRead || state == PcSamplingLayerState::kUnsupported ||
       IsRequestPending(request_id))
    {
        return true;
    }

    rocprofvis_handle_t* sampling_handle = GetWorkloadSourceSamplingHandle(workload_id);
    if(!sampling_handle)
    {
        return false;
    }

    std::unique_ptr<rocprofvis_controller_future_t,
                    decltype(&rocprofvis_controller_future_free)>
        future(rocprofvis_controller_future_alloc(), &rocprofvis_controller_future_free);
    std::unique_ptr<rocprofvis_controller_arguments_t,
                    decltype(&rocprofvis_controller_arguments_free)>
        args(rocprofvis_controller_arguments_alloc(), &rocprofvis_controller_arguments_free);
    if(!future || !args ||
       rocprofvis_controller_set_uint64(args.get(), kRPVControllerPcSamplingArgsWorkloadId,
                                        0, workload_id) != kRocProfVisResultSuccess)
    {
        return false;
    }

    const rocprofvis_result_t result = rocprofvis_controller_pc_sampling_fetch_workload_source_async(
        m_trace_controller, args.get(), future.get(), sampling_handle);
    if(result != kRocProfVisResultSuccess)
    {
        spdlog::error("Failed to start source sampling for workload {}, result: {}",
                      workload_id, static_cast<int>(result));
        return false;
    }

    m_requests.emplace(
        request_id,
        RequestInfo{ request_id, future.get(), nullptr, sampling_handle, args.get(),
                     RequestState::kLoading, RequestType::kFetchWorkloadSourceSampling,
                     std::make_shared<WorkloadSourceSamplingRequestParams>(workload_id) });
    future.release();
    args.release();
    return true;
}

void
DataProvider::ProcessLoadComputeTrace(RequestInfo& req)
{
    m_state = ProviderState::kError;
    if(req.response_code != kRocProfVisResultSuccess)
    {
        spdlog::error("Failed to load trace file: {}, error code: {}",
                      m_model.GetTraceFilePath(), req.response_code);

        if(m_trace_data_ready_callback)
        {
            m_trace_data_ready_callback(m_model.GetTraceFilePath(), req.response_code);
        }
        return;
    }
    LoadAnalysisInfo();

    uint64_t            num_workloads = 0;
    rocprofvis_result_t result        = rocprofvis_controller_get_uint64(
        m_trace_controller, kRPVControllerNumWorkloads, 0, &num_workloads);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    for(uint64_t workload_index = 0; workload_index < num_workloads; workload_index++)
    {
        LoadWorkload(workload_index);
    }
    m_state = ProviderState::kReady;

    if(m_trace_data_ready_callback)
    {
        m_trace_data_ready_callback(m_model.GetTraceFilePath(), kRocProfVisResultSuccess);
    }
}

inline void
DataProvider::LoadAnalysisInfo()
{
    // Metadata is best-effort: a missing value leaves its field empty.
    AnalysisInfo analysis_info;
    GetString(m_trace_controller, kRPVControllerComputeProfilerVersion, 0,
              analysis_info.profiler_version);
    GetString(m_trace_controller, kRPVControllerComputeProfilerGitVersion, 0,
              analysis_info.profiler_git_version);
    GetString(m_trace_controller, kRPVControllerComputeSchemaVersion, 0,
              analysis_info.schema_version);
    m_compute_model.SetAnalysisInfo(analysis_info);
}

inline void
DataProvider::LoadWorkload(uint64_t workload_index)
{
    rocprofvis_handle_t* workload_handle = nullptr;
    rocprofvis_result_t  result          = rocprofvis_controller_get_object(
        m_trace_controller, kRPVControllerWorkloadIndexed, workload_index,
        &workload_handle);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && workload_handle);
    uint64_t     uint64_data = 0;
    WorkloadInfo workload;
    result = rocprofvis_controller_get_uint64(workload_handle, kRPVControllerWorkloadId,
                                              0, &uint64_data);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    workload.id          = static_cast<uint32_t>(uint64_data);
    workload.name        = GetString(workload_handle, kRPVControllerWorkloadName, 0);

    LoadSystemInfo(workload, workload_handle);

    LoadProfilingConfig(workload, workload_handle);

    // Parse the memory-chart layout JSON once here so the view never re-parses it.
    std::string memory_chart_json =
        GetString(workload_handle, kRPVControllerWorkloadMemoryChartLayout, 0);
    if(!memory_chart_json.empty())
    {
        std::string memory_chart_error;
        if(!MemChartLayout::ParseFromString(memory_chart_json, workload.memory_chart_layout,
                                            &memory_chart_error))
        {
            spdlog::warn("Workload {} memory-chart layout blob invalid: {}", workload.id,
                         memory_chart_error);
        }
    }

    LoadMetricList(workload, workload_handle);

    LoadValueNames(workload, workload_handle);

    LoadKernels(workload, workload_handle);

    LoadRoofLine(workload, workload_handle);

    m_compute_model.AddWorkload(workload);
}

inline void
DataProvider::LoadSystemInfo(WorkloadInfo& workload,
                             rocprofvis_handle_t* workload_handle)
{
    uint64_t num_entries = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        workload_handle, kRPVControllerWorkloadSystemInfoNumEntries, 0, &num_entries);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    workload.system_info.resize(2);
    workload.system_info[0].resize(num_entries);
    workload.system_info[1].resize(num_entries);
    for(uint64_t i = 0; i < num_entries; i++)
    {
        workload.system_info[0][i] = GetString(
            workload_handle, kRPVControllerWorkloadSystemInfoEntryNameIndexed, i);
        workload.system_info[1][i] = GetString(
            workload_handle, kRPVControllerWorkloadSystemInfoEntryValueIndexed, i);
    }
}

inline void
DataProvider::LoadProfilingConfig(WorkloadInfo&        workload,
                                  rocprofvis_handle_t* workload_handle)
{
    uint64_t num_entries = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        workload_handle, kRPVControllerWorkloadConfigurationNumEntries, 0, &num_entries);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    workload.profiling_config.resize(2);
    workload.profiling_config[0].resize(num_entries);
    workload.profiling_config[1].resize(num_entries);
    for(uint64_t i = 0; i < num_entries; i++)
    {
        workload.profiling_config[0][i] = GetString(
            workload_handle, kRPVControllerWorkloadConfigurationEntryNameIndexed, i);
        workload.profiling_config[1][i] = GetString(
            workload_handle, kRPVControllerWorkloadConfigurationEntryValueIndexed, i);
    }
}

inline void
DataProvider::LoadMetricList(WorkloadInfo& workload, rocprofvis_handle_t* workload_handle)
{
    uint64_t            uint64_data = 0;
    uint64_t num_entries = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        workload_handle, kRPVControllerWorkloadNumAvailableMetrics, 0, &num_entries);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    workload.available_metrics.list.resize(num_entries);
    for(uint64_t j = 0; j < num_entries; j++)
    {
        result = rocprofvis_controller_get_uint64(
            workload_handle, kRPVControllerWorkloadAvailableMetricCategoryIdIndexed, j,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        workload.available_metrics.list[j].index = static_cast<size_t>(j);
        workload.available_metrics.list[j].category_id =
            static_cast<uint32_t>(uint64_data);
        result = rocprofvis_controller_get_uint64(
            workload_handle, kRPVControllerWorkloadAvailableMetricTableIdIndexed, j,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        workload.available_metrics.list[j].table_id = static_cast<uint32_t>(uint64_data);
        workload.available_metrics.list[j].name     = GetString(
            workload_handle, kRPVControllerWorkloadAvailableMetricNameIndexed, j);
        workload.available_metrics.list[j].description = GetString(
            workload_handle, kRPVControllerWorkloadAvailableMetricDescriptionIndexed, j);
        workload.available_metrics.list[j].unit = GetString(
            workload_handle, kRPVControllerWorkloadAvailableMetricUnitIndexed, j);
        AvailableMetrics::Category& category =
            workload.available_metrics
                .tree[workload.available_metrics.list[j].category_id];
        category.id   = workload.available_metrics.list[j].category_id;
        category.name = GetString(
            workload_handle, kRPVControllerWorkloadAvailableMetricCategoryNameIndexed, j);
        AvailableMetrics::Table& table =
            category.tables[workload.available_metrics.list[j].table_id];
        table.id   = workload.available_metrics.list[j].table_id;
        table.name = GetString(workload_handle,
                               kRPVControllerWorkloadAvailableMetricTableNameIndexed, j);
        result = rocprofvis_controller_get_uint64(
            workload_handle, kRPVControllerWorkloadAvailableMetricEntryIdIndexed, j,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        uint32_t entry_id = static_cast<uint32_t>(uint64_data);
        workload.available_metrics.list[j].id = entry_id;
        table.entries.insert({ entry_id, workload.available_metrics.list[j] });
    }
}

inline void
DataProvider::LoadValueNames(WorkloadInfo& workload, rocprofvis_handle_t* workload_handle)
{
    uint64_t num_value_names = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        workload_handle, kRPVControllerWorkloadNumMetricValueNames, 0, &num_value_names);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    for(uint64_t k = 0; k < num_value_names; k++)
    {
        uint64_t cat_id = 0;
        uint64_t tbl_id = 0;
        result          = rocprofvis_controller_get_uint64(
            workload_handle, kRPVControllerWorkloadMetricValueNameCategoryIdIndexed, k,
            &cat_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        result = rocprofvis_controller_get_uint64(
            workload_handle, kRPVControllerWorkloadMetricValueNameTableIdIndexed, k,
            &tbl_id);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        std::string name = GetString(
            workload_handle, kRPVControllerWorkloadMetricValueNameStringIndexed, k);
        auto cat_it = workload.available_metrics.tree.find(static_cast<uint32_t>(cat_id));
        if(cat_it != workload.available_metrics.tree.end())
        {
            auto tbl_it = cat_it->second.tables.find(static_cast<uint32_t>(tbl_id));
            if(tbl_it != cat_it->second.tables.end())
            {
                tbl_it->second.value_names.push_back(std::move(name));
            }
        }
    }
}

inline void
DataProvider::LoadKernels(WorkloadInfo& workload, rocprofvis_handle_t* workload_handle)
{
    uint64_t uint64_data = 0;
    uint64_t num_entries = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        workload_handle, kRPVControllerWorkloadNumKernels, 0, &num_entries);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    for(uint64_t j = 0; j < num_entries; j++)
    {
        rocprofvis_handle_t* kernel_handle = nullptr;
        result                             = rocprofvis_controller_get_object(
            workload_handle, kRPVControllerWorkloadKernelIndexed, j, &kernel_handle);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && kernel_handle);
        KernelInfo kernel;
        result = rocprofvis_controller_get_uint64(kernel_handle, kRPVControllerKernelId,
                                                  0, &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        kernel.id               = static_cast<uint32_t>(uint64_data);
        kernel.name             = GetString(kernel_handle, kRPVControllerKernelName, 0);
        kernel.dispatch_metrics = {};
        result = rocprofvis_controller_get_uint64(
            kernel_handle, kRPVControllerKernelHasIsaLines, 0, &uint64_data);
        kernel.has_isa_lines = (result == kRocProfVisResultSuccess) && (uint64_data != 0);
        result                  = rocprofvis_controller_get_uint64(
            kernel_handle, kRPVControllerKernelInvocationCount, 0, &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        kernel.dispatch_metrics[KernelInfo::InvocationCount] = uint64_data;
        result = rocprofvis_controller_get_uint64(
            kernel_handle, kRPVControllerKernelDurationTotal, 0, &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        kernel.dispatch_metrics[KernelInfo::DurationTotal] = uint64_data;
        result = rocprofvis_controller_get_uint64(
            kernel_handle, kRPVControllerKernelDurationMin, 0, &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        kernel.dispatch_metrics[KernelInfo::DurationMin] = uint64_data;
        result = rocprofvis_controller_get_uint64(
            kernel_handle, kRPVControllerKernelDurationMax, 0, &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        kernel.dispatch_metrics[KernelInfo::DurationMax] = uint64_data;
        result = rocprofvis_controller_get_uint64(
            kernel_handle, kRPVControllerKernelDurationMean, 0, &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        kernel.dispatch_metrics[KernelInfo::DurationMean] = uint64_data;
        result = rocprofvis_controller_get_uint64(
            kernel_handle, kRPVControllerKernelDurationMedian, 0, &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        kernel.dispatch_metrics[KernelInfo::DurationMedian] = uint64_data;
        workload.kernels[kernel.id] = std::move(kernel);
    }
}

inline void
DataProvider::LoadPcSamplingCodeObjects(KernelInfo&          kernel,
                                        rocprofvis_handle_t* pc_handle)
{
    uint64_t num_code_objects = 0;
    if(kRocProfVisResultSuccess !=
       rocprofvis_controller_get_uint64(pc_handle, kRPVControllerPCSamplingNumCodeObjects,
                                        0, &num_code_objects))
        return;

    uint64_t num_instruction_lines = 0;
    rocprofvis_controller_get_uint64(pc_handle, kRPVControllerPCSamplingNumInstructionLines, 0,
                                     &num_instruction_lines);
    uint64_t num_kernel_symbols = 0;
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingNumKernelSymbols, 0, &num_kernel_symbols);

    kernel.pc_sampling_data.code_objects.clear();
    kernel.pc_sampling_data.code_objects.resize(num_code_objects);
    kernel.pc_sampling_data.instruction_type_lookup_map.clear();
    std::unordered_map<uint64_t, CodeObjectStore*> code_objects_by_uuid;
    code_objects_by_uuid.reserve(num_code_objects);
    for(uint64_t i = 0; i < num_code_objects; i++)
    {
        CodeObjectStore& code_object = kernel.pc_sampling_data.code_objects[i];
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingCodeObjectUuid, i,
            &code_object.code_object_uuid);
        code_objects_by_uuid.emplace(code_object.code_object_uuid, &code_object);
    }

    for(uint64_t si = 0; si < num_kernel_symbols; si++)
    {
        KernelSymbol kernel_symbol;
        LoadPcSamplingKernelSymbol(kernel_symbol, pc_handle, si);
        auto code_object_it = code_objects_by_uuid.find(kernel_symbol.code_object_uuid);
        if(code_object_it == code_objects_by_uuid.end())
        {
            spdlog::debug("Skipping kernel symbol {} with unknown code object {}", si,
                          kernel_symbol.code_object_uuid);
            continue;
        }
        code_object_it->second->kernel_symbols.emplace_back(std::move(kernel_symbol));
    }

    std::unordered_map<uint64_t, KernelSymbol*> kernel_symbols_by_uuid;
    kernel_symbols_by_uuid.reserve(num_kernel_symbols);
    for(CodeObjectStore& code_object : kernel.pc_sampling_data.code_objects)
    {
        for(KernelSymbol& kernel_symbol : code_object.kernel_symbols)
        {
            kernel_symbols_by_uuid.emplace(kernel_symbol.kernel_symbol_uuid, &kernel_symbol);
        }
    }

    for(uint64_t ii = 0; ii < num_instruction_lines; ii++)
    {
        uint64_t kernel_symbol_uuid = 0;
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingInstructionLineKernelSymbolUuid, ii,
            &kernel_symbol_uuid);
        auto kernel_symbol_it = kernel_symbols_by_uuid.find(kernel_symbol_uuid);
        if(kernel_symbol_it == kernel_symbols_by_uuid.end())
        {
            spdlog::debug("Skipping ISA line {} with unknown kernel symbol {}", ii,
                          kernel_symbol_uuid);
            continue;
        }
        InstructionLine instruction_line;
        LoadPcSamplingInstructionLine(
            instruction_line, kernel.pc_sampling_data.instruction_type_lookup_map,
            pc_handle, ii);
        kernel_symbol_it->second->instruction_lines.emplace_back(std::move(instruction_line));
    }
}

inline void
DataProvider::LoadPcSamplingKernelSymbol(KernelSymbol&        kernel_symbol,
                                         rocprofvis_handle_t* pc_handle,
                                         uint64_t             index)
{
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingKernelSymbolUuid, index,
        &kernel_symbol.kernel_symbol_uuid);
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingKernelSymbolCodeObjectUuid, index,
        &kernel_symbol.code_object_uuid);
}

inline void DataProvider::LoadPcSamplingInstructionLine(
    InstructionLine&                          instruction_line,
    std::unordered_map<uint64_t, std::string>& instruction_type_lookup_map,
    rocprofvis_handle_t*                       pc_handle,
    uint64_t                                   index)
{
    uint64_t instruction_uuid = 0;
    rocprofvis_controller_get_uint64(pc_handle, kRPVControllerPCSamplingInstructionLineUuid, index,
                                     &instruction_uuid);
    instruction_line.instruction_uuid = instruction_uuid;
    instruction_line.instruction_type_uuid.reset();
    uint64_t instruction_type_uuid = 0;
    if(rocprofvis_controller_get_uint64(
           pc_handle, kRPVControllerPCSamplingInstructionLineInstructionTypeUuid, index,
           &instruction_type_uuid) == kRocProfVisResultSuccess)
    {
        instruction_line.instruction_type_uuid = instruction_type_uuid;
        const auto [lookup_it, inserted] =
            instruction_type_lookup_map.try_emplace(instruction_type_uuid);
        if(inserted)
        {
            lookup_it->second = GetString(
                pc_handle, kRPVControllerPCSamplingInstructionLineInstructionType, index);
        }
    }
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingInstructionLineCodeObjectOffset, index,
        &instruction_line.code_object_offset);
    instruction_line.instruction =
        GetString(pc_handle, kRPVControllerPCSamplingInstructionLineInstruction, index);
}

inline void
DataProvider::LoadPcSamplingInstructionSourceLines(KernelInfo&          kernel,
                                                   rocprofvis_handle_t* pc_handle)
{
    uint64_t num_instruction_source_lines = 0;
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingNumInstructionSourceLines, 0,
        &num_instruction_source_lines);
    kernel.pc_sampling_data.instruction_source_lines.resize(num_instruction_source_lines);
    for(uint64_t i = 0; i < num_instruction_source_lines; i++)
    {
        InstructionSourceLine& source_line =
            kernel.pc_sampling_data.instruction_source_lines[i];
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingInstructionSourceLineInstructionUuid, i,
            &source_line.instruction_uuid);
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingInstructionSourceLineSourceLineUuid, i,
            &source_line.source_line_uuid);
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingInstructionSourceLineSourceFileUuid, i,
            &source_line.source_file_uuid);
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingInstructionSourceLineFrameIndex, i,
            &source_line.frame_index);
    }
}

// Unset when the controller has no value for the row: NULL in the trace is
// distinct from a measured zero.
static std::optional<uint64_t>
read_optional_uint64(rocprofvis_handle_t* handle, rocprofvis_property_t property,
                     uint64_t index)
{
    uint64_t value = 0;
    return rocprofvis_controller_get_uint64(handle, property, index, &value) ==
                   kRocProfVisResultSuccess
               ? std::optional<uint64_t>(value)
               : std::nullopt;
}

static std::optional<double>
read_optional_double(rocprofvis_handle_t* handle, rocprofvis_property_t property,
                     uint64_t index)
{
    double value = 0.0;
    return rocprofvis_controller_get_double(handle, property, index, &value) ==
                   kRocProfVisResultSuccess
               ? std::optional<double>(value)
               : std::nullopt;
}

static PcSampleState
read_pc_sample_state(rocprofvis_handle_t* pc_handle, uint64_t index)
{
    PcSampleState state;
    rocprofvis_controller_get_uint64(pc_handle, kRPVControllerPCSamplingPcSampleStateUuid,
                                     index, &state.pc_sample_state_uuid);
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingPcSampleStateInstructionUuid, index,
        &state.instruction_uuid);
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingPcSampleStateSourceLineUuid, index,
        &state.source_line_uuid);
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingPcSampleStateTotalCount, index,
        &state.total_count);
    state.issue_count = read_optional_uint64(
        pc_handle, kRPVControllerPCSamplingPcSampleStateIssueCount, index);
    state.stall_count = read_optional_uint64(
        pc_handle, kRPVControllerPCSamplingPcSampleStateStallCount, index);
    state.wave_occupancy_percent = read_optional_double(
        pc_handle, kRPVControllerPCSamplingPcSampleStateWaveOccupancyPercent, index);
    state.active_thread_percent = read_optional_double(
        pc_handle, kRPVControllerPCSamplingPcSampleStateActiveThreadPercent, index);
    return state;
}

inline void
DataProvider::LoadPcSamplingStates(std::vector<PcSampleState>& states,
                                    rocprofvis_handle_t* pc_handle)
{
    uint64_t num_sampling_states = 0;
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingNumPcSampleStates, 0,
        &num_sampling_states);

    states.resize(num_sampling_states);
    for(uint64_t i = 0; i < num_sampling_states; i++)
    {
        states[i] = read_pc_sample_state(pc_handle, i);
    }
}

inline void
DataProvider::LoadPcSamplingStallReasons(std::vector<PcSampleStallReason>& reasons,
                                          rocprofvis_handle_t* pc_handle)
{
    uint64_t num_stall_reasons = 0;
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingNumPcSampleStallReasons, 0,
        &num_stall_reasons);

    reasons.resize(num_stall_reasons);
    for(uint64_t i = 0; i < num_stall_reasons; i++)
    {
        PcSampleStallReason& reason = reasons[i];
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingPcSampleStallReasonStateUuid, i,
            &reason.pc_sample_state_uuid);
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingPcSampleStallReasonLookupUuid, i,
            &reason.pc_sample_stall_reason_lookup_uuid);
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingPcSampleStallReasonCount, i,
            &reason.count);
    }
}

inline void
DataProvider::LoadPcSamplingStallReasonLookups(
    std::vector<PcSampleStallReasonLookup>& lookups, rocprofvis_handle_t* pc_handle)
{
    uint64_t num_stall_reason_lookups = 0;
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingNumPcSampleStallReasonLookups, 0,
        &num_stall_reason_lookups);

    lookups.resize(num_stall_reason_lookups);
    for(uint64_t i = 0; i < num_stall_reason_lookups; i++)
    {
        PcSampleStallReasonLookup& lookup = lookups[i];
        rocprofvis_controller_get_uint64(
            pc_handle,
            kRPVControllerPCSamplingPcSampleStallReasonLookupRecordUuid, i,
            &lookup.pc_sample_stall_reason_lookup_uuid);
        lookup.text = GetString(
            pc_handle, kRPVControllerPCSamplingPcSampleStallReasonLookupText, i);
    }
}

inline void
DataProvider::LoadPcSamplingInstructionSamples(KernelInfo&          kernel,
                                               rocprofvis_handle_t* pc_handle)
{
    uint64_t num_samples = 0;
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingNumInstructionSamples, 0, &num_samples);

    std::vector<InstructionSample>& samples = kernel.pc_sampling_data.instruction_samples;
    samples.clear();
    samples.resize(num_samples);
    for(uint64_t i = 0; i < num_samples; i++)
    {
        InstructionSample& sample = samples[i];
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingInstructionSampleStateUuid, i,
            &sample.pc_sample_state_uuid);
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingInstructionSampleLookupUuid, i,
            &sample.instruction_sample_lookup_uuid);
        uint64_t count = 0;
        if(rocprofvis_controller_get_uint64(
               pc_handle, kRPVControllerPCSamplingInstructionSampleCount, i, &count) ==
           kRocProfVisResultSuccess)
        {
            sample.count = count;
        }
    }
}

inline void
DataProvider::LoadPcSamplingInstructionSampleLookups(KernelInfo&          kernel,
                                                     rocprofvis_handle_t* pc_handle)
{
    uint64_t num_lookups = 0;
    rocprofvis_controller_get_uint64(
        pc_handle, kRPVControllerPCSamplingNumInstructionSampleLookups, 0, &num_lookups);

    std::vector<InstructionSampleLookup>& lookups =
        kernel.pc_sampling_data.instruction_sample_lookups;
    lookups.clear();
    lookups.resize(num_lookups);
    for(uint64_t i = 0; i < num_lookups; i++)
    {
        InstructionSampleLookup& lookup = lookups[i];
        rocprofvis_controller_get_uint64(
            pc_handle, kRPVControllerPCSamplingInstructionSampleLookupRecordUuid, i,
            &lookup.instruction_sample_lookup_uuid);
        lookup.text =
            GetString(pc_handle, kRPVControllerPCSamplingInstructionSampleLookupText, i);
    }
}

inline std::optional<uint64_t>
DataProvider::MergePcSamplingSourceFileMetadata(std::vector<SourceFile>& files,
                                                rocprofvis_handle_t*     pc_handle)
{
    uint64_t num_source_files = 0;
    if(rocprofvis_controller_get_uint64(pc_handle, kRPVControllerPCSamplingNumSourceFiles,
                                        0, &num_source_files) != kRocProfVisResultSuccess)
    {
        return std::nullopt;
    }
    if(num_source_files == 0)
    {
        return num_source_files;
    }

    std::vector<SourceFile> incoming(num_source_files);
    for(uint64_t i = 0; i < num_source_files; ++i)
    {
        SourceFile& file = incoming[i];
        if(rocprofvis_controller_get_uint64(
               pc_handle, kRPVControllerPCSamplingSourceFileUuid, i,
               &file.source_file_uuid) != kRocProfVisResultSuccess ||
           GetString(pc_handle, kRPVControllerPCSamplingSourceFilePath, i,
                     file.file_path) != kRocProfVisResultSuccess)
        {
            return std::nullopt;
        }
    }

    std::unordered_map<uint64_t, size_t> indices;
    indices.reserve(files.size() + incoming.size());
    for(size_t i = 0; i < files.size(); ++i)
    {
        indices.try_emplace(files[i].source_file_uuid, i);
    }
    for(SourceFile& file : incoming)
    {
        const auto [entry, inserted] = indices.try_emplace(file.source_file_uuid, files.size());
        if(inserted)
        {
            files.push_back(std::move(file));
        }
        else
        {
            files[entry->second].file_path = std::move(file.file_path);
        }
    }
    return num_source_files;
}

uint64_t
DataProvider::LoadKernelSourceData(KernelInfo& kernel, WorkloadInfo& workload,
                                   rocprofvis_handle_t* pc_handle, uint64_t source_file_uuid)
{
    PcSamplingData& data = kernel.pc_sampling_data;
    if(data.source_state != PcSamplingLayerState::kRead)
    {
        MergePcSamplingSourceFileMetadata(data.source_files, pc_handle);
        LoadPcSamplingInstructionSourceLines(kernel, pc_handle);
    }

    WorkloadSourceSamplingData& shared = workload.source_sampling_data;
    if(!shared.source_files_loaded)
    {
        // A successful kernel source fetch has already cached the workload file list
        // in the controller. Read its metadata so line text can be associated by UUID.
        rocprofvis_handle_t* sampling_handle = GetWorkloadSourceSamplingHandle(workload.id);
        if(sampling_handle)
        {
            shared.source_files_loaded =
                MergePcSamplingSourceFileMetadata(shared.source_files, sampling_handle)
                    .has_value();
        }
    }

    if(source_file_uuid == 0)
    {
        if(!data.source_files.empty())
        {
            source_file_uuid = data.source_files.front().source_file_uuid;
        }
        else if(!shared.source_files.empty())
        {
            source_file_uuid = shared.source_files.front().source_file_uuid;
        }
    }
    SourceFile* file = shared.FindSourceFile(source_file_uuid);
    if(file && !file->source_lines_loaded)
    {
        LoadPcSamplingSourceLines(*file, pc_handle);
    }
    return source_file_uuid;
}

inline void
DataProvider::LoadPcSamplingSourceLines(SourceFile& file, rocprofvis_handle_t* pc_handle)
{
    uint64_t num_source_lines = 0;
    if(rocprofvis_controller_get_uint64(pc_handle, kRPVControllerPCSamplingNumSourceLines,
                                        0, &num_source_lines) != kRocProfVisResultSuccess)
    {
        return;
    }
    if(num_source_lines != 0)
    {
        uint64_t loaded_file_uuid = 0;
        if(rocprofvis_controller_get_uint64(
               pc_handle, kRPVControllerPCSamplingSourceLineSourceFileUuid, 0,
               &loaded_file_uuid) != kRocProfVisResultSuccess)
        {
            spdlog::warn("Could not read the source-line file UUID for requested file {}",
                         file.source_file_uuid);
            return;
        }
        if(loaded_file_uuid != file.source_file_uuid)
        {
            spdlog::warn("Source lines for file {} were returned for requested file {}",
                         loaded_file_uuid, file.source_file_uuid);
            return;
        }
    }

    file.source_lines.resize(num_source_lines);
    for(uint64_t i = 0; i < num_source_lines; i++)
    {
        LoadPcSamplingSourceLine(file.source_lines[i], pc_handle, i);
    }
    file.source_lines_loaded = true;
}

inline void
DataProvider::LoadPcSamplingSourceLine(SourceLine& source_line, rocprofvis_handle_t* pc_handle, uint64_t index)
{
    uint64_t line_id = 0;
    rocprofvis_controller_get_uint64(pc_handle, kRPVControllerPCSamplingSourceLineUuid, index, &line_id);
    source_line.source_line_uuid = line_id;
    uint64_t line_number = 0;
    rocprofvis_controller_get_uint64(pc_handle, kRPVControllerPCSamplingSourceLineNumber, index, &line_number);
    source_line.line_number = line_number;
    source_line.content     = GetString(pc_handle, kRPVControllerPCSamplingSourceLineContent, index);
}

inline void
DataProvider::LoadRoofLine(WorkloadInfo& workload, rocprofvis_handle_t* workload_handle)
{
    rocprofvis_handle_t* roofline_handle = nullptr;
    rocprofvis_result_t  result          = rocprofvis_controller_get_object(
        workload_handle, kRPVControllerWorkloadRoofline, 0, &roofline_handle);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && roofline_handle);

    compute_ridge_map   compute_ridge;
    bandwidth_ridge_map bandwidth_ridge;

    LoadRoofLineCeilingsRidge(workload, roofline_handle, compute_ridge, bandwidth_ridge);

    LoadRoofLineCeilingsCompute(workload, roofline_handle, compute_ridge);

    LoadRoofLineCeilingsBandwidth(workload, roofline_handle, bandwidth_ridge);

    LoadRoofLineKernels(workload, roofline_handle);
}

inline void
DataProvider::LoadRoofLineCeilingsRidge(WorkloadInfo&        workload,
                                        rocprofvis_handle_t* roofline_handle,
                                        compute_ridge_map&   compute_ridge,
                                        bandwidth_ridge_map& bandwidth_ridge)
{
    double              double_data = 0.0;
    uint64_t            uint64_data = 0;
    uint64_t            num_entries = 0;
    rocprofvis_result_t result      = rocprofvis_controller_get_uint64(
        roofline_handle, kRPVControllerRooflineNumCeilingsRidge, 0, &num_entries);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

    for(uint64_t j = 0; j < num_entries; j++)
    {
        rocprofvis_controller_roofline_ceiling_compute_type_t   compute_type;
        rocprofvis_controller_roofline_ceiling_bandwidth_type_t bandwidth_type;
        Point                                                   position;
        result = rocprofvis_controller_get_uint64(
            roofline_handle, kRPVControllerRooflineCeilingRidgeComputeTypeIndexed, j,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        compute_type = static_cast<rocprofvis_controller_roofline_ceiling_compute_type_t>(
            uint64_data);
        result = rocprofvis_controller_get_uint64(
            roofline_handle, kRPVControllerRooflineCeilingRidgeBandwidthTypeIndexed, j,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        bandwidth_type =
            static_cast<rocprofvis_controller_roofline_ceiling_bandwidth_type_t>(
                uint64_data);
        result = rocprofvis_controller_get_double(
            roofline_handle, kRPVControllerRooflineCeilingRidgeXIndexed, j, &double_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        position.x = double_data;
        result     = rocprofvis_controller_get_double(
            roofline_handle, kRPVControllerRooflineCeilingRidgeYIndexed, j, &double_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        position.y                                    = double_data;
        compute_ridge[compute_type][bandwidth_type]   = position;
        bandwidth_ridge[bandwidth_type][compute_type] = std::move(position);
    }
}

inline void
DataProvider::LoadRoofLineCeilingsCompute(WorkloadInfo&        workload,
                                          rocprofvis_handle_t* roofline_handle,
                                          compute_ridge_map&   compute_ridge)
{
    double   double_data = 0.0;
    uint64_t uint64_data = 0;
    uint64_t num_entries = 0;
    
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        roofline_handle, kRPVControllerRooflineNumCeilingsCompute, 0, &num_entries);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    for(uint64_t j = 0; j < num_entries; j++)
    {
        WorkloadInfo::Roofline::Ceiling ceiling;
        result = rocprofvis_controller_get_uint64(
            roofline_handle, kRPVControllerRooflineCeilingComputeTypeIndexed, j,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        ceiling.compute_type =
            static_cast<rocprofvis_controller_roofline_ceiling_compute_type_t>(
                uint64_data);
        if(compute_ridge.count(ceiling.compute_type) > 0)
        {
            for(const std::pair<
                    const rocprofvis_controller_roofline_ceiling_bandwidth_type_t, Point>&
                    ridge : compute_ridge.at(ceiling.compute_type))
            {
                ceiling.bandwidth_type = ridge.first;
                ceiling.position.p1    = ridge.second;
                result                 = rocprofvis_controller_get_double(
                    roofline_handle, kRPVControllerRooflineCeilingComputeXIndexed, j,
                    &double_data);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                ceiling.position.p2.x = double_data;
                result                = rocprofvis_controller_get_double(
                    roofline_handle, kRPVControllerRooflineCeilingComputeYIndexed, j,
                    &double_data);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                ceiling.position.p2.y = double_data;
                result                = rocprofvis_controller_get_double(
                    roofline_handle,
                    kRPVControllerRooflineCeilingComputeThroughputIndexed, j,
                    &double_data);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                ceiling.throughput = double_data;
                workload.roofline
                    .ceiling_compute[ceiling.compute_type][ceiling.bandwidth_type] =
                    ceiling;
            }
        }
        else
        {
            spdlog::warn("DataProvider::LoadRoofLineCeilingsBandwidth - No ridge point "
                         "found for ceiling type {}",
                         static_cast<uint32_t>(ceiling.bandwidth_type));       
        }
    }
}

inline void
DataProvider::LoadRoofLineCeilingsBandwidth(WorkloadInfo&        workload,
                                            rocprofvis_handle_t* roofline_handle,
                                            bandwidth_ridge_map& bandwidth_ridge)
{
    double   double_data = 0.0;
    uint64_t uint64_data = 0;
    uint64_t num_entries = 0;
    
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        roofline_handle, kRPVControllerRooflineNumCeilingsBandwidth, 0, &num_entries);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    for(uint64_t j = 0; j < num_entries; j++)
    {
        WorkloadInfo::Roofline::Ceiling ceiling;
        result = rocprofvis_controller_get_uint64(
            roofline_handle, kRPVControllerRooflineCeilingBandwidthTypeIndexed, j,
            &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        ceiling.bandwidth_type =
            static_cast<rocprofvis_controller_roofline_ceiling_bandwidth_type_t>(
                uint64_data);
        if(bandwidth_ridge.count(ceiling.bandwidth_type) > 0)
        {
            for(const std::pair<
                    const rocprofvis_controller_roofline_ceiling_compute_type_t, Point>&
                    ridge : bandwidth_ridge.at(ceiling.bandwidth_type))
            {
                ceiling.compute_type = ridge.first;
                result               = rocprofvis_controller_get_double(
                    roofline_handle, kRPVControllerRooflineCeilingBandwidthXIndexed, j,
                    &double_data);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                ceiling.position.p1.x = double_data;
                result                = rocprofvis_controller_get_double(
                    roofline_handle, kRPVControllerRooflineCeilingBandwidthYIndexed, j,
                    &double_data);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                ceiling.position.p1.y = double_data;
                ceiling.position.p2   = ridge.second;
                result                = rocprofvis_controller_get_double(
                    roofline_handle,
                    kRPVControllerRooflineCeilingBandwidthThroughputIndexed, j,
                    &double_data);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                ceiling.throughput = double_data;
                workload.roofline
                    .ceiling_bandwidth[ceiling.bandwidth_type][ceiling.compute_type] =
                    ceiling;
            }
        }
        else
        {
            spdlog::warn("DataProvider::LoadRoofLineCeilingsCompute - No ridge point "
                         "found for ceiling type {}",
                         static_cast<uint32_t>(ceiling.compute_type));
        }
    }
}

inline void
DataProvider::LoadRoofLineKernels(WorkloadInfo&        workload,
                                  rocprofvis_handle_t* roofline_handle)
{
    uint64_t num_entries = 0;
    double   double_data = 0.0;
    uint64_t uint64_data = 0;
    rocprofvis_result_t result = rocprofvis_controller_get_uint64(
        roofline_handle, kRPVControllerRooflineNumKernels, 0, &num_entries);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    for(uint64_t j = 0; j < num_entries; j++)
    {
        uint32_t kernel_id;
        result = rocprofvis_controller_get_uint64(
            roofline_handle, kRPVControllerRooflineKernelIdIndexed, j, &uint64_data);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
        kernel_id = static_cast<uint32_t>(uint64_data);
        if(workload.kernels.count(kernel_id))
        {
            KernelInfo::Roofline::Intensity intensity;
            result = rocprofvis_controller_get_uint64(
                roofline_handle, kRPVControllerRooflineKernelIntensityTypeIndexed, j,
                &uint64_data);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            intensity.type =
                static_cast<rocprofvis_controller_roofline_kernel_intensity_type_t>(
                    uint64_data);
            result = rocprofvis_controller_get_double(
                roofline_handle, kRPVControllerRooflineKernelIntensityXIndexed, j,
                &double_data);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            intensity.position.x = double_data;
            result               = rocprofvis_controller_get_double(
                roofline_handle, kRPVControllerRooflineKernelIntensityYIndexed, j,
                &double_data);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            intensity.position.y = double_data;
            workload.kernels[kernel_id].roofline.intensities[intensity.type] =
                std::move(intensity);
        }
        else
        {
            spdlog::warn("DataProvider::LoadRoofLineKernels - Unexpected kernel id {}",
                         kernel_id);
        }
    }
}

void
DataProvider::ProcessMetricsRequest(RequestInfo& req)
{
    if(req.request_args)
    {
        rocprofvis_controller_arguments_free(req.request_args);
        req.request_args = nullptr;
    }
    std::shared_ptr<MetricsRequestParams> request_params =
        std::dynamic_pointer_cast<MetricsRequestParams>(req.custom_params);
    if(request_params)
    {
        m_metrics_fetch_succeeded[request_params->m_client_id] =
            req.request_obj_handle != nullptr &&
            req.response_code == kRocProfVisResultSuccess;
    }
    if(req.request_obj_handle && request_params)
    {
        rocprofvis_controller_metrics_container_t* container = req.request_obj_handle;
        if(req.response_code == kRocProfVisResultSuccess)
        {
            uint64_t                                   num_metrics = 0;
            rocprofvis_controller_metric_source_type_t metric_type;
            uint64_t                                   uint_data;
            double                                     double_data;
            std::string                                string_data;
            rocprofvis_result_t result = rocprofvis_controller_get_uint64(
                container, kRPVControllerMetricsContainerNumMetrics, 0, &num_metrics);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
            for(uint64_t i = 0; i < num_metrics; i++)
            {
                result = rocprofvis_controller_get_uint64(
                    container, kRPVControllerMetricsContainerMetricSourceTypeIndexed, i,
                    &uint_data);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                metric_type =
                    static_cast<rocprofvis_controller_metric_source_type_t>(uint_data);
                if(metric_type == kRPVControllerMetricSourceTypeWorkload)
                {
                    result = rocprofvis_controller_get_uint64(
                        container, kRPVControllerMetricsContainerWorkloadIdIndexed, i,
                        &uint_data);
                }
                else if(metric_type == kRPVControllerMetricSourceTypeKernel)
                {
                    result = rocprofvis_controller_get_uint64(
                        container, kRPVControllerMetricsContainerKernelIdIndexed, i,
                        &uint_data);
                }
                else
                {
                    result = kRocProfVisResultInvalidType;
                }
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                uint32_t source_id   = static_cast<uint32_t>(uint_data);
                string_data          = GetString(container,
                                                 kRPVControllerMetricsContainerMetricIdIndexed, i);
                auto category_id_end = string_data.find('.');
                auto table_id_end    = string_data.find('.', category_id_end + 1);
                // Should be chunked by datamodel if separate components are desirable...
                uint32_t category_id = static_cast<uint32_t>(
                    std::stoll(string_data.substr(0, category_id_end)));
                uint32_t table_id = static_cast<uint32_t>(
                    std::stoll(string_data.substr(category_id_end + 1, table_id_end)));
                uint32_t entry_id = static_cast<uint32_t>(
                    std::stoll(string_data.substr(table_id_end + 1)));
                string_data = GetString(
                    container, kRPVControllerMetricsContainerMetricValueNameIndexed, i);
                result = rocprofvis_controller_get_double(
                    container, kRPVControllerMetricsContainerMetricValueValueIndexed, i,
                    &double_data);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                m_compute_model.AddMetricValue(request_params->m_client_id, metric_type,
                                               request_params->m_workload_id, source_id,
                                               category_id, table_id, entry_id,
                                               string_data, double_data);
            }
            //call callback
            if(m_metrics_fetch_callback)
            {
                m_metrics_fetch_callback(m_model.GetTraceFilePath(), request_params->m_client_id, true);
            }
        }
        else
        {
            spdlog::warn("Metrics request failed with code {}", req.response_code);
            //call callback
            if(m_metrics_fetch_callback)
            {
                m_metrics_fetch_callback(m_model.GetTraceFilePath(), request_params->m_client_id, false);
            }
        }
        rocprofvis_controller_metrics_container_free(container);
        req.request_obj_handle = nullptr;
    }
}

void
DataProvider::ProcessMetricPivotTable(RequestInfo& req)
{
    // Free arguments
    if (req.request_args)
    {
        rocprofvis_controller_arguments_free(req.request_args);
        req.request_args = nullptr;
    }

    std::shared_ptr<ComputeTableRequestParams> request_params =
        std::dynamic_pointer_cast<ComputeTableRequestParams>(req.custom_params);

    if (req.request_array && request_params)
    {
        rocprofvis_controller_array_t* array = req.request_array;
        rocprofvis_controller_table_t* table = (rocprofvis_controller_table_t*)req.request_obj_handle;

        if (req.response_code == kRocProfVisResultSuccess)
        {
            // Get number of rows
            uint64_t num_rows = 0;
            rocprofvis_result_t result = rocprofvis_controller_get_uint64(
                (rocprofvis_handle_t*)array, kRPVControllerArrayNumEntries, 0, &num_rows);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            // Get table metadata (column names and types)
            uint64_t num_columns = 0;
            result = rocprofvis_controller_get_uint64(
                (rocprofvis_handle_t*)table, kRPVControllerTableNumColumns, 0, &num_columns);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            std::vector<std::string> column_names;
            std::vector<uint64_t> column_types;

            m_compute_model.GetKernelSelectionTable().Clear();

            ComputeTableInfo& kernel_pivot_table =
                m_compute_model.GetKernelSelectionTable().GetTableInfoMutable();

            for(uint64_t col = 0; col < num_columns; col++)
            {
                // Get column name
                std::string col_name = GetString(
                    (rocprofvis_handle_t*)table,
                    kRPVControllerTableColumnHeaderIndexed,
                    col);
                column_names.push_back(col_name);

                // Get column type
                uint64_t col_type = 0;
                result = rocprofvis_controller_get_uint64(
                    (rocprofvis_handle_t*)table,
                    kRPVControllerTableColumnTypeIndexed,
                    col,
                    &col_type);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
                column_types.push_back(col_type);

                spdlog::debug("Column {}: name='{}', type={}", col, col_name, col_type);
            }

            kernel_pivot_table.table_header = column_names;

            // Process rows and add to compute data model
            for (uint64_t row_idx = 0; row_idx < num_rows; row_idx++)
            {
                rocprofvis_handle_t* row_handle = nullptr;
                result = rocprofvis_controller_get_object(
                    (rocprofvis_handle_t*)array,
                    kRPVControllerArrayEntryIndexed,
                    row_idx,
                    &row_handle);
                ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess && row_handle);

                // Extract row data
                std::vector<std::string> row_values;
                row_values.resize(num_columns);
                for (uint64_t col = 0; col < num_columns; col++)
                {
                    if (column_types[col] == kRPVControllerPrimitiveTypeString)
                    {
                        std::string value =
                            GetString(row_handle, kRPVControllerArrayEntryIndexed, col);
                        row_values[col] = value;
                    }
                }

                kernel_pivot_table.table_data.push_back(row_values);
            }

            kernel_pivot_table.table_params = request_params;

            spdlog::debug("Processed {} rows from metric pivot table", num_rows);
        }
        else
        {
            spdlog::error("Metric pivot table request failed with code {}",
                         req.response_code);
        }

        if(m_table_data_ready_callback)
        {
            m_table_data_ready_callback(m_model.GetTraceFilePath(), req.request_id,
                                        req.response_code, req.error_message);
        }

        // Free array
        rocprofvis_controller_array_free(array);
        req.request_array = nullptr;
    }
}

static bool
pc_sampling_group_loaded(rocprofvis_handle_t* pc_handle, rocprofvis_property_t property)
{
    uint64_t loaded = 0;
    return rocprofvis_controller_get_uint64(pc_handle, property, 0, &loaded) ==
               kRocProfVisResultSuccess && loaded != 0;
}

void
DataProvider::ProcessPcSamplingRequest(RequestInfo& req)
{
    if(req.request_args)
    {
        rocprofvis_controller_arguments_free(req.request_args);
        req.request_args = nullptr;
    }

    std::shared_ptr<PcSamplingRequestParams> params =
        std::dynamic_pointer_cast<PcSamplingRequestParams>(req.custom_params);

    if(!params)
        return;

    if(m_pc_sampling_replacements.count(req.request_id))
    {
        req.request_obj_handle = nullptr;
        spdlog::debug("Discarding superseded PC sampling {} request",
                      static_cast<uint32_t>(params->m_layer));
        return;
    }

    const bool           success   = (req.response_code == kRocProfVisResultSuccess);
    rocprofvis_handle_t* pc_handle = req.request_obj_handle;
    rocprofvis_result_t  callback_result = static_cast<rocprofvis_result_t>(req.response_code);
    uint64_t             completed_source_file_uuid = params->m_source_file_uuid;
    KernelInfo*          kernel =
        m_compute_model.GetKernelInfoMutable(params->m_workload_id, params->m_kernel_id);
    WorkloadInfo* workload = params->m_layer == PcSamplingLayer::kSource
        ? m_compute_model.GetWorkloadMutable(params->m_workload_id)
        : nullptr;

    if(pc_handle && req.response_code != kRocProfVisResultCancelled &&
       (success || params->m_layer == PcSamplingLayer::kStalls))
    {
        if(kernel)
        {
            switch(params->m_layer)
            {
                case PcSamplingLayer::kIsa:
                    LoadPcSamplingCodeObjects(*kernel, pc_handle);
                    break;
                case PcSamplingLayer::kSource:
                    if(workload)
                    {
                        completed_source_file_uuid = LoadKernelSourceData(
                            *kernel, *workload, pc_handle, params->m_source_file_uuid);
                    }
                    break;
                case PcSamplingLayer::kStalls:
                {
                    PcSamplingData& data = kernel->pc_sampling_data;
                    data.sample_states_loaded = pc_sampling_group_loaded(
                        pc_handle, kRPVControllerPCSamplingSampleStatesLoaded);
                    data.stall_details_loaded = data.sample_states_loaded && pc_sampling_group_loaded(
                        pc_handle, kRPVControllerPCSamplingStallDetailsLoaded);
                    uint64_t instruction_samples_loaded = 0;
                    data.instruction_samples_loaded =
                        PcSamplingData::INSTRUCTION_SAMPLES_ENABLED &&
                        rocprofvis_controller_get_uint64(
                            pc_handle, kRPVControllerPCSamplingInstructionSamplesLoaded,
                            0, &instruction_samples_loaded) == kRocProfVisResultSuccess &&
                        instruction_samples_loaded != 0;
                    if(data.sample_states_loaded)
                    {
                        LoadPcSamplingStates(data.pc_sample_states, pc_handle);
                    }
                    else
                    {
                        data.pc_sample_states.clear();
                    }
                    if(data.stall_details_loaded)
                    {
                        LoadPcSamplingStallReasons(data.pc_sample_stall_reasons, pc_handle);
                        LoadPcSamplingStallReasonLookups(data.pc_sample_stall_reason_lookups, pc_handle);
                    }
                    else
                    {
                        data.pc_sample_stall_reasons.clear();
                        data.pc_sample_stall_reason_lookups.clear();
                    }
                    if(data.instruction_samples_loaded)
                    {
                        LoadPcSamplingInstructionSamples(*kernel, pc_handle);
                        LoadPcSamplingInstructionSampleLookups(*kernel, pc_handle);
                    }
                    else
                    {
                        data.instruction_samples.clear();
                        data.instruction_sample_lookups.clear();
                    }
                    break;
                }
            }
        }
    }
    if(!success && req.response_code != kRocProfVisResultCancelled)
    {
        spdlog::warn("PC sampling request failed with code {}", req.response_code);
    }

    // A cancelled request leaves existing layer and file statuses intact.
    if(kernel && req.response_code != kRocProfVisResultCancelled)
    {
        PcSamplingLayerState outcome = PcSamplingLayerState::kFailed;
        if(success && pc_handle)
        {
            outcome = PcSamplingLayerState::kRead;
        }
        else if(req.response_code == kRocProfVisResultNotSupported)
        {
            outcome = PcSamplingLayerState::kUnsupported;
        }
        PcSamplingData&            data    = kernel->pc_sampling_data;
        switch(params->m_layer)
        {
            case PcSamplingLayer::kIsa:
                data.isa_state = outcome;
                break;
            case PcSamplingLayer::kSource:
                if(data.source_state != PcSamplingLayerState::kRead)
                {
                    data.source_state = outcome;
                }
                if(completed_source_file_uuid != 0)
                {
                    const SourceFile* file = workload
                        ? workload->source_sampling_data.FindSourceFile(completed_source_file_uuid)
                        : nullptr;
                    const auto failed = std::find(data.source_files_failed.begin(),
                                                  data.source_files_failed.end(),
                                                  completed_source_file_uuid);
                    if(file && file->source_lines_loaded)
                    {
                        if(failed != data.source_files_failed.end())
                        {
                            data.source_files_failed.erase(failed);
                        }
                    }
                    else
                    {
                        if(success)
                        {
                            // Kernel mappings can be read even if the file text did not reach the cache.
                            callback_result = kRocProfVisResultNotLoaded;
                        }
                        if(failed == data.source_files_failed.end())
                        {
                            data.source_files_failed.push_back(completed_source_file_uuid);
                        }
                    }
                }
                break;
            case PcSamplingLayer::kStalls:
                data.stalls_state = outcome;
                break;
        }
    }

    req.request_obj_handle = nullptr;

    if(m_pc_sampling_fetch_callback)
    {
        m_pc_sampling_fetch_callback(m_model.GetTraceFilePath(), params->m_layer,
                                      params->m_kernel_id, completed_source_file_uuid,
                                      params->m_generation, params->m_request_token,
                                      callback_result);
    }
}

void
DataProvider::ProcessWorkloadSourceSamplingRequest(RequestInfo& req)
{
    if(req.request_args)
    {
        rocprofvis_controller_arguments_free(req.request_args);
        req.request_args = nullptr;
    }

    rocprofvis_handle_t* sampling_handle = req.request_obj_handle;
    req.request_obj_handle = nullptr;
    if(req.response_code == kRocProfVisResultCancelled)
    {
        return;
    }

    const auto params =
        std::dynamic_pointer_cast<WorkloadSourceSamplingRequestParams>(req.custom_params);
    if(!params)
    {
        return;
    }
    WorkloadInfo* workload = m_compute_model.GetWorkloadMutable(params->m_workload_id);
    if(!workload)
    {
        return;
    }

    WorkloadSourceSamplingData& data = workload->source_sampling_data;
    const bool supported = req.response_code != kRocProfVisResultNotSupported;
    const bool success   = req.response_code == kRocProfVisResultSuccess;
    bool sampling_changed = false;
    if(supported && sampling_handle)
    {
        if(!data.source_files_loaded)
        {
            const std::optional<uint64_t> num_files =
                MergePcSamplingSourceFileMetadata(data.source_files, sampling_handle);
            // Without a successful future, empty metadata can be an unread group.
            data.source_files_loaded = num_files && (success || *num_files != 0);
        }
        if(!data.sample_states_loaded && pc_sampling_group_loaded(
               sampling_handle, kRPVControllerPCSamplingSampleStatesLoaded))
        {
            LoadPcSamplingStates(data.source_line_sample_states, sampling_handle);
            data.sample_states_loaded = true;
            sampling_changed = true;
        }
        if(data.sample_states_loaded && !data.stall_details_loaded && pc_sampling_group_loaded(
               sampling_handle, kRPVControllerPCSamplingStallDetailsLoaded))
        {
            LoadPcSamplingStallReasons(data.pc_sample_stall_reasons, sampling_handle);
            LoadPcSamplingStallReasonLookups(data.pc_sample_stall_reason_lookups, sampling_handle);
            data.stall_details_loaded = true;
            sampling_changed = true;
        }
    }

    if(sampling_changed)
    {
        data.prepared_sampling = IsaDataBuilder::PrepareWorkloadSampling(data);
    }

    if(!supported)
    {
        data.state = PcSamplingLayerState::kUnsupported;
    }
    else if(success && data.source_files_loaded && data.sample_states_loaded && data.stall_details_loaded)
    {
        data.state = PcSamplingLayerState::kRead;
    }
    else
    {
        data.state = PcSamplingLayerState::kFailed;
        spdlog::warn("Workload {} source sampling did not complete, result: {}",
                     workload->id, req.response_code);
    }

    if(m_workload_source_sampling_ready_callback)
    {
        m_workload_source_sampling_ready_callback(workload->id);
    }
}

}  // namespace View
}  // namespace RocProfVis
