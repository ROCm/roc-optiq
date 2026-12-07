// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_controller.h"
#include "rocprofvis_controller_test_database.h"

#include <array>
#include <cfloat>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

// Add schema-2.2 sampling tables to a private copy of the compute fixture.
// Renaming one table injects a real query failure without mocking the controller.
struct PcSamplingFailureFixture
{
    RocProfVis::Controller::Test::TemporaryDatabase database;
    std::unique_ptr<rocprofvis_controller_t, decltype(&rocprofvis_controller_free)>
        controller{ nullptr, &rocprofvis_controller_free };
    std::unique_ptr<rocprofvis_controller_arguments_t,
                    decltype(&rocprofvis_controller_arguments_free)>
                         args{ nullptr, &rocprofvis_controller_arguments_free };
    rocprofvis_handle_t* sampling = nullptr;

    ~PcSamplingFailureFixture()
    {
        controller.reset();
    }

    void Execute(const std::string& sql) { database.Execute(sql); }

    // Newer databases let a sample state belong to a source line instead of an
    // instruction. Instruction 10 reaches lines 100 and 102 through its inline frames,
    // plus line 101, whose number is unknown. The 5 samples stored on line 101 are
    // the ones file 1 cannot attribute to a line.
    inline static const char* const SOURCE_LINE_STATE_SCHEMA = R"sql(
        ALTER TABLE compute_pc_sample_state ADD COLUMN source_line_uuid INTEGER;
        CREATE TABLE compute_source_file(source_file_uuid INTEGER,
            workload_id INTEGER, file_path TEXT, md5_checksum TEXT);
        INSERT INTO compute_source_file
            SELECT 1, workload_id, 'a.cpp', '' FROM compute_workload;
        CREATE TABLE compute_source_line(source_line_uuid INTEGER,
            source_file_uuid INTEGER, line_number INTEGER, content TEXT);
        CREATE TABLE compute_instruction_source_line(
            instruction_source_line_uuid INTEGER, instruction_uuid INTEGER,
            source_line_uuid INTEGER, frame_index INTEGER);
        INSERT INTO compute_source_line VALUES
            (100, 1, 7, 'a'), (101, 1, NULL, NULL), (102, 1, 9, 'b');
        INSERT INTO compute_instruction_source_line VALUES
            (1, 10, 100, 0), (2, 10, 101, 1), (3, 10, 102, 2);
        INSERT INTO compute_pc_sample_state(pc_sample_state_uuid, source_line_uuid,
            total_count, issue_count, stall_count, active_thread_percent,
            wave_occupancy_percent) VALUES
            (2, 100, 250, 90, 160, 100, 42.5),
            (3, 101, 5, 1, 4, 100, 10),
            (4, 102, 40, NULL, NULL, 99.5, NULL);
        INSERT INTO compute_pc_sample_stall_reason VALUES(2, 2, 2, 160), (3, 3, 1, 4);
        INSERT INTO compute_pc_sample_stall_reason_lookup VALUES(2, 'ALU_DEPENDENCY');
    )sql";

    uint64_t Get(rocprofvis_property_t property, uint64_t index = 0)
    {
        uint64_t value = 0;
        REQUIRE(rocprofvis_controller_get_uint64(sampling, property, index, &value) ==
                kRocProfVisResultSuccess);
        return value;
    }

    double GetDouble(rocprofvis_property_t property, uint64_t index = 0)
    {
        double value = 0.0;
        REQUIRE(rocprofvis_controller_get_double(sampling, property, index, &value) ==
                kRocProfVisResultSuccess);
        return value;
    }

    void Initialize(const std::string& broken_table   = "",
                    const std::string& schema_changes = "")
    {
        database.Copy(std::filesystem::path(ROCPROFVIS_TEST_SOURCE_DIR) / "sample" /
                          "rocprof_compute_23ed6f36.db",
                      "roc-optiq-pcsampling-");
        Execute(R"sql(
            UPDATE compute_metadata SET schema_version = '2.2.0';
            ALTER TABLE compute_kernel_roofline_data ADD COLUMN lds_cache_data REAL;
            CREATE TABLE compute_kernel_symbol(kernel_symbol_uuid INTEGER,
                                                kernel_uuid INTEGER, code_object_uuid INTEGER);
            CREATE TABLE compute_instruction_line(instruction_uuid INTEGER,
                                                   kernel_symbol_uuid INTEGER);
            CREATE TABLE compute_pc_sample_state(pc_sample_state_uuid INTEGER,
                instruction_uuid INTEGER, total_count INTEGER, issue_count INTEGER,
                stall_count INTEGER, active_thread_percent REAL,
                wave_occupancy_percent REAL, dispatch_uuid INTEGER);
            CREATE TABLE compute_pc_sample_stall_reason(pc_sample_stall_reason_uuid INTEGER,
                pc_sample_state_uuid INTEGER, pc_sample_stall_reason_lookup_uuid INTEGER,
                count INTEGER);
            CREATE TABLE compute_pc_sample_stall_reason_lookup(
                pc_sample_stall_reason_lookup_uuid INTEGER, text TEXT);
            INSERT INTO compute_instruction_line VALUES(10, 1);
            INSERT INTO compute_pc_sample_state VALUES(1, 10, 100, 30, 70, 0, 0, 0);
            INSERT INTO compute_pc_sample_stall_reason VALUES(1, 1, 1, 70);
            INSERT INTO compute_pc_sample_stall_reason_lookup VALUES(1, 'WAITCNT');
        )sql");

        if(!schema_changes.empty())
        {
            Execute(schema_changes);
        }
        if(!broken_table.empty())
        {
            Execute("ALTER TABLE " + broken_table + " RENAME TO failed_query;");
        }

        controller.reset(
            rocprofvis_controller_alloc(database.Path().string().c_str(), nullptr));
        REQUIRE(controller);
        std::unique_ptr<rocprofvis_controller_future_t,
                        decltype(&rocprofvis_controller_future_free)>
            future(rocprofvis_controller_future_alloc(),
                   &rocprofvis_controller_future_free);
        REQUIRE(future);
        REQUIRE(rocprofvis_controller_load_async(controller.get(), future.get()) ==
                kRocProfVisResultSuccess);
        REQUIRE(rocprofvis_controller_future_wait(future.get(), 30.0f) ==
                kRocProfVisResultSuccess);
        uint64_t result = 0;
        REQUIRE(rocprofvis_controller_get_uint64(future.get(), kRPVControllerFutureResult,
                                                 0, &result) == kRocProfVisResultSuccess);
        REQUIRE(result == kRocProfVisResultSuccess);

        rocprofvis_handle_t* workload = nullptr;
        rocprofvis_handle_t* kernel   = nullptr;
        REQUIRE(rocprofvis_controller_get_object(controller.get(),
                                                 kRPVControllerWorkloadIndexed, 0,
                                                 &workload) == kRocProfVisResultSuccess);
        REQUIRE(rocprofvis_controller_get_object(workload,
                                                 kRPVControllerWorkloadKernelIndexed, 0,
                                                 &kernel) == kRocProfVisResultSuccess);
        uint64_t kernel_id = 0;
        REQUIRE(rocprofvis_controller_get_uint64(kernel, kRPVControllerKernelId, 0,
                                                 &kernel_id) == kRocProfVisResultSuccess);
        Execute("INSERT INTO compute_kernel_symbol(kernel_symbol_uuid, kernel_uuid) "
                "VALUES(1, " +
                std::to_string(kernel_id) + ");");
        REQUIRE(rocprofvis_controller_get_object(kernel, kRPVControllerKernelPcSampling,
                                                 0,
                                                 &sampling) == kRocProfVisResultSuccess);

        args.reset(rocprofvis_controller_arguments_alloc());
        REQUIRE(args);
        REQUIRE(rocprofvis_controller_set_uint64(args.get(),
                                                 kRPVControllerPcSamplingArgsKernelId, 0,
                                                 kernel_id) == kRocProfVisResultSuccess);
        REQUIRE(rocprofvis_controller_set_uint64(
                    args.get(), kRPVControllerPcSamplingArgsIncludeInstructionSamples, 0,
                    0) == kRocProfVisResultSuccess);
    }

    void AddIsaTables()
    {
        Execute(R"sql(
            ALTER TABLE compute_kernel_symbol ADD COLUMN code_object_offset INTEGER;
            UPDATE compute_kernel_symbol SET code_object_uuid = 1;
            CREATE TABLE compute_code_object_store(code_object_uuid INTEGER,
                workload_id INTEGER, pid INTEGER, code_object_id INTEGER, load_base INTEGER);
            INSERT INTO compute_code_object_store VALUES(1, 1, 0, 1, 0);
            ALTER TABLE compute_instruction_line ADD COLUMN instruction_type_uuid INTEGER;
            ALTER TABLE compute_instruction_line ADD COLUMN code_object_offset INTEGER;
            ALTER TABLE compute_instruction_line ADD COLUMN instruction TEXT;
            UPDATE compute_instruction_line SET instruction_type_uuid = 1,
                code_object_offset = 16, instruction = 's_nop 0';
            CREATE TABLE compute_instruction_type_lookup(
                instruction_type_lookup_uuid INTEGER, text TEXT);
            INSERT INTO compute_instruction_type_lookup VALUES(1, 'INTERNAL');
        )sql");
    }

    using LayerFetch = rocprofvis_result_t (*)(rocprofvis_controller_t*,
                                               rocprofvis_controller_arguments_t*,
                                               rocprofvis_controller_future_t*,
                                               rocprofvis_handle_t*);

    rocprofvis_result_t Fetch(
        LayerFetch fetch = rocprofvis_controller_pc_sampling_fetch_stalls_async)
    {
        std::unique_ptr<rocprofvis_controller_future_t,
                        decltype(&rocprofvis_controller_future_free)>
            future(rocprofvis_controller_future_alloc(),
                   &rocprofvis_controller_future_free);
        REQUIRE(future);
        REQUIRE(fetch(controller.get(), args.get(), future.get(), sampling) ==
                kRocProfVisResultSuccess);
        REQUIRE(rocprofvis_controller_future_wait(future.get(), 30.0f) ==
                kRocProfVisResultSuccess);
        uint64_t result = 0;
        REQUIRE(rocprofvis_controller_get_uint64(future.get(), kRPVControllerFutureResult,
                                                 0, &result) == kRocProfVisResultSuccess);
        return static_cast<rocprofvis_result_t>(result);
    }
};

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling loads counts when optional percentage columns are absent",
                 "[pc-sampling][sample-metrics]")
{
    bool occupancy_present      = true;
    bool active_threads_present = true;
    SECTION("Wave occupancy column absent") { occupancy_present = false; }
    SECTION("Active thread column absent") { active_threads_present = false; }
    SECTION("Both percentage columns absent")
    {
        occupancy_present      = false;
        active_threads_present = false;
    }
    std::string schema_changes;
    if(!occupancy_present)
    {
        schema_changes +=
            "ALTER TABLE compute_pc_sample_state DROP COLUMN wave_occupancy_percent;";
    }
    if(!active_threads_present)
    {
        schema_changes +=
            "ALTER TABLE compute_pc_sample_state DROP COLUMN active_thread_percent;";
    }
    Initialize("", schema_changes);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount) == 100);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateIssueCount) == 30);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateStallCount) == 70);
    const std::pair<rocprofvis_property_t, bool> metrics[] = {
        { kRPVControllerPCSamplingPcSampleStateWaveOccupancyPercent, occupancy_present },
        { kRPVControllerPCSamplingPcSampleStateActiveThreadPercent,
          active_threads_present }
    };
    for(const auto& [property, present] : metrics)
    {
        double value = -1.0;
        CHECK(rocprofvis_controller_get_double(sampling, property, 0, &value) ==
              (present ? kRocProfVisResultSuccess : kRocProfVisResultNotLoaded));
        CHECK(value == (present ? 0.0 : -1.0));
    }
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling loads nullable percentages independently and retains zero",
                 "[pc-sampling][sample-metrics]")
{
    Initialize();
    Execute(R"sql(
        UPDATE compute_pc_sample_state SET total_count = 9538, issue_count = 2012,
            stall_count = 7526, wave_occupancy_percent = 49.401407527783604,
            active_thread_percent = 100;
        INSERT INTO compute_pc_sample_state VALUES
            (2, 10, 100, 100, 0, 0, 0, 0),
            (3, 10, 100, NULL, NULL, NULL, NULL, 0),
            (4, 10, 1901, 252, 1649, NULL, 24.710678590215675, 0),
            (5, 10, 100, 50, 50, 100, NULL, 0);
    )sql");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    REQUIRE(Get(kRPVControllerPCSamplingNumPcSampleStates) == 5);
    const std::array<rocprofvis_property_t, 2> properties = {
        kRPVControllerPCSamplingPcSampleStateWaveOccupancyPercent,
        kRPVControllerPCSamplingPcSampleStateActiveThreadPercent
    };
    const std::array<std::optional<double>, 2> expected[] = {
        { 49.401407527783604, 100.0 },
        { 0.0, 0.0 },
        { std::nullopt, std::nullopt },
        { 24.710678590215675, std::nullopt },
        { std::nullopt, 100.0 }
    };
    for(size_t row = 0; row < std::size(expected); row++)
    {
        for(size_t column = 0; column < properties.size(); column++)
        {
            CAPTURE(row, column);
            double                    value  = -1.0;
            const rocprofvis_result_t result = rocprofvis_controller_get_double(
                sampling, properties[column], row, &value);
            if(expected[row][column])
            {
                CHECK(result == kRocProfVisResultSuccess);
                CHECK(value == Catch::Approx(*expected[row][column]));
            }
            else
            {
                CHECK(result == kRocProfVisResultNotLoaded);
                CHECK(value == -1.0);
            }
        }
    }
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount) == 9538);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateIssueCount) == 2012);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateStallCount) == 7526);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling preserves percentages across stall failure and retry",
                 "[pc-sampling][sample-metrics]")
{
    Initialize("compute_pc_sample_stall_reason");
    Execute("UPDATE compute_pc_sample_state SET wave_occupancy_percent = 49.4, "
            "active_thread_percent = 0;");
    REQUIRE(Fetch() != kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 0);
    CHECK(GetDouble(kRPVControllerPCSamplingPcSampleStateWaveOccupancyPercent) ==
          Catch::Approx(49.4));
    CHECK(GetDouble(kRPVControllerPCSamplingPcSampleStateActiveThreadPercent) == 0.0);

    // A detail retry must retain the completed state query, including its metrics.
    Execute("UPDATE compute_pc_sample_state SET wave_occupancy_percent = NULL, "
            "active_thread_percent = NULL;");
    Execute("ALTER TABLE failed_query RENAME TO compute_pc_sample_stall_reason;");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(GetDouble(kRPVControllerPCSamplingPcSampleStateWaveOccupancyPercent) ==
          Catch::Approx(49.4));
    CHECK(GetDouble(kRPVControllerPCSamplingPcSampleStateActiveThreadPercent) == 0.0);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Replacing PC sampling rows clears previously loaded percentages",
                 "[pc-sampling][sample-metrics]")
{
    Initialize();
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(GetDouble(kRPVControllerPCSamplingPcSampleStateWaveOccupancyPercent) == 0.0);
    CHECK(GetDouble(kRPVControllerPCSamplingPcSampleStateActiveThreadPercent) == 0.0);
    REQUIRE(rocprofvis_controller_set_uint64(sampling,
                                             kRPVControllerPCSamplingNumPcSampleStates, 0,
                                             1) == kRocProfVisResultSuccess);
    const rocprofvis_property_t properties[] = {
        kRPVControllerPCSamplingPcSampleStateWaveOccupancyPercent,
        kRPVControllerPCSamplingPcSampleStateActiveThreadPercent
    };
    for(rocprofvis_property_t property : properties)
    {
        double value = -1.0;
        CHECK(rocprofvis_controller_get_double(sampling, property, 0, &value) ==
              kRocProfVisResultNotLoaded);
        CHECK(value == -1.0);
        REQUIRE(rocprofvis_controller_set_double(sampling, property, 0, 100.0) ==
                kRocProfVisResultSuccess);
        CHECK(GetDouble(property) == 100.0);
        CHECK(rocprofvis_controller_get_double(sampling, property, 1, &value) ==
              kRocProfVisResultInvalidArgument);
        CHECK(rocprofvis_controller_get_double(sampling, property, 0, nullptr) ==
              kRocProfVisResultInvalidArgument);
    }
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling preserves completed query groups across failure and retry",
                 "[pc-sampling]")
{
    std::string broken_table;
    bool        counts_loaded = true;
    SECTION("Sample states fail")
    {
        broken_table  = "compute_pc_sample_state";
        counts_loaded = false;
    }
    SECTION("Stall reasons fail") { broken_table = "compute_pc_sample_stall_reason"; }
    SECTION("Stall lookups fail")
    {
        broken_table = "compute_pc_sample_stall_reason_lookup";
    }
    Initialize(broken_table);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 0);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 0);
    CHECK(Fetch() != kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == (counts_loaded ? 1 : 0));
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 0);
    if(counts_loaded)
    {
        CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount) == 100);
        // Retrying a later group must reuse the completed sample-state query.
        Execute("UPDATE compute_pc_sample_state SET total_count = 999;");
    }
    Execute("ALTER TABLE failed_query RENAME TO " + broken_table + ";");
    CHECK(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount) == 100);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling distinguishes an empty successful query from failure",
                 "[pc-sampling]")
{
    Initialize();
    Execute("DELETE FROM compute_pc_sample_state;");
    CHECK(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStates) == 0);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Concurrent PC sampling layers retain all completed query groups",
                 "[pc-sampling][concurrency]")
{
    Initialize();
    AddIsaTables();
    Execute(R"sql(
        CREATE TABLE compute_source_file(source_file_uuid INTEGER,
            workload_id INTEGER, file_path TEXT, md5_checksum TEXT);
        CREATE TABLE compute_source_line(source_line_uuid INTEGER,
            source_file_uuid INTEGER, line_number INTEGER, content TEXT);
        CREATE TABLE compute_instruction_source_line(instruction_source_line_uuid INTEGER,
            instruction_uuid INTEGER, source_line_uuid INTEGER, frame_index INTEGER);
    )sql");
    REQUIRE(rocprofvis_controller_set_uint64(args.get(),
                                             kRPVControllerPcSamplingArgsSourceFileUuid,
                                             0, 0) == kRocProfVisResultSuccess);

    const auto fetch_all_layers = [this]() {
        using FetchFunction = rocprofvis_result_t (*)(
            rocprofvis_controller_t*, rocprofvis_controller_arguments_t*,
            rocprofvis_controller_future_t*, rocprofvis_handle_t*);
        constexpr std::array<FetchFunction, 3> FETCHERS{
            rocprofvis_controller_pc_sampling_fetch_isa_lines_async,
            rocprofvis_controller_pc_sampling_fetch_source_async,
            rocprofvis_controller_pc_sampling_fetch_stalls_async
        };
        using FuturePtr = std::unique_ptr<rocprofvis_controller_future_t,
                                          decltype(&rocprofvis_controller_future_free)>;
        std::vector<FuturePtr> futures;
        futures.reserve(FETCHERS.size());
        for(size_t i = 0; i < FETCHERS.size(); ++i)
        {
            futures.emplace_back(rocprofvis_controller_future_alloc(),
                                 &rocprofvis_controller_future_free);
            REQUIRE(futures.back());
        }
        std::array<rocprofvis_result_t, FETCHERS.size()> submissions{};
        std::array<rocprofvis_result_t, FETCHERS.size()> waits{};
        // Submit every layer before waiting, as the ISA view does on selection.
        for(size_t i = 0; i < FETCHERS.size(); ++i)
        {
            submissions[i] =
                FETCHERS[i](controller.get(), args.get(), futures[i].get(), sampling);
        }
        // Drain all submitted jobs before assertions can unwind their owners.
        for(size_t i = 0; i < FETCHERS.size(); ++i)
        {
            if(submissions[i] == kRocProfVisResultSuccess)
            {
                waits[i] = rocprofvis_controller_future_wait(futures[i].get(), FLT_MAX);
            }
        }
        for(size_t i = 0; i < FETCHERS.size(); ++i)
        {
            INFO("Layer index: " << i);
            REQUIRE(submissions[i] == kRocProfVisResultSuccess);
            REQUIRE(waits[i] == kRocProfVisResultSuccess);
            uint64_t result = 0;
            REQUIRE(rocprofvis_controller_get_uint64(
                        futures[i].get(), kRPVControllerFutureResult, 0, &result) ==
                    kRocProfVisResultSuccess);
            REQUIRE(result == kRocProfVisResultSuccess);
        }
    };
    fetch_all_layers();
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);

    // With every table removed, retries succeed only if every completion bit survived.
    Execute(R"sql(
        DROP TABLE compute_code_object_store;
        DROP TABLE compute_kernel_symbol;
        DROP TABLE compute_instruction_line;
        DROP TABLE compute_instruction_type_lookup;
        DROP TABLE compute_source_file;
        DROP TABLE compute_source_line;
        DROP TABLE compute_instruction_source_line;
        DROP TABLE compute_pc_sample_state;
        DROP TABLE compute_pc_sample_stall_reason;
        DROP TABLE compute_pc_sample_stall_reason_lookup;
    )sql");
    fetch_all_layers();
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumCodeObjects) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumKernelSymbols) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionLines) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumSourceFiles) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSourceLines) == 0);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount) == 100);
}

TEST_CASE_METHOD(
    PcSamplingFailureFixture,
    "Instruction source lines keep every inline frame and zero unknown lines",
    "[pc-sampling][source]")
{
    Initialize();
    Execute(R"sql(
        CREATE TABLE compute_source_file(source_file_uuid INTEGER,
            workload_id INTEGER, file_path TEXT, md5_checksum TEXT);
        CREATE TABLE compute_source_line(source_line_uuid INTEGER,
            source_file_uuid INTEGER, line_number INTEGER, content TEXT);
        CREATE TABLE compute_instruction_source_line(instruction_source_line_uuid INTEGER,
            instruction_uuid INTEGER, source_line_uuid INTEGER, frame_index INTEGER);
        INSERT INTO compute_source_file
            SELECT 10, workload_id, 'unreached.cpp', '' FROM compute_workload
            UNION ALL SELECT 11, workload_id, 'inlined.h', '' FROM compute_workload
            UNION ALL SELECT 12, workload_id, 'kernel.cpp', '' FROM compute_workload;
        INSERT INTO compute_source_line VALUES
            (101, 11, 7, 'return a + b;'), (201, 12, NULL, NULL),
            (202, 12, 0, NULL), (203, 12, 9, 'call();');
        INSERT INTO compute_instruction_source_line VALUES
            (1, 10, 101, 0), (2, 10, 201, 1), (3, 10, 202, 2), (4, 10, 203, 3);
    )sql");
    REQUIRE(rocprofvis_controller_set_uint64(args.get(),
                                             kRPVControllerPcSamplingArgsSourceFileUuid,
                                             0, 0) == kRocProfVisResultSuccess);
    REQUIRE(Fetch(rocprofvis_controller_pc_sampling_fetch_source_async) ==
            kRocProfVisResultSuccess);

    // The kernel's own files come first, then the workload's other file. The
    // default file is the kernel's first one, not the lowest UUID.
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceFiles) == 3);
    CHECK(Get(kRPVControllerPCSamplingSourceFileUuid, 0) == 11);
    CHECK(Get(kRPVControllerPCSamplingSourceFileInKernel, 0) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceFileUuid, 1) == 12);
    CHECK(Get(kRPVControllerPCSamplingSourceFileInKernel, 1) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceFileUuid, 2) == 10);
    CHECK(Get(kRPVControllerPCSamplingSourceFileInKernel, 2) == 0);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceLines) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSourceFileUuid) == 11);

    struct ExpectedFrame
    {
        uint64_t frame_index;
        uint64_t source_line_uuid;
        uint64_t source_file_uuid;
    };
    // NULL and zero line numbers stay in the chain with their file and no line.
    constexpr ExpectedFrame EXPECTED[] = {
        { 0, 101, 11 }, { 1, 0, 12 }, { 2, 0, 12 }, { 3, 203, 12 }
    };
    REQUIRE(Get(kRPVControllerPCSamplingNumInstructionSourceLines) ==
            std::size(EXPECTED));
    for(size_t i = 0; i < std::size(EXPECTED); i++)
    {
        INFO("Frame row: " << i);
        CHECK(Get(kRPVControllerPCSamplingInstructionSourceLineInstructionUuid, i) == 10);
        CHECK(Get(kRPVControllerPCSamplingInstructionSourceLineFrameIndex, i) ==
              EXPECTED[i].frame_index);
        CHECK(Get(kRPVControllerPCSamplingInstructionSourceLineSourceLineUuid, i) ==
              EXPECTED[i].source_line_uuid);
        CHECK(Get(kRPVControllerPCSamplingInstructionSourceLineSourceFileUuid, i) ==
              EXPECTED[i].source_file_uuid);
    }
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "ISA instruction types preserve lookup names and unavailable values",
                 "[pc-sampling][instruction-types]")
{
    Initialize();
    AddIsaTables();
    Execute(R"sql(
        INSERT INTO compute_instruction_type_lookup VALUES
            (0, 'FLAT'), (42, 'SCALAR'), (7, 'VALU'), (81, NULL);
        INSERT INTO compute_instruction_line(instruction_uuid, kernel_symbol_uuid,
            instruction_type_uuid, code_object_offset, instruction) VALUES
            (20, 1, 42, 20, 's_add_u32 s0, s1, s2'),
            (30, 1, 7, 24, 'v_add_f32 v0, v1, v2'),
            (40, 1, 42, 28, 's_mov_b32 s0, 0'),
            (50, 1, NULL, 32, 's_nop 0'),
            (60, 1, 99, 36, 's_nop 1'),
            (70, 1, 81, 40, 's_endpgm'),
            (80, 1, 0, 44, 'flat_load_dword v1, v2');
    )sql");

    bool all_unavailable = false;
    SECTION("Mixed known and unavailable types") {}
    SECTION("All instruction types are unavailable")
    {
        Execute("UPDATE compute_instruction_line SET instruction_type_uuid = NULL;");
        all_unavailable = true;
    }

    std::unique_ptr<rocprofvis_controller_future_t,
                    decltype(&rocprofvis_controller_future_free)>
        future(rocprofvis_controller_future_alloc(), &rocprofvis_controller_future_free);
    REQUIRE(future);
    REQUIRE(rocprofvis_controller_pc_sampling_fetch_isa_lines_async(
                controller.get(), args.get(), future.get(), sampling) ==
            kRocProfVisResultSuccess);
    REQUIRE(rocprofvis_controller_future_wait(future.get(), FLT_MAX) ==
            kRocProfVisResultSuccess);
    uint64_t future_result = 0;
    REQUIRE(rocprofvis_controller_get_uint64(future.get(), kRPVControllerFutureResult, 0,
                                             &future_result) == kRocProfVisResultSuccess);
    REQUIRE(future_result == kRocProfVisResultSuccess);

    struct ExpectedInstruction
    {
        uint64_t    instruction_uuid;
        bool        type_present;
        uint64_t    type_uuid;
        const char* type_name;
    };
    // UUIDs deliberately differ from type ordering. Repeated types must retain
    // the same name. A NULL type stays unset and does not share lookup id 0.
    constexpr ExpectedInstruction EXPECTED[] = {
        { 10, true, 1, "INTERNAL" }, { 20, true, 42, "SCALAR" },
        { 30, true, 7, "VALU" },     { 40, true, 42, "SCALAR" },
        { 50, false, 0, "" },        { 60, true, 99, "" },
        { 70, true, 81, "" },        { 80, true, 0, "FLAT" }
    };
    REQUIRE(Get(kRPVControllerPCSamplingNumInstructionLines) == std::size(EXPECTED));
    for(size_t i = 0; i < std::size(EXPECTED); i++)
    {
        const ExpectedInstruction& expected = EXPECTED[i];
        INFO("Instruction UUID: " << expected.instruction_uuid);
        CHECK(Get(kRPVControllerPCSamplingInstructionLineUuid, i) ==
              expected.instruction_uuid);
        uint64_t                  type_uuid   = 99;
        const rocprofvis_result_t type_result = rocprofvis_controller_get_uint64(
            sampling, kRPVControllerPCSamplingInstructionLineInstructionTypeUuid, i,
            &type_uuid);
        if(!all_unavailable && expected.type_present)
        {
            CHECK(type_result == kRocProfVisResultSuccess);
            CHECK(type_uuid == expected.type_uuid);
        }
        else
        {
            CHECK(type_result == kRocProfVisResultNotLoaded);
        }
        uint32_t length = 0;
        REQUIRE(rocprofvis_controller_get_string(
                    sampling, kRPVControllerPCSamplingInstructionLineInstructionType, i,
                    nullptr, &length) == kRocProfVisResultSuccess);
        std::string name(length, '\0');
        REQUIRE(rocprofvis_controller_get_string(
                    sampling, kRPVControllerPCSamplingInstructionLineInstructionType, i,
                    name.data(), &length) == kRocProfVisResultSuccess);
        CHECK(name == (all_unavailable ? "" : expected.type_name));
    }
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling loads source-line states apart from instruction states",
                 "[pc-sampling][source-line]")
{
    Initialize("", SOURCE_LINE_STATE_SCHEMA);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStatesStatus) ==
          kRPVControllerPcSamplingSourceLineStatusLoaded);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);

    // The instruction rows are exactly what an older database would give.
    REQUIRE(Get(kRPVControllerPCSamplingNumPcSampleStates) == 1);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateUuid) == 1);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateInstructionUuid) == 10);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount) == 100);
    REQUIRE(Get(kRPVControllerPCSamplingNumPcSampleStallReasons) == 1);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStallReasonStateUuid) == 1);

    // State 3 sits on the line without a number and is left out.
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceLineSampleStates) == 2);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateUuid, 0) == 2);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateSourceLineUuid, 0) == 100);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateTotalCount, 0) == 250);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateIssueCount, 0) == 90);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateStallCount, 0) == 160);
    CHECK(GetDouble(kRPVControllerPCSamplingSourceLineSampleStateActiveThreadPercent,
                    0) == 100.0);
    CHECK(GetDouble(kRPVControllerPCSamplingSourceLineSampleStateWaveOccupancyPercent,
                    0) == Catch::Approx(42.5));
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateUuid, 1) == 4);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateSourceLineUuid, 1) == 102);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateTotalCount, 1) == 40);
    CHECK(GetDouble(kRPVControllerPCSamplingSourceLineSampleStateActiveThreadPercent,
                    1) == Catch::Approx(99.5));

    // NULL measurements are reported as not loaded and leave the output untouched.
    const rocprofvis_property_t unmeasured_counts[] = {
        kRPVControllerPCSamplingSourceLineSampleStateIssueCount,
        kRPVControllerPCSamplingSourceLineSampleStateStallCount
    };
    for(rocprofvis_property_t property : unmeasured_counts)
    {
        uint64_t count = 7;
        CHECK(rocprofvis_controller_get_uint64(sampling, property, 1, &count) ==
              kRocProfVisResultNotLoaded);
        CHECK(count == 7);
    }
    double occupancy = -1.0;
    CHECK(rocprofvis_controller_get_double(
              sampling, kRPVControllerPCSamplingSourceLineSampleStateWaveOccupancyPercent,
              1, &occupancy) == kRocProfVisResultNotLoaded);
    CHECK(occupancy == -1.0);

    // Only the reason of a returned state comes back, and its text is in the lookups.
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceLineStallReasons) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStallReasonUuid) == 2);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStallReasonStateUuid) == 2);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStallReasonLookupUuid) == 2);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStallReasonCount) == 160);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasonLookups) == 2);

    // The state left out above comes back as its file's unattributed samples.
    REQUIRE(Get(kRPVControllerPCSamplingNumUnattributedSourceSamples) == 1);
    CHECK(Get(kRPVControllerPCSamplingUnattributedSourceFileUuid) == 1);
    CHECK(Get(kRPVControllerPCSamplingUnattributedSampleCount) == 5);

    uint64_t value = 0;
    CHECK(rocprofvis_controller_get_uint64(
              sampling, kRPVControllerPCSamplingUnattributedSampleCount, 1, &value) ==
          kRocProfVisResultInvalidArgument);
    CHECK(rocprofvis_controller_get_uint64(
              sampling, kRPVControllerPCSamplingSourceLineSampleStateUuid, 2, &value) ==
          kRocProfVisResultInvalidArgument);
    CHECK(rocprofvis_controller_get_uint64(
              sampling, kRPVControllerPCSamplingSourceLineStallReasonUuid, 1, &value) ==
          kRocProfVisResultInvalidArgument);
    CHECK(rocprofvis_controller_get_double(
              sampling, kRPVControllerPCSamplingSourceLineSampleStateActiveThreadPercent,
              2, &occupancy) == kRocProfVisResultInvalidArgument);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling reports source-line states as unsupported by an older database",
                 "[pc-sampling][source-line]")
{
    Initialize();
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStatesStatus) ==
          kRPVControllerPcSamplingSourceLineStatusNotSupported);
    CHECK(Get(kRPVControllerPCSamplingNumSourceLineSampleStates) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumSourceLineStallReasons) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumUnattributedSourceSamples) == 0);

    // The rest of the layer loads as before.
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStates) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasons) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasonLookups) == 1);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling retries a failed source-line state query and then caches it",
                 "[pc-sampling][source-line]")
{
    Initialize("compute_source_line", SOURCE_LINE_STATE_SCHEMA);
    AddIsaTables();
    Execute(R"sql(
        CREATE TABLE compute_instruction_sample(instruction_sample_uuid INTEGER,
            pc_sample_state_uuid INTEGER, instruction_sample_lookup_uuid INTEGER,
            count INTEGER);
        CREATE TABLE compute_instruction_sample_lookup(
            instruction_sample_lookup_uuid INTEGER, text TEXT);
        INSERT INTO compute_instruction_sample VALUES(1, 1, 1, 100);
        INSERT INTO compute_instruction_sample_lookup VALUES(1, 'sample');
    )sql");
    REQUIRE(rocprofvis_controller_set_uint64(
                args.get(), kRPVControllerPcSamplingArgsIncludeInstructionSamples, 0,
                1) == kRocProfVisResultSuccess);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStatesStatus) ==
          kRPVControllerPcSamplingSourceLineStatusFailed);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasons) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasonLookups) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumSourceLineSampleStates) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumUnattributedSourceSamples) == 0);

    Execute("ALTER TABLE failed_query RENAME TO compute_source_line;");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStatesStatus) ==
          kRPVControllerPcSamplingSourceLineStatusLoaded);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceLineSampleStates) == 2);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceLineStallReasons) == 1);
    REQUIRE(Get(kRPVControllerPCSamplingNumUnattributedSourceSamples) == 1);

    // A further fetch reuses the completed groups instead of reading the database.
    Execute("UPDATE compute_pc_sample_state SET total_count = 1;");
    Execute("UPDATE compute_pc_sample_stall_reason SET count = 1;");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateTotalCount) == 250);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStallReasonCount) == 160);
    CHECK(Get(kRPVControllerPCSamplingUnattributedSampleCount) == 5);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling keeps instruction details when source-line reasons fail",
                 "[pc-sampling][source-line]")
{
    Initialize("", SOURCE_LINE_STATE_SCHEMA);
    // Force SQLite to fail only when the source-line reason's count is read.
    Execute(R"sql(
        ALTER TABLE compute_pc_sample_stall_reason RENAME TO original_reasons;
        CREATE VIEW compute_pc_sample_stall_reason AS
        SELECT pc_sample_stall_reason_uuid, pc_sample_state_uuid,
            pc_sample_stall_reason_lookup_uuid,
            CASE WHEN pc_sample_state_uuid = 2
                 THEN abs(-9223372036854775808) ELSE count END AS count
        FROM original_reasons;
    )sql");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasons) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasonLookups) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStatesStatus) ==
          kRPVControllerPcSamplingSourceLineStatusLoaded);
    CHECK(Get(kRPVControllerPCSamplingNumSourceLineSampleStates) == 2);
    CHECK(Get(kRPVControllerPCSamplingNumSourceLineStallReasons) == 0);
    CHECK(Get(kRPVControllerPCSamplingUnattributedSampleCount) == 5);

    Execute(R"sql(
        DROP VIEW compute_pc_sample_stall_reason;
        ALTER TABLE original_reasons RENAME TO compute_pc_sample_stall_reason;
    )sql");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingNumSourceLineStallReasons) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasonLookups) == 2);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "PC sampling discards source-line states when the unattributed query fails",
                 "[pc-sampling][source-line]")
{
    Initialize("", SOURCE_LINE_STATE_SCHEMA);
    // The aggregate for the unknown line overflows, after the numbered rows load.
    Execute(R"sql(
        INSERT INTO compute_pc_sample_state(pc_sample_state_uuid, source_line_uuid,
            total_count) VALUES(5, 101, 9223372036854775807);
    )sql");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStatesStatus) ==
          kRPVControllerPcSamplingSourceLineStatusFailed);
    CHECK(Get(kRPVControllerPCSamplingNumSourceLineSampleStates) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumUnattributedSourceSamples) == 0);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Replacing source-line PC sampling rows clears the previous values",
                 "[pc-sampling][source-line]")
{
    Initialize("", SOURCE_LINE_STATE_SCHEMA);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    REQUIRE(rocprofvis_controller_set_uint64(
                sampling, kRPVControllerPCSamplingNumSourceLineSampleStates, 0, 1) ==
            kRocProfVisResultSuccess);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceLineSampleStates) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateUuid) == 0);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSampleStateTotalCount) == 0);
    uint64_t count = 7;
    CHECK(rocprofvis_controller_get_uint64(
              sampling, kRPVControllerPCSamplingSourceLineSampleStateIssueCount, 0,
              &count) == kRocProfVisResultNotLoaded);
    double percent = -1.0;
    CHECK(rocprofvis_controller_get_double(
              sampling, kRPVControllerPCSamplingSourceLineSampleStateActiveThreadPercent,
              0, &percent) == kRocProfVisResultNotLoaded);

    REQUIRE(rocprofvis_controller_set_uint64(
                sampling, kRPVControllerPCSamplingNumSourceLineStallReasons, 0, 1) ==
            kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStallReasonCount) == 0);

    REQUIRE(rocprofvis_controller_set_uint64(
                sampling, kRPVControllerPCSamplingNumUnattributedSourceSamples, 0, 1) ==
            kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingUnattributedSourceFileUuid) == 0);
    CHECK(Get(kRPVControllerPCSamplingUnattributedSampleCount) == 0);

    // The status is reported by the fetch and cannot be written.
    CHECK(rocprofvis_controller_set_uint64(
              sampling, kRPVControllerPCSamplingSourceLineStatesStatus, 0,
              kRPVControllerPcSamplingSourceLineStatusNotSupported) !=
          kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSourceLineStatesStatus) ==
          kRPVControllerPcSamplingSourceLineStatusLoaded);
}
