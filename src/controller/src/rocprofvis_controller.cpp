// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_controller.h"
#include "rocprofvis_controller_analysis.h"
#include "rocprofvis_controller_reference.h"
#include "rocprofvis_controller_handle.h"
#include "rocprofvis_controller_array.h"
#include "rocprofvis_controller_future.h"
#include "rocprofvis_controller_arguments.h"
#include "rocprofvis_controller_table.h"
#include "rocprofvis_controller_trace.h"
#include "rocprofvis_core_assert.h"
// TEMPORARY (remote/SSH): remove guard when remote graduates.
#ifdef ROCPROFVIS_ENABLE_REMOTE
#include "remote/rocprofvis_controller_remote.h"
#endif
#include "system/rocprofvis_controller_event.h"
#include "system/rocprofvis_controller_sample.h"
#include "system/rocprofvis_controller_track.h"
#include "system/rocprofvis_controller_timeline.h"
#include "system/rocprofvis_controller_trace_system.h"
#include "system/rocprofvis_controller_table_system.h"
#include "system/rocprofvis_controller_table_system_search.h"
#include "system/rocprofvis_controller_graph.h"
#include "system/rocprofvis_controller_summary_metrics.h"
#include "compute/rocprofvis_controller_metrics_container.h"
#include "compute/rocprofvis_controller_trace_compute.h"
#include "compute/rocprofvis_controller_pc_sampling.h"
#include "rocprofvis_c_interface.h"

#include <cstring>

namespace RocProfVis
{
namespace Controller
{
typedef Reference<rocprofvis_controller_t, SystemTrace, kRPVControllerObjectTypeControllerSystem> SystemTraceRef;
typedef Reference<rocprofvis_controller_timeline_t, Timeline, kRPVControllerObjectTypeTimeline> TimelineRef;
typedef Reference<rocprofvis_controller_track_t, Track, kRPVControllerObjectTypeTrack> TrackRef;
typedef Reference<rocprofvis_controller_event_t, Event, kRPVControllerObjectTypeEvent> EventRef;
typedef Reference<rocprofvis_controller_sample_t, Sample, kRPVControllerObjectTypeSample> SampleRef;
typedef Reference<rocprofvis_controller_array_t, Array, kRPVControllerObjectTypeArray> ArrayRef;
typedef Reference<rocprofvis_controller_future_t, Future, kRPVControllerObjectTypeFuture> FutureRef;
typedef Reference<rocprofvis_controller_graph_t, Graph, kRPVControllerObjectTypeGraph> GraphRef;
typedef Reference<rocprofvis_controller_table_t, Table, kRPVControllerObjectTypeTable> TableRef;
typedef Reference<rocprofvis_controller_arguments_t, Arguments, kRPVControllerObjectTypeArguments> ArgumentsRef;
typedef Reference<rocprofvis_controller_summary_metrics_t, SummaryMetrics, kRPVControllerObjectTypeSummaryMetrics> SummaryMetricsRef;
typedef Reference<rocprofvis_controller_t, ComputeTrace, kRPVControllerObjectTypeControllerCompute> ComputeTraceRef;
typedef Reference<rocprofvis_controller_t, MetricsContainer, kRPVControllerObjectTypeMetricsContainer> MetricsContainerRef;
typedef Reference<rocprofvis_handle_t, PcSampling, kRPVControllerObjectTypePCSampling> PcSamplingRef;
typedef Reference<rocprofvis_handle_t, Handle, kRPVControllerObjectTypeWorkloadSourceSampling>
    WorkloadSourceSamplingRef;
#ifdef ROCPROFVIS_ENABLE_REMOTE
typedef Reference<rocprofvis_controller_connection_t, SshConnection, kRPVControllerObjectTypeRemoteConnection > ConnectionRef;
#endif
}
}

extern "C"
{
rocprofvis_result_t rocprofvis_controller_get_uint64(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, uint64_t* value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if (object && value)
    {
        RocProfVis::Controller::Handle* handle = (RocProfVis::Controller::Handle*)object;
        result = handle->GetUInt64(property, index, value);
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_get_double(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, double* value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if (object && value)
    {
        RocProfVis::Controller::Handle* handle = (RocProfVis::Controller::Handle*)object;
        result = handle->GetDouble(property, index, value);
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_get_object(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t** value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if (object && value)
    {
        RocProfVis::Controller::Handle* handle = (RocProfVis::Controller::Handle*)object;
        result = handle->GetObject(property, index, value);
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_get_object_type(rocprofvis_handle_t* object, rocprofvis_controller_object_type_t* type)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(object && type)
    {
        RocProfVis::Controller::Handle* handle = (RocProfVis::Controller::Handle*) object;
        *type = handle->GetType();
        result = kRocProfVisResultSuccess;
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_set_uint64(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, uint64_t value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(object)
    {
        RocProfVis::Controller::Handle* handle = (RocProfVis::Controller::Handle*) object;
        result = handle->SetUInt64(property, index, value);
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_set_double(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, double value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(object)
    {
        RocProfVis::Controller::Handle* handle = (RocProfVis::Controller::Handle*) object;
        result = handle->SetDouble(property, index, value);
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_set_object(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t* value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if (object && value)
    {
        RocProfVis::Controller::Handle* handle = (RocProfVis::Controller::Handle*)object;
        result = handle->SetObject(property, index, value);
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_get_string(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, char* value, uint32_t* length)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if (object && length)
    {
        RocProfVis::Controller::Handle* handle = (RocProfVis::Controller::Handle*)object;
        result = handle->GetString(property, index, value, length);
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_set_string(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, char const* value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(object && value)
    {
        RocProfVis::Controller::Handle* handle = (RocProfVis::Controller::Handle*) object;
        result = handle->SetString(property, index, value);
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_save_trimmed_trace(rocprofvis_handle_t* object, double start, double end, char const* path, rocprofvis_controller_future_t* future)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(object && path)
    {
        RocProfVis::Controller::SystemTraceRef trace(object);
        RocProfVis::Controller::FutureRef future_ref(future);
        if (trace.IsValid() && future_ref.IsValid())
        {
            result = trace->SaveTrimmedTrace(*future_ref.Get(), start, end, path);
        }
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_cleanup_trace_database(rocprofvis_handle_t* object, bool rebuild, rocprofvis_controller_future_t* future)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(object)
    {
        RocProfVis::Controller::SystemTraceRef trace(object);
        RocProfVis::Controller::FutureRef future_ref(future);
        if (trace.IsValid() && future_ref.IsValid())
        {
            result = trace->CleanupTraceDatabase(*future_ref.Get(), rebuild);
        }
    }
    return result;
}
rocprofvis_controller_t* rocprofvis_controller_alloc(char const* const filename, char const* const config_path, bool use_profiler_hub)
{
    rocprofvis_controller_t* controller = nullptr;
    if(filename == nullptr)
    {
        spdlog::info("rocprofvis_controller_alloc: filename is null");
    }
    else
    {
        try
        {
            RocProfVis::Controller::Trace* trace = nullptr;
            const rocprofvis_db_type_t db_type = rocprofvis_db_identify_type(filename, use_profiler_hub);
            spdlog::info("rocprofvis_controller_alloc '{}' identify_type={}", filename,
                         static_cast<int>(db_type));
            switch(db_type)
            {
                case kRocpdSqlite:
                case kRocprofSqlite:
                case kRocprofMultinodeSqlite:
                case kChromeTrace:
                case kPerfettoTrace:
                case kGoogleSqlite:
                case kProfilerHub:
                {
                    trace = new RocProfVis::Controller::SystemTrace(filename, config_path!=nullptr?config_path:"", use_profiler_hub && db_type == kProfilerHub);
                    break;
                }
                case kComputeSqlite:
                {
                    trace = new RocProfVis::Controller::ComputeTrace(filename);
                    break;
                }
                default:
                {
                    spdlog::info("rocprofvis_controller_alloc '{}' unhandled identify_type={}",
                                 filename, static_cast<int>(db_type));
                    break;
                }
            }
            if(trace != nullptr)
            {
                const rocprofvis_result_t init_result = trace->Init();
                spdlog::info("rocprofvis_controller_alloc '{}' init_result={}", filename,
                             static_cast<int>(init_result));
                if(init_result == kRocProfVisResultSuccess)
                {
                    controller = (rocprofvis_controller_t*) trace;
                }
                else
                {
                    delete trace;
                }
            }
        }
        catch(const std::exception& e)
        {
            spdlog::error("Failed to allocate controller: {}", e.what());
        }
        if(controller == nullptr)
        {
            spdlog::info("rocprofvis_controller_alloc '{}' returned null", filename);
        }
    }
    return controller;
}
#ifdef ROCPROFVIS_ENABLE_TRACE_COMPARE
rocprofvis_controller_t* rocprofvis_controller_alloc_compare(char const* const* filenames,
                                                             uint64_t           count,
                                                             char const* const  config_path,
                                                             bool               use_profiler_hub)
{
    rocprofvis_controller_t* controller = nullptr;
    if(filenames && count > 0)
    {
        try
        {
            std::vector<std::string> files;
            files.reserve(count);
            bool all_supported = true;
            for(uint64_t i = 0; i < count; i++)
            {
                // Compare combines the inputs through the multinode rocprof engine, so
                // every file must be a rocprof trace (reject legacy rocpd / compute / etc).
                if(filenames[i] == nullptr ||
                   rocprofvis_db_identify_type(filenames[i], use_profiler_hub) != kRocprofSqlite)
                {
                    spdlog::error("Compare: unsupported or missing trace '{}'",
                                  filenames[i] ? filenames[i] : "(null)");
                    all_supported = false;
                    break;
                }
                files.emplace_back(filenames[i]);
            }
            // Compare always produces a combined system trace.
            RocProfVis::Controller::Trace* trace =
                all_supported ? new RocProfVis::Controller::SystemTrace(
                                    files, config_path != nullptr ? config_path : "",
                                    use_profiler_hub)
                              : nullptr;
            if(trace && trace->Init() == kRocProfVisResultSuccess)
            {
                controller = (rocprofvis_controller_t*) trace;
            }
            else
            {
                delete trace;
            }
        }
        catch(const std::exception& e)
        {
            spdlog::error("Failed to allocate compare controller: {}", e.what());
        }
    }
    return controller;
}
#endif  // ROCPROFVIS_ENABLE_TRACE_COMPARE
rocprofvis_result_t rocprofvis_controller_load_async(rocprofvis_controller_t* controller, rocprofvis_controller_future_t* future)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;

    RocProfVis::Controller::SystemTraceRef system_trace(controller);
    RocProfVis::Controller::ComputeTraceRef compute_trace(controller);
    RocProfVis::Controller::FutureRef future_ref(future);
    if(future_ref.IsValid())
    {
        if(system_trace.IsValid())
        {
            result = system_trace->Load(*future_ref);
        }
        else if(compute_trace.IsValid())
        {
            result = compute_trace->Load(*future_ref);
        }
    }

    return result;
}
rocprofvis_controller_future_t* rocprofvis_controller_future_alloc(void)
{
    rocprofvis_controller_future_t* future = (rocprofvis_controller_future_t*)new RocProfVis::Controller::Future();
    return future;
}
rocprofvis_controller_array_t* rocprofvis_controller_array_alloc(uint32_t initial_size)
{
    RocProfVis::Controller::Array* array = new RocProfVis::Controller::Array();
    if (initial_size)
    {
        rocprofvis_result_t result = array->SetUInt64(kRPVControllerArrayNumEntries, 0, initial_size);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
    }
    return (rocprofvis_controller_array_t*)array;
}
rocprofvis_controller_arguments_t* rocprofvis_controller_arguments_alloc(void)
{
    rocprofvis_controller_arguments_t* args = (rocprofvis_controller_arguments_t*)new RocProfVis::Controller::Arguments();
    return args;
}
rocprofvis_controller_table_t* rocprofvis_controller_table_alloc(void)
{
    RocProfVis::Controller::SystemTable* table =
        new RocProfVis::Controller::SystemTable(0);
    return (rocprofvis_controller_table_t*)table;
}
rocprofvis_controller_table_t* rocprofvis_controller_search_table_alloc(void)
{
    RocProfVis::Controller::EventSearchTable* table =
        new RocProfVis::Controller::EventSearchTable(0);
    return (rocprofvis_controller_table_t*)table;
}
rocprofvis_controller_summary_metrics_t* rocprofvis_controller_summary_metrics_alloc(void)
{
    rocprofvis_controller_summary_metrics_t* summary = (rocprofvis_controller_summary_metrics_t*)new RocProfVis::Controller::SummaryMetrics();
    return summary;
}
rocprofvis_result_t rocprofvis_controller_future_wait(rocprofvis_controller_future_t* object, float timeout)
{
    rocprofvis_result_t result = kRocProfVisResultUnknownError;
    RocProfVis::Controller::FutureRef future(object);
    if (future.IsValid())
    {
        result = future->Wait(timeout);
    }
    return result;
}
rocprofvis_result_t rocprofvis_controller_future_cancel(rocprofvis_controller_future_t* object)
{
    rocprofvis_result_t               result = kRocProfVisResultUnknownError;
    RocProfVis::Controller::FutureRef future(object);
    if(future.IsValid())
    {
        result = future->Cancel();
    }
    return result;
}

rocprofvis_result_t rocprofvis_controller_track_fetch_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_track_t* track,
    double start_time, double end_time, rocprofvis_controller_future_t* result,
    rocprofvis_controller_array_t* output)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::SystemTraceRef trace(controller);
    RocProfVis::Controller::TrackRef track_ref(track);
    RocProfVis::Controller::FutureRef future(result);
    RocProfVis::Controller::ArrayRef array(output);
    if (trace.IsValid() && track_ref.IsValid() && future.IsValid() && array.IsValid())
    {
        error = trace->AsyncFetch(*track_ref, *future, *array, start_time, end_time);
    }
    return error;
}
rocprofvis_result_t rocprofvis_controller_graph_fetch_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_graph_t* graph,
    double start_time, double end_time, uint32_t x_resolution,
    rocprofvis_controller_future_t* result, rocprofvis_controller_array_t* output)
{
    rocprofvis_result_t               error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::SystemTraceRef  trace(controller);
    RocProfVis::Controller::GraphRef  graph_ref(graph);
    RocProfVis::Controller::FutureRef future(result);
    RocProfVis::Controller::ArrayRef  array(output);
    if(trace.IsValid() && graph_ref.IsValid() && future.IsValid() && array.IsValid())
    {
        error = trace->AsyncFetch(*graph_ref, *future, *array, start_time, end_time, x_resolution);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_get_indexed_property_async(
    rocprofvis_controller_t* controller, rocprofvis_handle_t* object,
    rocprofvis_property_t property, uint64_t index, uint32_t count,
    rocprofvis_controller_future_t* result, rocprofvis_controller_array_t* output)
{
    rocprofvis_result_t               error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::SystemTraceRef  trace(controller);
    RocProfVis::Controller::Handle*   handle = (RocProfVis::Controller::Handle*) object;
    RocProfVis::Controller::EventRef  event_ref(object);
    RocProfVis::Controller::FutureRef future(result);
    RocProfVis::Controller::ArrayRef  array(output);
    if(trace.IsValid() && handle && future.IsValid() && array.IsValid())
    {
        switch(handle->GetType())
        {
            case kRPVControllerObjectTypeEvent:
            {
                error = trace->AsyncFetch(*((RocProfVis::Controller::Event*) handle),
                                          *future, *array, property);
                break;
            }
            case kRPVControllerObjectTypeControllerSystem:
            {
                error = trace->AsyncFetch(property, *future, *array, index, count);
                break;
            }
            default:
            {
                break;
            }
        }
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_table_fetch_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_table_t* table,
    rocprofvis_controller_arguments_t* args, rocprofvis_controller_future_t* result,
    rocprofvis_controller_array_t* output)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    
    // Determine actual controller type first to avoid ambiguous reference validation
    rocprofvis_controller_object_type_t controller_type;
    if(rocprofvis_controller_get_object_type(controller, &controller_type) != kRocProfVisResultSuccess)
    {
        return error;
    }
    
    RocProfVis::Controller::TableRef table_ref(table);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::FutureRef future(result);
    RocProfVis::Controller::ArrayRef array(output);

    if (table_ref.IsValid() && args_ref.IsValid() && future.IsValid() && array.IsValid())
    {
        if (controller_type == kRPVControllerObjectTypeControllerSystem)
        {
            RocProfVis::Controller::SystemTraceRef system_trace(controller);
            if(system_trace.IsValid())
            {
                error = system_trace->AsyncFetch(*table_ref, *args_ref, *future, *array);
            }
        }
        else if (controller_type == kRPVControllerObjectTypeControllerCompute)
        {
            RocProfVis::Controller::ComputeTraceRef compute_trace(controller);
            if(compute_trace.IsValid())
            {
                error = compute_trace->AsyncFetch(*table_ref, *args_ref, *future, *array);
            }
        }
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_table_export_csv(
    rocprofvis_controller_t* controller, rocprofvis_controller_table_t* table,
    rocprofvis_controller_arguments_t* args, rocprofvis_controller_future_t* result,
    char const* path)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::SystemTraceRef system_trace(controller);
    RocProfVis::Controller::ComputeTraceRef compute_trace(controller);
    RocProfVis::Controller::TableRef table_ref(table);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::FutureRef future(result);

    if (table_ref.IsValid() && args_ref.IsValid() && future.IsValid() && path)
    {
        if (system_trace.IsValid())
        {
            error = system_trace->TableExportCSV(*table_ref, *args_ref, *future, path);
        }
        else if (compute_trace.IsValid())
        {
            error = kRocProfVisResultUnknownError;
        }
    }
    return error;
}

rocprofvis_controller_metrics_container_t* rocprofvis_controller_metrics_container_alloc(void)
{
    rocprofvis_controller_metrics_container_t* container = (rocprofvis_controller_metrics_container_t*)new RocProfVis::Controller::MetricsContainer();
    return container;
}

void rocprofvis_controller_metrics_container_free(rocprofvis_controller_metrics_container_t* object)
{
    RocProfVis::Controller::MetricsContainerRef container(object);
    if(container.IsValid())
    {
        delete container.Get();
    }
}

rocprofvis_result_t rocprofvis_controller_metric_fetch_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args,
    rocprofvis_controller_future_t* result, rocprofvis_controller_metrics_container_t* output)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ComputeTraceRef trace(controller);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::FutureRef future(result);
    RocProfVis::Controller::MetricsContainerRef container(output);
    if(trace.IsValid() && args_ref.IsValid() && future.IsValid() && container.IsValid())
    {
        error = trace->AsyncFetch(*args_ref, *future, *container);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_pc_sampling_fetch_isa_lines_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args,
    rocprofvis_controller_future_t* result, rocprofvis_handle_t* output)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ComputeTraceRef trace(controller);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::FutureRef future(result);
    RocProfVis::Controller::PcSamplingRef pc_sampling(output);
    if(trace.IsValid() && args_ref.IsValid() && future.IsValid() && pc_sampling.IsValid())
    {
        error = trace->AsyncFetchPcSamplingIsaData(*args_ref, *future, *pc_sampling);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_pc_sampling_fetch_source_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args,
    rocprofvis_controller_future_t* result, rocprofvis_handle_t* output)
{
    rocprofvis_result_t                     error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ComputeTraceRef trace(controller);
    RocProfVis::Controller::ArgumentsRef    args_ref(args);
    RocProfVis::Controller::FutureRef       future(result);
    RocProfVis::Controller::PcSamplingRef   pc_sampling(output);
    if(trace.IsValid() && args_ref.IsValid() && future.IsValid() && pc_sampling.IsValid())
    {
        error = trace->AsyncFetchPcSamplingSource(*args_ref, *future, *pc_sampling);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_pc_sampling_fetch_stalls_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args,
    rocprofvis_controller_future_t* result, rocprofvis_handle_t* output)
{
    rocprofvis_result_t                     error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ComputeTraceRef trace(controller);
    RocProfVis::Controller::ArgumentsRef    args_ref(args);
    RocProfVis::Controller::FutureRef       future(result);
    RocProfVis::Controller::PcSamplingRef   pc_sampling(output);
    if(trace.IsValid() && args_ref.IsValid() && future.IsValid() && pc_sampling.IsValid())
    {
        error = trace->AsyncFetchPcSamplingStalls(*args_ref, *future, *pc_sampling);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_pc_sampling_fetch_workload_source_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args,
    rocprofvis_controller_future_t* result, rocprofvis_handle_t* output)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ComputeTraceRef trace(controller);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::FutureRef future(result);
    RocProfVis::Controller::WorkloadSourceSamplingRef source_sampling(output);
    if(trace.IsValid() && args_ref.IsValid() && future.IsValid() && source_sampling.IsValid())
    {
        error = trace->AsyncFetchWorkloadSourceSampling(
            *args_ref, *future,
            static_cast<RocProfVis::Controller::WorkloadSourceSampling&>(*source_sampling));
    }
    return error;
}

// TEMPORARY (remote/SSH): remote connection C ABI. Remove guard when remote
// graduates.
#ifdef ROCPROFVIS_ENABLE_REMOTE
rocprofvis_result_t rocprofvis_controller_ssh_connection_alloc(
    rocprofvis_controller_arguments_t* args,    
    rocprofvis_controller_array_t* output)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::ArrayRef array(output);
    if (args_ref.IsValid() && array.IsValid())
    {
        error = RocProfVis::Controller::Remote::AllocateConnection( *args_ref, *array);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_connect_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::FutureRef future_ref(future);
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (future_ref.IsValid() && connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::AsyncConnect(*future_ref, *connection_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_keepalive_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::FutureRef future_ref(future);
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (future_ref.IsValid() && connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::AsyncKeepAlive(*future_ref, *connection_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_disconnect_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::FutureRef future_ref(future);
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (future_ref.IsValid() && connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::AsyncDisconnect(*future_ref, *connection_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_authenticate_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::FutureRef future_ref(future);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (future_ref.IsValid() && args_ref.IsValid() && connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::AsyncAuthenticate(*future_ref, *connection_ref, *args_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_ssh_connection_free(
    rocprofvis_controller_connection_t* connection)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::DeleteConnection(*connection_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_submit_responses(
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    if (connection_ref.IsValid() && args_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::SubmitPromptResponses(*connection_ref, *args_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_submit_hostkey_decision(
    rocprofvis_controller_connection_t* connection,
    uint64_t decision)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::SubmitHostKeyDecision(*connection_ref, decision);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_cancel_prompt(
    rocprofvis_controller_connection_t* connection)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::CancelPrompt(*connection_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_reset(
    rocprofvis_controller_connection_t* connection)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::Reset(*connection_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_execute_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args
    )
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::FutureRef future_ref(future);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (future_ref.IsValid() && args_ref.IsValid() && connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::AsyncExecute(*future_ref, *connection_ref, *args_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_transfer_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args
)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::FutureRef future_ref(future);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (future_ref.IsValid() && args_ref.IsValid() && connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::AsyncTransfer(*future_ref, *connection_ref, *args_ref);
    }
    return error;
}

rocprofvis_result_t rocprofvis_controller_remote_browser_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args
)
{
    rocprofvis_result_t error = kRocProfVisResultInvalidArgument;
    RocProfVis::Controller::FutureRef future_ref(future);
    RocProfVis::Controller::ArgumentsRef args_ref(args);
    RocProfVis::Controller::ConnectionRef connection_ref(connection);
    if (future_ref.IsValid() && args_ref.IsValid() && connection_ref.IsValid())
    {
        error = RocProfVis::Controller::Remote::AsyncRemoteDirectory(*future_ref, *connection_ref, *args_ref);
    }
    return error;
}
#endif // ROCPROFVIS_ENABLE_REMOTE

void rocprofvis_controller_summary_metric_free(rocprofvis_controller_summary_metrics_t* object)
{
    RocProfVis::Controller::SummaryMetricsRef summary_metrics(object);
    if(summary_metrics.IsValid())
    {
        delete summary_metrics.Get();
    }
}

void rocprofvis_controller_arguments_free(rocprofvis_controller_arguments_t* args)
{
    RocProfVis::Controller::ArgumentsRef arguments(args);
    if(arguments.IsValid())
    {
        delete arguments.Get();
    }
}

void rocprofvis_controller_table_free(rocprofvis_controller_table_t* table)
{
    RocProfVis::Controller::TableRef table_ref(table);
    if(table_ref.IsValid())
    {
        delete table_ref.Get();
    }
}

void rocprofvis_controller_array_free(rocprofvis_controller_array_t* object)
{
    RocProfVis::Controller::ArrayRef array(object);
    if (array.IsValid())
    {
        if(array.Get()->GetContext())
        {
            RocProfVis::Controller::MemoryManager* mgr = ((RocProfVis::Controller::SystemTrace*) array.Get()->GetContext())->GetMemoryManager();
            if(mgr)
            {
                mgr->CancelArrayOwnership(array.Get()->GetArrayId(), RocProfVis::Controller::kRocProfVisOwnerTypeTrack);
                mgr->CancelArrayOwnership(array.Get()->GetArrayId(), RocProfVis::Controller::kRocProfVisOwnerTypeGraph);           
            }
        }
        delete array.Get();
    }
}
void rocprofvis_controller_future_free(rocprofvis_controller_future_t* object)
{
    RocProfVis::Controller::FutureRef future(object);
    if (future.IsValid())
    {
        delete future.Get();
    }
}
void rocprofvis_controller_free(rocprofvis_controller_t* object)
{
    RocProfVis::Controller::SystemTraceRef trace(object);
    if (trace.IsValid())
    {
        delete trace.Get();
    }
}

}
