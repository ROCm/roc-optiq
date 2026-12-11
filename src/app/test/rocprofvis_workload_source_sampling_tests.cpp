// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "app_tests.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include "imgui.h"
#include "rocprofvis_controller_test_database.h"
#include "rocprofvis_view_test_access.h"

using namespace RocProfVis::View;

TEST_CASE("Workload source sampling caches file text and reports load failures", "[workload-source-sampling]")
{
    RocProfVis::Controller::Test::TemporaryDatabase database;
    database.Copy(std::filesystem::path("sample") / "rocprof_compute_23ed6f36.db",
                  "roc-optiq-workload-source-sampling-");
    database.Execute(R"sql(
        UPDATE compute_metadata SET schema_version = '2.5.0';
        ALTER TABLE compute_kernel_roofline_data ADD COLUMN lds_cache_data REAL;
        ALTER TABLE compute_kernel_roofline_data ADD COLUMN l0_cache_data REAL;
        CREATE TABLE compute_code_object_store(code_object_uuid INTEGER,
            workload_id INTEGER, pid INTEGER, code_object_id INTEGER, load_base INTEGER);
        CREATE TABLE compute_kernel_symbol(kernel_symbol_uuid INTEGER, kernel_uuid INTEGER,
            code_object_uuid INTEGER, code_object_offset INTEGER);
        CREATE TABLE compute_instruction_line(instruction_uuid INTEGER, kernel_symbol_uuid INTEGER,
            instruction_type_uuid INTEGER, code_object_offset INTEGER, instruction TEXT);
        CREATE TABLE compute_instruction_type_lookup(instruction_type_uuid INTEGER, text TEXT);
        CREATE TABLE compute_source_file(source_file_uuid INTEGER, workload_id INTEGER,
            file_path TEXT, md5_checksum TEXT);
        CREATE TABLE compute_source_line(source_line_uuid INTEGER, source_file_uuid INTEGER,
            line_number INTEGER, content TEXT);
        CREATE TABLE compute_instruction_source_line(instruction_source_line_uuid INTEGER,
            instruction_uuid INTEGER, source_line_uuid INTEGER, frame_index INTEGER);
        CREATE TABLE compute_pc_sample_state(pc_sample_state_uuid INTEGER,
            instruction_uuid INTEGER, total_count INTEGER, issue_count INTEGER,
            stall_count INTEGER, active_thread_percent REAL, wave_occupancy_percent REAL,
            dispatch_uuid INTEGER, source_line_uuid INTEGER);
        CREATE TABLE compute_pc_sample_stall_reason(pc_sample_stall_reason_uuid INTEGER,
            pc_sample_state_uuid INTEGER, pc_sample_stall_reason_lookup_uuid INTEGER, count INTEGER);
        CREATE TABLE compute_pc_sample_stall_reason_lookup(
            pc_sample_stall_reason_lookup_uuid INTEGER, text TEXT);
        INSERT INTO compute_code_object_store VALUES(1, 1, 0, 1, 0);
        INSERT INTO compute_kernel_symbol
            SELECT kernel_uuid, kernel_uuid, 1, 0 FROM compute_kernel WHERE workload_id = 1;
        INSERT INTO compute_instruction_line
            SELECT kernel_uuid, kernel_symbol_uuid, 1, 16, 's_nop 0' FROM compute_kernel_symbol;
        INSERT INTO compute_instruction_type_lookup VALUES(1, 'INTERNAL');
        INSERT INTO compute_source_file VALUES(11, 1, 'shared.cpp', ''), (12, 1, 'other.cpp', '');
        INSERT INTO compute_source_line VALUES(101, 11, 1, 'shared();'), (102, 12, 1, 'other();');
        INSERT INTO compute_instruction_source_line
            SELECT instruction_uuid, instruction_uuid, 101, 0 FROM compute_instruction_line;
        INSERT INTO compute_pc_sample_state
            SELECT instruction_uuid, instruction_uuid, 100, 25, 75, NULL, NULL, NULL, NULL
            FROM compute_instruction_line;
        INSERT INTO compute_pc_sample_state VALUES(1000000, NULL, 500, 200, 300, NULL, NULL, NULL, 101);
        INSERT INTO compute_pc_sample_stall_reason_lookup VALUES(1, 'WAITCNT');
        INSERT INTO compute_pc_sample_stall_reason VALUES(1, 1000000, 1, 300);
    )sql");

    DataProvider provider;
    const std::string trace_path = database.Path().string();
    REQUIRE(provider.FetchTrace(rocprofvis_controller_alloc(trace_path.c_str(), nullptr), trace_path));

    const auto drain_requests = [&](const auto& update) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        do
        {
            update();
            if(provider.GetPendingRequestCount() == 0)
            {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while(std::chrono::steady_clock::now() < deadline);
        return false;
    };
    REQUIRE(drain_requests([&] { provider.Update(); }));
    REQUIRE(provider.GetState() == ProviderState::kReady);

    constexpr uint32_t workload_id = 1;
    const WorkloadInfo* workload = provider.ComputeModel().GetWorkload(workload_id);
    REQUIRE(workload);
    const std::vector<const KernelInfo*> kernels = provider.ComputeModel().GetKernelInfoList(workload_id);
    REQUIRE(kernels.size() >= 2);
    REQUIRE(kernels[0]->has_isa_lines);
    REQUIRE(kernels[1]->has_isa_lines);

    const std::unique_ptr<ImGuiContext, decltype(&ImGui::DestroyContext)> context(
        ImGui::CreateContext(), &ImGui::DestroyContext);
    ComputeIsaView view(provider);
    ComputeIsaViewTestPeer peer{view};
    SourceCodeWidgetTestPeer source{peer.SourceWidget()};
    ComputeSelection selection(provider);
    const uint64_t workload_request = DataProvider::WorkloadSourceSamplingRequestId(workload_id);

    selection.SelectWorkload(workload_id);
    EventManager::GetInstance()->DispatchEvents();
    REQUIRE(provider.IsRequestPending(workload_request));
    view.Update();
    REQUIRE(drain_requests([&] {
        provider.Update();
        view.Update();
    }));
    REQUIRE(workload->source_sampling_data.state == PcSamplingLayerState::kRead);
    REQUIRE(peer.SamplingLoaded());
    REQUIRE(peer.SourceLoaded());
    REQUIRE(source.Lines().size() == 1);
    CHECK(source.Lines().front().sample_counts.total_count == 500);
    CHECK(source.Lines().front().content == "shared();");

    SECTION("Switching kernels reuses workload source sampling")
    {
        // A query for workload state or file text would now see different data.
        database.Execute(R"sql(
            UPDATE compute_pc_sample_state SET total_count = 700 WHERE source_line_uuid = 101;
            UPDATE compute_source_line SET content = 'changed();' WHERE source_line_uuid = 101;
        )sql");
        REQUIRE(kernels[1]->pc_sampling_data.stalls_state == PcSamplingLayerState::kNotRead);
        selection.SelectKernel(kernels[1]->id);
        EventManager::GetInstance()->DispatchEvents();
        REQUIRE(drain_requests([&] {
            REQUIRE_FALSE(provider.IsRequestPending(workload_request));
            provider.Update();
            view.Update();
            REQUIRE_FALSE(provider.IsRequestPending(workload_request));
        }));

        REQUIRE(peer.SamplingLoaded());
        REQUIRE(peer.SourceLoaded());
        const PcSamplingData& second_kernel = kernels[1]->pc_sampling_data;
        REQUIRE(second_kernel.pc_sample_states.size() == 1);
        CHECK(second_kernel.pc_sample_states.front().instruction_uuid == kernels[1]->id);
        CHECK(second_kernel.pc_sample_states.front().source_line_uuid == 0);
        REQUIRE(workload->source_sampling_data.source_line_sample_states.size() == 1);
        CHECK(workload->source_sampling_data.source_line_sample_states.front().total_count == 500);
        REQUIRE(source.Lines().size() == 1);
        CHECK(source.Lines().front().sample_counts.total_count == 500);
        CHECK(source.Lines().front().content == "shared();");
    }

    SECTION("Mismatched source lines report a retryable file failure")
    {
        constexpr uint64_t other_file_uuid = 12;
        const SourceFile* other_file = workload->source_sampling_data.FindSourceFile(other_file_uuid);
        REQUIRE(other_file);
        REQUIRE_FALSE(other_file->source_lines_loaded);

        const uint32_t kernel_id = selection.GetSelectedKernel();
        KernelInfo* kernel = provider.ComputeModel().GetKernelInfoMutable(workload_id, kernel_id);
        REQUIRE(kernel);
        PcSamplingData& data = kernel->pc_sampling_data;
        REQUIRE(data.source_state == PcSamplingLayerState::kRead);
        REQUIRE_FALSE(data.source_files.empty());

        // Simulate a stale default in the view model. The controller still returns file 11.
        data.source_files.front() = *other_file;
        uint64_t completed_file = 0;
        rocprofvis_result_t result = kRocProfVisResultUnknownError;
        provider.SetFetchPcSamplingCallback(
            [&](const std::string&, PcSamplingLayer, uint32_t, uint64_t file_uuid,
                uint32_t, uint64_t, rocprofvis_result_t completion_result) {
                completed_file = file_uuid;
                result = completion_result;
            });

        REQUIRE(provider.FetchPcSampling(
            PcSamplingRequestParams(PcSamplingLayer::kSource, workload_id, kernel_id, 0, 0, 0)));
        REQUIRE(drain_requests([&] { provider.Update(); }));
        CHECK(completed_file == other_file_uuid);
        CHECK(result == kRocProfVisResultNotLoaded);
        CHECK(data.source_state == PcSamplingLayerState::kRead);
        CHECK(data.source_files_failed == std::vector<uint64_t>{other_file_uuid});
        CHECK_FALSE(other_file->source_lines_loaded);

        REQUIRE(provider.FetchPcSampling(PcSamplingRequestParams(
            PcSamplingLayer::kSource, workload_id, kernel_id, other_file_uuid, 0, 0)));
        REQUIRE(drain_requests([&] { provider.Update(); }));
        CHECK(completed_file == other_file_uuid);
        CHECK(result == kRocProfVisResultSuccess);
        CHECK(data.source_files_failed.empty());
        CHECK(other_file->source_lines_loaded);
        REQUIRE(other_file->source_lines.size() == 1);
        CHECK(other_file->source_lines.front().content == "other();");
    }
}

int
RunWorkloadSourceSamplingTest()
{
    Catch::Session session;
    return session.run();
}
