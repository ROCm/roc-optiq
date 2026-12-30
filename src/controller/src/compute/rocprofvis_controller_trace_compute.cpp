// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_controller_trace_compute.h"
#include "rocprofvis_controller_metric_handles.h"
#include "rocprofvis_controller_metrics_container.h"
#include "rocprofvis_controller_arguments.h"
#include "rocprofvis_controller_workload.h"
#include "rocprofvis_controller_kernel.h"
#include "rocprofvis_controller_roofline.h"
#include "rocprofvis_controller_future.h"
#include "rocprofvis_controller_reference.h"
#include "rocprofvis_controller_pc_sampling.h"
#include "rocprofvis_core_assert.h"
#include "rocprofvis_controller_table_compute_pivot.h"
#include "json.h"
#include "spdlog/spdlog.h"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <cstdlib>
#include <set>
#include <unordered_map>

namespace RocProfVis
{
namespace Controller
{

typedef Reference<rocprofvis_handle_t, PcSampling, kRPVControllerObjectTypePCSampling> PcSamplingRef;

ComputeTrace::ComputeTrace(const std::string& filename)
: Trace(__kRPVControllerComputePropertiesFirst, __kRPVControllerComputePropertiesLast,
        filename)
, m_async_fetch_counter(0)
, m_kernel_metric_table(nullptr)
{}

ComputeTrace::~ComputeTrace()
{
    for(Workload* workload : m_workloads)
    {
        delete workload;
    }
    if(m_kernel_metric_table)
    {
        delete m_kernel_metric_table;
    }
}

rocprofvis_result_t ComputeTrace::Init()
{
    rocprofvis_result_t result = kRocProfVisResultUnknownError;
    try
    {
        m_kernel_metric_table = new ComputePivotTable(0);
        result = kRocProfVisResultSuccess;
    }
    catch(const std::exception&)
    {
        result = kRocProfVisResultMemoryAllocError;
    }


    return result;
}

rocprofvis_result_t ComputeTrace::Load(RocProfVis::Controller::Future& future)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    future.Set(JobSystem::Get().IssueJob([this](Future* future) -> rocprofvis_result_t
        {
            rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
            if(m_trace_file.find(".db", m_trace_file.size() - 3) != std::string::npos)
            {
                result = LoadRocpd(future);
            }
            else
            {
                result = kRocProfVisResultInvalidArgument;
            }
        return result;
        },&future));
    if(future.IsValid())
    {
        result = kRocProfVisResultSuccess;
    }

    return result;
}

rocprofvis_controller_object_type_t ComputeTrace::GetType(void)
{
    return kRPVControllerObjectTypeControllerCompute;
}

rocprofvis_result_t ComputeTrace::GetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t* value)
{
    (void) index;
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if (value)
    {
        switch(property)
        {
            case kRPVControllerCommonMemoryUsageInclusive:
            {
                uint64_t size = 0;
                for(Workload* workload : m_workloads)
                {
                    size += workload->GetUInt64(kRPVControllerCommonMemoryUsageInclusive, 0, &size);
                }
                size += sizeof(ComputeTrace);
                *value = size;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerCommonMemoryUsageExclusive:
            {
                *value = sizeof(ComputeTrace);
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerWorkloadId:
            {
                *value = (uint64_t)m_id;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerNumWorkloads:
            {
                *value = m_workloads.size();
                result = kRocProfVisResultSuccess;
                break;
            }
            default:
            {
                result = UnhandledProperty(property);
                break;
            }
        }
    }
    return result;
}

rocprofvis_result_t ComputeTrace::GetObject(rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t** value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(value)
    {
        switch(property)
        {
            case kRPVControllerWorkloadIndexed:
            {
                if(index < m_workloads.size())
                {
                    *value = (rocprofvis_handle_t*)m_workloads[index];
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadById:
            {
                Workload* workload = FindWorkload(index);
                if(workload)
                {
                    *value = reinterpret_cast<rocprofvis_handle_t*>(workload);
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerKernelMetricTable:
            {
                *value = (rocprofvis_handle_t*)m_kernel_metric_table;
                result = kRocProfVisResultSuccess;
                break;
            }
            default:
            {
                result = UnhandledProperty(property);
                break;
            }
        }
    }
    return result;
}

rocprofvis_result_t ComputeTrace::GetString(rocprofvis_property_t property, uint64_t index, char* value, uint32_t* length)
{
    (void) index;
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(length)
    {
        switch(property)
        {
            case kRPVControllerComputeProfilerVersion:
            {
                result = GetStdStringImpl(value, length, m_profiler_version);
                break;
            }
            case kRPVControllerComputeProfilerGitVersion:
            {
                result = GetStdStringImpl(value, length, m_profiler_git_version);
                break;
            }
            case kRPVControllerComputeSchemaVersion:
            {
                result = GetStdStringImpl(value, length, m_schema_version);
                break;
            }
            default:
            {
                result = UnhandledProperty(property);
                break;
            }
        }
    }
    return result;
}

rocprofvis_result_t ComputeTrace::AsyncFetch(Arguments& args, Future& future, MetricsContainer& output)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    uint64_t num_entries = 0;
    uint64_t uint64_data = 0;
    result = output.GetUInt64(kRPVControllerMetricsContainerNumMetrics, 0, &num_entries);
    if(result == kRocProfVisResultSuccess && num_entries == 0)
    {
        std::shared_ptr<QueryArgumentStore> query_args = nullptr;
        rocprofvis_db_compute_use_case_enum_t use_case;
        const Workload* workload = nullptr;
        if(kRocProfVisResultSuccess == args.GetUInt64(kRPVControllerMetricArgsNumKernels, 0, &num_entries) && num_entries > 0)
        {
            query_args = std::make_shared<QueryArgumentStore>();
            for(uint64_t i = 0; i < num_entries; i++)
            {
                result = args.GetUInt64(kRPVControllerMetricArgsKernelIdIndexed, i, &uint64_data);
                if(result == kRocProfVisResultSuccess)
                {
                    query_args->emplace_back(kRPVComputeParamKernelId, std::to_string(uint64_data));
                    if(!workload)
                    {
                        // The model only reads kernels of the first one's workload.
                        workload = FindKernelWorkload(uint64_data);
                    }
                }
                else
                {
                    break;
                }
            }
            use_case = kRPVComputeFetchMetricValues;
        }
        else if(kRocProfVisResultSuccess == args.GetUInt64(kRPVControllerMetricArgsWorkloadId, 0, &uint64_data))
        {
            query_args = std::make_shared<QueryArgumentStore>();
            query_args->emplace_back(kRPVComputeParamWorkloadId, std::to_string(uint64_data));
            workload = FindWorkload(uint64_data);
            use_case = kRPVComputeFetchMetricValuesByWorkload;
        }
        if(query_args)
        {
            std::shared_ptr<QueryDataStore> query_out = std::make_shared<QueryDataStore>();
            // The workload has none of the metrics: a valid request with no values.
            bool nothing_to_fetch = false;
            result = args.GetUInt64(kRPVControllerMetricArgsNumMetrics, 0, &num_entries);
            if(result == kRocProfVisResultSuccess)
            {
                std::set<uint64_t> metric_uuids;
                for(uint64_t i = 0; i < num_entries; i++)
                {
                    result = args.GetUInt64(kRPVControllerMetricArgsMetricCategoryIdIndexed, i, &uint64_data);
                    if(result == kRocProfVisResultSuccess)
                    {
                        const uint32_t category_id = static_cast<uint32_t>(uint64_data);
                        std::optional<uint32_t> table_id;
                        std::optional<uint32_t> entry_id;
                        if(args.GetUInt64(kRPVControllerMetricArgsMetricTableIdIndexed, i, &uint64_data) == kRocProfVisResultSuccess)
                        {
                            table_id = static_cast<uint32_t>(uint64_data);
                            if(args.GetUInt64(kRPVControllerMetricArgsMetricEntryIdIndexed, i, &uint64_data) == kRocProfVisResultSuccess)
                            {
                                entry_id = static_cast<uint32_t>(uint64_data);
                            }
                        }
                        if(workload)
                        {
                            workload->CollectMetricUuids(category_id, table_id, entry_id, metric_uuids);
                        }
                    }
                    else
                    {
                        break;
                    }
                }
                for(const uint64_t metric_uuid : metric_uuids)
                {
                    query_args->emplace_back(kRPVComputeParamMetricUuid, std::to_string(metric_uuid));
                }
                nothing_to_fetch = workload && num_entries > 0 && metric_uuids.empty();
            }
            if(result == kRocProfVisResultSuccess)
            {
                future.Set(JobSystem::Get().IssueJob([this, use_case, &output, query_args, query_out, nothing_to_fetch](Future* future) -> rocprofvis_result_t {
                    if(nothing_to_fetch)
                    {
                        return kRocProfVisResultSuccess;
                    }
                    rocprofvis_result_t result = kRocProfVisResultUnknownError;
                    *query_out = {
                        {
                            { kRPVComputeColumnMetricUuid, std::nullopt },
                            { kRPVComputeColumnMetricId, std::nullopt },
                            { kRPVComputeColumnMetricName, std::nullopt },
                            { kRPVComputeColumnMetricValueName, std::nullopt },
                            { kRPVComputeColumnMetricValue, std::nullopt },
                        },
                        {}
                    };
                    rocprofvis_dm_database_t db = rocprofvis_dm_get_property_as_handle(m_dm_handle, kRPVDMDatabaseHandle, 0);
                    rocprofvis_dm_result_t dm_result = ExecuteQuery(db, m_dm_handle, nullptr, future, use_case, *query_args, *query_out, [this, &output](const QueryDataStore& data_store){
                        uint64_t valid_results = 0;
                        rocprofvis_property_t property;
                        rocprofvis_controller_primitive_type_t type;
                        std::optional<int> workload_id_column_idx = data_store.columns.count(kRPVComputeColumnWorkloadId) > 0 ? data_store.columns.at(kRPVComputeColumnWorkloadId) : std::nullopt;
                        std::optional<int> kernel_id_column_idx = data_store.columns.count(kRPVComputeColumnKernelUUID) > 0 ? data_store.columns.at(kRPVComputeColumnKernelUUID) : std::nullopt;
                        for(size_t i = 0; i < data_store.rows.size(); i++)
                        {
                            const char* metric_uuid = data_store.rows[i][data_store.columns.at(kRPVComputeColumnMetricUuid).value()];
                            const char* workload_id = workload_id_column_idx ? data_store.rows[i][workload_id_column_idx.value()] : "";
                            const char* kernel_id = kernel_id_column_idx ? data_store.rows[i][kernel_id_column_idx.value()] : "";
                            const char* value = data_store.rows[i][data_store.columns.at(kRPVComputeColumnMetricValue).value()];
                            if((strlen(kernel_id) || strlen(workload_id)) && strlen(metric_uuid) && strlen(value))
                            {
                                output.SetUInt64(kRPVControllerMetricsContainerNumMetrics, 0, valid_results + 1);
                                for(const std::pair<const rocprofvis_db_compute_column_enum_t, std::optional<int>>& column : data_store.columns)
                                {
                                    if(output.QueryToPropertyEnum(column.first, property, type))
                                    {
                                        SetObjectProperty((rocprofvis_handle_t*)&output, property, valid_results, data_store.rows[i][column.second.value()], type);
                                    }
                                }
                                valid_results++;
                            }
                        }
                    });
                    if(future->IsCancelled())
                    {
                        result = kRocProfVisResultCancelled;
                    }
                    else
                    {
                        result = (dm_result == kRocProfVisDmResultSuccess || dm_result == kRocProfVisDmResultNotSupported) ? kRocProfVisResultSuccess : kRocProfVisResultUnknownError;
                    }
                    return result;
                }, &future));
                if(future.IsValid())
                {
                    result = kRocProfVisResultSuccess;
                }
            }
        }
    }
    return result;
}

rocprofvis_result_t ComputeTrace::AsyncFetch(Table& table, Arguments& args, Future& future, Array& array)
{
    rocprofvis_result_t   error     = kRocProfVisResultUnknownError;

    future.Set(JobSystem::Get().IssueJob([this, &table, &args, &array](Future* future) -> rocprofvis_result_t {
            return table.SetupAndFetch(*this, args, array, future);
        }, &future));

    if(future.IsValid())
    {
        error = kRocProfVisResultSuccess;
    }

    return error;
}

rocprofvis_result_t
ComputeTrace::AsyncFetchPcSamplingIsaData(Arguments& args, Future& future,
                                          PcSampling& output)
{
    uint64_t kernel_id = 0;
    if(kRocProfVisResultSuccess !=
       args.GetUInt64(kRPVControllerPcSamplingArgsKernelId, 0, &kernel_id))
    {
        return kRocProfVisResultInvalidArgument;
    }

    future.Set(JobSystem::Get().IssueJob(
        [this, &output, kernel_id](Future* future) -> rocprofvis_result_t {
            std::unique_lock<std::recursive_mutex> data_lock(
                output.GetLayerMutex(PcSampling::DataLayer::kIsa));
            if(future->IsCancelled()) return kRocProfVisResultCancelled;
            rocprofvis_dm_database_t db = rocprofvis_dm_get_property_as_handle(
                m_dm_handle, kRPVDMDatabaseHandle, 0);
            const rocprofvis_dm_result_t dm_result =
                FetchPcSamplingIsaData(db, future, kernel_id, output);
            if(future->IsCancelled()) return kRocProfVisResultCancelled;
            return PcSamplingJobResult(dm_result);
        },
        &future));
    return future.IsValid() ? kRocProfVisResultSuccess : kRocProfVisResultUnknownError;
}

rocprofvis_result_t
ComputeTrace::AsyncFetchPcSamplingSource(Arguments& args, Future& future,
                                         PcSampling& output)
{
    uint64_t kernel_id        = 0;
    uint64_t source_file_uuid = 0;
    uint64_t workload_id      = 0;
    if(kRocProfVisResultSuccess !=
           args.GetUInt64(kRPVControllerPcSamplingArgsKernelId, 0, &kernel_id) ||
       kRocProfVisResultSuccess !=
           args.GetUInt64(kRPVControllerPcSamplingArgsSourceFileUuid, 0,
                          &source_file_uuid))
    {
        return kRocProfVisResultInvalidArgument;
    }
    const bool has_workload_id =
        args.GetUInt64(kRPVControllerPcSamplingArgsWorkloadId, 0, &workload_id) ==
        kRocProfVisResultSuccess;

    future.Set(JobSystem::Get().IssueJob(
        [this, &output, kernel_id, source_file_uuid, has_workload_id,
         workload_id](Future* future) -> rocprofvis_result_t {
            std::unique_lock<std::recursive_mutex> data_lock(
                output.GetLayerMutex(PcSampling::DataLayer::kSource));
            if(future->IsCancelled()) return kRocProfVisResultCancelled;
            Workload* workload = nullptr;
            if(has_workload_id)
            {
                workload = FindWorkload(workload_id);
                rocprofvis_handle_t* kernel = nullptr;
                rocprofvis_handle_t* sampling = nullptr;
                if(!workload ||
                   workload->GetObject(kRPVControllerWorkloadKernelById, kernel_id,
                                        &kernel) != kRocProfVisResultSuccess ||
                   reinterpret_cast<Kernel*>(kernel)->GetObject(
                       kRPVControllerKernelPcSampling, 0, &sampling) !=
                       kRocProfVisResultSuccess ||
                   sampling != reinterpret_cast<rocprofvis_handle_t*>(&output))
                {
                    return kRocProfVisResultInvalidArgument;
                }
            }
            rocprofvis_dm_database_t db = rocprofvis_dm_get_property_as_handle(
                m_dm_handle, kRPVDMDatabaseHandle, 0);
            const rocprofvis_dm_result_t dm_result = FetchPcSamplingSourceData(
                db, future, kernel_id, source_file_uuid, workload, output);
            if(future->IsCancelled()) return kRocProfVisResultCancelled;
            return PcSamplingJobResult(dm_result);
        },
        &future));
    return future.IsValid() ? kRocProfVisResultSuccess : kRocProfVisResultUnknownError;
}

rocprofvis_result_t
ComputeTrace::AsyncFetchPcSamplingStalls(Arguments& args, Future& future,
                                         PcSampling& output)
{
    uint64_t kernel_id                   = 0;
    uint64_t include_instruction_samples = 1;
    if(kRocProfVisResultSuccess !=
       args.GetUInt64(kRPVControllerPcSamplingArgsKernelId, 0, &kernel_id))
    {
        return kRocProfVisResultInvalidArgument;
    }
    args.GetUInt64(kRPVControllerPcSamplingArgsIncludeInstructionSamples, 0,
                   &include_instruction_samples);

    future.Set(JobSystem::Get().IssueJob(
        [this, &output, kernel_id,
         include_instruction_samples](Future* future) -> rocprofvis_result_t {
            std::unique_lock<std::recursive_mutex> data_lock(
                output.GetLayerMutex(PcSampling::DataLayer::kStalls));
            if(future->IsCancelled()) return kRocProfVisResultCancelled;
            rocprofvis_dm_database_t db = rocprofvis_dm_get_property_as_handle(
                m_dm_handle, kRPVDMDatabaseHandle, 0);
            const rocprofvis_dm_result_t dm_result = FetchPcSamplingStallData(
                db, future, kernel_id, include_instruction_samples != 0, output);
            if(future->IsCancelled()) return kRocProfVisResultCancelled;
            return PcSamplingJobResult(dm_result);
        },
        &future));
    return future.IsValid() ? kRocProfVisResultSuccess : kRocProfVisResultUnknownError;
}

Workload*
ComputeTrace::FindWorkload(uint64_t workload_id) const
{
    for(Workload* workload : m_workloads)
    {
        if(workload->GetId() == workload_id)
        {
            return workload;
        }
    }
    return nullptr;
}

Workload*
ComputeTrace::FindKernelWorkload(uint64_t kernel_id) const
{
    for(Workload* workload : m_workloads)
    {
        rocprofvis_handle_t* kernel = nullptr;
        if(workload->GetObject(kRPVControllerWorkloadKernelById, kernel_id, &kernel) ==
           kRocProfVisResultSuccess)
        {
            return workload;
        }
    }
    return nullptr;
}

rocprofvis_result_t
ComputeTrace::AsyncFetchWorkloadSourceSampling(Arguments& args, Future& future,
                                              WorkloadSourceSampling& output)
{
    uint64_t workload_id = 0;
    if(args.GetUInt64(kRPVControllerPcSamplingArgsWorkloadId, 0, &workload_id) !=
       kRocProfVisResultSuccess)
    {
        return kRocProfVisResultInvalidArgument;
    }
    Workload* workload = FindWorkload(workload_id);
    if(!workload || &workload->GetSourceSampling() != &output)
    {
        return kRocProfVisResultInvalidArgument;
    }

    future.Set(JobSystem::Get().IssueJob(
        [this, &output, workload_id](Future* future) -> rocprofvis_result_t {
            if(future->IsCancelled())
            {
                return kRocProfVisResultCancelled;
            }
            rocprofvis_dm_database_t db = rocprofvis_dm_get_property_as_handle(
                m_dm_handle, kRPVDMDatabaseHandle, 0);
            rocprofvis_dm_result_t result =
                FetchWorkloadSourceFiles(db, future, workload_id, output);
            if(result == kRocProfVisDmResultSuccess)
            {
                std::lock_guard<std::recursive_mutex> lock(
                    output.GetLayerMutex(PcSampling::DataLayer::kStalls));
                if(future->IsCancelled())
                {
                    return kRocProfVisResultCancelled;
                }
                result = FetchPcSamplingStallData(db, future, workload_id, false, output);
                if(result == kRocProfVisDmResultNotSupported &&
                   !output.m_pc_sample_states_loaded)
                {
                    // Earlier schemas can supply source files without per-line sampling.
                    output.m_pc_sample_states_loaded = true;
                    output.m_stalls_loaded = true;
                    result = kRocProfVisDmResultSuccess;
                }
            }
            return future->IsCancelled() ? kRocProfVisResultCancelled
                                         : PcSamplingJobResult(result);
        },
        &future));
    return future.IsValid() ? kRocProfVisResultSuccess : kRocProfVisResultUnknownError;
}

rocprofvis_dm_result_t
ComputeTrace::FetchPcSamplingIsaData(rocprofvis_dm_database_t db, Future* future,
                                     uint64_t kernel_id, PcSampling& output)
{
    rocprofvis_dm_result_t result = kRocProfVisDmResultSuccess;
    if(!output.m_code_object_store_loaded)
    {
        result = FetchCodeObjects(db, future, kernel_id, output);
        if(result == kRocProfVisDmResultSuccess)
        {
            output.m_code_object_store_loaded = true;
        }
    }
    if(result == kRocProfVisDmResultSuccess && !output.m_kernel_symbols_loaded)
    {
        result = FetchKernelSymbols(db, future, kernel_id, output);
        if(result == kRocProfVisDmResultSuccess)
        {
            output.m_kernel_symbols_loaded = true;
        }
    }
    if(result == kRocProfVisDmResultSuccess && !output.m_instruction_lines_loaded)
    {
        result = FetchInstructionLines(db, future, kernel_id, output);
        if(result == kRocProfVisDmResultSuccess)
        {
            output.m_instruction_lines_loaded = true;
        }
    }
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchPcSamplingSourceData(rocprofvis_dm_database_t db, Future* future,
                                        uint64_t kernel_id, uint64_t source_file_uuid,
                                        Workload* workload, PcSampling& output)
{
    rocprofvis_dm_result_t result = kRocProfVisDmResultSuccess;
    if(!output.m_source_files_loaded)
    {
        result = FetchSourceFiles(db, future, kernel_id, output);
        if(result == kRocProfVisDmResultSuccess)
        {
            output.m_source_files_loaded = true;
        }
    }
    if(future && future->IsCancelled()) return kRocProfVisDmResultDbAbort;
    if(result == kRocProfVisDmResultSuccess && !output.m_instruction_source_lines_loaded)
    {
        result = FetchInstructionSourceLines(db, future, kernel_id, output);
        if(result == kRocProfVisDmResultSuccess)
        {
            output.m_instruction_source_lines_loaded = true;
        }
    }
    if(future && future->IsCancelled()) return kRocProfVisDmResultDbAbort;

    uint64_t selected_source_file_uuid = source_file_uuid;
    if(selected_source_file_uuid == 0 && !output.m_source_files.empty())
    {
        selected_source_file_uuid = output.m_source_files.front().source_file_uuid;
    }
    if(result == kRocProfVisDmResultSuccess)
    {
        if(!workload)
        {
            workload = FindKernelWorkload(kernel_id);
        }
        result = FetchSourceFileLines(db, future, selected_source_file_uuid,
                                      workload, output);
    }
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchPcSamplingStallData(rocprofvis_dm_database_t db, Future* future,
                                       uint64_t    owner_id,
                                       bool        include_instruction_samples,
                                       PcSampling& output)
{
    rocprofvis_dm_result_t result = kRocProfVisDmResultSuccess;
    if(!output.m_pc_sample_states_loaded)
    {
        result = FetchPcSampleStates(db, future, owner_id, output);
        if(result == kRocProfVisDmResultSuccess)
        {
            output.m_pc_sample_states_loaded = true;
        }
    }
    if(future && future->IsCancelled())
    {
        return kRocProfVisDmResultDbAbort;
    }
    if(result == kRocProfVisDmResultSuccess && !output.m_stalls_loaded)
    {
        result = FetchStalls(db, future, owner_id, output);
        if(result == kRocProfVisDmResultSuccess)
        {
            output.m_stalls_loaded = true;
        }
    }
    if(result == kRocProfVisDmResultSuccess && include_instruction_samples &&
       !output.m_instruction_samples_loaded)
    {
        result = FetchInstructionSamples(db, future, owner_id, output);
        if(result == kRocProfVisDmResultSuccess)
        {
            output.m_instruction_samples_loaded = true;
        }
    }
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchCodeObjects(rocprofvis_dm_database_t db, Future* future,
                               uint64_t kernel_id, PcSampling& output)
{
    QueryArgumentStore query_args = { {kRPVComputeParamKernelId, std::to_string(kernel_id)} };
    QueryDataStore query_out = {
        {
            { kRPVComputeColumnPcSamplingCodeObjectUuid,       std::nullopt },
            { kRPVComputeColumnPcSamplingCodeObjectWorkloadId, std::nullopt },
            { kRPVComputeColumnPcSamplingCodeObjectPid,        std::nullopt },
            { kRPVComputeColumnPcSamplingCodeObjectId,         std::nullopt },
            { kRPVComputeColumnPcSamplingCodeObjectLoadBase,   std::nullopt },
        }, {}
    };
    rocprofvis_dm_result_t result = ExecuteQuery(
        db, m_dm_handle, nullptr, future, kRPVComputeFetchKernelCodeObjects, query_args, query_out,
        [this, &output](const QueryDataStore& data_store){
            StorePcSamplingRows(output, kRPVControllerPCSamplingNumCodeObjects, data_store);
        });
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchKernelSymbols(rocprofvis_dm_database_t db, Future* future,
                                 uint64_t kernel_id, PcSampling& output)
{
    QueryArgumentStore query_args = { {kRPVComputeParamKernelId, std::to_string(kernel_id)} };
    QueryDataStore query_out = {
        {
            { kRPVComputeColumnPcSamplingKernelSymbolUuid,             std::nullopt },
            { kRPVComputeColumnPcSamplingKernelSymbolCodeObjectUuid,   std::nullopt },
            { kRPVComputeColumnPcSamplingKernelSymbolKernelUuid,       std::nullopt },
            { kRPVComputeColumnPcSamplingKernelSymbolCodeObjectOffset, std::nullopt },
        }, {}
    };
    rocprofvis_dm_result_t result = ExecuteQuery(
        db, m_dm_handle, nullptr, future, kRPVComputeFetchKernelSymbols,
        query_args, query_out,
        [this, &output](const QueryDataStore& data_store){
            StorePcSamplingRows(output, kRPVControllerPCSamplingNumKernelSymbols, data_store);
        });
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchInstructionLines(rocprofvis_dm_database_t db, Future* future,
                                    uint64_t kernel_id, PcSampling& output)
{
    QueryArgumentStore query_args = { {kRPVComputeParamKernelId, std::to_string(kernel_id)} };
    QueryDataStore query_out = {
        {
            { kRPVComputeColumnPcSamplingInstructionLineUuid,                std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionLineKernelSymbolUuid,    std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionLineInstructionTypeUuid, std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionLineCodeObjectOffset,    std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionLineInstruction,         std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionLineInstructionType,     std::nullopt },
        }, {}
    };
    rocprofvis_dm_result_t result = ExecuteQuery(
        db, m_dm_handle, nullptr, future, kRPVComputeFetchKernelInstructionLines,
        query_args, query_out,
        [this, &output](const QueryDataStore& data_store){
            StorePcSamplingRows(output, kRPVControllerPCSamplingNumInstructionLines, data_store);
            StoreInstructionTypeLookupMap(output, data_store);
        });
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchInstructionSourceLines(rocprofvis_dm_database_t db, Future* future,
                                          uint64_t kernel_id, PcSampling& output)
{
    QueryArgumentStore query_args = { {kRPVComputeParamKernelId, std::to_string(kernel_id)} };
    QueryDataStore query_out = {
        {
            { kRPVComputeColumnPcSamplingInstructionSourceLineUuid,            std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionSourceLineInstructionUuid, std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionSourceLineSourceLineUuid,  std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionSourceLineFrameIndex,      std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionSourceLineSourceFileUuid,  std::nullopt },
        }, {}
    };
    return ExecuteQuery(
        db, m_dm_handle, nullptr, future, kRPVComputeFetchKernelInstructionSourceLines,
        query_args, query_out,
        [this, &output](const QueryDataStore& data_store){
            StorePcSamplingRows(output, kRPVControllerPCSamplingNumInstructionSourceLines,
                                data_store);
        });
}

rocprofvis_dm_result_t
ComputeTrace::FetchPcSampleStates(rocprofvis_dm_database_t db, Future* future,
                                  uint64_t owner_id, PcSampling& output)
{
    const bool workload_scope = output.GetType() == kRPVControllerObjectTypeWorkloadSourceSampling;
    QueryArgumentStore query_args = {
        {workload_scope ? kRPVComputeParamWorkloadId : kRPVComputeParamKernelId,
         std::to_string(owner_id)}
    };
    const rocprofvis_db_compute_use_case_enum_t use_case = workload_scope
        ? kRPVComputeFetchWorkloadSourceLinePcSampleStates
        : kRPVComputeFetchKernelPcSampleStates;
    QueryDataStore query_out = {
        {
            { kRPVComputeColumnPcSampleStateUuid,            std::nullopt },
            { kRPVComputeColumnPcSampleStateInstructionUuid, std::nullopt },
            { kRPVComputeColumnPcSampleStateTotalCount,      std::nullopt },
            { kRPVComputeColumnPcSampleStateIssueCount,      std::nullopt },
            { kRPVComputeColumnPcSampleStateStallCount,      std::nullopt },
            { kRPVComputeColumnPcSampleStateActiveThreadPercent,   std::nullopt },
            { kRPVComputeColumnPcSampleStateWaveOccupancyPercent,  std::nullopt },
            { kRPVComputeColumnPcSampleStateDispatchUuid,           std::nullopt },
            { kRPVComputeColumnPcSampleStateSourceLineUuid,         std::nullopt },
        }, {}
    };
    rocprofvis_dm_result_t result = ExecuteQuery(
        db, m_dm_handle, nullptr, future, use_case,
        query_args, query_out,
        [this, &output](const QueryDataStore& data_store){
            StorePcSamplingRows(output, kRPVControllerPCSamplingNumPcSampleStates,
                                data_store);
        });
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchStalls(rocprofvis_dm_database_t db, Future* future,
                          uint64_t owner_id, PcSampling& output)
{
    const bool workload_scope = output.GetType() == kRPVControllerObjectTypeWorkloadSourceSampling;
    QueryArgumentStore query_args = {
        {workload_scope ? kRPVComputeParamWorkloadId : kRPVComputeParamKernelId,
         std::to_string(owner_id)}
    };
    const rocprofvis_db_compute_use_case_enum_t reasons_use_case = workload_scope
        ? kRPVComputeFetchWorkloadSourceLinePcSampleStallReasons
        : kRPVComputeFetchKernelPcSampleStallReasons;
    QueryDataStore reason_rows = {
        {
            { kRPVComputeColumnPcSampleStallReasonUuid,       std::nullopt },
            { kRPVComputeColumnPcSampleStallReasonStateUuid,  std::nullopt },
            { kRPVComputeColumnPcSampleStallReasonLookupUuid, std::nullopt },
            { kRPVComputeColumnPcSampleStallReasonCount,      std::nullopt },
        }, {}
    };
    rocprofvis_dm_result_t result = ExecuteQuery(
        db, m_dm_handle, nullptr, future, reasons_use_case, query_args, reason_rows,
        [this, &output](const QueryDataStore& data_store) {
            StorePcSamplingRows(output, kRPVControllerPCSamplingNumPcSampleStallReasons,
                                data_store);
        });
    if(future && future->IsCancelled())
    {
        return kRocProfVisDmResultDbAbort;
    }
    if(result == kRocProfVisDmResultSuccess)
    {
        const rocprofvis_db_compute_use_case_enum_t lookups_use_case = workload_scope
            ? kRPVComputeFetchWorkloadSourceLinePcSampleStallReasonLookups
            : kRPVComputeFetchKernelPcSampleStallReasonLookups;
        QueryDataStore lookup_rows = {
            {
                { kRPVComputeColumnPcSampleStallReasonLookupRecordUuid, std::nullopt },
                { kRPVComputeColumnPcSampleStallReasonLookupText,       std::nullopt },
            }, {}
        };
        result = ExecuteQuery(
            db, m_dm_handle, nullptr, future, lookups_use_case, query_args, lookup_rows,
            [this, &output](const QueryDataStore& data_store) {
                StorePcSamplingRows(
                    output, kRPVControllerPCSamplingNumPcSampleStallReasonLookups,
                    data_store);
            });
    }
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchInstructionSamples(rocprofvis_dm_database_t db, Future* future,
                                      uint64_t kernel_id, PcSampling& output)
{
    QueryArgumentStore query_args = {
        {kRPVComputeParamKernelId, std::to_string(kernel_id)}
    };
    QueryDataStore query_out = {
        {
            { kRPVComputeColumnPcSamplingInstructionTypeLookupUuid, std::nullopt },
            { kRPVComputeColumnPcSamplingInstructionTypeLookupText, std::nullopt },
        }, {}
    };
    rocprofvis_dm_result_t result = ExecuteQuery(
        db, m_dm_handle, nullptr, future,
        kRPVComputeFetchKernelInstructionTypeLookups, query_args, query_out,
        [this, &output](const QueryDataStore& data_store){
            StorePcSamplingRows(output,
                                kRPVControllerPCSamplingNumInstructionTypeLookups,
                                data_store);
        });

    if(result == kRocProfVisDmResultSuccess)
    {
        query_out = {
            {
                { kRPVComputeColumnPcSamplingInstructionSampleUuid,       std::nullopt },
                { kRPVComputeColumnPcSamplingInstructionSampleStateUuid,  std::nullopt },
                { kRPVComputeColumnPcSamplingInstructionSampleLookupUuid, std::nullopt },
                { kRPVComputeColumnPcSamplingInstructionSampleCount,      std::nullopt },
            }, {}
        };
        result = ExecuteQuery(
            db, m_dm_handle, nullptr, future,
            kRPVComputeFetchKernelInstructionSamples, query_args, query_out,
            [this, &output](const QueryDataStore& data_store){
                StorePcSamplingRows(output,
                                    kRPVControllerPCSamplingNumInstructionSamples,
                                    data_store);
            });
    }

    if(result == kRocProfVisDmResultSuccess)
    {
        query_out = {
            {
                { kRPVComputeColumnPcSamplingInstructionSampleLookupRecordUuid, std::nullopt },
                { kRPVComputeColumnPcSamplingInstructionSampleLookupText,       std::nullopt },
            }, {}
        };
        result = ExecuteQuery(
            db, m_dm_handle, nullptr, future,
            kRPVComputeFetchKernelInstructionSampleLookups, query_args, query_out,
            [this, &output](const QueryDataStore& data_store){
                StorePcSamplingRows(output,
                                    kRPVControllerPCSamplingNumInstructionSampleLookups,
                                    data_store);
            });
    }
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchSourceFiles(rocprofvis_dm_database_t db, Future* future,
                               uint64_t owner_id, PcSampling& output)
{
    const bool workload_scope = output.GetType() == kRPVControllerObjectTypeWorkloadSourceSampling;
    QueryArgumentStore query_args = {
        {workload_scope ? kRPVComputeParamWorkloadId : kRPVComputeParamKernelId,
         std::to_string(owner_id)}
    };
    QueryDataStore query_out = {
        {
            { kRPVComputeColumnPcSamplingSourceFileUuid, std::nullopt },
            { kRPVComputeColumnPcSamplingSourceFileWorkloadId, std::nullopt },
            { kRPVComputeColumnPcSamplingSourceFilePath, std::nullopt },
            { kRPVComputeColumnPcSamplingSourceFileMd5Checksum, std::nullopt },
        },
        {}
    };
    if(!workload_scope)
    {
        query_out.columns.emplace(kRPVComputeColumnKernelUUID, std::nullopt);
    }
    const rocprofvis_db_compute_use_case_enum_t use_case = workload_scope
        ? kRPVComputeFetchWorkloadSourceFiles
        : kRPVComputeFetchKernelSourceFiles;
    return ExecuteQuery(
        db, m_dm_handle, nullptr, future, use_case, query_args, query_out,
        [this, &output](const QueryDataStore& data_store) {
            StorePcSamplingRows(output, kRPVControllerPCSamplingNumSourceFiles,
                                data_store);
        });
}

rocprofvis_dm_result_t
ComputeTrace::FetchWorkloadSourceFiles(rocprofvis_dm_database_t db, Future* future,
                                      uint64_t workload_id, WorkloadSourceSampling& output)
{
    std::lock_guard<std::recursive_mutex> lock(
        output.GetLayerMutex(PcSampling::DataLayer::kSource));
    if(future->IsCancelled())
    {
        return kRocProfVisDmResultDbAbort;
    }

    rocprofvis_dm_result_t result = kRocProfVisDmResultSuccess;
    if(!output.m_source_files_loaded)
    {
        result = FetchSourceFiles(db, future, workload_id, output);
        output.m_source_files_loaded = result == kRocProfVisDmResultSuccess;
    }
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::FetchSourceFileLines(rocprofvis_dm_database_t db, Future* future,
                                  uint64_t source_file_uuid, Workload* workload,
                                  PcSampling& output)
{
    const auto contains_file = [&source_file_uuid](const std::vector<PcSampling::SourceFile>& files) {
        return std::any_of(files.begin(), files.end(),
                           [source_file_uuid](const PcSampling::SourceFile& file) {
                               return file.source_file_uuid == source_file_uuid;
                           });
    };
    output.m_cached_source_lines.reset();
    output.m_source_lines.clear();
    if(!workload)
    {
        return contains_file(output.m_source_files)
            ? QuerySourceFileLines(db, future, source_file_uuid, output)
            : kRocProfVisDmResultSuccess;
    }

    WorkloadSourceSampling& shared = workload->GetSourceSampling();
    rocprofvis_dm_result_t result = FetchWorkloadSourceFiles(
        db, future, workload->GetId(), shared);
    if(result != kRocProfVisDmResultSuccess)
    {
        return result;
    }

    std::lock_guard<std::recursive_mutex> lock(
        shared.GetLayerMutex(PcSampling::DataLayer::kSource));
    if(future->IsCancelled())
    {
        return kRocProfVisDmResultDbAbort;
    }
    if(source_file_uuid == 0 && !shared.m_source_files.empty())
    {
        source_file_uuid = shared.m_source_files.front().source_file_uuid;
    }
    if(!contains_file(shared.m_source_files))
    {
        return kRocProfVisDmResultSuccess;
    }

    const auto cached = shared.m_source_line_cache.find(source_file_uuid);
    if(cached != shared.m_source_line_cache.end())
    {
        output.m_cached_source_lines = cached->second;
        return kRocProfVisDmResultSuccess;
    }

    result = QuerySourceFileLines(db, future, source_file_uuid, output);
    if(result == kRocProfVisDmResultSuccess)
    {
        output.m_cached_source_lines =
            std::make_shared<const PcSampling::SourceLines>(std::move(output.m_source_lines));
        shared.m_source_line_cache.try_emplace(source_file_uuid, output.m_cached_source_lines);
    }
    return result;
}

rocprofvis_dm_result_t
ComputeTrace::QuerySourceFileLines(rocprofvis_dm_database_t db, Future* future,
                                  uint64_t source_file_uuid, PcSampling& output)
{
    QueryArgumentStore query_args = {
        {kRPVComputeParamSourceFileUuid, std::to_string(source_file_uuid)}
    };
    QueryDataStore query_out = {
        {
            { kRPVComputeColumnPcSamplingSourceLineUuid,      std::nullopt },
            { kRPVComputeColumnPcSamplingSourceLineSourceFileUuid,  std::nullopt },
            { kRPVComputeColumnPcSamplingSourceLineNumber,  std::nullopt },
            { kRPVComputeColumnPcSamplingSourceLineContent, std::nullopt },
        }, {}
    };
    return ExecuteQuery(
        db, m_dm_handle, nullptr, future, kRPVComputeFetchSourceFileSourceLines,
        query_args, query_out,
        [this, &output](const QueryDataStore& data_store){
            StorePcSamplingRows(output, kRPVControllerPCSamplingNumSourceLines,
                                data_store);
        });
}

void
ComputeTrace::StorePcSamplingRows(PcSampling& output,
                                  rocprofvis_property_t count_property,
                                  const QueryDataStore& data_store)
{
    output.SetUInt64(count_property, 0, data_store.rows.size());
    rocprofvis_property_t property;
    rocprofvis_controller_primitive_type_t type;
    for(size_t row = 0; row < data_store.rows.size(); row++)
    {
        for(const std::pair<const rocprofvis_db_compute_column_enum_t,
                            std::optional<int>>& column : data_store.columns)
        {
            if(column.second && output.QueryToPropertyEnum(column.first, property, type))
            {
                SetObjectProperty(reinterpret_cast<rocprofvis_handle_t*>(&output),
                                  property, row,
                                  data_store.rows[row][column.second.value()], type);
            }
        }
    }
}

void
ComputeTrace::StoreInstructionTypeLookupMap(PcSampling& output,
                                            const QueryDataStore& data_store)
{
    output.m_instruction_type_lookup_map.clear();

    const auto uuid_column = data_store.columns.find(
        kRPVComputeColumnPcSamplingInstructionLineInstructionTypeUuid);
    const auto text_column = data_store.columns.find(
        kRPVComputeColumnPcSamplingInstructionLineInstructionType);
    if(uuid_column == data_store.columns.end() || !uuid_column->second ||
       text_column == data_store.columns.end() || !text_column->second)
    {
        return;
    }

    for(const std::vector<const char*>& row : data_store.rows)
    {
        uint64_t instruction_type_uuid = 0;
        if(ParseUInt64(row[uuid_column->second.value()], instruction_type_uuid))
        {
            output.m_instruction_type_lookup_map.try_emplace(
                instruction_type_uuid, row[text_column->second.value()]);
        }
    }
}

rocprofvis_result_t ComputeTrace::LoadRocpd(Future* future)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    QueryArgumentStore query_arguments;
    QueryDataStore     query_output;
    SetDMHandle(rocprofvis_dm_create_trace());
    if(nullptr != m_dm_handle)
    {
        rocprofvis_dm_database_t db = rocprofvis_db_open_database(m_trace_file.c_str(), kComputeSqlite, false);
        if (nullptr != db && kRocProfVisDmResultSuccess == rocprofvis_dm_bind_trace_to_database(m_dm_handle, db, nullptr))
        {
            rocprofvis_db_future_t object2wait = rocprofvis_db_future_alloc(&Future::ProgressCallback, future);
            if (nullptr != object2wait)
            {
                if (kRocProfVisDmResultSuccess == rocprofvis_db_read_metadata_async(db, object2wait))
                {
                    future->AddDependentFuture(object2wait);
                    if (kRocProfVisDmResultSuccess == rocprofvis_db_future_wait(object2wait, UINT64_MAX))
                    {
                        future->ResetProgress();
                        if(FetchMetadata(db, object2wait) != kRocProfVisDmResultSuccess)
                        {
                            spdlog::warn("Compute metadata unavailable for {}", m_trace_file);
                        }
                        query_arguments.clear();
                        query_output = {
                            {
                                { kRPVComputeColumnWorkloadId, std::nullopt },
                                { kRPVComputeColumnWorkloadName, std::nullopt },
                                { kRPVComputeColumnWorkloadSubName, std::nullopt },
                                { kRPVComputeColumnWorkloadSysInfo, std::nullopt },
                                { kRPVComputeColumnWorkloadProfileConfig, std::nullopt }
                            },
                            {}
                        };
                        future->ResetProgress();
                        rocprofvis_dm_result_t dm_result = ExecuteQuery(db, m_dm_handle, object2wait, nullptr, kRPVComputeFetchListOfWorkloads, query_arguments, query_output, [this](const QueryDataStore& data_store){
                            m_workloads.resize(data_store.rows.size());
                            rocprofvis_property_t property;
                            rocprofvis_controller_primitive_type_t type;
                            for(size_t i = 0; i < data_store.rows.size(); i++)
                            {
                                m_workloads[i] = new Workload();
                                for(const std::pair<const rocprofvis_db_compute_column_enum_t, std::optional<int>>& column : data_store.columns)
                                {
                                    if(m_workloads[i]->QueryToPropertyEnum(column.first, property, type))
                                    {
                                        SetObjectProperty((rocprofvis_handle_t*)m_workloads[i], property, 0, data_store.rows[i][column.second.value()], type);
                                    }
                                    else if(column.first == kRPVComputeColumnWorkloadSysInfo)
                                    {
                                        std::pair<jt::Json::Status, jt::Json> json = jt::Json::parse(data_store.rows[i][column.second.value()]);
                                        if(json.first == jt::Json::Status::success && json.second.isObject())
                                        {
                                            m_workloads[i]->SetUInt64(kRPVControllerWorkloadSystemInfoNumEntries, 0, json.second.getObject().size());
                                            int j = 0;
                                            for(std::pair<std::string, jt::Json> data : json.second.getObject())
                                            {
                                                std::replace(data.first.begin(), data.first.end(), '_', ' ');
                                                m_workloads[i]->SetString(kRPVControllerWorkloadSystemInfoEntryNameIndexed, j, data.first.c_str());
                                                m_workloads[i]->SetString(kRPVControllerWorkloadSystemInfoEntryValueIndexed, j++, data.second.isString() ? data.second.getString().c_str() : data.second.toString().c_str());
                                            }
                                        }
                                    }
                                    else if(column.first == kRPVComputeColumnWorkloadProfileConfig)
                                    {
                                        std::pair<jt::Json::Status, jt::Json> json = jt::Json::parse(data_store.rows[i][column.second.value()]);
                                        if(json.first == jt::Json::Status::success && json.second.isObject())
                                        {
                                            m_workloads[i]->SetUInt64(kRPVControllerWorkloadConfigurationNumEntries, 0, json.second.getObject().size());
                                            int j = 0;
                                            for(std::pair<std::string, jt::Json> data : json.second.getObject())
                                            {
                                                m_workloads[i]->SetString(kRPVControllerWorkloadConfigurationEntryNameIndexed, j, data.first.c_str());
                                                m_workloads[i]->SetString(kRPVControllerWorkloadConfigurationEntryValueIndexed, j++, data.second.isString() ? data.second.getString().c_str() : data.second.toString().c_str());
                                            }
                                        }
                                    }
                                    else if(column.first == kRPVComputeColumnWorkloadMemoryChart)
                                    {
                                        // Store the memory-chart layout as raw JSON; the view parses it.
                                        const char* layout = data_store.rows[i][column.second.value()];
                                        if(layout)
                                        {
                                            m_workloads[i]->SetString(kRPVControllerWorkloadMemoryChartLayout, 0, layout);
                                        }
                                    }
                                }
                            }
                        });
                        if(dm_result == kRocProfVisDmResultSuccess)
                        {
                            std::optional<double> roofline_max_intensity_x;
                            std::optional<double> roofline_min_intensity_x;
                            uint64_t uint_data;
                            MetricHandleAssigner metric_handles;
                            for(Workload* workload : m_workloads)
                            {
                                uint_data = 0;
                                uint64_t id = 0;
                                result = workload->GetUInt64(kRPVControllerWorkloadId, 0, &id);
                                if(result == kRocProfVisResultSuccess)
                                {
                                    query_arguments = { {kRPVComputeParamWorkloadId, std::to_string(id)} };
                                    query_output = {
                                        {
                                            { kRPVComputeColumnWorkloadId, std::nullopt },
                                            { kRPVComputeColumnMetricName, std::nullopt },
                                            { kRPVComputeColumnMetricDescription, std::nullopt },
                                            { kRPVComputeColumnMetricUuid, std::nullopt },
                                            { kRPVComputeColumnMetricId, std::nullopt },
                                            { kRPVComputeColumnMetricLibraryId, std::nullopt },
                                            { kRPVComputeColumnMetricTableName, std::nullopt },
                                            { kRPVComputeColumnMetricSubTableName, std::nullopt },
                                            { kRPVComputeColumnMetricUnit, std::nullopt },
                                        },
                                        {}
                                    };
                                    std::set<std::pair<uint32_t, uint32_t>> unique_tables;
                                    metric_handles.BeginWorkload();
                                    future->ResetProgress();
                                    dm_result = ExecuteQuery(db, m_dm_handle, object2wait, nullptr, kRPVComputeFetchWorkloadMetricsDefinition, query_arguments, query_output, [this, &workload, &unique_tables, &metric_handles](const QueryDataStore& data_store){
                                        workload->SetUInt64(kRPVControllerWorkloadNumAvailableMetrics, 0, data_store.rows.size());
                                        rocprofvis_property_t property;
                                        rocprofvis_controller_primitive_type_t type;
                                        for(size_t i = 0; i < data_store.rows.size(); i++)
                                        {
                                            for(const std::pair<const rocprofvis_db_compute_column_enum_t, std::optional<int>>& column : data_store.columns)
                                            {
                                                if(workload->QueryToPropertyEnum(column.first, property, type))
                                                {
                                                    SetObjectProperty((rocprofvis_handle_t*)workload, property, i, data_store.rows[i][column.second.value()], type);
                                                }
                                            }
                                            const std::vector<const char*>& row = data_store.rows[i];
                                            const MetricHandleAssigner::Handles handles = metric_handles.Assign(
                                                row[data_store.columns.at(kRPVComputeColumnMetricTableName).value()],
                                                row[data_store.columns.at(kRPVComputeColumnMetricSubTableName).value()],
                                                row[data_store.columns.at(kRPVComputeColumnMetricId).value()],
                                                row[data_store.columns.at(kRPVComputeColumnMetricName).value()]);
                                            workload->SetUInt64(kRPVControllerWorkloadAvailableMetricCategoryIdIndexed, i, handles.category_id);
                                            workload->SetUInt64(kRPVControllerWorkloadAvailableMetricTableIdIndexed, i, handles.table_id);
                                            workload->SetUInt64(kRPVControllerWorkloadAvailableMetricEntryIdIndexed, i, handles.entry_id);
                                            workload->SetString(kRPVControllerWorkloadAvailableMetricTableNameIndexed, i, handles.table_name.c_str());
                                            unique_tables.insert({handles.category_id, handles.table_id});
                                        }
                                    });
                                    if(dm_result == kRocProfVisDmResultSuccess)
                                    {
                                        std::string workload_id_str = std::to_string(id);
                                        uint64_t value_names_count = 0;
                                        for(const auto& p : unique_tables)
                                        {
                                            auto cat_id = p.first;
                                            auto tbl_id = p.second;

                                            std::set<uint64_t> metric_uuids;
                                            workload->CollectMetricUuids(cat_id, tbl_id, std::nullopt, metric_uuids);
                                            query_arguments = { {kRPVComputeParamWorkloadId, workload_id_str} };
                                            for(const uint64_t metric_uuid : metric_uuids)
                                            {
                                                query_arguments.emplace_back(kRPVComputeParamMetricUuid, std::to_string(metric_uuid));
                                            }
                                            query_output = {
                                                { { kRPVComputeColumnMetricValueName, std::nullopt } },
                                                {}
                                            };
                                            future->ResetProgress();
                                            dm_result = ExecuteQuery(db, m_dm_handle, object2wait, nullptr, kRPVComputeFetchWorkloadMetricValueNames, query_arguments, query_output,
                                                [&workload, &value_names_count, cat_id, tbl_id](const QueryDataStore& data_store){
                                                    for(size_t i = 0; i < data_store.rows.size(); i++)
                                                    {
                                                        workload->SetUInt64(kRPVControllerWorkloadNumMetricValueNames, 0, value_names_count + 1);
                                                        workload->SetUInt64(kRPVControllerWorkloadMetricValueNameCategoryIdIndexed, value_names_count, cat_id);
                                                        workload->SetUInt64(kRPVControllerWorkloadMetricValueNameTableIdIndexed, value_names_count, tbl_id);
                                                        workload->SetString(kRPVControllerWorkloadMetricValueNameStringIndexed, value_names_count, data_store.rows[i][data_store.columns.at(kRPVComputeColumnMetricValueName).value()]);
                                                        value_names_count++;
                                                    }
                                                });
                                            if(dm_result != kRocProfVisDmResultSuccess) break;
                                        }
                                        query_arguments = { {kRPVComputeParamWorkloadId, workload_id_str} };
                                    }
                                    std::vector<uint32_t> kernel_ids;
                                    if(dm_result == kRocProfVisDmResultSuccess)
                                    {
                                        query_output = {
                                            {
                                                { kRPVComputeColumnKernelUUID, std::nullopt },
                                                { kRPVComputeColumnKernelName, std::nullopt },
                                                { kRPVComputeColumnKernelsCount, std::nullopt },
                                                { kRPVComputeColumnKernelDurationsSum, std::nullopt },
                                                { kRPVComputeColumnKernelDurationsAvg, std::nullopt },
                                                { kRPVComputeColumnKernelDurationsMedian, std::nullopt },
                                                { kRPVComputeColumnKernelDurationsMin, std::nullopt },
                                                { kRPVComputeColumnKernelDurationsMax, std::nullopt },
                                                { kRPVComputeColumnKernelHasIsaLines, std::nullopt },
                                            },
                                            {}
                                        };
                                        future->ResetProgress();
                                        dm_result = ExecuteQuery(db, m_dm_handle, object2wait, nullptr, kRPVComputeFetchWorkloadTopKernels, query_arguments, query_output, [this, &workload, &kernel_ids](const QueryDataStore& data_store){
                                            workload->SetUInt64(kRPVControllerWorkloadNumKernels, 0, data_store.rows.size());
                                            rocprofvis_property_t property;
                                            rocprofvis_controller_primitive_type_t type;
                                            for(size_t i = 0; i < data_store.rows.size(); i++)
                                            {
                                                Kernel* kernel = new Kernel();
                                                for(const std::pair<const rocprofvis_db_compute_column_enum_t, std::optional<int>>& column : data_store.columns)
                                                {
                                                    if(kernel->QueryToPropertyEnum(column.first, property, type))
                                                    {
                                                        SetObjectProperty((rocprofvis_handle_t*)kernel, property, 0, data_store.rows[i][column.second.value()], type);
                                                    }
                                                }
                                                        workload->SetObject(kRPVControllerWorkloadKernelIndexed, i, (rocprofvis_handle_t*)kernel);
                                                uint64_t id = 0;
                                                if(ParseUInt64(data_store.rows[i][data_store.columns.at(kRPVComputeColumnKernelUUID).value()], id))
                                                {
                                                    kernel_ids.push_back(static_cast<uint32_t>(id));
                                                }
                                            }
                                        });
                                    }
                                    if(dm_result == kRocProfVisDmResultSuccess)
                                    {
                                        Roofline* roofline = new Roofline();
                                        for(const uint32_t& kernel_id : kernel_ids)
                                        {
                                            query_arguments = { {kRPVComputeParamKernelId, std::to_string(kernel_id)} };
                                            query_output = {
                                                {
                                                    { kRPVComputeColumnKernelUUID, std::nullopt },
                                                    { kRPVComputeColumnKernelName, std::nullopt },
                                                    { kRPVComputeColumnRooflineTotalFlops, std::nullopt },
                                                    { kRPVComputeColumnRooflineL1CacheData, std::nullopt },
                                                    { kRPVComputeColumnRooflineL2CacheData, std::nullopt },
                                                    { kRPVComputeColumnRooflineDeviceMemoryData, std::nullopt },
                                                },
                                                {}
                                            };
                                            future->ResetProgress();
                                            dm_result = ExecuteQuery(db, m_dm_handle, object2wait, nullptr, kRPVComputeFetchKernelRooflineIntensities, query_arguments, query_output, [&roofline, &kernel_id, &uint_data, &roofline_max_intensity_x, &roofline_min_intensity_x](const QueryDataStore& data_store){
                                                if(data_store.rows.size() == 1)
                                                {
                                                    const char* data = data_store.rows[0][data_store.columns.at(kRPVComputeColumnRooflineTotalFlops).value()];
                                                    if(strlen(data))
                                                    {
                                                        double flops = std::stod(data);
                                                        if(flops > 0.0)
                                                        {
                                                            rocprofvis_controller_roofline_kernel_intensity_type_t type;
                                                            for(const std::pair<const rocprofvis_db_compute_column_enum_t, std::optional<int>>& column : data_store.columns)
                                                            {
                                                                if(roofline->QueryToPropertyEnum(column.first, type))
                                                                {
                                                                    data = data_store.rows[0][column.second.value()];
                                                                    if(strlen(data))
                                                                    {
                                                                        double value = std::stod(data);
                                                                        if(value > 0.0)
                                                                        {
                                                                            roofline->SetUInt64(kRPVControllerRooflineNumKernels, 0, uint_data + 1);
                                                                            roofline->SetUInt64(kRPVControllerRooflineKernelIdIndexed, uint_data, kernel_id);
                                                                            roofline->SetUInt64(kRPVControllerRooflineKernelIntensityTypeIndexed, uint_data, type);
                                                                            roofline->SetDouble(kRPVControllerRooflineKernelIntensityXIndexed, uint_data, value);
                                                                            roofline->SetDouble(kRPVControllerRooflineKernelIntensityYIndexed, uint_data, flops);
                                                                            roofline_max_intensity_x = roofline_max_intensity_x ? std::max(roofline_max_intensity_x.value(), value) : value;
                                                                            roofline_min_intensity_x = roofline_min_intensity_x ? std::min(roofline_min_intensity_x.value(), value) : value;
                                                                            uint_data++;
                                                                        }
                                                                    }
                                                                }
                                                            }
                                                        }
                                                    }
                                                }
                                            });
                                        }
                                        workload->SetObject(kRPVControllerWorkloadRoofline, 0, (rocprofvis_handle_t*)roofline);
                                    }
                                }
                            }
                            for(size_t i = 0; i < m_workloads.size() && dm_result == kRocProfVisDmResultSuccess ; i++)
                            {
                                uint64_t id = 0;
                                result = m_workloads[i]->GetUInt64(kRPVControllerWorkloadId, 0, &id);
                                if(result == kRocProfVisResultSuccess)
                                {
                                    rocprofvis_handle_t* roofline_handle = nullptr;
                                    result = m_workloads[i]->GetObject(kRPVControllerWorkloadRoofline, 0, &roofline_handle);
                                    if(result == kRocProfVisResultSuccess && roofline_handle)
                                    {
                                        Roofline* roofline = (Roofline*)roofline_handle;
                                        query_arguments = { {kRPVComputeParamWorkloadId, std::to_string(id)} };
                                        query_output = { {}, {} };
                                        future->ResetProgress();
                                        dm_result = ExecuteQuery(db, m_dm_handle, object2wait, nullptr, kRPVComputeFetchWorkloadRooflineCeiling, query_arguments, query_output, [&roofline, &uint_data, &roofline_max_intensity_x, &roofline_min_intensity_x](const QueryDataStore& data_store){
                                            if(data_store.rows.size() == 1)
                                            {
                                                std::unordered_map<rocprofvis_controller_roofline_ceiling_compute_type_t, double> compute_ceilings;
                                                std::unordered_map<rocprofvis_controller_roofline_ceiling_bandwidth_type_t, double> bandwidth_ceilings;
                                                rocprofvis_controller_roofline_ceiling_compute_type_t compute_type;
                                                rocprofvis_controller_roofline_ceiling_bandwidth_type_t bandwidth_type;
                                                for(const std::pair<const rocprofvis_db_compute_column_enum_t, std::optional<int>>& column : data_store.columns)
                                                {
                                                    if(column.second)
                                                    {
                                                        const char* data = data_store.rows[0][column.second.value()];
                                                        if(strlen(data))
                                                        {
                                                            double value = std::stod(data);
                                                            if(value > 0.0)
                                                            {
                                                                if(roofline->QueryToPropertyEnum(column.first, compute_type))
                                                                {
                                                                    roofline->SetUInt64(kRPVControllerRooflineNumCeilingsCompute, 0, compute_ceilings.size() + 1);
                                                                    roofline->SetUInt64(kRPVControllerRooflineCeilingComputeTypeIndexed, compute_ceilings.size(), (uint64_t)compute_type);
                                                                    roofline->SetDouble(kRPVControllerRooflineCeilingComputeXIndexed, compute_ceilings.size(), roofline_max_intensity_x ? std::max(roofline_max_intensity_x.value() * 10.0, roofline->MaxX()) : roofline->MaxX());
                                                                    roofline->SetDouble(kRPVControllerRooflineCeilingComputeYIndexed, compute_ceilings.size(), value);
                                                                    roofline->SetDouble(kRPVControllerRooflineCeilingComputeThroughputIndexed, compute_ceilings.size(), value);
                                                                    compute_ceilings[compute_type] = value;
                                                                }
                                                                else if(roofline->QueryToPropertyEnum(column.first, bandwidth_type))
                                                                {
                                                                    roofline->SetUInt64(kRPVControllerRooflineNumCeilingsBandwidth, 0, bandwidth_ceilings.size() + 1);
                                                                    roofline->SetUInt64(kRPVControllerRooflineCeilingBandwidthTypeIndexed, bandwidth_ceilings.size(), (uint64_t)bandwidth_type);
                                                                    roofline->SetDouble(kRPVControllerRooflineCeilingBandwidthXIndexed, bandwidth_ceilings.size(), roofline_min_intensity_x ? std::min(roofline_min_intensity_x.value() / 10.0, roofline->MinX()) : roofline->MinX());
                                                                    roofline->SetDouble(kRPVControllerRooflineCeilingBandwidthYIndexed, bandwidth_ceilings.size(), value * (roofline_min_intensity_x ? std::min(roofline_min_intensity_x.value() / 10.0, roofline->MinX()) : roofline->MinX()));
                                                                    roofline->SetDouble(kRPVControllerRooflineCeilingBandwidthThroughputIndexed, bandwidth_ceilings.size(), value);
                                                                    bandwidth_ceilings[bandwidth_type] = value;
                                                                }
                                                            }
                                                        }
                                                    }
                                                }
                                                uint_data = 0;
                                                roofline->SetUInt64(kRPVControllerRooflineNumCeilingsRidge, 0, compute_ceilings.size() * bandwidth_ceilings.size());
                                                for(const std::pair<const rocprofvis_controller_roofline_ceiling_compute_type_t, double>& compute_ceiling : compute_ceilings)
                                                {
                                                    for(const std::pair<const rocprofvis_controller_roofline_ceiling_bandwidth_type_t, double>& bandwidth_ceiling : bandwidth_ceilings)
                                                    {
                                                        roofline->SetUInt64(kRPVControllerRooflineCeilingRidgeComputeTypeIndexed, uint_data, (uint64_t)compute_ceiling.first);
                                                        roofline->SetUInt64(kRPVControllerRooflineCeilingRidgeBandwidthTypeIndexed, uint_data, (uint64_t)bandwidth_ceiling.first);
                                                        roofline->SetDouble(kRPVControllerRooflineCeilingRidgeXIndexed, uint_data, compute_ceiling.second / bandwidth_ceiling.second);
                                                        roofline->SetDouble(kRPVControllerRooflineCeilingRidgeYIndexed, uint_data, compute_ceiling.second);
                                                        uint_data++;
                                                    }
                                                }
                                            }
                                        }); 
                                    }
                                }
                            }                            
                        }
                        result = (dm_result == kRocProfVisDmResultSuccess) ? result : kRocProfVisResultUnknownError;
                        future->RemoveDependentFuture(object2wait);
                    }
                }
                rocprofvis_db_future_free(object2wait);
            }
        }
    }
    return result;
}

rocprofvis_dm_result_t ComputeTrace::FetchMetadata(rocprofvis_dm_database_t db,
                                                   rocprofvis_db_future_t   db_future)
{
    m_profiler_version.clear();
    m_profiler_git_version.clear();
    m_schema_version.clear();

    QueryArgumentStore query_args;
    QueryDataStore     query_out = {
        {
            { kRPVComputeColumnMetadataComputeVersion, std::nullopt },
            { kRPVComputeColumnMetadataGitVersion,     std::nullopt },
            { kRPVComputeColumnMetadataSchemaVersion,  std::nullopt },
        }, {}
    };
    return ExecuteQuery(
        db, m_dm_handle, db_future, nullptr, kRPVComputeFetchMetadata, query_args, query_out,
        [this](const QueryDataStore& data_store){
            if(!data_store.rows.empty())
            {
                const std::vector<const char*>& row = data_store.rows.front();
                m_profiler_version     = row[data_store.columns.at(kRPVComputeColumnMetadataComputeVersion).value()];
                m_profiler_git_version = row[data_store.columns.at(kRPVComputeColumnMetadataGitVersion).value()];
                m_schema_version       = row[data_store.columns.at(kRPVComputeColumnMetadataSchemaVersion).value()];
            }
        });
}

rocprofvis_dm_result_t ComputeTrace::ExecuteQuery(rocprofvis_dm_database_t              db,
                                                  rocprofvis_dm_trace_t                 dm,
                                                  rocprofvis_db_future_t                db_future,
                                                  Future*                               controller_future,
                                                  rocprofvis_db_compute_use_case_enum_t use_case,
                                                  QueryArgumentStore&                   argument_store,
                                                  QueryDataStore&                       data_store,
                                                  QueryCallback                         callback)
{
    rocprofvis_dm_result_t result = kRocProfVisDmResultInvalidParameter;
    bool allocate_db_future = false;
    if(db_future && !controller_future)
    {
        result = kRocProfVisDmResultSuccess;
    }
    else if(!db_future && controller_future)
    {
        allocate_db_future = true;
        result = kRocProfVisDmResultSuccess;
    }
    if(db && dm && callback && result == kRocProfVisDmResultSuccess)
    {
        char* query = nullptr;
        std::vector<rocprofvis_db_compute_param_t> query_args(argument_store.size());
        for(size_t i = 0; i < argument_store.size(); i++)
        {
            query_args[i] = {argument_store[i].first, argument_store[i].second.c_str()};
        }
        result = rocprofvis_db_build_compute_query(
            db, use_case,
            static_cast<rocprofvis_db_num_of_params_t>(query_args.size()),
            query_args.data(), &query);
        if(result == kRocProfVisDmResultSuccess)
        {
            if(allocate_db_future)
            {
                db_future = rocprofvis_db_future_alloc(nullptr);
            }
            if(db_future)
            {
                rocprofvis_dm_table_id_t table_id = 0;
                std::string async_fetch_query;
                if(controller_future)
                {
                    async_fetch_query = std::string(query) + " /* " + std::to_string(m_async_fetch_counter ++) + " */";
                }
                result = rocprofvis_db_execute_compute_query_async(db, use_case, async_fetch_query.empty() ? query : async_fetch_query.c_str(), db_future, &table_id);
                if(result == kRocProfVisDmResultSuccess)
                {
                    if(controller_future)
                    {
                        controller_future->AddDependentFuture(db_future);
                    }
                    result = rocprofvis_db_future_wait(db_future, UINT64_MAX);
                    if(result == kRocProfVisDmResultSuccess)
                    {
                        uint64_t num_tables = rocprofvis_dm_get_property_as_uint64(dm, kRPVDMNumberOfTablesUInt64, 0);
                        if(num_tables > 0)
                        {
                            rocprofvis_dm_table_t table_handle = rocprofvis_dm_get_property_as_handle(dm, kRPVDMTableHandleByID, table_id);
                            if(table_handle)
                            {
                                if(controller_future && controller_future->IsCancelled())
                                {
                                    result = kRocProfVisDmResultDbAbort;
                                }
                                else
                                {
                                    uint64_t num_columns = rocprofvis_dm_get_property_as_uint64(table_handle, kRPVDMNumberOfTableColumnsUInt64, 0);
                                    uint64_t num_rows = rocprofvis_dm_get_property_as_uint64(table_handle, kRPVDMNumberOfTableRowsUInt64, 0);
                                    const bool empty_result = num_columns == 0 && num_rows == 0;

                                    for(uint64_t i = 0; i < num_columns; i++)
                                    {
                                        data_store.columns[rocprofvis_db_compute_column_enum_t(rocprofvis_dm_get_property_as_uint64(table_handle, kRPVDMExtTableColumnEnumUInt64Indexed, i))] = (int)i;
                                    }
                                    if(!empty_result)
                                    {
                                        for(auto& store_column : data_store.columns)
                                        {
                                            if(!store_column.second)
                                            {
                                                result = kRocProfVisDmResultUnknownError;
                                                break;
                                            }
                                        }
                                    }
                                    if(empty_result)
                                    {
                                        callback(data_store);
                                    }
                                    else if(result == kRocProfVisDmResultSuccess)
                                    {
                                        data_store.rows.resize(num_rows);
                                        for(uint64_t i = 0; i < num_rows; i++)
                                        {
                                            rocprofvis_dm_table_row_t row_handle = rocprofvis_dm_get_property_as_handle(table_handle, kRPVDMExtTableRowHandleIndexed, i);
                                            if(row_handle)
                                            {
                                                uint64_t num_cells = rocprofvis_dm_get_property_as_uint64(row_handle, kRPVDMNumberOfTableRowCellsUInt64, 0);
                                                if(num_cells == num_columns)
                                                {
                                                    data_store.rows[i].resize(num_columns);
                                                    for(auto& store_column : data_store.columns)
                                                    {
                                                        const char* cell_data = rocprofvis_dm_get_property_as_charptr(row_handle, kRPVDMExtTableRowCellValueCharPtrIndexed, store_column.second.value());
                                                        if(cell_data)
                                                        {
                                                            data_store.rows[i][store_column.second.value()] = cell_data;
                                                        }
                                                        else
                                                        {
                                                            result = kRocProfVisDmResultUnknownError;
                                                            break;
                                                        }
                                                    }
                                                }
                                                else
                                                {
                                                    result = kRocProfVisDmResultUnknownError;
                                                    break;
                                                }
                                            }
                                            else
                                            {
                                                result = kRocProfVisDmResultUnknownError;
                                                break;
                                            }
                                        }
                                        if(result == kRocProfVisDmResultSuccess)
                                        {
                                            callback(data_store);
                                        }
                                    }
                                }
                                rocprofvis_dm_delete_table_at(dm, table_id);
                            }
                            else
                            {
                                result = kRocProfVisDmResultNotLoaded;
                            }
                        }
                        else
                        {
                            result = kRocProfVisDmResultNotLoaded;
                        }
                    }
                    if(controller_future)
                    {
                        controller_future->RemoveDependentFuture(db_future);
                    }
                }
                if(allocate_db_future)
                {
                    rocprofvis_db_future_free(db_future);
                }
            }
        }
        free(query);
    }
    return result;
}

rocprofvis_result_t ComputeTrace::SetObjectProperty(rocprofvis_handle_t*                   object,
                                                    rocprofvis_property_t                  property,
                                                    uint64_t                               index,
                                                    const char*                            value,
                                                    rocprofvis_controller_primitive_type_t type)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(object && value)
    {
        switch(type)
        {
            case kRPVControllerPrimitiveTypeString:
            {
                result = ((Handle*)object)->SetString(property, index, value);
                break;
            }
            case kRPVControllerPrimitiveTypeUInt64:
            {
                if(strlen(value))
                {
                    uint64_t uint_value = 0;
                    if(ParseUInt64(value, uint_value))
                    {
                        result = ((Handle*)object)->SetUInt64(property, index, uint_value);
                    }
                }
                break;
            }
            case kRPVControllerPrimitiveTypeDouble:
            {
                if(strlen(value))
                {
                    double double_value = std::stod(value);
                    result = ((Handle*)object)->SetDouble(property, index, double_value);
                }
                break;
            }
            default:
            {
                result = kRocProfVisResultInvalidType;
                break;
            }
        }
    }
    return result;
}

rocprofvis_result_t ComputeTrace::PcSamplingJobResult(rocprofvis_dm_result_t dm_result)
{
    rocprofvis_result_t result = kRocProfVisResultUnknownError;
    if(dm_result == kRocProfVisDmResultSuccess)
    {
        result = kRocProfVisResultSuccess;
    }
    else if(dm_result == kRocProfVisDmResultNotSupported)
    {
        result = kRocProfVisResultNotSupported;
    }
    return result;
}

bool ComputeTrace::ParseUInt64(const char* value, uint64_t& result)
{
    if(!value)
    {
        return false;
    }

    const char* end = value + std::strlen(value);
    const std::from_chars_result conversion = std::from_chars(value, end, result);
    if(value == end || conversion.ec != std::errc())
    {
        return false;
    }

    const char* current = conversion.ptr;
    if(current != end && *current == '.')
    {
        current++;
        while(current != end && *current >= '0' && *current <= '9')
        {
            current++;
        }
    }
    return current == end;
}

}  // namespace Controller
}
