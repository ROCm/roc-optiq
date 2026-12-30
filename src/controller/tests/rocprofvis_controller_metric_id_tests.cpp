// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "compute/rocprofvis_controller_metric_handles.h"
#include "rocprofvis_controller.h"
#include "rocprofvis_controller_test_database.h"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using RocProfVis::Controller::MetricHandleAssigner;

TEST_CASE("Metric handles follow table names, not ids", "[metric-id]")
{
    MetricHandleAssigner assigner;
    assigner.BeginWorkload();
    const MetricHandleAssigner::Handles first =
        assigner.Assign("Compute", "Mix", "compute.salu", "SALU");
    CHECK(first.category_id == 1);
    CHECK(first.table_id == 1);
    CHECK(first.entry_id == 1);
    CHECK(first.table_name == "Mix");

    // Metrics of one id are told apart by name.
    const MetricHandleAssigner::Handles channel_0 =
        assigner.Assign("Compute", "Channels", "l2.requests", "Channel 0");
    const MetricHandleAssigner::Handles channel_1 =
        assigner.Assign("Compute", "Channels", "l2.requests", "Channel 1");
    CHECK(channel_0.table_id == 2);
    CHECK(channel_1.table_id == 2);
    CHECK(channel_0.entry_id != channel_1.entry_id);

    // A name again: another table that happens to have the same name.
    const MetricHandleAssigner::Handles repeated =
        assigner.Assign("Compute", "Channels", "18.4.0", "Channel 0");
    CHECK(repeated.category_id == 1);
    CHECK(repeated.table_id == 3);
    CHECK(repeated.table_name == "Channels (2)");

    // Same metric, another workload: same handles.
    assigner.BeginWorkload();
    const MetricHandleAssigner::Handles again =
        assigner.Assign("Compute", "Channels", "l2.requests", "Channel 1");
    CHECK(again.table_id == channel_1.table_id);
    CHECK(again.entry_id == channel_1.entry_id);
    CHECK(again.table_name == "Channels");
}

// A trace's first workload, opened from a private copy of the compute sample.
struct MetricIdFixture
{
    struct Metric
    {
        uint64_t    category_id = 0;
        uint64_t    table_id    = 0;
        uint64_t    entry_id    = 0;
        uint64_t    uuid        = 0;
        std::string name;
        std::string table_name;
        std::string metric_id;
        std::string library_id;
    };
    // Metric uuid and value name.
    typedef std::map<std::pair<uint64_t, std::string>, double> Values;

    RocProfVis::Controller::Test::TemporaryDatabase database;
    std::unique_ptr<rocprofvis_controller_t, decltype(&rocprofvis_controller_free)>
                         controller{ nullptr, &rocprofvis_controller_free };
    rocprofvis_handle_t* workload = nullptr;
    std::vector<Metric>  metrics;

    ~MetricIdFixture() { controller.reset(); }

    static uint64_t GetUInt64(rocprofvis_handle_t* handle, rocprofvis_property_t property,
                              uint64_t index = 0)
    {
        uint64_t value = 0;
        REQUIRE(rocprofvis_controller_get_uint64(handle, property, index, &value) ==
                kRocProfVisResultSuccess);
        return value;
    }

    static std::string GetString(rocprofvis_handle_t*  handle,
                                 rocprofvis_property_t property, uint64_t index)
    {
        uint32_t length = 0;
        REQUIRE(rocprofvis_controller_get_string(handle, property, index, nullptr,
                                                 &length) == kRocProfVisResultSuccess);
        std::string value(length, '\0');
        if(length > 0)
        {
            REQUIRE(rocprofvis_controller_get_string(handle, property, index, &value[0],
                                                     &length) == kRocProfVisResultSuccess);
        }
        return value;
    }

    static void Wait(rocprofvis_controller_future_t* future)
    {
        constexpr float TIMEOUT_SECONDS = 60.0f;
        REQUIRE(rocprofvis_controller_future_wait(future, TIMEOUT_SECONDS) ==
                kRocProfVisResultSuccess);
        REQUIRE(GetUInt64(future, kRPVControllerFutureResult) == kRocProfVisResultSuccess);
    }

    void Open(const std::string& schema_changes)
    {
        database.Copy(std::filesystem::path(ROCPROFVIS_TEST_SOURCE_DIR) / "sample" /
                          "rocprof_compute_23ed6f36.db",
                      "roc-optiq-metric-id-");
        if(!schema_changes.empty())
        {
            database.Execute(schema_changes);
        }
        controller.reset(
            rocprofvis_controller_alloc(database.Path().string().c_str(), nullptr));
        REQUIRE(controller);
        std::unique_ptr<rocprofvis_controller_future_t,
                        decltype(&rocprofvis_controller_future_free)>
            future(rocprofvis_controller_future_alloc(), &rocprofvis_controller_future_free);
        REQUIRE(rocprofvis_controller_load_async(controller.get(), future.get()) ==
                kRocProfVisResultSuccess);
        Wait(future.get());
        REQUIRE(rocprofvis_controller_get_object(controller.get(),
                                                 kRPVControllerWorkloadIndexed, 0,
                                                 &workload) == kRocProfVisResultSuccess);

        const uint64_t count = GetUInt64(workload, kRPVControllerWorkloadNumAvailableMetrics);
        for(uint64_t i = 0; i < count; ++i)
        {
            Metric metric;
            metric.category_id =
                GetUInt64(workload, kRPVControllerWorkloadAvailableMetricCategoryIdIndexed, i);
            metric.table_id =
                GetUInt64(workload, kRPVControllerWorkloadAvailableMetricTableIdIndexed, i);
            metric.entry_id =
                GetUInt64(workload, kRPVControllerWorkloadAvailableMetricEntryIdIndexed, i);
            metric.uuid =
                GetUInt64(workload, kRPVControllerWorkloadAvailableMetricUuidIndexed, i);
            metric.name =
                GetString(workload, kRPVControllerWorkloadAvailableMetricNameIndexed, i);
            metric.table_name =
                GetString(workload, kRPVControllerWorkloadAvailableMetricTableNameIndexed, i);
            metric.metric_id =
                GetString(workload, kRPVControllerWorkloadAvailableMetricIdIndexed, i);
            metric.library_id =
                GetString(workload, kRPVControllerWorkloadAvailableMetricLibraryIdIndexed, i);
            metrics.push_back(std::move(metric));
        }
        REQUIRE_FALSE(metrics.empty());
    }

    // The first kernel's values of `metric`'s whole table, or of just the metric.
    Values Fetch(const Metric& metric, bool whole_table)
    {
        rocprofvis_handle_t* kernel = nullptr;
        REQUIRE(rocprofvis_controller_get_object(workload,
                                                 kRPVControllerWorkloadKernelIndexed, 0,
                                                 &kernel) == kRocProfVisResultSuccess);
        std::unique_ptr<rocprofvis_controller_arguments_t,
                        decltype(&rocprofvis_controller_arguments_free)>
            args(rocprofvis_controller_arguments_alloc(),
                 &rocprofvis_controller_arguments_free);
        auto set = [&args](rocprofvis_property_t property, uint64_t value) {
            REQUIRE(rocprofvis_controller_set_uint64(args.get(), property, 0, value) ==
                    kRocProfVisResultSuccess);
        };
        set(kRPVControllerMetricArgsNumKernels, 1);
        set(kRPVControllerMetricArgsKernelIdIndexed, GetUInt64(kernel, kRPVControllerKernelId));
        set(kRPVControllerMetricArgsNumMetrics, 1);
        set(kRPVControllerMetricArgsMetricCategoryIdIndexed, metric.category_id);
        set(kRPVControllerMetricArgsMetricTableIdIndexed, metric.table_id);
        if(!whole_table)
        {
            set(kRPVControllerMetricArgsMetricEntryIdIndexed, metric.entry_id);
        }
        set(kRPVControllerMetricArgsWorkloadId, GetUInt64(workload, kRPVControllerWorkloadId));

        std::unique_ptr<rocprofvis_controller_metrics_container_t,
                        decltype(&rocprofvis_controller_metrics_container_free)>
            output(rocprofvis_controller_metrics_container_alloc(),
                   &rocprofvis_controller_metrics_container_free);
        std::unique_ptr<rocprofvis_controller_future_t,
                        decltype(&rocprofvis_controller_future_free)>
            future(rocprofvis_controller_future_alloc(), &rocprofvis_controller_future_free);
        REQUIRE(rocprofvis_controller_metric_fetch_async(controller.get(), args.get(),
                                                         future.get(), output.get()) ==
                kRocProfVisResultSuccess);
        Wait(future.get());

        Values         values;
        const uint64_t count =
            GetUInt64(output.get(), kRPVControllerMetricsContainerNumMetrics);
        for(uint64_t i = 0; i < count; ++i)
        {
            double value = 0.0;
            REQUIRE(rocprofvis_controller_get_double(
                        output.get(), kRPVControllerMetricsContainerMetricValueValueIndexed,
                        i, &value) == kRocProfVisResultSuccess);
            values[{ GetUInt64(output.get(), kRPVControllerMetricsContainerMetricUuidIndexed,
                               i),
                     GetString(output.get(),
                               kRPVControllerMetricsContainerMetricValueNameIndexed, i) }] =
                value;
        }
        return values;
    }
};

TEST_CASE("Any form of metric id loads the same metrics", "[metric-id]")
{
    MetricIdFixture positional;
    positional.Open("");
    for(const MetricIdFixture::Metric& metric : positional.metrics)
    {
        CHECK_FALSE(metric.metric_id.empty());
        CHECK(metric.library_id.empty());
    }

    MetricIdFixture library;
    std::string     expected_library_prefix;
    SECTION("Positional ids with library ids beside them")
    {
        library.Open("ALTER TABLE compute_metric_definition "
                     "ADD COLUMN metric_library_id VARCHAR;"
                     "UPDATE compute_metric_definition "
                     "SET metric_library_id = 'block.metric_' || (metric_uuid / 2);");
        expected_library_prefix = "block.metric_";
        CHECK(library.metrics.front().metric_id == positional.metrics.front().metric_id);
    }
    SECTION("Library ids in place of positional ones, shared by several metrics")
    {
        library.Open("UPDATE compute_metric_definition "
                     "SET metric_id = 'block.metric_' || (metric_uuid / 2);");
        CHECK(library.metrics.front().metric_id.rfind("block.metric_", 0) == 0);
    }
    SECTION("Ids without a dot")
    {
        library.Open("UPDATE compute_metric_definition SET metric_id = 'm' || metric_uuid;");
        CHECK(library.metrics.front().metric_id.find('.') == std::string::npos);
    }

    REQUIRE(library.metrics.size() == positional.metrics.size());
    std::set<std::tuple<uint64_t, uint64_t, uint64_t>> handles;
    for(size_t i = 0; i < positional.metrics.size(); ++i)
    {
        const MetricIdFixture::Metric& expected = positional.metrics[i];
        const MetricIdFixture::Metric& actual   = library.metrics[i];
        CAPTURE(i, expected.metric_id, actual.metric_id);
        CHECK(actual.uuid == expected.uuid);
        CHECK(actual.name == expected.name);
        CHECK(actual.table_name == expected.table_name);
        CHECK(actual.category_id == expected.category_id);
        CHECK(actual.table_id == expected.table_id);
        CHECK(actual.entry_id == expected.entry_id);
        CHECK(actual.library_id.rfind(expected_library_prefix, 0) == 0);
        CHECK(handles.insert({ actual.category_id, actual.table_id, actual.entry_id }).second);
    }

    // Each table's values, and one metric's alone.
    std::set<std::pair<uint64_t, uint64_t>> fetched;
    size_t                                  value_count = 0;
    for(size_t i = 0; i < positional.metrics.size(); ++i)
    {
        const MetricIdFixture::Metric& metric = positional.metrics[i];
        if(!fetched.insert({ metric.category_id, metric.table_id }).second)
        {
            continue;
        }
        CAPTURE(metric.table_name);
        const MetricIdFixture::Values expected = positional.Fetch(metric, true);
        CHECK(library.Fetch(library.metrics[i], true) == expected);
        value_count += expected.size();

        const MetricIdFixture::Values one = library.Fetch(library.metrics[i], false);
        CHECK(one == positional.Fetch(metric, false));
        for(const std::pair<const std::pair<uint64_t, std::string>, double>& value : one)
        {
            CHECK(value.first.first == metric.uuid);
        }
    }
    CHECK(value_count > 0);
}
