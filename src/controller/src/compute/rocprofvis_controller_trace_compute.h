// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller.h"
#include "rocprofvis_controller_handle.h"
#include "rocprofvis_controller_trace.h"
#include "rocprofvis_c_interface.h"
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace RocProfVis
{
namespace Controller
{

class Arguments;
class Array;
class Future;
class Workload;
class MetricsContainer;
class MetricID;
class PcSampling;
class Table;
class ComputePivotTable;

class ComputeTrace : public Trace
{
public:
    ComputeTrace(const std::string& filename);

    virtual ~ComputeTrace();

    virtual rocprofvis_result_t Init() final;

    virtual rocprofvis_result_t Load(Future& future) final;

    rocprofvis_controller_object_type_t GetType(void) final;

    rocprofvis_result_t GetUInt64(rocprofvis_property_t property,
                                  uint64_t              index,
                                  uint64_t*             value) final;
    rocprofvis_result_t GetObject(rocprofvis_property_t property,
                                  uint64_t              index,
                                  rocprofvis_handle_t** value) final;
    rocprofvis_result_t GetString(rocprofvis_property_t property,
                                  uint64_t              index,
                                  char*                 value,
                                  uint32_t*             length) final;

    rocprofvis_result_t AsyncFetch(Arguments&        args,
                                   Future&           future,
                                   MetricsContainer& output);
    rocprofvis_result_t AsyncFetch(Table&     table,
                                   Arguments& args,
                                   Future&    future,
                                   Array&     array);
    rocprofvis_result_t AsyncFetchPcSamplingIsaData(Arguments&  args,
                                                    Future&     future,
                                                    PcSampling& output);
    rocprofvis_result_t AsyncFetchPcSamplingSource(Arguments& args, Future& future,
                                                   PcSampling& output);
    rocprofvis_result_t AsyncFetchPcSamplingStalls(Arguments& args, Future& future,
                                                   PcSampling& output);

private:
    class MetricID
    {
    public:
        MetricID(uint32_t cateory_id);
        ~MetricID() = default;

        void SetTableID(uint32_t table_id);
        void SetEntryID(uint32_t entry_id);

        std::string ToString() const;

    private:
        uint32_t m_category_id;
        std::optional<uint32_t> m_table_id;
        std::optional<uint32_t> m_entry_id;
    };

    typedef std::vector<std::pair<rocprofvis_db_compute_param_enum_t, std::string>> QueryArgumentStore;
    typedef struct {
        std::unordered_map<rocprofvis_db_compute_column_enum_t, std::optional<int>> columns;
        std::vector<std::vector<const char*>> rows;
    } QueryDataStore;
    typedef std::function<void(const QueryDataStore&)> QueryCallback;

    rocprofvis_result_t LoadRocpd(Future* future);

    rocprofvis_dm_result_t FetchMetadata(rocprofvis_dm_database_t db,
                                         rocprofvis_db_future_t   db_future);

    rocprofvis_dm_result_t FetchCodeObjects(rocprofvis_dm_database_t db,
                                            Future*                  future,
                                            uint64_t                 kernel_id,
                                            PcSampling&              output);

    rocprofvis_dm_result_t FetchKernelSymbols(rocprofvis_dm_database_t db,
                                              Future*                  future,
                                              uint64_t                 kernel_id,
                                              PcSampling&              output);

    rocprofvis_dm_result_t FetchInstructionLines(rocprofvis_dm_database_t db,
                                                  Future*                  future,
                                                  uint64_t                 kernel_id,
                                                  PcSampling&              output);

    rocprofvis_dm_result_t FetchInstructionSourceLines(
        rocprofvis_dm_database_t db,
        Future*                  future,
        uint64_t                 kernel_id,
        PcSampling&              output);

    rocprofvis_dm_result_t FetchPcSampleStates(rocprofvis_dm_database_t db,
                                               Future*                  future,
                                               uint64_t                 kernel_id,
                                               PcSampling&              output);

    // Fetches the sample states the database attributes to source lines. Returns
    // NotSupported, without touching the output, when it stores none.
    rocprofvis_dm_result_t FetchSourceLineSampleStates(rocprofvis_dm_database_t db,
                                                       Future*                  future,
                                                       uint64_t                 kernel_id,
                                                       PcSampling&              output);

    // Fetches, per source file, the samples the database stores without a line
    // number. Part of the source-line state group.
    rocprofvis_dm_result_t FetchUnattributedSourceSamples(rocprofvis_dm_database_t db,
                                                          Future*                  future,
                                                          uint64_t                 kernel_id,
                                                          PcSampling&              output);

    rocprofvis_dm_result_t FetchSourceLineStalls(rocprofvis_dm_database_t db,
                                                 Future* future, uint64_t kernel_id,
                                                 PcSampling& output);
    rocprofvis_dm_result_t FetchStallReasonLookups(
        rocprofvis_dm_database_t db, Future* future, uint64_t kernel_id, PcSampling& output,
        rocprofvis_db_compute_use_case_enum_t use_case);
    rocprofvis_dm_result_t FetchStalls(rocprofvis_dm_database_t db,
                                       Future*                  future,
                                       uint64_t                 kernel_id,
                                       PcSampling&              output);

    rocprofvis_dm_result_t FetchInstructionSamples(rocprofvis_dm_database_t db,
                                                   Future*                  future,
                                                   uint64_t                 kernel_id,
                                                   PcSampling&              output);

    rocprofvis_dm_result_t FetchSourceFiles(rocprofvis_dm_database_t db, Future* future,
                                            uint64_t kernel_id, PcSampling& output);

    rocprofvis_dm_result_t FetchSourceFileLines(rocprofvis_dm_database_t db,
                                                Future*                  future,
                                                uint64_t                 source_file_uuid,
                                                PcSampling&              output);

    rocprofvis_dm_result_t FetchPcSamplingIsaData(rocprofvis_dm_database_t db,
                                                  Future* future, uint64_t kernel_id,
                                                  PcSampling& output);
    rocprofvis_dm_result_t FetchPcSamplingSourceData(rocprofvis_dm_database_t db,
                                                     Future* future, uint64_t kernel_id,
                                                     uint64_t    source_file_uuid,
                                                     PcSampling& output);
    rocprofvis_dm_result_t FetchPcSamplingStallData(rocprofvis_dm_database_t db,
                                                    Future* future, uint64_t kernel_id,
                                                    bool include_instruction_samples,
                                                    PcSampling& output);
    // source_line_rows selects the source-line property mapping for a query that
    // reuses the instruction-state column ids.
    void StorePcSamplingRows(PcSampling&           output,
                             rocprofvis_property_t count_property,
                             const QueryDataStore&  data_store,
                             bool                   source_line_rows = false);
    void StoreInstructionTypeLookupMap(PcSampling&          output,
                                       const QueryDataStore& data_store);

    static bool ParseUInt64(const char* value,
                            uint64_t&   result);

    // A PC-sampling job's result. The model answers NotSupported when this
    // compute schema is older than the one PC-sampling queries need, and that
    // is passed through rather than folded into UnknownError, so a caller can
    // tell a trace that cannot hold samples from a read that failed.
    static rocprofvis_result_t PcSamplingJobResult(rocprofvis_dm_result_t dm_result);

    rocprofvis_result_t SetObjectProperty(rocprofvis_handle_t*                  object,
                                          rocprofvis_property_t                 property,
                                          uint64_t                              index,
                                          const char*                           value,
                                          rocprofvis_controller_primitive_type_t type);

    rocprofvis_dm_result_t ExecuteQuery(rocprofvis_dm_database_t              db,
                                        rocprofvis_dm_trace_t                 dm,
                                        rocprofvis_db_future_t                db_future,
                                        Future*                               controller_future,
                                        rocprofvis_db_compute_use_case_enum_t use_case,
                                        QueryArgumentStore&                   argument_store,
                                        QueryDataStore&                       data_store,
                                        QueryCallback                         callback);

    std::vector<Workload*> m_workloads;
    std::atomic<uint64_t> m_async_fetch_counter;

    ComputePivotTable* m_kernel_metric_table;

    std::string m_profiler_version;
    std::string m_profiler_git_version;
    std::string m_schema_version;
};

}
}
