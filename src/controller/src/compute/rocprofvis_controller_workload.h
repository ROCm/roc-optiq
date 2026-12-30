// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "rocprofvis_c_interface_types.h"
#include "rocprofvis_controller_handle.h"
#include "rocprofvis_controller_pc_sampling.h"

namespace RocProfVis
{
namespace Controller
{

class Kernel;
class Roofline;

class Workload : public Handle
{
public:
    Workload();

    virtual ~Workload();

    uint64_t GetId() const;
    WorkloadSourceSampling& GetSourceSampling();
    // Adds the uuids of the metrics in a category, or only those in one of its
    // tables, or only that table's entry.
    void CollectMetricUuids(uint32_t category_id, const std::optional<uint32_t>& table_id,
                            const std::optional<uint32_t>& entry_id,
                            std::set<uint64_t>&            uuids) const;

    rocprofvis_controller_object_type_t GetType(void) final;

    rocprofvis_result_t GetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t* value) final;
    rocprofvis_result_t GetString(rocprofvis_property_t property, uint64_t index, char* value, uint32_t* length) final;
    rocprofvis_result_t GetObject(rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t** value) final;

    rocprofvis_result_t SetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t value) final;
    rocprofvis_result_t SetObject(rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t* value) final;
    rocprofvis_result_t SetString(rocprofvis_property_t property, uint64_t index, char const* value) final;

    bool QueryToPropertyEnum(rocprofvis_db_compute_column_enum_t in, rocprofvis_property_t& property, rocprofvis_controller_primitive_type_t& type) const;

private:
    friend class Kernel;

    void RebuildKernelIndex();

    struct JsonData {
        // Vector to preserve order
        std::vector<std::string> keys;
        std::vector<std::string> values;
    };
    struct MetricDefinition {
        uint64_t uuid = 0;
        size_t id_idx = 0;
        size_t library_id_idx = 0;
        uint32_t category_id = 0;
        uint32_t table_id = 0;
        uint32_t entry_id = 0;
        size_t category_name_idx = 0;
        size_t table_name_idx = 0;
        size_t name_idx = 0;
        size_t description_idx = 0;
        size_t unit_idx = 0;
    };
    struct MetricValueName {
        uint32_t category_id;
        uint32_t table_id;
        size_t   value_name_idx;
    };

    uint32_t m_id;
    std::string m_name;
    std::string m_sub_name;
    JsonData m_system_info;
    JsonData m_profiling_config;
    std::string m_memory_chart_layout;
    std::vector<MetricDefinition> m_available_metrics;
    std::vector<MetricValueName>  m_metric_value_names;
    std::vector<Kernel*> m_kernels;
    std::unordered_map<uint64_t, size_t> m_kernel_indices;
    WorkloadSourceSampling m_source_sampling;
    Roofline* m_roofline;
};

}
}
