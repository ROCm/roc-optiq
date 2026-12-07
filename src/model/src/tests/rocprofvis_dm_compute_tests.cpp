// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_c_interface.h"
#include "rocprofvis_core.h"
#include "rocprofvis_db_compute.h"
#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string.h>
#include <vector>

#define MULTI_LINE_LOG_START auto multi_line_log = fmt::memory_buffer()
#define MULTI_LINE_LOG(format, ...)                                                      \
    fmt::format_to(std::back_inserter(multi_line_log), format, __VA_ARGS__)
#define MULTI_LINE_LOG_ARGS "{:.{}}", multi_line_log.data(), multi_line_log.size()

std::string g_input_file = "sample/rocprof_compute_23ed6f36.db";

int
main(int argc, char** argv)
{
    Catch::Session session;

    using namespace Catch::Clara;
    auto cli = session.cli() |
               Opt(g_input_file, "input_file")["--input_file"]("Path to input file");

    // Now pass the new composite back to Catch2 so it uses that
    session.cli(cli);

    // Let Catch2 (using Clara) parse the command line
    int returnCode = session.applyCommandLine(argc, argv);
    if(returnCode != 0)  // Indicates a command line error
        return returnCode;

    std::string log_file = "Testing/Temporary/rocprofvis_dm_compute_tests/" +
                           std::filesystem::path(g_input_file).filename().string() +
                           ".txt";
    rocprofvis_core_enable_log(log_file.c_str(), spdlog::level::trace);

    return session.run();
}

void
CheckMemoryFootprint(rocprofvis_dm_trace_t trace)
{
    uint64_t memory_used = 0;
    if(trace)
    {
        memory_used += rocprofvis_dm_get_property_as_uint64(
            trace, kRPVDMTraceMemoryFootprintUInt64, 0);
        rocprofvis_dm_database_t db =
            rocprofvis_dm_get_property_as_handle(trace, kRPVDMDatabaseHandle, 0);
        if(db)
        {
            memory_used += rocprofvis_db_get_memory_footprint(db);
        }
    }

    spdlog::info("\x1b[0mTotal memory utilization so far = {}", memory_used);
}

#define LIST_SIZE_LIMIT 2
#define HEADER_LEN      100

void
PrintHeader(const char* fmt, ...)
{
    std::string header;
    va_list     argptr;
    char        buffer[256];
    va_start(argptr, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, argptr);
    va_end(argptr);
    size_t text_len = strlen(buffer);
    if(HEADER_LEN > text_len) header.assign((HEADER_LEN - text_len) / 2, '*');

    spdlog::info("\x1b[0m{0}{1}{2}", header, std::string(buffer), header);
}

void
db_progress(rocprofvis_db_filename_t db_name, rocprofvis_db_future_id_t id,
            rocprofvis_db_progress_percent_t progress, rocprofvis_db_status_t status,
            rocprofvis_db_status_message_t msg, void* user_data)
{
    (void) id;
    (void) user_data;
    const char* str   = " ERROR ";
    const char* color = "\x1b[31m";
    if(status == kRPVDbSuccess)
    {
        color = "\x1b[32m";
        str   = " DONE ";
    }
    else if(status == kRPVDbBusy)
    {
        color = "\x1b[33m";
        str   = " BUSY ";
    }

    spdlog::info("{0}[{1}] {2} - {3} - {4}", color, db_name, progress, str, msg);
}

struct ComputeQueryResult
{
    std::map<rocprofvis_db_compute_column_enum_t, int> columns;
    std::vector<std::vector<std::string>>              rows;
};

rocprofvis_dm_result_t
ExecuteComputeQuery(
    rocprofvis_dm_database_t db, rocprofvis_db_compute_use_case_enum_t use_case,
    const std::vector<std::pair<rocprofvis_db_compute_param_enum_t, std::string>>& args,
    rocprofvis_dm_table_id_t& out_table_id)
{
    std::vector<rocprofvis_db_compute_param_t> query_args(args.size());
    for(size_t i = 0; i < args.size(); i++)
    {
        query_args[i] = { args[i].first, args[i].second.c_str() };
    }

    char*                  query  = nullptr;
    rocprofvis_dm_result_t result = rocprofvis_db_build_compute_query(
        db, use_case, (uint32_t) query_args.size(), query_args.data(), &query);
    if(result != kRocProfVisDmResultSuccess)
    {
        free(query);
        return result;
    }

    rocprofvis_db_future_t object2wait = rocprofvis_db_future_alloc(db_progress);
    if(object2wait == nullptr)
    {
        free(query);
        return kRocProfVisDmResultInvalidParameter;
    }

    out_table_id = 0;
    result = rocprofvis_db_execute_compute_query_async(db, use_case, query, object2wait,
                                                       &out_table_id);
    if(result == kRocProfVisDmResultSuccess)
    {
        result = rocprofvis_db_future_wait(object2wait, UINT64_MAX);
    }

    rocprofvis_db_future_free(object2wait);
    free(query);
    return result;
}

ComputeQueryResult
ParseComputeQueryResult(rocprofvis_dm_trace_t dm, rocprofvis_dm_table_id_t table_id)
{
    ComputeQueryResult result;

    uint64_t num_tables =
        rocprofvis_dm_get_property_as_uint64(dm, kRPVDMNumberOfTablesUInt64, 0);
    REQUIRE(num_tables > 0);

    rocprofvis_dm_table_t table_handle =
        rocprofvis_dm_get_property_as_handle(dm, kRPVDMTableHandleByID, table_id);
    REQUIRE(table_handle != nullptr);

    uint64_t num_columns = rocprofvis_dm_get_property_as_uint64(
        table_handle, kRPVDMNumberOfTableColumnsUInt64, 0);
    uint64_t num_rows = rocprofvis_dm_get_property_as_uint64(
        table_handle, kRPVDMNumberOfTableRowsUInt64, 0);

    for(uint64_t i = 0; i < num_columns; i++)
    {
        rocprofvis_db_compute_column_enum_t col_enum =
            rocprofvis_db_compute_column_enum_t(rocprofvis_dm_get_property_as_uint64(
                table_handle, kRPVDMExtTableColumnEnumUInt64Indexed, i));
        result.columns[col_enum] = (int) i;
    }

    result.rows.resize(num_rows);
    for(uint64_t i = 0; i < num_rows; i++)
    {
        rocprofvis_dm_table_row_t row_handle = rocprofvis_dm_get_property_as_handle(
            table_handle, kRPVDMExtTableRowHandleIndexed, i);
        REQUIRE(row_handle != nullptr);

        uint64_t num_cells = rocprofvis_dm_get_property_as_uint64(
            row_handle, kRPVDMNumberOfTableRowCellsUInt64, 0);
        REQUIRE(num_cells == num_columns);

        result.rows[i].resize(num_columns);
        for(uint64_t j = 0; j < num_columns; j++)
        {
            const char* cell_data = rocprofvis_dm_get_property_as_charptr(
                row_handle, kRPVDMExtTableRowCellValueCharPtrIndexed, j);
            REQUIRE(cell_data != nullptr);
            result.rows[i][j] = cell_data;
        }
    }

    rocprofvis_dm_delete_table_at(dm, table_id);

    return result;
}

struct RocProfVisDMFixture
{
    struct WorkloadInfo
    {
        std::string                                     id;
        std::string                                     name;
        std::vector<std::string>                        kernel_uuids;
        std::set<std::string>                           metric_prefixes;
        std::vector<std::string>                        full_metric_ids;
        std::map<std::string, std::vector<std::string>> prefix_value_names;
    };

    mutable rocprofvis_dm_trace_t     m_trace = nullptr;
    mutable rocprofvis_dm_database_t  m_db    = nullptr;
    mutable std::vector<WorkloadInfo> m_workloads;
};

TEST_CASE_PERSISTENT_FIXTURE(RocProfVisDMFixture, "Compute Trace Data-Model Tests")
{
    // Allocates a new DM trace handle.
    // Fixture Writes: m_trace
    SECTION("Create Trace")
    {
        PrintHeader("Create trace");
        m_trace = rocprofvis_dm_create_trace();
        REQUIRE(nullptr != m_trace);
    }

    // Opens the database file and binds it to the trace handle.
    // Fixture Reads:  m_trace
    // Fixture Writes: m_db
    SECTION("Data-Model Initialisation")
    {
        CheckMemoryFootprint(m_trace);
        PrintHeader("Open database %s", g_input_file.c_str());
        m_db = rocprofvis_db_open_database(g_input_file.c_str(), kAutodetect, false);
        REQUIRE(nullptr != m_db);
        rocprofvis_dm_result_t bind_result =
            rocprofvis_dm_bind_trace_to_database(m_trace, m_db, nullptr);
        REQUIRE(kRocProfVisDmResultSuccess == bind_result);
    }

    // Loads database metadata (schema version, indexes) asynchronously and waits.
    // Fixture Reads: m_db
    SECTION("Issue Read Metadata")
    {
        PrintHeader("Issue Read Metadata");
        rocprofvis_db_future_t object2wait = rocprofvis_db_future_alloc(db_progress);
        REQUIRE(object2wait);
        spdlog::info("Issue metadata read");
        rocprofvis_dm_result_t meta_result =
            rocprofvis_db_read_metadata_async(m_db, object2wait);
        REQUIRE(kRocProfVisDmResultSuccess == meta_result);
        spdlog::info("Wait for metadata");
        rocprofvis_dm_result_t wait_result =
            rocprofvis_db_future_wait(object2wait, UINT64_MAX);
        REQUIRE(kRocProfVisDmResultSuccess == wait_result);
        rocprofvis_db_future_free(object2wait);
    }

    SECTION("PC sampling percentages preserve NULL and measured zero")
    {
        // CTE fixtures exercise the real versioned query and generic table callback
        // without changing the input database or requiring a schema-2.2 capture.
        const char* fixture = R"sql(
            WITH compute_pc_sample_state(pc_sample_state_uuid, instruction_uuid,
                total_count, issue_count, stall_count, active_thread_percent,
                wave_occupancy_percent, dispatch_uuid) AS (VALUES
                (1, 10, 100, NULL, NULL, NULL, NULL, 0),
                (2, 10, 100, 100, 0, 0, 0, 0),
                (3, 10, 9538, 2012, 7526, 100, 49.4, 0),
                (4, 10, 100, 50, 50, 100, NULL, 0),
                (5, 10, 1901, 252, 1649, NULL, 24.7, 0),
                (6, 20, 100, 100, 0, 100, 100, 0)),
            compute_instruction_line(instruction_uuid, kernel_symbol_uuid)
                AS (VALUES (10, 1), (20, 2)),
            compute_kernel_symbol(kernel_symbol_uuid, kernel_uuid)
                AS (VALUES (1, 42), (2, 43))
        )sql";
        for(const char* version : { "2.2.0", "2.3.0" })
        {
            CAPTURE(version);
            RocProfVis::DataModel::ComputeQueryFactory factory(nullptr);
            factory.SetVersion(version);
            rocprofvis_db_compute_param_t kernel = { kRPVComputeParamKernelId, "42" };
            std::string                   query;
            REQUIRE(factory.GetComputeKernelPcSampleStates(1, &kernel, query) ==
                    kRocProfVisDmResultSuccess);
            query.insert(0, fixture);
            std::unique_ptr<void, decltype(&rocprofvis_db_future_free)> future(
                rocprofvis_db_future_alloc(db_progress), &rocprofvis_db_future_free);
            REQUIRE(future);
            rocprofvis_dm_table_id_t table_id = 0;
            REQUIRE(rocprofvis_db_execute_compute_query_async(
                        m_db, kRPVComputeFetchKernelPcSampleStates, query.c_str(),
                        future.get(), &table_id) == kRocProfVisDmResultSuccess);
            REQUIRE(rocprofvis_db_future_wait(future.get(), 30) ==
                    kRocProfVisDmResultSuccess);
            const ComputeQueryResult result = ParseComputeQueryResult(m_trace, table_id);
            REQUIRE(result.rows.size() == 5);
            const int occupancy =
                result.columns.at(kRPVComputeColumnPcSampleStateWaveOccupancyPercent);
            const int active_threads =
                result.columns.at(kRPVComputeColumnPcSampleStateActiveThreadPercent);
            CHECK(result.rows[0][occupancy].empty());
            CHECK(result.rows[0][active_threads].empty());
            CHECK(std::stod(result.rows[1][occupancy]) == 0.0);
            CHECK(std::stod(result.rows[1][active_threads]) == 0.0);
            CHECK(std::stod(result.rows[2][occupancy]) == Catch::Approx(49.4));
            CHECK(std::stod(result.rows[2][active_threads]) == 100.0);
            CHECK(result.rows[3][occupancy].empty());
            CHECK(std::stod(result.rows[3][active_threads]) == 100.0);
            CHECK(std::stod(result.rows[4][occupancy]) == Catch::Approx(24.7));
            CHECK(result.rows[4][active_threads].empty());
        }
    }

    // Source-line-owned sample states have their own use cases, so the instruction
    // queries keep returning only instruction-owned rows. CTE fixtures stand in for a
    // schema-2.5 capture: kernel 42 owns instructions 10 and 11, kernel 43 owns 20.
    // Line 101 is reached by both kernels, line 102 only by kernel 43. Lines 103 and
    // 104 have no line number: 103 is in file 1 and reached by kernel 42, 104 is in
    // file 2 and reached by kernel 43. Kernels 42, 43 and 99 share workload 1; kernel
    // 50 and line 105 of file 3 belong to workload 2.
    SECTION("PC sampling source-line states stay apart from instruction states")
    {
        const char* fixture = R"sql(
            WITH compute_pc_sample_state(pc_sample_state_uuid, instruction_uuid,
                source_line_uuid, total_count, issue_count, stall_count,
                active_thread_percent, wave_occupancy_percent, dispatch_uuid) AS (VALUES
                (1, 10, NULL, 100, 40, 60, 100, 50, NULL),
                (2, 11, NULL, 20, 5, 15, 100, 25, NULL),
                (3, 20, NULL, 7, 7, 0, 100, 100, NULL),
                (4, NULL, 100, 120, 45, 75, 100, 45.8, NULL),
                (5, NULL, 101, 107, NULL, NULL, 99.5, NULL, NULL),
                (6, NULL, 102, 7, 7, 0, 100, 100, NULL),
                (7, NULL, 103, 20, 5, 15, 100, 25, NULL),
                (8, NULL, 104, 3, NULL, NULL, 100, NULL, NULL),
                (9, NULL, 105, 11, 11, 0, 100, 100, NULL)),
            compute_instruction_line(instruction_uuid, kernel_symbol_uuid)
                AS (VALUES (10, 1), (11, 1), (20, 2)),
            compute_kernel_symbol(kernel_symbol_uuid, kernel_uuid)
                AS (VALUES (1, 42), (2, 43)),
            compute_kernel(kernel_uuid, workload_id)
                AS (VALUES (42, 1), (43, 1), (99, 1), (50, 2)),
            compute_source_file(source_file_uuid, workload_id, file_path, md5_checksum)
                AS (VALUES (1, 1, 'a.cpp', ''), (2, 1, 'b.h', ''), (3, 2, 'c.cpp', '')),
            compute_source_line(source_line_uuid, source_file_uuid, line_number)
                AS (VALUES (100, 1, 7), (101, 1, 9), (102, 1, 12), (103, 1, NULL),
                (104, 2, NULL), (105, 3, 4)),
            compute_instruction_source_line(instruction_uuid, source_line_uuid,
                frame_index) AS (VALUES (10, 100, 0), (10, 101, 1), (11, 100, 0),
                (11, 103, 1), (20, 101, 0), (20, 102, 1), (20, 104, 2)),
            compute_pc_sample_stall_reason(pc_sample_stall_reason_uuid,
                pc_sample_state_uuid, pc_sample_stall_reason_lookup_uuid, count)
                AS (VALUES (1, 1, 1, 60), (2, 2, 1, 15), (3, 4, 1, 75), (4, 5, 2, 9),
                (5, 6, 3, 1)),
            compute_pc_sample_stall_reason_lookup(pc_sample_stall_reason_lookup_uuid,
                text) AS (VALUES (1, 'WAITCNT'), (2, 'ALU_DEPENDENCY'),
                (3, 'BARRIER_WAIT'))
        )sql";
        using Values = std::vector<std::string>;
        const auto run_query = [&](rocprofvis_db_compute_use_case_enum_t use_case,
                                   std::string                           query) {
            query.insert(0, fixture);
            std::unique_ptr<void, decltype(&rocprofvis_db_future_free)> future(
                rocprofvis_db_future_alloc(db_progress), &rocprofvis_db_future_free);
            REQUIRE(future);
            rocprofvis_dm_table_id_t table_id = 0;
            REQUIRE(rocprofvis_db_execute_compute_query_async(
                        m_db, use_case, query.c_str(), future.get(), &table_id) ==
                    kRocProfVisDmResultSuccess);
            REQUIRE(rocprofvis_db_future_wait(future.get(), 30) ==
                    kRocProfVisDmResultSuccess);
            return ParseComputeQueryResult(m_trace, table_id);
        };
        const auto column = [](const ComputeQueryResult&           result,
                               rocprofvis_db_compute_column_enum_t column_enum) {
            Values values;
            REQUIRE(result.columns.count(column_enum) == 1);
            const int index = result.columns.at(column_enum);
            for(const std::vector<std::string>& row : result.rows)
            {
                values.push_back(row[index]);
            }
            return values;
        };

        RocProfVis::DataModel::ComputeQueryFactory factory(nullptr);
        factory.SetVersion("2.5.0");
        rocprofvis_db_compute_param_t kernel       = { kRPVComputeParamKernelId, "42" };
        rocprofvis_db_compute_param_t other_kernel = { kRPVComputeParamKernelId, "43" };
        std::string                   query;

        // Line 102 is reached by the other kernel only and is still returned. Line 103
        // has no number and line 105 belongs to another workload.
        REQUIRE(factory.GetComputeKernelSourceLinePcSampleStates(1, &kernel, query) ==
                kRocProfVisDmResultSuccess);
        const ComputeQueryResult states =
            run_query(kRPVComputeFetchKernelSourceLinePcSampleStates, query);
        CHECK(column(states, kRPVComputeColumnPcSampleStateUuid) ==
              Values{ "4", "5", "6" });
        CHECK(column(states, kRPVComputeColumnPcSampleStateSourceLineUuid) ==
              Values{ "100", "101", "102" });
        CHECK(column(states, kRPVComputeColumnPcSampleStateTotalCount) ==
              Values{ "120", "107", "7" });
        // NULL progress counts and percentages stay empty, as for instruction states.
        CHECK(column(states, kRPVComputeColumnPcSampleStateIssueCount) ==
              Values{ "45", "", "7" });
        CHECK(column(states, kRPVComputeColumnPcSampleStateStallCount) ==
              Values{ "75", "", "0" });
        CHECK(column(states, kRPVComputeColumnPcSampleStateWaveOccupancyPercent) ==
              Values{ "45.8", "", "100" });
        CHECK(column(states, kRPVComputeColumnPcSampleStateActiveThreadPercent) ==
              Values{ "100", "99.5", "100" });
        CHECK(states.columns.count(kRPVComputeColumnPcSampleStateInstructionUuid) == 0);

        // Every kernel of the workload gets the same rows, including one that
        // reaches none of the lines.
        rocprofvis_db_compute_param_t idle_kernel = { kRPVComputeParamKernelId, "99" };
        for(rocprofvis_db_compute_param_t* same_workload : { &other_kernel, &idle_kernel })
        {
            REQUIRE(factory.GetComputeKernelSourceLinePcSampleStates(
                        1, same_workload, query) == kRocProfVisDmResultSuccess);
            CHECK(column(run_query(kRPVComputeFetchKernelSourceLinePcSampleStates, query),
                         kRPVComputeColumnPcSampleStateUuid) == Values{ "4", "5", "6" });
        }
        // A kernel of another workload gets that workload's rows only.
        rocprofvis_db_compute_param_t foreign_kernel = { kRPVComputeParamKernelId, "50" };
        REQUIRE(factory.GetComputeKernelSourceLinePcSampleStates(1, &foreign_kernel,
                                                                 query) ==
                kRocProfVisDmResultSuccess);
        CHECK(column(run_query(kRPVComputeFetchKernelSourceLinePcSampleStates, query),
                     kRPVComputeColumnPcSampleStateUuid) == Values{ "9" });

        REQUIRE(factory.GetComputeKernelSourceLinePcSampleStallReasons(1, &kernel,
                                                                       query) ==
                kRocProfVisDmResultSuccess);
        const ComputeQueryResult reasons =
            run_query(kRPVComputeFetchKernelSourceLinePcSampleStallReasons, query);
        CHECK(column(reasons, kRPVComputeColumnPcSampleStallReasonUuid) ==
              Values{ "3", "4", "5" });
        CHECK(column(reasons, kRPVComputeColumnPcSampleStallReasonStateUuid) ==
              Values{ "4", "5", "6" });
        CHECK(column(reasons, kRPVComputeColumnPcSampleStallReasonLookupUuid) ==
              Values{ "1", "2", "3" });
        CHECK(column(reasons, kRPVComputeColumnPcSampleStallReasonCount) ==
              Values{ "75", "9", "1" });

        // Reasons 2 and 3 reach kernel 42 only through the workload's line states.
        REQUIRE(factory.GetComputeKernelPcSampleStallReasonLookups(1, &kernel, query) ==
                kRocProfVisDmResultSuccess);
        const ComputeQueryResult lookups =
            run_query(kRPVComputeFetchKernelPcSampleStallReasonLookups, query);
        CHECK(column(lookups, kRPVComputeColumnPcSampleStallReasonLookupRecordUuid) ==
              Values{ "1", "2", "3" });
        CHECK(column(lookups, kRPVComputeColumnPcSampleStallReasonLookupText) ==
              Values{ "WAITCNT", "ALU_DEPENDENCY", "BARRIER_WAIT" });

        // The instruction use cases never see the source-line rows.
        REQUIRE(factory.GetComputeKernelPcSampleStates(1, &kernel, query) ==
                kRocProfVisDmResultSuccess);
        const ComputeQueryResult instruction_states =
            run_query(kRPVComputeFetchKernelPcSampleStates, query);
        CHECK(column(instruction_states, kRPVComputeColumnPcSampleStateUuid) ==
              Values{ "1", "2" });
        CHECK(column(instruction_states, kRPVComputeColumnPcSampleStateInstructionUuid) ==
              Values{ "10", "11" });
        REQUIRE(factory.GetComputeKernelPcSampleStallReasons(1, &kernel, query) ==
                kRocProfVisDmResultSuccess);
        const ComputeQueryResult instruction_reasons =
            run_query(kRPVComputeFetchKernelPcSampleStallReasons, query);
        CHECK(column(instruction_reasons, kRPVComputeColumnPcSampleStallReasonUuid) ==
              Values{ "1", "2" });

        // The samples on a line without a number are reported per source file, the
        // same for every kernel of the workload.
        for(rocprofvis_db_compute_param_t* same_workload :
            { &kernel, &other_kernel, &idle_kernel })
        {
            REQUIRE(factory.GetComputeKernelUnattributedSourceSamples(
                        1, same_workload, query) == kRocProfVisDmResultSuccess);
            const ComputeQueryResult unattributed =
                run_query(kRPVComputeFetchKernelUnattributedSourceSamples, query);
            CHECK(column(unattributed,
                         kRPVComputeColumnPcSamplingUnattributedSourceFileUuid) ==
                  Values{ "1", "2" });
            CHECK(column(unattributed,
                         kRPVComputeColumnPcSamplingUnattributedSampleCount) ==
                  Values{ "20", "3" });
        }
        // A workload without such a line gets an empty result, not an error.
        REQUIRE(factory.GetComputeKernelUnattributedSourceSamples(1, &foreign_kernel,
                                                                  query) ==
                kRocProfVisDmResultSuccess);
        CHECK(run_query(kRPVComputeFetchKernelUnattributedSourceSamples, query)
                  .rows.empty());

        // The source-file list holds every file of the workload, the kernel's own
        // first: kernel 42 reaches file 1 only, kernel 43 both, kernel 99 neither.
        const auto source_files = [&](rocprofvis_db_compute_param_t* for_kernel) {
            REQUIRE(factory.GetComputeKernelSourceFiles(1, for_kernel, query) ==
                    kRocProfVisDmResultSuccess);
            const ComputeQueryResult files =
                run_query(kRPVComputeFetchKernelSourceFiles, query);
            return std::make_pair(
                column(files, kRPVComputeColumnPcSamplingSourceFileUuid),
                column(files, kRPVComputeColumnPcSamplingSourceFileInKernel));
        };
        CHECK(source_files(&kernel) == std::make_pair(Values{ "1", "2" }, Values{ "1", "0" }));
        CHECK(source_files(&other_kernel) ==
              std::make_pair(Values{ "1", "2" }, Values{ "1", "1" }));
        CHECK(source_files(&idle_kernel) ==
              std::make_pair(Values{ "1", "2" }, Values{ "0", "0" }));
        CHECK(source_files(&foreign_kernel) == std::make_pair(Values{ "3" }, Values{ "0" }));

        CHECK(factory.GetComputeKernelUnattributedSourceSamples(0, nullptr, query) ==
              kRocProfVisDmResultInvalidParameter);
        CHECK(factory.GetComputeKernelSourceLinePcSampleStates(0, nullptr, query) ==
              kRocProfVisDmResultInvalidParameter);
        CHECK(factory.GetComputeKernelSourceLinePcSampleStallReasons(0, nullptr, query) ==
              kRocProfVisDmResultInvalidParameter);
        factory.SetVersion("2.1.0");
        CHECK(factory.GetComputeKernelSourceLinePcSampleStates(1, &kernel, query) ==
              kRocProfVisDmResultNotSupported);
        CHECK(factory.GetComputeKernelSourceLinePcSampleStallReasons(1, &kernel, query) ==
              kRocProfVisDmResultNotSupported);
        CHECK(factory.GetComputeKernelUnattributedSourceSamples(1, &kernel, query) ==
              kRocProfVisDmResultNotSupported);
    }

    // Queries all available workloads and stores their id/name in the fixture.
    // Fixture Reads:  m_db, m_trace
    // Fixture Writes: m_workloads[].id, m_workloads[].name
    SECTION("Fetch List Of Workloads")
    {
        PrintHeader("Fetch list of workloads");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result =
            ExecuteComputeQuery(m_db, kRPVComputeFetchListOfWorkloads, {}, table_id);
        REQUIRE(kRocProfVisDmResultSuccess == dm_result);
        ComputeQueryResult result = ParseComputeQueryResult(m_trace, table_id);
        REQUIRE(result.rows.size() > 0);
        REQUIRE(result.columns.count(kRPVComputeColumnWorkloadId) > 0);
        REQUIRE(result.columns.count(kRPVComputeColumnWorkloadName) > 0);

        for(size_t i = 0; i < result.rows.size(); i++)
        {
            WorkloadInfo info;
            info.id   = result.rows[i][result.columns.at(kRPVComputeColumnWorkloadId)];
            info.name = result.rows[i][result.columns.at(kRPVComputeColumnWorkloadName)];
            REQUIRE(!info.id.empty());
            spdlog::info("Workload {}: id={}, name={}", i, info.id, info.name);
            m_workloads.push_back(std::move(info));
        }

        REQUIRE(!m_workloads.empty());
    }

    // Queries the single compute_metadata row describing the profiler that produced
    // the database.
    // Fixture Reads: m_db, m_trace
    SECTION("Fetch Metadata")
    {
        PrintHeader("Fetch metadata");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result =
            ExecuteComputeQuery(m_db, kRPVComputeFetchMetadata, {}, table_id);
        REQUIRE(kRocProfVisDmResultSuccess == dm_result);
        ComputeQueryResult result = ParseComputeQueryResult(m_trace, table_id);
        REQUIRE(result.rows.size() == 1);
        REQUIRE(result.columns.count(kRPVComputeColumnMetadataComputeVersion) > 0);
        REQUIRE(result.columns.count(kRPVComputeColumnMetadataGitVersion) > 0);
        REQUIRE(result.columns.count(kRPVComputeColumnMetadataSchemaVersion) > 0);

        const std::vector<std::string>& row = result.rows[0];
        REQUIRE(!row[result.columns.at(kRPVComputeColumnMetadataSchemaVersion)].empty());
        spdlog::info("Metadata: compute_version={}, git_version={}, schema_version={}",
                     row[result.columns.at(kRPVComputeColumnMetadataComputeVersion)],
                     row[result.columns.at(kRPVComputeColumnMetadataGitVersion)],
                     row[result.columns.at(kRPVComputeColumnMetadataSchemaVersion)]);
    }

    // Fetches the metric catalog for each workload. Builds unique metric prefixes
    // (tableId.subTableId) and full metric IDs from the parsed category, table, and
    // entry components. Asserts that entry_id is the trailing metric_id component
    // rather than the row index — SQLite serves this query from UNIQUE(workload_id,
    // metric_id), which orders "3.1.10" before "3.1.2".
    // Fixture Reads:  m_db, m_trace, m_workloads[].id
    // Fixture Writes: m_workloads[].metric_prefixes, m_workloads[].full_metric_ids
    SECTION("Fetch Workload Metrics Definition")
    {
        PrintHeader("Fetch workload metrics definition");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result;

        for(size_t w = 0; w < m_workloads.size(); w++)
        {
            WorkloadInfo& workload = m_workloads[w];
            spdlog::info("Metrics definition for workload {}", workload.id);

            dm_result = ExecuteComputeQuery(
                m_db, kRPVComputeFetchWorkloadMetricsDefinition,
                { { kRPVComputeParamWorkloadId, workload.id } }, table_id);
            REQUIRE(kRocProfVisDmResultSuccess == dm_result);
            ComputeQueryResult metrics = ParseComputeQueryResult(m_trace, table_id);

            REQUIRE(metrics.columns.count(kRPVComputeColumnMetricName) > 0);
            REQUIRE(metrics.columns.count(kRPVComputeColumnTableId) > 0);
            REQUIRE(metrics.columns.count(kRPVComputeColumnSubTableId) > 0);
            REQUIRE(metrics.columns.count(kRPVComputeColumnEntryId) > 0);

            int table_id_col     = metrics.columns.at(kRPVComputeColumnTableId);
            int sub_table_id_col = metrics.columns.at(kRPVComputeColumnSubTableId);
            int entry_id_col     = metrics.columns.at(kRPVComputeColumnEntryId);

            std::map<std::string, std::set<std::string>> prefix_entry_ids;
            bool saw_salu = false;
            for(size_t i = 0; i < metrics.rows.size(); i++)
            {
                const std::string& name =
                    metrics.rows[i][metrics.columns.at(kRPVComputeColumnMetricName)];
                const std::string& tid      = metrics.rows[i][table_id_col];
                const std::string& stid     = metrics.rows[i][sub_table_id_col];
                const std::string& entry_id = metrics.rows[i][entry_id_col];
                REQUIRE(!name.empty());
                spdlog::info("  Metric {}: name={}, tableId={}, subTableId={}, entryId={}",
                             i, name, tid, stid, entry_id);

                if(!tid.empty() && !stid.empty())
                {
                    REQUIRE(!entry_id.empty());
                    REQUIRE(entry_id.find_first_not_of("0123456789") ==
                            std::string::npos);

                    std::string prefix = tid + "." + stid;
                    REQUIRE(prefix_entry_ids[prefix].insert(entry_id).second);
                    workload.metric_prefixes.insert(prefix);
                    workload.full_metric_ids.push_back(prefix + "." + entry_id);

                    if(name == "SALU" && prefix == "3.1")
                    {
                        saw_salu = true;
                        REQUIRE(entry_id == "2");
                    }
                }
            }
            REQUIRE(saw_salu);
        }
    }

    // Queries distinct metric value names for each workload's metric prefixes.
    // Fixture Reads:  m_db, m_trace, m_workloads[].id, m_workloads[].metric_prefixes
    // Fixture Writes: m_workloads[].prefix_value_names
    SECTION("Fetch Workload Metric Value Names")
    {
        PrintHeader("Fetch workload metric value names");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result;

        for(size_t w = 0; w < m_workloads.size(); w++)
        {
            WorkloadInfo& workload = m_workloads[w];

            for(const std::string& metric_prefix : workload.metric_prefixes)
            {
                spdlog::info("Value names for workload={} metric={}", workload.id,
                             metric_prefix);

                dm_result =
                    ExecuteComputeQuery(m_db, kRPVComputeFetchWorkloadMetricValueNames,
                                        { { kRPVComputeParamWorkloadId, workload.id },
                                          { kRPVComputeParamMetricId, metric_prefix } },
                                        table_id);
                REQUIRE(kRocProfVisDmResultSuccess == dm_result);
                ComputeQueryResult value_names =
                    ParseComputeQueryResult(m_trace, table_id);

                REQUIRE(value_names.columns.count(kRPVComputeColumnMetricValueName) > 0);
                for(size_t i = 0; i < value_names.rows.size(); i++)
                {
                    const std::string& name = value_names.rows[i][value_names.columns.at(
                        kRPVComputeColumnMetricValueName)];
                    spdlog::info("  Value name {}: {}", i, name);
                    workload.prefix_value_names[metric_prefix].push_back(name);
                }
            }
        }

        constexpr const char* missing_id = "4294967295";
        dm_result = ExecuteComputeQuery(
            m_db, kRPVComputeFetchWorkloadMetricValueNames,
            { { kRPVComputeParamWorkloadId, missing_id },
              { kRPVComputeParamMetricId, missing_id } },
            table_id);
        REQUIRE(kRocProfVisDmResultSuccess == dm_result);
        ComputeQueryResult missing_value_names =
            ParseComputeQueryResult(m_trace, table_id);
        REQUIRE(missing_value_names.rows.empty());

        dm_result = ExecuteComputeQuery(
            m_db, kRPVComputeFetchMetricValuesByWorkload,
            { { kRPVComputeParamWorkloadId, missing_id },
              { kRPVComputeParamMetricId, missing_id } },
            table_id);
        if(kRocProfVisDmResultNotSupported != dm_result)
        {
            REQUIRE(kRocProfVisDmResultInvalidParameter == dm_result);
        }
    }

    // Fetches the top kernels for each workload, storing their UUIDs in the fixture.
    // Fixture Reads:  m_db, m_trace, m_workloads[].id
    // Fixture Writes: m_workloads[].kernel_uuids
    SECTION("Fetch Workload Top Kernels")
    {
        PrintHeader("Fetch workload top kernels");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result;

        for(size_t w = 0; w < m_workloads.size(); w++)
        {
            WorkloadInfo& workload = m_workloads[w];
            spdlog::info("Top kernels for workload {}", workload.id);

            dm_result = ExecuteComputeQuery(
                m_db, kRPVComputeFetchWorkloadTopKernels,
                { { kRPVComputeParamWorkloadId, workload.id } }, table_id);
            REQUIRE(kRocProfVisDmResultSuccess == dm_result);
            ComputeQueryResult kernels = ParseComputeQueryResult(m_trace, table_id);

            REQUIRE(kernels.columns.count(kRPVComputeColumnKernelUUID) > 0);
            REQUIRE(kernels.columns.count(kRPVComputeColumnKernelName) > 0);
            REQUIRE(kernels.columns.count(kRPVComputeColumnKernelHasIsaLines) > 0);

            for(size_t i = 0; i < kernels.rows.size(); i++)
            {
                const std::string& uuid =
                    kernels.rows[i][kernels.columns.at(kRPVComputeColumnKernelUUID)];
                const std::string& name =
                    kernels.rows[i][kernels.columns.at(kRPVComputeColumnKernelName)];
                const std::string& has_isa_lines =
                    kernels
                        .rows[i][kernels.columns.at(kRPVComputeColumnKernelHasIsaLines)];
                REQUIRE(!uuid.empty());
                REQUIRE((has_isa_lines == "0" || has_isa_lines == "1"));
                spdlog::info("  Kernel {}: uuid={}, name={}, has_isa_lines={}", i, uuid,
                             name, has_isa_lines);
                workload.kernel_uuids.push_back(uuid);
            }
        }
    }

    // Runs the source-line use cases against the input database. They are unsupported
    // unless compute_pc_sample_state has the source_line_uuid column. When it does,
    // every returned state names a line, every reason belongs to a returned state,
    // and the instruction use case returns none of those states.
    // Fixture Reads: m_db, m_trace, m_workloads[].kernel_uuids
    SECTION("PC sampling source-line use cases follow the database schema")
    {
        PrintHeader("Fetch source-line PC sampling states");
        // The generic callback keeps known aliases only, so the probe borrows one.
        std::unique_ptr<void, decltype(&rocprofvis_db_future_free)> probe(
            rocprofvis_db_future_alloc(db_progress), &rocprofvis_db_future_free);
        REQUIRE(probe);
        rocprofvis_dm_table_id_t probe_id = 0;
        REQUIRE(rocprofvis_db_execute_compute_query_async(
                    m_db, kRPVComputeFetchMetadata,
                    "SELECT name AS schema_version FROM "
                    "pragma_table_info('compute_pc_sample_state') "
                    "WHERE name = 'source_line_uuid'",
                    probe.get(), &probe_id) == kRocProfVisDmResultSuccess);
        REQUIRE(rocprofvis_db_future_wait(probe.get(), 30) == kRocProfVisDmResultSuccess);
        const bool has_source_line_states =
            !ParseComputeQueryResult(m_trace, probe_id).rows.empty();
        const rocprofvis_dm_result_t expected = has_source_line_states
                                                    ? kRocProfVisDmResultSuccess
                                                    : kRocProfVisDmResultNotSupported;
        spdlog::info("Source-line PC sampling states supported: {}",
                     has_source_line_states);

        for(const WorkloadInfo& workload : m_workloads)
        {
            for(const std::string& kernel_uuid : workload.kernel_uuids)
            {
                rocprofvis_dm_table_id_t states_id       = 0;
                rocprofvis_dm_table_id_t reasons_id      = 0;
                rocprofvis_dm_table_id_t unattributed_id = 0;
                REQUIRE(ExecuteComputeQuery(
                            m_db, kRPVComputeFetchKernelSourceLinePcSampleStates,
                            { { kRPVComputeParamKernelId, kernel_uuid } },
                            states_id) == expected);
                REQUIRE(ExecuteComputeQuery(
                            m_db, kRPVComputeFetchKernelSourceLinePcSampleStallReasons,
                            { { kRPVComputeParamKernelId, kernel_uuid } },
                            reasons_id) == expected);
                REQUIRE(ExecuteComputeQuery(
                            m_db, kRPVComputeFetchKernelUnattributedSourceSamples,
                            { { kRPVComputeParamKernelId, kernel_uuid } },
                            unattributed_id) == expected);
                if(!has_source_line_states)
                {
                    continue;
                }

                const ComputeQueryResult states =
                    ParseComputeQueryResult(m_trace, states_id);
                std::set<std::string> state_uuids;
                for(const std::vector<std::string>& row : states.rows)
                {
                    const std::string& line_uuid = row[states.columns.at(
                        kRPVComputeColumnPcSampleStateSourceLineUuid)];
                    CHECK(!line_uuid.empty());
                    CHECK(line_uuid != "0");
                    state_uuids.insert(
                        row[states.columns.at(kRPVComputeColumnPcSampleStateUuid)]);
                }
                CHECK(state_uuids.size() == states.rows.size());

                // One row per source file, each naming the file and a count.
                const ComputeQueryResult unattributed =
                    ParseComputeQueryResult(m_trace, unattributed_id);
                std::set<std::string> unattributed_files;
                for(const std::vector<std::string>& row : unattributed.rows)
                {
                    const std::string& file_uuid = row[unattributed.columns.at(
                        kRPVComputeColumnPcSamplingUnattributedSourceFileUuid)];
                    CHECK(!file_uuid.empty());
                    CHECK(!row[unattributed.columns.at(
                               kRPVComputeColumnPcSamplingUnattributedSampleCount)]
                               .empty());
                    unattributed_files.insert(file_uuid);
                }
                CHECK(unattributed_files.size() == unattributed.rows.size());

                const ComputeQueryResult reasons =
                    ParseComputeQueryResult(m_trace, reasons_id);
                for(const std::vector<std::string>& row : reasons.rows)
                {
                    CHECK(state_uuids.count(row[reasons.columns.at(
                              kRPVComputeColumnPcSampleStallReasonStateUuid)]) == 1);
                }

                rocprofvis_dm_table_id_t instruction_states_id = 0;
                REQUIRE(ExecuteComputeQuery(
                            m_db, kRPVComputeFetchKernelPcSampleStates,
                            { { kRPVComputeParamKernelId, kernel_uuid } },
                            instruction_states_id) == kRocProfVisDmResultSuccess);
                const ComputeQueryResult instruction_states =
                    ParseComputeQueryResult(m_trace, instruction_states_id);
                for(const std::vector<std::string>& row : instruction_states.rows)
                {
                    CHECK(!row[instruction_states.columns.at(
                               kRPVComputeColumnPcSampleStateInstructionUuid)]
                               .empty());
                    CHECK(state_uuids.count(row[instruction_states.columns.at(
                              kRPVComputeColumnPcSampleStateUuid)]) == 0);
                }
                spdlog::info("  Kernel {}: {} source-line states, {} reasons, "
                             "{} instruction states",
                             kernel_uuid, states.rows.size(), reasons.rows.size(),
                             instruction_states.rows.size());
            }
        }
    }

    // Fetches roofline intensity data (flops, cache) for each kernel in each workload.
    // Fixture Reads: m_db, m_trace, m_workloads[].kernel_uuids
    SECTION("Fetch Kernel Roofline Intensities")
    {
        PrintHeader("Fetch kernel roofline intensities");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result;

        for(size_t w = 0; w < m_workloads.size(); w++)
        {
            const WorkloadInfo& workload = m_workloads[w];

            for(size_t k = 0; k < workload.kernel_uuids.size(); k++)
            {
                const std::string& kernel_id = workload.kernel_uuids[k];
                spdlog::info("Roofline intensities for kernel {}", kernel_id);

                dm_result = ExecuteComputeQuery(
                    m_db, kRPVComputeFetchKernelRooflineIntensities,
                    { { kRPVComputeParamKernelId, kernel_id } }, table_id);
                REQUIRE(kRocProfVisDmResultSuccess == dm_result);
                ComputeQueryResult roofline = ParseComputeQueryResult(m_trace, table_id);

                REQUIRE(roofline.columns.count(kRPVComputeColumnKernelUUID) > 0);
                REQUIRE(roofline.columns.count(kRPVComputeColumnRooflineTotalFlops) > 0);
                REQUIRE(roofline.columns.count(kRPVComputeColumnRooflineL1CacheData) > 0);
                REQUIRE(roofline.columns.count(kRPVComputeColumnRooflineL2CacheData) > 0);
                REQUIRE(roofline.columns.count(kRPVComputeColumnRooflineHBMCacheData) > 0);

                for(size_t i = 0; i < roofline.rows.size(); i++)
                {
                    spdlog::info("  Row {}: flops={}", i,
                                 roofline.rows[i][roofline.columns.at(
                                     kRPVComputeColumnRooflineTotalFlops)]);
                }
            }
        }
    }

    // Fetches roofline ceiling benchmarks (bandwidth/compute throughputs) per workload.
    // Fixture Reads: m_db, m_trace, m_workloads[].id
    SECTION("Fetch Workload Roofline Ceiling")
    {
        PrintHeader("Fetch workload roofline ceiling");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result;

        for(size_t w = 0; w < m_workloads.size(); w++)
        {
            const WorkloadInfo& workload = m_workloads[w];
            spdlog::info("Roofline ceiling for workload {}", workload.id);

            dm_result = ExecuteComputeQuery(
                m_db, kRPVComputeFetchWorkloadRooflineCeiling,
                { { kRPVComputeParamWorkloadId, workload.id } }, table_id);
            REQUIRE(kRocProfVisDmResultSuccess == dm_result);
            ComputeQueryResult ceiling = ParseComputeQueryResult(m_trace, table_id);

            spdlog::info("  Ceiling query returned {} rows with {} columns",
                         ceiling.rows.size(), ceiling.columns.size());

            for(const std::pair<const rocprofvis_db_compute_column_enum_t, int>&
                    col_entry : ceiling.columns)
            {
                spdlog::info("  Column enum={}, index={}", (int) col_entry.first,
                             col_entry.second);
            }
        }
    }

    // Fetches per-kernel aggregated metric values for all kernels and metric prefixes.
    // Fixture Reads: m_db, m_trace, m_workloads[].id, m_workloads[].kernel_uuids,
    //        m_workloads[].metric_prefixes
    SECTION("Fetch Kernel Metric Values")
    {
        PrintHeader("Fetch kernel metric values");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result;

        for(size_t w = 0; w < m_workloads.size(); w++)
        {
            const WorkloadInfo& workload = m_workloads[w];

            if(!workload.kernel_uuids.empty() && !workload.metric_prefixes.empty())
            {
                std::vector<std::pair<rocprofvis_db_compute_param_enum_t, std::string>>
                    args;
                for(const std::string& uuid : workload.kernel_uuids)
                {
                    args.push_back({ kRPVComputeParamKernelId, uuid });
                }
                for(const std::string& prefix : workload.metric_prefixes)
                {
                    args.push_back({ kRPVComputeParamMetricId, prefix });
                }

                spdlog::info("Metric values for workload {}", workload.id);
                dm_result = ExecuteComputeQuery(m_db, kRPVComputeFetchMetricValues, args,
                                                table_id);
                REQUIRE(kRocProfVisDmResultSuccess == dm_result);
                ComputeQueryResult values = ParseComputeQueryResult(m_trace, table_id);

                REQUIRE(values.columns.count(kRPVComputeColumnMetricId) > 0);
                REQUIRE(values.columns.count(kRPVComputeColumnMetricName) > 0);
                REQUIRE(values.columns.count(kRPVComputeColumnMetricValueName) > 0);
                REQUIRE(values.columns.count(kRPVComputeColumnMetricValue) > 0);

                spdlog::info("  Metric values: {} rows", values.rows.size());
                for(size_t i = 0; i < values.rows.size(); i++)
                {
                    spdlog::trace(
                        "  Row {}: metric_id={}, name={}, value_name={}, value={}", i,
                        values.rows[i][values.columns.at(kRPVComputeColumnMetricId)],
                        values.rows[i][values.columns.at(kRPVComputeColumnMetricName)],
                        values
                            .rows[i][values.columns.at(kRPVComputeColumnMetricValueName)],
                        values.rows[i][values.columns.at(kRPVComputeColumnMetricValue)]);
                }
            }
        }
    }

    // Fetches per-workload aggregated metric values for all metric prefixes.
    // Falls back gracefully if the DB version does not support this query.
    // Fixture Reads: m_db, m_trace, m_workloads[].id, m_workloads[].metric_prefixes
    SECTION("Fetch Workload Metric Values")
    {
        PrintHeader("Fetch workload metric values");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result;

        for(size_t w = 0; w < m_workloads.size(); w++)
        {
            const WorkloadInfo& workload = m_workloads[w];

            if(!workload.metric_prefixes.empty())
            {
                std::vector<std::pair<rocprofvis_db_compute_param_enum_t, std::string>>
                    args;
                args.push_back({ kRPVComputeParamWorkloadId, workload.id });
                for(const std::string& prefix : workload.metric_prefixes)
                {
                    args.push_back({ kRPVComputeParamMetricId, prefix });
                }

                spdlog::info("Metric values by workload {}", workload.id);
                dm_result = ExecuteComputeQuery(
                    m_db, kRPVComputeFetchMetricValuesByWorkload, args, table_id);

                if(kRocProfVisDmResultSuccess == dm_result)
                {
                    ComputeQueryResult values =
                        ParseComputeQueryResult(m_trace, table_id);

                    REQUIRE(values.columns.count(kRPVComputeColumnMetricId) > 0);
                    REQUIRE(values.columns.count(kRPVComputeColumnMetricName) > 0);
                    REQUIRE(values.columns.count(kRPVComputeColumnMetricValueName) > 0);
                    REQUIRE(values.columns.count(kRPVComputeColumnMetricValue) > 0);

                    spdlog::info("  Metric values by workload: {} rows",
                                 values.rows.size());
                    for(size_t i = 0; i < values.rows.size(); i++)
                    {
                        spdlog::trace(
                            "  Row {}: metric_id={}, name={}, value_name={}, value={}", i,
                            values.rows[i][values.columns.at(kRPVComputeColumnMetricId)],
                            values
                                .rows[i][values.columns.at(kRPVComputeColumnMetricName)],
                            values.rows[i][values.columns.at(
                                kRPVComputeColumnMetricValueName)],
                            values.rows[i]
                                       [values.columns.at(kRPVComputeColumnMetricValue)]);
                    }
                }
                else
                {
                    spdlog::info("FetchMetricValuesByWorkload unsupported");
                }
            }
        }
    }

    // Missing metrics are valid unavailable data, not malformed requests. Both
    // kernel and workload queries should complete successfully with no rows,
    // while a mixed request should still return its available metric values.
    // Fixture Reads: m_db, m_trace, m_workloads[].id, m_workloads[].kernel_uuids
    SECTION("Missing Metric Values Return Empty Results")
    {
        PrintHeader("Fetch missing metric values");
        constexpr const char* missing_metric_id =
            "4294967295.4294967295.4294967295";

        const auto workload_it = std::find_if(
            m_workloads.begin(), m_workloads.end(),
            [](const WorkloadInfo& workload) {
                return !workload.kernel_uuids.empty();
            });
        REQUIRE(workload_it != m_workloads.end());

        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t dm_result = ExecuteComputeQuery(
            m_db, kRPVComputeFetchMetricValues,
            { { kRPVComputeParamKernelId, workload_it->kernel_uuids.front() },
              { kRPVComputeParamMetricId, missing_metric_id } },
            table_id);
        REQUIRE(kRocProfVisDmResultSuccess == dm_result);
        ComputeQueryResult kernel_values = ParseComputeQueryResult(m_trace, table_id);
        REQUIRE(kernel_values.rows.empty());

        dm_result = ExecuteComputeQuery(
            m_db, kRPVComputeFetchMetricValues,
            { { kRPVComputeParamKernelId, "4294967295" },
              { kRPVComputeParamMetricId, missing_metric_id } },
            table_id);
        REQUIRE(kRocProfVisDmResultInvalidParameter == dm_result);

        if(!workload_it->metric_prefixes.empty())
        {
            const std::string& existing_metric_id =
                *workload_it->metric_prefixes.begin();
            dm_result = ExecuteComputeQuery(
                m_db, kRPVComputeFetchMetricValues,
                { { kRPVComputeParamKernelId, workload_it->kernel_uuids.front() },
                  { kRPVComputeParamMetricId, existing_metric_id } },
                table_id);
            REQUIRE(kRocProfVisDmResultSuccess == dm_result);
            ComputeQueryResult existing_values =
                ParseComputeQueryResult(m_trace, table_id);

            dm_result = ExecuteComputeQuery(
                m_db, kRPVComputeFetchMetricValues,
                { { kRPVComputeParamKernelId, workload_it->kernel_uuids.front() },
                  { kRPVComputeParamMetricId, existing_metric_id },
                  { kRPVComputeParamMetricId, missing_metric_id } },
                table_id);
            REQUIRE(kRocProfVisDmResultSuccess == dm_result);
            ComputeQueryResult mixed_values =
                ParseComputeQueryResult(m_trace, table_id);
            REQUIRE(mixed_values.columns == existing_values.columns);
            REQUIRE(mixed_values.rows == existing_values.rows);
        }

        dm_result = ExecuteComputeQuery(
            m_db, kRPVComputeFetchMetricValuesByWorkload,
            { { kRPVComputeParamWorkloadId, workload_it->id },
              { kRPVComputeParamMetricId, missing_metric_id } },
            table_id);
        if(kRocProfVisDmResultSuccess == dm_result)
        {
            ComputeQueryResult workload_values =
                ParseComputeQueryResult(m_trace, table_id);
            REQUIRE(workload_values.rows.empty());
        }
        else
        {
            REQUIRE(kRocProfVisDmResultNotSupported == dm_result);
        }

        dm_result = ExecuteComputeQuery(
            m_db, kRPVComputeFetchMetricValuesByWorkload,
            { { kRPVComputeParamWorkloadId, "4294967295" },
              { kRPVComputeParamMetricId, missing_metric_id } },
            table_id);
        if(kRocProfVisDmResultNotSupported != dm_result)
        {
            REQUIRE(kRocProfVisDmResultInvalidParameter == dm_result);
        }
    }

    // Builds metric selectors from fixture data and executes a kernel metrics matrix
    // (pivot table) query. Validates the result has the 4 static columns plus one
    // dynamic column per selector, and that each row has a valid kernel name and
    // duration.
    // Fixture Reads: m_db, m_trace, m_workloads[].id, m_workloads[].kernel_uuids,
    //        m_workloads[].full_metric_ids, m_workloads[].prefix_value_names
    SECTION("Fetch Kernel Metrics Matrix")
    {
        PrintHeader("Fetch kernel metrics matrix (pivot table)");
        rocprofvis_dm_table_id_t table_id = 0;
        rocprofvis_dm_result_t   dm_result;

        for(size_t w = 0; w < m_workloads.size(); w++)
        {
            const WorkloadInfo& workload = m_workloads[w];
            if(workload.full_metric_ids.empty() || workload.prefix_value_names.empty() ||
               workload.kernel_uuids.empty())
                continue;

            spdlog::info("Building metric selectors for workload {}/{} (id={})", w + 1,
                         m_workloads.size(), workload.id);

            std::vector<std::pair<rocprofvis_db_compute_param_enum_t, std::string>> args;
            args.push_back({ kRPVComputeParamWorkloadId, workload.id });

            size_t num_selectors = 0;
            for(const std::string& mid : workload.full_metric_ids)
            {
                size_t      last_dot = mid.rfind('.');
                std::string prefix   = mid.substr(0, last_dot);

                auto vnames_it = workload.prefix_value_names.find(prefix);
                if(vnames_it != workload.prefix_value_names.end())
                {
                    for(const std::string& vname : vnames_it->second)
                    {
                        args.push_back(
                            { kRPVComputeParamMetricSelector, mid + ":" + vname });
                        num_selectors++;
                    }
                }
            }

            args.push_back({ kRPVComputeParamSortColumnIndex, "0" });
            args.push_back({ kRPVComputeParamSortColumnOrder, "ASC" });

            spdlog::info("  Built {} metric selectors", num_selectors);
            REQUIRE(num_selectors > 0);

            spdlog::info("Kernel metrics matrix for workload {}", workload.id);
            dm_result = ExecuteComputeQuery(m_db, kRPVComputeFetchKernelMetricsMatrix,
                                            args, table_id);
            REQUIRE(kRocProfVisDmResultSuccess == dm_result);
            ComputeQueryResult matrix = ParseComputeQueryResult(m_trace, table_id);

            REQUIRE(matrix.columns.count(kRPVComputeColumnDynamicKernelUUID) > 0);
            REQUIRE(matrix.columns.count(kRPVComputeColumnKernelName) > 0);
            REQUIRE(matrix.columns.count(kRPVComputeColumnKernelsCount) > 0);
            REQUIRE(matrix.columns.count(kRPVComputeColumnKernelDurationsSum) > 0);

            REQUIRE(matrix.rows.size() > 0);
            size_t total_columns = matrix.rows[0].size();
            spdlog::info("  Matrix: {} rows x {} columns (expected {} dynamic)",
                         matrix.rows.size(), total_columns, num_selectors);
            REQUIRE(total_columns == 4 + num_selectors);

            for(size_t i = 0; i < matrix.rows.size(); i++)
            {
                const std::string& kernel_name =
                    matrix.rows[i][matrix.columns.at(kRPVComputeColumnKernelName)];
                REQUIRE(!kernel_name.empty());

                const std::string& duration =
                    matrix
                        .rows[i][matrix.columns.at(kRPVComputeColumnKernelDurationsSum)];
                REQUIRE(!duration.empty());

                spdlog::info("  Row {}: kernel={} duration_sum={}", i, kernel_name,
                             duration);
            }
        }
    }

    // Reports memory footprint and frees the trace handle.
    // Fixture Reads: m_trace
    SECTION("Delete trace")
    {
        CheckMemoryFootprint(m_trace);
        PrintHeader("Delete trace");
        rocprofvis_dm_delete_trace(m_trace);
    }
}
