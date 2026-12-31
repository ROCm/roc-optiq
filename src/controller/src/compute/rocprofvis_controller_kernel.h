// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_handle.h"
#include "rocprofvis_c_interface_types.h"
#include "rocprofvis_controller_pc_sampling.h"
#include <string>

namespace RocProfVis
{
namespace Controller
{

class Workload;

class Kernel : public Handle
{
public:
    Kernel();

    virtual ~Kernel();

    rocprofvis_controller_object_type_t GetType(void) final;

    rocprofvis_result_t GetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t* value) final;
    rocprofvis_result_t GetString(rocprofvis_property_t property, uint64_t index, char* value, uint32_t* length) final;
    rocprofvis_result_t GetObject(rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t** value) final;

    rocprofvis_result_t SetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t value) final;
    rocprofvis_result_t SetString(rocprofvis_property_t property, uint64_t index, char const* value) final;

    bool QueryToPropertyEnum(rocprofvis_db_compute_column_enum_t in, rocprofvis_property_t& property, rocprofvis_controller_primitive_type_t& type) const;

private:
    friend class Workload;

    Workload* m_workload = nullptr;
    uint32_t m_id;
    std::string m_name;
    uint64_t m_invocation_count;
    uint64_t m_duration_total;
    uint64_t m_duration_min;
    uint64_t m_duration_max;
    uint64_t m_duration_median;
    uint64_t m_duration_mean;
    bool m_has_isa_lines;
    PcSampling m_pc_sampling_data;
};

}
}
