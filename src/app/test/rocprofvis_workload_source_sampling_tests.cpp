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

#ifdef ROCPROFVIS_ENABLE_AGENTIC_COMPUTE
#    include "agenticprofiling/rocprofvis_ai_tools.h"
#endif
#include "imgui.h"
#include "imgui_te_context.h"
#include "imgui_te_engine.h"
#include "implot.h"
#include "rocprofvis_controller_test_database.h"
#include "rocprofvis_settings_manager.h"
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
        CREATE TABLE compute_instruction_type_lookup(instruction_type_lookup_uuid INTEGER, text TEXT);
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

    const auto update_view = [&] {
        provider.Update();
        view.Update();
    };
    const auto load_initial_selection = [&] {
        // SelectWorkload would open the busiest kernel; these tests use the first.
        selection.Select(workload_id, kernels.front()->id);
        EventManager::GetInstance()->DispatchEvents();
        // The view has no subscriptions of its own; its pane forwards the selection.
        view.SetSelectedWorkload(selection.GetSelectedWorkload());
        view.SetSelectedKernel(selection.GetSelectedKernel());
        REQUIRE(provider.IsRequestPending(workload_request));
        view.Update();
        REQUIRE(drain_requests(update_view));
    };

    using SamplingLoadState   = SamplingStateRenderer::LoadState;
    using SourceSamplingScope = IsaDataBuilder::SourceSamplingScope;

    SECTION("Reading workload file metadata preserves previously cached source lines")
    {
        WorkloadSourceSamplingData& data =
            provider.ComputeModel().GetWorkloadMutable(workload_id)->source_sampling_data;
        // Exercise the metadata reader with an existing cache in a different order.
        data.source_files = {
            { 12, "other.cpp", {}, true },
            { 11, "old/shared.cpp", { { 101, 1, "shared();" } }, true },
        };
        REQUIRE_FALSE(data.source_files_loaded);

        const char* expected_shared_path = "old/shared.cpp";
        bool        expect_new_file      = false;
        bool        expect_metadata      = true;
        SECTION("The result includes updated paths and a new file")
        {
            database.Execute(
                "INSERT INTO compute_source_file VALUES(13, 1, 'new.cpp', '');");
            expected_shared_path = "shared.cpp";
            expect_new_file      = true;
        }
        SECTION("The result is empty")
        {
            database.Execute("DELETE FROM compute_source_file;");
        }
        SECTION("The metadata query fails")
        {
            database.Execute(
                "ALTER TABLE compute_source_file RENAME TO unavailable_source_file;");
            expect_metadata = false;
        }

        REQUIRE(provider.FetchWorkloadSourceSampling(workload_id));
        REQUIRE(drain_requests([&] { provider.Update(); }));
        CHECK(data.source_files_loaded == expect_metadata);
        REQUIRE(data.source_files.size() == (expect_new_file ? 3u : 2u));
        const SourceFile& other_file  = data.source_files[0];
        const SourceFile& shared_file = data.source_files[1];
        CHECK(other_file.source_file_uuid == 12);
        CHECK(other_file.source_lines_loaded);
        CHECK(other_file.source_lines.empty());
        CHECK(shared_file.source_file_uuid == 11);
        CHECK(shared_file.file_path == expected_shared_path);
        CHECK(shared_file.source_lines_loaded);
        REQUIRE(shared_file.source_lines.size() == 1);
        CHECK(shared_file.source_lines.front().content == "shared();");
        if(expect_new_file)
        {
            CHECK(data.source_files.back().source_file_uuid == 13);
            CHECK(data.source_files.back().file_path == "new.cpp");
        }
    }

    const uint32_t first_kernel_id = kernels.front()->id;
#ifdef ROCPROFVIS_ENABLE_AGENTIC_COMPUTE
    AssistantToolContext assistant_context;
    assistant_context.data_provider = &provider;
    assistant_context.is_compute    = true;
    const std::string assistant_args = "{\"workload_id\":" + std::to_string(workload_id) +
                                       ",\"kernel_id\":" + std::to_string(first_kernel_id) + "}";
    const auto read_kernel_samples = [&] {
        return StartAssistantTool(assistant_context, "kernel_pc_samples", assistant_args);
    };
    const auto check_kernel_report = [](const AssistantToolStartResult& result) {
        CHECK_FALSE(result.pending);
        CHECK(result.request_ids.empty());
        CHECK(result.content.find("samples_total: 100") != std::string::npos);
        CHECK(result.content.find("at=shared.cpp:1") != std::string::npos);
        CHECK(result.content.find("shared();") != std::string::npos);
    };

    SECTION("Ask Optiq fills the cold kernel source cache without fetching workload samples")
    {
        // Selecting a workload in the ISA View would start its own sampling request.
        REQUIRE(workload->source_sampling_data.state == PcSamplingLayerState::kNotRead);
        REQUIRE_FALSE(workload->source_sampling_data.source_files_loaded);
        const uint64_t kernel_requests[] = {
            DataProvider::FETCH_PC_SAMPLING_STALLS_REQUEST_ID,
            DataProvider::FETCH_PC_SAMPLING_ISA_REQUEST_ID,
            DataProvider::FETCH_PC_SAMPLING_SOURCE_REQUEST_ID,
        };
        for(uint64_t request : kernel_requests)
        {
            const AssistantToolStartResult result = read_kernel_samples();
            REQUIRE(result.pending);
            REQUIRE(result.request_ids == std::vector<uint64_t>{request});
            REQUIRE(provider.IsRequestPending(request));
            CHECK_FALSE(provider.IsRequestPending(workload_request));
            REQUIRE(drain_requests([&] { provider.Update(); }));
        }

        check_kernel_report(read_kernel_samples());
        CHECK_FALSE(provider.IsRequestPending(workload_request));
        CHECK(workload->source_sampling_data.state == PcSamplingLayerState::kNotRead);
        CHECK_FALSE(workload->source_sampling_data.prepared_sampling);
        CHECK(workload->source_sampling_data.source_files_loaded);
    }
#endif

    const auto fail_workload_sampling = [&] {
        REQUIRE(provider.FetchPcSampling(PcSamplingRequestParams(
            PcSamplingLayer::kStalls, workload_id, first_kernel_id, 0, 0, 0)));
        REQUIRE(drain_requests([&] { provider.Update(); }));
        REQUIRE(kernels.front()->pc_sampling_data.stalls_state ==
                    PcSamplingLayerState::kRead);

        // Only the workload still needs to query the sample-state table.
        database.Execute(
            "ALTER TABLE compute_pc_sample_state RENAME TO unavailable_sample_state;");
        load_initial_selection();

        REQUIRE(workload->source_sampling_data.state == PcSamplingLayerState::kFailed);
        REQUIRE_FALSE(workload->source_sampling_data.sample_states_loaded);
        REQUIRE(peer.SamplingLoaded());
        REQUIRE(peer.SourceLoaded());
    };

    SECTION("Kernel sampling stays visible when workload sample states fail")
    {
        fail_workload_sampling();
        CHECK(peer.SourceSamplingState() == SamplingLoadState::kReady);
        CHECK(source.ShownScope() == SourceSamplingScope::kKernel);
        REQUIRE(source.Lines().size() == 1);
        CHECK(source.Lines().front().sample_counts.total_count == 100);
        CHECK_FALSE(workload->source_sampling_data.prepared_sampling);
        CHECK(peer.PreparedWorkloadSampling() == nullptr);

        database.Execute(
            "ALTER TABLE unavailable_sample_state RENAME TO compute_pc_sample_state;");
#ifdef ROCPROFVIS_ENABLE_AGENTIC_COMPUTE
        check_kernel_report(read_kernel_samples());
        REQUIRE_FALSE(provider.IsRequestPending(workload_request));
        CHECK(workload->source_sampling_data.state == PcSamplingLayerState::kFailed);
#endif
        REQUIRE(provider.FetchWorkloadSourceSampling(workload_id));
#ifdef ROCPROFVIS_ENABLE_AGENTIC_COMPUTE
        check_kernel_report(read_kernel_samples());
        CHECK(provider.IsRequestPending(workload_request));
#endif
        REQUIRE(drain_requests(update_view));
        REQUIRE(workload->source_sampling_data.state == PcSamplingLayerState::kRead);
        REQUIRE(workload->source_sampling_data.prepared_sampling);
        CHECK(peer.PreparedWorkloadSampling() ==
              workload->source_sampling_data.prepared_sampling.get());
        CHECK(source.ShownScope() == SourceSamplingScope::kWorkload);
        REQUIRE(source.Lines().size() == 1);
        CHECK(source.Lines().front().sample_counts.total_count == 500);
        CHECK(source.Lines().front().stall_reasons.size() == 1);
    }

    SECTION("The empty source pane refreshes workload sampling")
    {
        constexpr uint64_t empty_file_uuid = 12;
        database.Execute("DELETE FROM compute_source_line WHERE source_file_uuid = 12;");
        fail_workload_sampling();
        REQUIRE(workload->source_sampling_data.FindSourceFile(empty_file_uuid));
        peer.SelectSourceFile(empty_file_uuid);
        REQUIRE(drain_requests(update_view));
        REQUIRE(peer.SourceLoaded());
        REQUIRE(source.SourceFileUuid() == empty_file_uuid);
        REQUIRE(source.Lines().empty());

        database.Execute(
            "ALTER TABLE unavailable_sample_state RENAME TO compute_pc_sample_state;");
        REQUIRE(provider.GetPendingRequestCount() == 0);

        ImGuiIO& io    = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1024.0f, 768.0f);
        io.Fonts->Build();
        const std::unique_ptr<ImPlotContext, decltype(&ImPlot::DestroyContext)>
                         plot_context(ImPlot::CreateContext(), &ImPlot::DestroyContext);
        SettingsManager& settings = SettingsManager::GetInstance();
        settings.ApplyUserSettings(settings.GetDefaultUserSettings());

        const std::unique_ptr<ImGuiTestEngine, decltype(&ImGuiTestEngine_DestroyContext)>
            engine(ImGuiTestEngine_CreateContext(), &ImGuiTestEngine_DestroyContext);
        ImGuiTestEngine_GetIO(engine.get()).ConfigSavedSettings = false;
        ImGuiTest* retry_test =
            IM_REGISTER_TEST(engine.get(), "isa", "empty_source_workload_retry");
        retry_test->UserData = &view;
        retry_test->GuiFunc  = [](ImGuiTestContext* ctx) {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
            ImGui::Begin("ISA View");
            static_cast<ComputeIsaView*>(ctx->Test->UserData)->Render();
            ImGui::End();
        };
        retry_test->TestFunc = [](ImGuiTestContext* ctx) {
            constexpr const char* REFETCH_LINK = "**/refetch";
            ctx->SetRef("ISA View");
            IM_CHECK(!ctx->ItemExists("**/Refresh"));
            ctx->ItemClick(REFETCH_LINK);
            IM_CHECK(!ctx->ItemExists(REFETCH_LINK));
        };

        ImGuiTestEngine_Start(engine.get(), context.get());
        ImGuiTestEngine_QueueTest(engine.get(), retry_test);
        constexpr int32_t FRAME_LIMIT = 120;
        for(int32_t frame = 0;
            frame < FRAME_LIMIT && !ImGuiTestEngine_IsTestQueueEmpty(engine.get());
            ++frame)
        {
            ImGui::NewFrame();
            ImGui::Render();
            ImGuiTestEngine_PostSwap(engine.get());
        }
        ImGuiTestEngine_Stop(engine.get());
        INFO(retry_test->Output.Log.GetText());
        REQUIRE(retry_test->Output.Status == ImGuiTestStatus_Success);
        REQUIRE(provider.IsRequestPending(workload_request));
        CHECK(provider.GetPendingRequestCount() == 1);

        REQUIRE(drain_requests(update_view));
        REQUIRE(workload->source_sampling_data.state == PcSamplingLayerState::kRead);
        REQUIRE(workload->source_sampling_data.source_line_sample_states.size() == 1);
        CHECK(workload->source_sampling_data.source_line_sample_states.front()
                  .total_count == 500);
        CHECK(peer.PreparedWorkloadSampling() == workload->source_sampling_data.prepared_sampling.get());
        CHECK(source.ShownScope() == SourceSamplingScope::kWorkload);
        CHECK(source.SourceFileUuid() == empty_file_uuid);
        CHECK(source.Lines().empty());
    }

    const auto load_healthy_selection = [&] {
        load_initial_selection();
        REQUIRE(workload->source_sampling_data.state == PcSamplingLayerState::kRead);
        REQUIRE(peer.SamplingLoaded());
        REQUIRE(peer.SourceLoaded());
        REQUIRE(source.Lines().size() == 1);
        CHECK(source.Lines().front().sample_counts.total_count == 500);
        CHECK(source.Lines().front().content == "shared();");
    };

    SECTION("Switching kernels reuses workload source sampling")
    {
        load_healthy_selection();
        const std::shared_ptr<const PreparedWorkloadSamplingData> prepared =
            workload->source_sampling_data.prepared_sampling;
        REQUIRE(prepared);
        CHECK(peer.PreparedWorkloadSampling() == prepared.get());

        // A query for workload state or file text would now see different data.
        database.Execute(R"sql(
            UPDATE compute_pc_sample_state SET total_count = 700 WHERE source_line_uuid = 101;
            UPDATE compute_source_line SET content = 'changed();' WHERE source_line_uuid = 101;
        )sql");
        REQUIRE(kernels[1]->pc_sampling_data.stalls_state == PcSamplingLayerState::kNotRead);
        selection.SelectKernel(kernels[1]->id);
        EventManager::GetInstance()->DispatchEvents();
        view.SetSelectedKernel(selection.GetSelectedKernel());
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
        CHECK(workload->source_sampling_data.prepared_sampling == prepared);
        CHECK(peer.PreparedWorkloadSampling() == prepared.get());
        REQUIRE(source.Lines().size() == 1);
        CHECK(source.Lines().front().sample_counts.total_count == 500);
        CHECK(source.Lines().front().content == "shared();");
    }

    SECTION("Workload sampling keeps its breakdown when a kernel stall query fails")
    {
        load_healthy_selection();

        // The workload has cached its stall reasons. The second kernel still needs them.
        database.Execute("ALTER TABLE compute_pc_sample_stall_reason RENAME TO unavailable_stalls;");
        selection.SelectKernel(kernels[1]->id);
        EventManager::GetInstance()->DispatchEvents();
        view.SetSelectedKernel(selection.GetSelectedKernel());
        REQUIRE(drain_requests(update_view));

        REQUIRE(kernels[1]->pc_sampling_data.stalls_state == PcSamplingLayerState::kFailed);
        REQUIRE(kernels[1]->pc_sampling_data.sample_states_loaded);
        REQUIRE_FALSE(kernels[1]->pc_sampling_data.stall_details_loaded);
        REQUIRE(peer.SourceLoaded());
        CHECK(peer.SourceSamplingState() == SamplingLoadState::kReady);
        CHECK(source.ShownScope() == SourceSamplingScope::kWorkload);
        REQUIRE(source.Lines().size() == 1);
        CHECK(source.Lines().front().sample_counts.total_count == 500);
        CHECK(source.Lines().front().stall_reasons.size() == 1);

#ifdef ROCPROFVIS_DEVELOPER_MODE
        peer.SetSourceScope(SourceSamplingScope::kKernel);
        CHECK(peer.SourceSamplingState() == SamplingLoadState::kTotalsOnly);
        CHECK(source.ShownScope() == SourceSamplingScope::kKernel);
        REQUIRE(source.Lines().size() == 1);
        CHECK(source.Lines().front().sample_counts.total_count == 100);

        peer.SetSourceScope(SourceSamplingScope::kWorkload);
        CHECK(peer.SourceSamplingState() == SamplingLoadState::kReady);
        CHECK(source.ShownScope() == SourceSamplingScope::kWorkload);
#endif
    }

    SECTION("Mismatched source lines report a retryable file failure")
    {
        load_healthy_selection();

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
