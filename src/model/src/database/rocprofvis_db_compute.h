// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_db_sqlite.h"
#include "rocprofvis_shared_types.h"
#include "json.h"

#include <unordered_set>

namespace RocProfVis
{
namespace DataModel
{

    enum class MetricIdFormat {
        XY,
        XYZ,
        Other
    };

    class ComputeDatabase;

    class ComputeQueryFactory : public DatabaseVersion
    {
    public:
        ComputeQueryFactory(ComputeDatabase* db) : m_db(db) {}
        rocprofvis_dm_result_t GetComputeListOfWorkloads(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeWorkloadRooflineCeiling(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeWorkloadTopKernels(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeWorkloadKernelsList(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelRooflineIntensities(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelMetricCategoriesList(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeWorkloadMetricsDefinition(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeWorkloadMetricValueNames(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeMetricCategoryTablesList(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeMetricValues(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeMetricValuesByWorkload(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelMetricsMatrix(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelSourceFiles(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeSourceFileSourceLines(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelCodeObjects(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelSymbols(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelInstructionLines(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelInstructionSourceLines(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelPcSampleStates(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelPcSampleStallReasons(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelPcSampleStallReasonLookups(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeWorkloadSourceFiles(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeWorkloadSourceLinePcSampleStates(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeWorkloadSourceLinePcSampleStallReasons(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeWorkloadSourceLinePcSampleStallReasonLookups(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelInstructionTypeLookups(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelInstructionSamples(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeKernelInstructionSampleLookups(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
        rocprofvis_dm_result_t GetComputeMetadata(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, rocprofvis_dm_string_t& query_out);
    private:
        MetricIdFormat ClassifyMetricIdFormat(const std::string& s);
        std::string SanitizeMetricValueName(const std::string& name);
        void ParseMetricParam(std::string metric_str, uint32_t workload_id, std::set<uint32_t>& metric_ids);
        // True when compute_pc_sample_state rows can be owned by a source line
        // (schema 2.5.0 and the source_line_uuid column is present). A factory
        // without a database trusts the schema version alone.
        bool HasPcSourceLineOwner();
        std::string PcSampleStateCountColumns() const;
        // Comma-separated kernel IDs for an IN list. False when a parameter is not
        // a kernel ID made only of digits.
        static bool JoinKernelIds(rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params, std::string& ids_out);
        ComputeDatabase * m_db;
    };

    struct KernelStats {
        uint64_t count = 0;
        uint64_t sum = 0;
        uint64_t min = std::numeric_limits<uint64_t>::max();
        uint64_t max = 0;
        double mean = 0;
        double median = 0;
        bool has_isa_lines = false;
        std::string name;
        std::vector<uint64_t> durations;
    };

    struct MetricSelector {
        std::string metric_id;
        std::string value_name;
    };

    struct MetricRow {
        uint32_t kernel_uuid;
        uint32_t metric_uuid;
        std::string value_name;
        double value;
    };

    struct KernelMetricsRow {
        uint32_t kernel_uuid;
        KernelStats stats;
        std::vector<double> metrics; // pivoted metric columns
    };

    class ComputeDatabase : public Database, public SqliteDatabase
    {
    public:
        ComputeDatabase(rocprofvis_db_filename_t path) :
            Database(path),
            SqliteDatabase(this),
            m_query_factory(this),
		m_last_matrix_workload_id(INVALID_INDEX)
        {
            CreateDbNode(path);
        };

        // class destructor, not really required, unless declared as virtual
        ~ComputeDatabase() override {};

        // Method to open sqlite database
        // @return status of operation
        rocprofvis_dm_result_t Open() override { return OpenAsSqlite(); };
        // Method to close sqlite database
        // @return status of operation
        rocprofvis_dm_result_t Close()  override { return CloseAsSqlite(); };
        // Method to interrupt a running sqlite query
        // @param connection - sqlite connection running the query
        void InterruptQuery(void* connection) override { InterruptAsSqlite(connection); };

        // worker method to read trace metadata
        // @param object - future object providing asynchronous execution mechanism 
        // @return status of operation
        rocprofvis_dm_result_t  ReadTraceMetadata(
            Future* object);

        rocprofvis_dm_result_t BuildComputeQuery(
            rocprofvis_db_compute_use_case_enum_t use_case, rocprofvis_db_num_of_params_t num, rocprofvis_db_compute_params_t params,
            rocprofvis_dm_string_t& query);

        rocprofvis_dm_result_t  ExecuteComputeQueryAsync(
            rocprofvis_db_compute_use_case_enum_t use_case,
            rocprofvis_dm_charptr_t query,
            rocprofvis_db_future_t object,
            rocprofvis_dm_table_id_t* id);

    private:
        rocprofvis_dm_result_t  ExecuteComputeQuery(
            rocprofvis_db_compute_use_case_enum_t use_case,
            rocprofvis_dm_charptr_t query,
            Future* future);

    protected:

        const rocprofvis_null_data_exceptions_int* GetNullDataExceptionsInt() override
        {
            return &s_null_data_exceptions_int;
        }
        const rocprofvis_null_data_exceptions_string* GetNullDataExceptionsString() override
        {
            return &s_null_data_exceptions_string;
        }
        const rocprofvis_null_data_exceptions_skip* GetNullDataExceptionsSkip() override
        {
            return &s_null_data_exceptions_skip;
        }

    private:

        ComputeQueryFactory m_query_factory;
        std::string m_db_version;
        // True when the compute_workload table has the optional
        // memory_chart_layout_extdata column (detected once at metadata load).
        bool m_has_memory_chart_layout_extdata = false;
        bool                                      m_has_pc_wave_occupancy_percent = false;
        bool                                      m_has_pc_active_thread_percent  = false;
        bool                                      m_has_pc_source_line_uuid       = false;
        bool                                      m_has_instruction_type_lookups  = false;
        bool                                      m_has_instruction_sample_tables = false;
        bool                                      m_has_instruction_sample_count  = false;
        std::unordered_map<uint32_t, KernelStats> m_kernel_stats;
        std::vector<MetricRow> m_metric_rows;
        std::mutex m_mutex;
        std::map<uint32_t, std::map<uint32_t, std::string>> m_metric_id_lookup;
        std::map<uint32_t, std::vector<std::pair<std::string, uint32_t>>> m_metric_uuid_lookup;
        std::map<uint32_t, uint32_t> m_kernel_workload_lookup;
        std::unordered_set<uint32_t> m_workload_id_set;
        uint32_t m_last_matrix_workload_id;
        std::string m_last_top_kernels_query;

        static int CallbackGetComputeGeneric(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        static int CallbackGetComputeKernelWorkloadLookupTable(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        static int CallbackStoreWorkloadIdSet(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        static int CallbackGetComputeRooflineCeiling(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        static int CallbackGetComputeKernelMetricsMatrix(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        static int CallbackParseMetadata(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        static int CallbackDetectMemoryChartColumn(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        static int CallbackDetectPcSampleStateColumns(void* data, int argc,
                                                      sqlite3_stmt* stmt,
                                                      char**        azColName);
        static int CallbackDetectInstructionSampleCountColumn(void* data, int argc,
                                                              sqlite3_stmt* stmt,
                                                              char**        azColName);
        static int CallbackGetComputeWorkloadTopKernels(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        static int CallbackGetComputeMetricsData(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        static int CallbackStoreMetricsLookupTable(void* data, int argc, sqlite3_stmt* stmt, char** azColName);
        rocprofvis_dm_result_t ComputeWorkloadTopKernelsMeanAndMedian(rocprofvis_dm_table_t table);
        rocprofvis_dm_result_t BuildKernelMetricsMatrix(Future* future, rocprofvis_dm_table_t table, jt::Json & plan);
        rocprofvis_dm_result_t CreateIndexes();

        inline static const rocprofvis_null_data_exceptions_skip
            s_null_data_exceptions_skip = {
                { (void*)&CallbackGetComputeMetricsData,
                    {
                       "value"
                    }
                } 
        };

        inline static const rocprofvis_null_data_exceptions_int 
            s_null_data_exceptions_int = {
                { 

                }
        };
        inline static const rocprofvis_null_data_exceptions_string
            s_null_data_exceptions_string = {
                { 

                }
        };

        friend class ComputeQueryFactory;
    };

}  // namespace DataModel
}  // namespace RocProfVis
