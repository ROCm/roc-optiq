// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "compute/rocprofvis_controller_kernel.h"
#include "compute/rocprofvis_controller_pc_sampling.h"
#include "compute/rocprofvis_controller_workload.h"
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

namespace RocProfVis
{
namespace Controller
{

struct PcSamplingTestPeer
{
    static const void* SourceLineStorage(rocprofvis_handle_t* handle)
    {
        PcSampling& sampling = *reinterpret_cast<PcSampling*>(handle);
        std::lock_guard<std::recursive_mutex> lock(sampling.m_source_data_mutex);
        return sampling.GetSourceLines().data();
    }
};

}  // namespace Controller
}  // namespace RocProfVis

TEST_CASE("Workload keeps indexed kernel IDs in workload order", "[pc-sampling][kernel-lookup]")
{
    RocProfVis::Controller::Workload workload;
    using RocProfVis::Controller::Kernel;

    REQUIRE(workload.SetUInt64(kRPVControllerWorkloadNumKernels, 0, 2) ==
            kRocProfVisResultSuccess);
    constexpr uint64_t first_id = 42;
    constexpr uint64_t second_id = 81;
    auto first = std::make_unique<Kernel>();
    auto second = std::make_unique<Kernel>();
    REQUIRE(first->SetUInt64(kRPVControllerKernelId, 0, first_id) == kRocProfVisResultSuccess);
    REQUIRE(second->SetUInt64(kRPVControllerKernelId, 0, second_id) == kRocProfVisResultSuccess);

    auto* first_handle = reinterpret_cast<rocprofvis_handle_t*>(first.get());
    auto* second_handle = reinterpret_cast<rocprofvis_handle_t*>(second.get());
    REQUIRE(workload.SetObject(kRPVControllerWorkloadKernelIndexed, 1, second_handle) ==
            kRocProfVisResultSuccess);
    second.release();
    REQUIRE(workload.SetObject(kRPVControllerWorkloadKernelIndexed, 0, first_handle) ==
            kRocProfVisResultSuccess);
    first.release();

    rocprofvis_handle_t* indexed = nullptr;
    REQUIRE(workload.GetObject(kRPVControllerWorkloadKernelById, first_id, &indexed) ==
            kRocProfVisResultSuccess);
    CHECK(indexed == first_handle);
    REQUIRE(workload.GetObject(kRPVControllerWorkloadKernelById, second_id, &indexed) ==
            kRocProfVisResultSuccess);
    CHECK(indexed == second_handle);
    CHECK(workload.GetObject(kRPVControllerWorkloadKernelById, UINT64_MAX, &indexed) ==
          kRocProfVisResultOutOfRange);

    REQUIRE(rocprofvis_controller_set_uint64(second_handle, kRPVControllerKernelId, 0,
                                             first_id) == kRocProfVisResultSuccess);
    CHECK(workload.GetObject(kRPVControllerWorkloadKernelById, second_id, &indexed) ==
          kRocProfVisResultOutOfRange);
    REQUIRE(workload.GetObject(kRPVControllerWorkloadKernelById, first_id, &indexed) ==
            kRocProfVisResultSuccess);
    CHECK(indexed == first_handle);
}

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
    rocprofvis_handle_t* workload = nullptr;
    rocprofvis_handle_t* workload_sampling = nullptr;
    rocprofvis_handle_t* sampling = nullptr;

    ~PcSamplingFailureFixture()
    {
        controller.reset();
    }

    void Execute(const std::string& sql) { database.Execute(sql); }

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

    void Initialize(const std::string& broken_table               = "",
                    const std::string& schema_changes             = "",
                    bool               use_default_sampling_fetch = false)
    {
        database.Copy(std::filesystem::path(ROCPROFVIS_TEST_SOURCE_DIR) / "sample" /
                          "rocprof_compute_23ed6f36.db",
                      "roc-optiq-pcsampling-");
        Execute(R"sql(
            UPDATE compute_metadata SET schema_version = '2.2.0';
            ALTER TABLE compute_kernel_roofline_data ADD COLUMN lds_cache_data REAL;
            ALTER TABLE compute_kernel_roofline_data ADD COLUMN l0_cache_data REAL;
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

        rocprofvis_handle_t* kernel = nullptr;
        REQUIRE(rocprofvis_controller_get_object(controller.get(),
                                                 kRPVControllerWorkloadIndexed, 0,
                                                 &workload) == kRocProfVisResultSuccess);
        REQUIRE(rocprofvis_controller_get_object(workload, kRPVControllerWorkloadSourceSampling,
                                                 0, &workload_sampling) ==
                kRocProfVisResultSuccess);
        uint64_t workload_id = 0;
        REQUIRE(rocprofvis_controller_get_uint64(workload, kRPVControllerWorkloadId, 0,
                                                 &workload_id) == kRocProfVisResultSuccess);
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
                                                 kRPVControllerPcSamplingArgsWorkloadId, 0,
                                                 workload_id) == kRocProfVisResultSuccess);
        REQUIRE(rocprofvis_controller_set_uint64(args.get(),
                                                 kRPVControllerPcSamplingArgsKernelId, 0,
                                                 kernel_id) == kRocProfVisResultSuccess);
        if(!use_default_sampling_fetch)
        {
            REQUIRE(rocprofvis_controller_set_uint64(
                        args.get(), kRPVControllerPcSamplingArgsIncludeInstructionSamples, 0,
                        0) == kRocProfVisResultSuccess);
        }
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

constexpr const char* INSTRUCTION_SAMPLE_SCHEMA = R"sql(
    ALTER TABLE compute_instruction_line ADD COLUMN instruction_type_uuid INTEGER;
    UPDATE compute_instruction_line SET instruction_type_uuid = 1;
    CREATE TABLE compute_instruction_type_lookup(
        instruction_type_lookup_uuid INTEGER, text TEXT);
    INSERT INTO compute_instruction_type_lookup VALUES(1, 'BARRIER');
    CREATE TABLE compute_instruction_sample(instruction_sample_uuid INTEGER,
        pc_sample_state_uuid INTEGER, instruction_sample_lookup_uuid INTEGER,
        count INTEGER);
    CREATE TABLE compute_instruction_sample_lookup(
        instruction_sample_lookup_uuid INTEGER, text TEXT);
    INSERT INTO compute_instruction_sample_lookup VALUES(1, 'NO_INST'), (2, 'BARRIER');
    INSERT INTO compute_instruction_sample VALUES(1, 1, 1, 70), (2, 1, 2, 30);
)sql";

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Default PC sampling fetch accepts unavailable instruction samples",
                 "[pc-sampling][instruction-samples]")
{
    std::string schema = INSTRUCTION_SAMPLE_SCHEMA;
    SECTION("Both instruction-sample tables absent")
    {
        schema += "DROP TABLE compute_instruction_sample;"
                  "DROP TABLE compute_instruction_sample_lookup;";
    }
    SECTION("Instruction-sample table absent")
    {
        schema += "DROP TABLE compute_instruction_sample;";
    }
    SECTION("Instruction-sample lookup table absent")
    {
        schema += "DROP TABLE compute_instruction_sample_lookup;";
    }
    SECTION("Instruction-sample tables empty")
    {
        schema += "DELETE FROM compute_instruction_sample;"
                  "DELETE FROM compute_instruction_sample_lookup;";
    }
    SECTION("No instruction samples for this kernel")
    {
        schema += "UPDATE compute_instruction_sample SET pc_sample_state_uuid = 999;";
    }
    SECTION("All instruction metadata absent") { schema.clear(); }
    Initialize("", schema, true);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 0);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount) == 100);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateIssueCount) == 30);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateStallCount) == 70);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasons) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSampleLookups) == 0);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Instruction-sample counts distinguish unavailable data from zero",
                 "[pc-sampling][instruction-samples]")
{
    bool        count_column_present = true;
    std::string schema               = INSTRUCTION_SAMPLE_SCHEMA;
    SECTION("NULL and measured zero")
    {
        schema += "UPDATE compute_instruction_sample SET count = NULL "
                  "WHERE instruction_sample_uuid = 1;"
                  "UPDATE compute_instruction_sample SET count = 0 "
                  "WHERE instruction_sample_uuid = 2;";
    }
    SECTION("Count column absent")
    {
        count_column_present = false;
        schema += "ALTER TABLE compute_instruction_sample DROP COLUMN count;";
    }
    Initialize("", schema, true);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    REQUIRE(Get(kRPVControllerPCSamplingNumInstructionSamples) == 2);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSampleLookups) == 2);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    uint64_t count = 123;
    CHECK(rocprofvis_controller_get_uint64(sampling,
                                           kRPVControllerPCSamplingInstructionSampleCount,
                                           0, &count) == kRocProfVisResultNotLoaded);
    CHECK(count == 123);
    CHECK(rocprofvis_controller_get_uint64(
              sampling, kRPVControllerPCSamplingInstructionSampleCount, 1, &count) ==
          (count_column_present ? kRocProfVisResultSuccess : kRocProfVisResultNotLoaded));
    CHECK(count == (count_column_present ? 0 : 123));
    CHECK(Get(kRPVControllerPCSamplingInstructionSampleLookupUuid, 0) == 1);

    REQUIRE(rocprofvis_controller_set_uint64(
                sampling, kRPVControllerPCSamplingInstructionSampleCount, 0, 42) ==
            kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingInstructionSampleCount) == 42);
    REQUIRE(rocprofvis_controller_set_uint64(
                sampling, kRPVControllerPCSamplingNumInstructionSamples, 0, 2) ==
            kRocProfVisResultSuccess);
    CHECK(rocprofvis_controller_get_uint64(sampling,
                                           kRPVControllerPCSamplingInstructionSampleCount,
                                           0, &count) == kRocProfVisResultNotLoaded);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Default PC sampling fetch retains instruction-sample counts",
                 "[pc-sampling][instruction-samples]")
{
    Initialize("", INSTRUCTION_SAMPLE_SCHEMA, true);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 0);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    REQUIRE(Get(kRPVControllerPCSamplingNumInstructionSamples) == 2);
    CHECK(Get(kRPVControllerPCSamplingInstructionSampleCount, 0) == 70);
    CHECK(Get(kRPVControllerPCSamplingInstructionSampleCount, 1) == 30);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSampleLookups) == 2);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Malformed instruction-sample tables still report query failures",
                 "[pc-sampling][instruction-samples]")
{
    Initialize("", INSTRUCTION_SAMPLE_SCHEMA, true);
    std::string table;
    std::string column;
    bool        samples_fetched = false;
    SECTION("Instruction-sample query fails")
    {
        table  = "compute_instruction_sample";
        column = "pc_sample_state_uuid";
    }
    SECTION("Lookup query fails after sample records load")
    {
        table           = "compute_instruction_sample_lookup";
        column          = "text";
        samples_fetched = true;
    }
    Execute("ALTER TABLE " + table + " RENAME COLUMN " + column + " TO broken_column;");
    CHECK(Fetch() != kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) ==
          (samples_fetched ? 2 : 0));

    Execute("UPDATE compute_pc_sample_state SET total_count = 999;");
    Execute("UPDATE compute_instruction_sample SET count = NULL "
            "WHERE instruction_sample_uuid = 1;");
    Execute("ALTER TABLE " + table + " RENAME COLUMN broken_column TO " + column + ";");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) == 2);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSampleLookups) == 2);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount) == 100);
    uint64_t count = 123;
    CHECK(rocprofvis_controller_get_uint64(sampling,
                                           kRPVControllerPCSamplingInstructionSampleCount,
                                           0, &count) == kRocProfVisResultNotLoaded);
    CHECK(count == 123);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Workload exposes its own initially empty source-sampling handle",
                 "[pc-sampling][workload-source-sampling]")
{
    Initialize();

    rocprofvis_handle_t* source_sampling = workload_sampling;
    REQUIRE(source_sampling != nullptr);
    CHECK(source_sampling != sampling);
    rocprofvis_handle_t* same_handle = nullptr;
    REQUIRE(rocprofvis_controller_get_object(workload, kRPVControllerWorkloadSourceSampling,
                                             0, &same_handle) == kRocProfVisResultSuccess);
    CHECK(same_handle == source_sampling);

    rocprofvis_controller_object_type_t type{};
    REQUIRE(rocprofvis_controller_get_object_type(source_sampling, &type) ==
            kRocProfVisResultSuccess);
    CHECK(type == kRPVControllerObjectTypeWorkloadSourceSampling);
    constexpr std::array<rocprofvis_property_t, 7> EMPTY_PROPERTIES = {
        kRPVControllerPCSamplingNumSourceFiles,
        kRPVControllerPCSamplingNumSourceLines,
        kRPVControllerPCSamplingNumPcSampleStates,
        kRPVControllerPCSamplingNumPcSampleStallReasons,
        kRPVControllerPCSamplingNumPcSampleStallReasonLookups,
        kRPVControllerPCSamplingSampleStatesLoaded,
        kRPVControllerPCSamplingStallDetailsLoaded,
    };
    for(rocprofvis_property_t property : EMPTY_PROPERTIES)
    {
        CAPTURE(property);
        uint64_t value = 1;
        REQUIRE(rocprofvis_controller_get_uint64(source_sampling, property, 0, &value) ==
                kRocProfVisResultSuccess);
        CHECK(value == 0);
    }

    std::unique_ptr<rocprofvis_controller_future_t,
                    decltype(&rocprofvis_controller_future_free)>
        future(rocprofvis_controller_future_alloc(), &rocprofvis_controller_future_free);
    REQUIRE(future);
    CHECK(rocprofvis_controller_pc_sampling_fetch_stalls_async(
              controller.get(), args.get(), future.get(), source_sampling) ==
          kRocProfVisResultInvalidArgument);
    CHECK(rocprofvis_controller_pc_sampling_fetch_workload_source_async(
              controller.get(), args.get(), future.get(), sampling) ==
          kRocProfVisResultInvalidArgument);

    uint64_t workload_id = 0;
    REQUIRE(rocprofvis_controller_get_uint64(workload, kRPVControllerWorkloadId, 0,
                                             &workload_id) == kRocProfVisResultSuccess);
    REQUIRE(rocprofvis_controller_set_uint64(args.get(), kRPVControllerPcSamplingArgsWorkloadId,
                                             0, workload_id + 1) == kRocProfVisResultSuccess);
    CHECK(rocprofvis_controller_pc_sampling_fetch_workload_source_async(
              controller.get(), args.get(), future.get(), source_sampling) ==
          kRocProfVisResultInvalidArgument);
    REQUIRE(rocprofvis_controller_set_uint64(args.get(), kRPVControllerPcSamplingArgsSourceFileUuid,
                                             0, 0) == kRocProfVisResultSuccess);
    CHECK(Fetch(rocprofvis_controller_pc_sampling_fetch_source_async) ==
          kRocProfVisResultInvalidArgument);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Stall failures do not prevent instruction samples from loading",
                 "[pc-sampling][instruction-samples]")
{
    Initialize("", INSTRUCTION_SAMPLE_SCHEMA, true);
    std::string table             = "compute_pc_sample_stall_reason";
    std::string column            = "pc_sample_state_uuid";
    bool        issue_query_fails = false;
    SECTION("Stall reasons fail") {}
    SECTION("Stall lookups fail")
    {
        table  = "compute_pc_sample_stall_reason_lookup";
        column = "text";
    }
    SECTION("Both distributions fail") { issue_query_fails = true; }
    Execute("ALTER TABLE " + table + " RENAME COLUMN " + column + " TO broken_column;");
    if(issue_query_fails)
    {
        Execute("ALTER TABLE compute_instruction_sample "
                "RENAME COLUMN pc_sample_state_uuid TO broken_column;");
    }
    CHECK(Fetch() != kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 0);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) ==
          (issue_query_fails ? 0 : 1));
    if(!issue_query_fails)
    {
        REQUIRE(Get(kRPVControllerPCSamplingNumInstructionSamples) == 2);
        CHECK(Get(kRPVControllerPCSamplingInstructionSampleCount) == 70);
        CHECK(Get(kRPVControllerPCSamplingNumInstructionSampleLookups) == 2);
        // A completed issue group must stay cached during the stall retry.
        Execute("UPDATE compute_instruction_sample SET count = 999;");
    }
    Execute("ALTER TABLE " + table + " RENAME COLUMN broken_column TO " + column + ";");
    if(issue_query_fails)
    {
        Execute("ALTER TABLE compute_instruction_sample "
                "RENAME COLUMN broken_column TO pc_sample_state_uuid;");
    }
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingInstructionSampleCount) == 70);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStallReasonCount) == 70);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "A sample-state failure leaves both distributions incomplete",
                 "[pc-sampling][instruction-samples]")
{
    Initialize("compute_pc_sample_state", INSTRUCTION_SAMPLE_SCHEMA, true);
    CHECK(Fetch() != kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 0);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 0);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) == 0);
    Execute("ALTER TABLE failed_query RENAME TO compute_pc_sample_state;");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "An omitted instruction-sample fetch can be loaded later",
                 "[pc-sampling][instruction-samples]")
{
    Initialize("", INSTRUCTION_SAMPLE_SCHEMA);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) == 0);
    REQUIRE(rocprofvis_controller_set_uint64(
                args.get(), kRPVControllerPcSamplingArgsIncludeInstructionSamples, 0,
                1) == kRocProfVisResultSuccess);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) == 2);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "An empty instruction-sample fetch remains completed in the cache",
                 "[pc-sampling][instruction-samples]")
{
    Initialize("",
               std::string(INSTRUCTION_SAMPLE_SCHEMA) +
                   "DELETE FROM compute_instruction_sample;",
               true);
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) == 0);
    Execute("INSERT INTO compute_instruction_sample VALUES(1, 1, 1, 70);");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSampleLookups) == 0);
}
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
    // Schemas before 2.5.0 have no source-line owner. Every state is an instruction's.
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateInstructionUuid) == 10);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateSourceLineUuid) == 0);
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
                 "Workload source sampling reuses its rows and file cache across kernels",
                 "[pc-sampling][source-line-states]")
{
    Initialize("", R"sql(
        UPDATE compute_metadata SET schema_version = '2.5.0';
        ALTER TABLE compute_pc_sample_state ADD COLUMN source_line_uuid INTEGER;
        CREATE TABLE compute_source_file(source_file_uuid INTEGER,
            workload_id INTEGER, file_path TEXT, md5_checksum TEXT);
        CREATE TABLE compute_source_line(source_line_uuid INTEGER,
            source_file_uuid INTEGER, line_number INTEGER, content TEXT);
        CREATE TABLE compute_instruction_source_line(instruction_source_line_uuid INTEGER,
            instruction_uuid INTEGER, source_line_uuid INTEGER, frame_index INTEGER);
        INSERT INTO compute_source_file
            SELECT 13, workload_id, 'other_kernel.cpp', '' FROM compute_workload
            UNION SELECT 11, workload_id, 'kernel.cpp', '' FROM compute_workload;
        INSERT INTO compute_source_file VALUES(12, 999999, 'other_workload.cpp', '');
        INSERT INTO compute_source_line VALUES
            (101, 11, 7, 'a += b;'), (102, 11, 8, 'c += d;'), (103, 11, NULL, NULL),
            (201, 12, 3, 'other();'), (301, 13, 5, 'shared();');
        INSERT INTO compute_instruction_source_line VALUES(1, 10, 102, 0);
        INSERT INTO compute_pc_sample_state VALUES
            (2, NULL, 500, 200, 300, 50, 75, NULL, 101),
            (3, NULL, 40, 40, 0, NULL, NULL, NULL, 201),
            (4, NULL, 60, 10, 50, NULL, NULL, NULL, 301);
        INSERT INTO compute_pc_sample_stall_reason_lookup VALUES(2, 'OTHER_WORKLOAD');
        INSERT INTO compute_pc_sample_stall_reason VALUES
            (2, 2, 1, 300), (3, 3, 2, 9), (4, 4, 1, 50);
    )sql");
    REQUIRE(Fetch() == kRocProfVisResultSuccess);
    REQUIRE(Get(kRPVControllerPCSamplingNumPcSampleStates) == 1);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateInstructionUuid) == 10);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateSourceLineUuid) == 0);
    REQUIRE(Get(kRPVControllerPCSamplingNumPcSampleStallReasons) == 1);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStallReasonStateUuid) == 1);

    const LayerFetch fetch_workload =
        rocprofvis_controller_pc_sampling_fetch_workload_source_async;
    rocprofvis_handle_t* first_kernel_sampling = sampling;
    sampling = workload_sampling;

    Execute("ALTER TABLE compute_pc_sample_stall_reason_lookup RENAME TO failed_query;");
    REQUIRE(Fetch(fetch_workload) != kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 0);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceFiles) == 2);
    CHECK(Get(kRPVControllerPCSamplingSourceFileUuid, 0) == 11);
    CHECK(Get(kRPVControllerPCSamplingSourceFileUuid, 1) == 13);

    // Retrying details keeps the completed state rows.
    Execute("UPDATE compute_pc_sample_state SET total_count = 999 WHERE pc_sample_state_uuid = 2;");
    Execute("ALTER TABLE failed_query RENAME TO compute_pc_sample_stall_reason_lookup;");
    REQUIRE(Fetch(fetch_workload) == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    REQUIRE(Get(kRPVControllerPCSamplingNumPcSampleStates) == 2);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateUuid, 0) == 2);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateInstructionUuid, 0) == 0);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateSourceLineUuid, 0) == 101);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount, 0) == 500);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateIssueCount, 0) == 200);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateStallCount, 0) == 300);
    CHECK(GetDouble(kRPVControllerPCSamplingPcSampleStateWaveOccupancyPercent, 0) ==
          Catch::Approx(75.0));
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateUuid, 1) == 4);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateSourceLineUuid, 1) == 301);
    REQUIRE(Get(kRPVControllerPCSamplingNumPcSampleStallReasons) == 2);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStallReasonStateUuid, 0) == 2);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStallReasonCount, 0) == 300);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStallReasonStateUuid, 1) == 4);
    REQUIRE(Get(kRPVControllerPCSamplingNumPcSampleStallReasonLookups) == 1);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStallReasonLookupRecordUuid) == 1);
    CHECK(Get(kRPVControllerPCSamplingNumInstructionSamples) == 0);

    const LayerFetch fetch_kernel_source = rocprofvis_controller_pc_sampling_fetch_source_async;
    sampling = first_kernel_sampling;
    REQUIRE(rocprofvis_controller_set_uint64(args.get(), kRPVControllerPcSamplingArgsSourceFileUuid,
                                             0, 0) == kRocProfVisResultSuccess);
    REQUIRE(Fetch(fetch_kernel_source) == kRocProfVisResultSuccess);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceFiles) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceFileUuid) == 11);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceLines) == 3);
    CHECK(Get(kRPVControllerPCSamplingSourceLineSourceFileUuid) == 11);
    CHECK(Get(kRPVControllerPCSamplingSourceLineUuid) == 103);
    CHECK(Get(kRPVControllerPCSamplingSourceLineNumber) == 0);

    REQUIRE(rocprofvis_controller_set_uint64(args.get(), kRPVControllerPcSamplingArgsSourceFileUuid,
                                             0, 12) == kRocProfVisResultSuccess);
    REQUIRE(Fetch(fetch_kernel_source) == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingNumSourceLines) == 0);

    REQUIRE(rocprofvis_controller_set_uint64(args.get(), kRPVControllerPcSamplingArgsSourceFileUuid,
                                             0, 13) == kRocProfVisResultSuccess);
    REQUIRE(Fetch(fetch_kernel_source) == kRocProfVisResultSuccess);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceLines) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceLineUuid) == 301);
    CHECK(Get(kRPVControllerPCSamplingSourceLineNumber) == 5);

    // A different kernel must see the cached line rather than the modified row.
    rocprofvis_handle_t* second_kernel = nullptr;
    REQUIRE(rocprofvis_controller_get_object(workload, kRPVControllerWorkloadKernelIndexed,
                                             1, &second_kernel) == kRocProfVisResultSuccess);
    uint64_t second_kernel_id = 0;
    REQUIRE(rocprofvis_controller_get_uint64(second_kernel, kRPVControllerKernelId, 0,
                                             &second_kernel_id) == kRocProfVisResultSuccess);
    Execute("INSERT INTO compute_kernel_symbol(kernel_symbol_uuid, kernel_uuid) VALUES(2, " +
            std::to_string(second_kernel_id) + ");");
    Execute(R"sql(
        INSERT INTO compute_instruction_line VALUES(20, 2);
        INSERT INTO compute_instruction_source_line VALUES(2, 20, 301, 0);
        UPDATE compute_source_line SET line_number = 55 WHERE source_line_uuid = 301;
    )sql");
    REQUIRE(rocprofvis_controller_get_object(second_kernel, kRPVControllerKernelPcSampling, 0,
                                             &sampling) == kRocProfVisResultSuccess);
    CHECK(Fetch(fetch_kernel_source) == kRocProfVisResultInvalidArgument);
    REQUIRE(rocprofvis_controller_set_uint64(args.get(), kRPVControllerPcSamplingArgsKernelId, 0,
                                             second_kernel_id) == kRocProfVisResultSuccess);
    REQUIRE(rocprofvis_controller_set_uint64(args.get(), kRPVControllerPcSamplingArgsSourceFileUuid,
                                             0, 0) == kRocProfVisResultSuccess);
    REQUIRE(Fetch(fetch_kernel_source) == kRocProfVisResultSuccess);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceFiles) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceFileUuid) == 13);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceLines) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceLineNumber) == 5);

    const void* shared_lines =
        RocProfVis::Controller::PcSamplingTestPeer::SourceLineStorage(first_kernel_sampling);
    REQUIRE(shared_lines != nullptr);
    CHECK(RocProfVis::Controller::PcSamplingTestPeer::SourceLineStorage(sampling) == shared_lines);

    const auto source_text = [](rocprofvis_handle_t* handle) {
        std::array<char, 32> text{};
        uint32_t length = static_cast<uint32_t>(text.size());
        REQUIRE(rocprofvis_controller_get_string(handle, kRPVControllerPCSamplingSourceLineContent,
                                                 0, text.data(), &length) == kRocProfVisResultSuccess);
        return std::string(text.data());
    };
    REQUIRE(rocprofvis_controller_set_string(first_kernel_sampling,
                kRPVControllerPCSamplingSourceLineContent, 0, "local edit") ==
            kRocProfVisResultSuccess);
    CHECK(RocProfVis::Controller::PcSamplingTestPeer::SourceLineStorage(first_kernel_sampling) !=
          shared_lines);
    CHECK(source_text(first_kernel_sampling) == "local edit");
    CHECK(source_text(sampling) == "shared();");

    Execute(R"sql(
        DROP TABLE compute_source_file;
        DROP TABLE compute_source_line;
        DROP TABLE compute_pc_sample_state;
        DROP TABLE compute_pc_sample_stall_reason;
        DROP TABLE compute_pc_sample_stall_reason_lookup;
    )sql");
    REQUIRE(Fetch(fetch_kernel_source) == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingSourceLineNumber) == 5);
    sampling = workload_sampling;
    REQUIRE(Fetch(fetch_workload) == kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingNumSourceFiles) == 2);
    CHECK(Get(kRPVControllerPCSamplingPcSampleStateTotalCount) == 500);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasons) == 2);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasonLookups) == 1);
}

TEST_CASE_METHOD(PcSamplingFailureFixture,
                 "Older workloads can cache source files without stored source-line samples",
                 "[pc-sampling][source-line-states]")
{
    Initialize("", R"sql(
        CREATE TABLE compute_source_file(source_file_uuid INTEGER,
            workload_id INTEGER, file_path TEXT, md5_checksum TEXT);
        INSERT INTO compute_source_file
            SELECT 11, workload_id, 'kernel.cpp', '' FROM compute_workload;
    )sql");

    sampling = workload_sampling;
    REQUIRE(Fetch(rocprofvis_controller_pc_sampling_fetch_workload_source_async) ==
            kRocProfVisResultSuccess);
    REQUIRE(Get(kRPVControllerPCSamplingNumSourceFiles) == 1);
    CHECK(Get(kRPVControllerPCSamplingSourceFileUuid) == 11);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStates) == 0);
    CHECK(Get(kRPVControllerPCSamplingNumPcSampleStallReasons) == 0);
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);

    Execute("DROP TABLE compute_source_file;");
    REQUIRE(Fetch(rocprofvis_controller_pc_sampling_fetch_workload_source_async) ==
            kRocProfVisResultSuccess);
    CHECK(Get(kRPVControllerPCSamplingNumSourceFiles) == 1);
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
    Initialize("", R"sql(
        CREATE TABLE compute_instruction_sample(instruction_sample_uuid INTEGER,
            pc_sample_state_uuid INTEGER, instruction_sample_lookup_uuid INTEGER,
            count INTEGER);
        CREATE TABLE compute_instruction_sample_lookup(
            instruction_sample_lookup_uuid INTEGER, text TEXT);
        INSERT INTO compute_instruction_sample_lookup VALUES(1, 'NO_INST'), (2, 'BARRIER');
        INSERT INTO compute_instruction_sample VALUES(1, 1, 1, 70), (2, 1, 2, 30);
    )sql",
               true);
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
        constexpr std::array<LayerFetch, 4> FETCHERS{
            rocprofvis_controller_pc_sampling_fetch_isa_lines_async,
            rocprofvis_controller_pc_sampling_fetch_source_async,
            rocprofvis_controller_pc_sampling_fetch_stalls_async,
            rocprofvis_controller_pc_sampling_fetch_workload_source_async
        };
        const std::array<rocprofvis_handle_t*, FETCHERS.size()> outputs{
            sampling, sampling, sampling, workload_sampling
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
        // Let kernel source and workload source requests race for the shared file list.
        for(size_t i = 0; i < FETCHERS.size(); ++i)
        {
            submissions[i] =
                FETCHERS[i](controller.get(), args.get(), futures[i].get(), outputs[i]);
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
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    REQUIRE(Get(kRPVControllerPCSamplingNumInstructionSamples) == 2);
    CHECK(Get(kRPVControllerPCSamplingInstructionSampleCount, 0) == 70);
    CHECK(Get(kRPVControllerPCSamplingInstructionSampleCount, 1) == 30);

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
        DROP TABLE compute_instruction_sample;
        DROP TABLE compute_instruction_sample_lookup;
    )sql");
    fetch_all_layers();
    CHECK(Get(kRPVControllerPCSamplingSampleStatesLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingStallDetailsLoaded) == 1);
    CHECK(Get(kRPVControllerPCSamplingInstructionSamplesLoaded) == 1);
    REQUIRE(Get(kRPVControllerPCSamplingNumInstructionSamples) == 2);
    CHECK(Get(kRPVControllerPCSamplingInstructionSampleCount, 0) == 70);
    CHECK(Get(kRPVControllerPCSamplingInstructionSampleCount, 1) == 30);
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
        INSERT INTO compute_source_file VALUES
            (11, 1, 'inlined.h', ''), (12, 1, 'kernel.cpp', '');
        INSERT INTO compute_source_line VALUES
            (101, 11, 7, 'return a + b;'), (201, 12, NULL, NULL),
            (202, 12, 0, NULL), (203, 12, 9, 'call();');
        INSERT INTO compute_instruction_source_line VALUES
            (1, 10, 101, 0), (2, 10, 201, 1), (3, 10, 202, 2), (4, 10, 203, 3);
    )sql");
    // Source reads from callers that omit the workload ID still resolve the kernel's workload.
    uint64_t kernel_id = 0;
    REQUIRE(rocprofvis_controller_get_uint64(args.get(), kRPVControllerPcSamplingArgsKernelId,
                                             0, &kernel_id) == kRocProfVisResultSuccess);
    args.reset(rocprofvis_controller_arguments_alloc());
    REQUIRE(args);
    REQUIRE(rocprofvis_controller_set_uint64(args.get(), kRPVControllerPcSamplingArgsKernelId,
                                             0, kernel_id) == kRocProfVisResultSuccess);
    REQUIRE(rocprofvis_controller_set_uint64(args.get(),
                                             kRPVControllerPcSamplingArgsSourceFileUuid,
                                             0, 0) == kRocProfVisResultSuccess);
    REQUIRE(Fetch(rocprofvis_controller_pc_sampling_fetch_source_async) ==
            kRocProfVisResultSuccess);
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
