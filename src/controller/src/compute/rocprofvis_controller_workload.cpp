// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_controller_workload.h"
#include "rocprofvis_controller_kernel.h"
#include "rocprofvis_controller_roofline.h"
#include "rocprofvis_controller_reference.h"
#include "rocprofvis_controller_string_table.h"
#include "json.h"
#include <algorithm>

namespace RocProfVis
{
namespace Controller
{

typedef Reference<rocprofvis_controller_kernel_t, Kernel, kRPVControllerObjectTypeKernel> KernelRef;
typedef Reference<rocprofvis_controller_kernel_t, Roofline, kRPVControllerObjectTypeRoofline> RooflineRef;

Workload::Workload()
: Handle(__kRPVControllerWorkloadPropertiesFirst, __kRPVControllerWorkloadPropertiesLast)
, m_id(0)
, m_roofline(nullptr)
{}

Workload::~Workload()
{
    for(Kernel* kernel : m_kernels)
    {
        delete kernel;
    }
    if(m_roofline)
    {
        delete m_roofline;
    }
}

uint64_t Workload::GetId() const
{
    return m_id;
}

void Workload::RebuildKernelIndex()
{
    m_kernel_indices.clear();
    for(size_t index = 0; index < m_kernels.size(); ++index)
    {
        if(const Kernel* kernel = m_kernels[index])
        {
            m_kernel_indices.try_emplace(kernel->m_id, index);
        }
    }
}

WorkloadSourceSampling& Workload::GetSourceSampling()
{
    return m_source_sampling;
}

void Workload::CollectMetricUuids(uint32_t category_id, const std::optional<uint32_t>& table_id,
                                  const std::optional<uint32_t>& entry_id,
                                  std::set<uint64_t>&            uuids) const
{
    for(const MetricDefinition& metric : m_available_metrics)
    {
        if(metric.category_id == category_id &&
           (!table_id || metric.table_id == table_id.value()) &&
           (!entry_id || metric.entry_id == entry_id.value()))
        {
            uuids.insert(metric.uuid);
        }
    }
}

rocprofvis_controller_object_type_t Workload::GetType(void) 
{
    return kRPVControllerObjectTypeWorkload;
}

rocprofvis_result_t Workload::GetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t* value) 
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(value)
    {
        switch(property)
        {
            case kRPVControllerCommonMemoryUsageInclusive:
            {
                uint64_t size = 0;
                for(Kernel* kernel : m_kernels)
                {
                    size += kernel->GetUInt64(kRPVControllerCommonMemoryUsageInclusive, 0, &size);
                }
                size += sizeof(Workload);
                *value = size;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerCommonMemoryUsageExclusive:
            {
                *value = sizeof(Workload);
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerWorkloadId:
            {
                *value = GetId();
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerWorkloadSystemInfoNumEntries:
            {
                *value = m_system_info.keys.size();
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerWorkloadConfigurationNumEntries:
            {
                *value = m_profiling_config.keys.size();
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerWorkloadNumAvailableMetrics:
            {
                *value = m_available_metrics.size();
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerWorkloadAvailableMetricCategoryIdIndexed:
            {
                if(index < m_available_metrics.size())
                {
                    *value = m_available_metrics[index].category_id;
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadAvailableMetricTableIdIndexed:
            {
                if(index < m_available_metrics.size())
                {
                    *value = m_available_metrics[index].table_id;
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadAvailableMetricEntryIdIndexed:
            {
                if(index < m_available_metrics.size())
                {
                    *value = m_available_metrics[index].entry_id;
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadAvailableMetricUuidIndexed:
            {
                if(index < m_available_metrics.size())
                {
                    *value = m_available_metrics[index].uuid;
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadNumMetricValueNames:
            {
                *value = m_metric_value_names.size();
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerWorkloadMetricValueNameCategoryIdIndexed:
            {
                if(index < m_metric_value_names.size())
                {
                    *value = m_metric_value_names[index].category_id;
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadMetricValueNameTableIdIndexed:
            {
                if(index < m_metric_value_names.size())
                {
                    *value = m_metric_value_names[index].table_id;
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadNumKernels:
            {
                *value = m_kernels.size();
                result = kRocProfVisResultSuccess;
                break;
            }
            default:
            {
                result = UnhandledProperty(property);
                break;
            }
        }
    }
    return result;
}

rocprofvis_result_t Workload::GetString(rocprofvis_property_t property, uint64_t index, char* value, uint32_t* length)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(length)
    {
        switch(property)
        {
            case kRPVControllerWorkloadName:
            {
                result = GetStdStringImpl(value, length, m_name);
                break;
            }
            case kRPVControllerWorkloadMemoryChartLayout:
            {
                result = GetStdStringImpl(value, length, m_memory_chart_layout);
                break;
            }
            case kRPVControllerWorkloadSystemInfoEntryNameIndexed:
            {
                if(index < m_system_info.keys.size())
                {
                    result = GetStdStringImpl(value, length, m_system_info.keys[index]);
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadSystemInfoEntryValueIndexed:
            {
                if(index < m_system_info.values.size())
                {
                    result = GetStdStringImpl(value, length, m_system_info.values[index]);
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadConfigurationEntryNameIndexed:
            {
                if(index < m_profiling_config.keys.size())
                {
                    result = GetStdStringImpl(value, length, m_profiling_config.keys[index]);
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadConfigurationEntryValueIndexed:
            {
                if(index < m_profiling_config.values.size())
                {
                    result = GetStdStringImpl(value, length, m_profiling_config.values[index]);
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadAvailableMetricCategoryNameIndexed:
            {
                if(index < m_available_metrics.size())
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_available_metrics[index].category_name_idx));
                else
                    result = kRocProfVisResultOutOfRange;
                break;
            }
            case kRPVControllerWorkloadAvailableMetricTableNameIndexed:
            {
                if(index < m_available_metrics.size())
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_available_metrics[index].table_name_idx));
                else
                    result = kRocProfVisResultOutOfRange;
                break;
            }
            case kRPVControllerWorkloadAvailableMetricNameIndexed:
            {
                if(index < m_available_metrics.size())
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_available_metrics[index].name_idx));
                else
                    result = kRocProfVisResultOutOfRange;
                break;
            }
            case kRPVControllerWorkloadAvailableMetricIdIndexed:
            {
                if(index < m_available_metrics.size())
                {
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_available_metrics[index].id_idx));
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadAvailableMetricLibraryIdIndexed:
            {
                if(index < m_available_metrics.size())
                {
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_available_metrics[index].library_id_idx));
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadAvailableMetricDescriptionIndexed:
            {
                if(index < m_available_metrics.size())
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_available_metrics[index].description_idx));
                else
                    result = kRocProfVisResultOutOfRange;
                break;
            }
            case kRPVControllerWorkloadAvailableMetricUnitIndexed:
            {
                if(index < m_available_metrics.size())
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_available_metrics[index].unit_idx));
                else
                    result = kRocProfVisResultOutOfRange;
                break;
            }
            case kRPVControllerWorkloadMetricValueNameStringIndexed:
            {
                if(index < m_metric_value_names.size())
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_metric_value_names[index].value_name_idx));
                else
                    result = kRocProfVisResultOutOfRange;
                break;
            }
            default:
            {
                result = UnhandledProperty(property);
                break;
            }
        }
    }
    return result;
}

rocprofvis_result_t Workload::GetObject(rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t** value) 
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(value)
    {
        switch(property)
        {
            case kRPVControllerWorkloadKernelIndexed:
            {
                if(index < m_kernels.size())
                {
                    *value = (rocprofvis_handle_t*)m_kernels[index];
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadKernelById:
            {
                const auto entry = m_kernel_indices.find(index);
                if(entry != m_kernel_indices.end())
                {
                    *value = reinterpret_cast<rocprofvis_handle_t*>(m_kernels[entry->second]);
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerWorkloadRoofline:
            {
                *value = (rocprofvis_handle_t*)m_roofline;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerWorkloadSourceSampling:
            {
                *value = reinterpret_cast<rocprofvis_handle_t*>(&GetSourceSampling());
                result = kRocProfVisResultSuccess;
                break;
            }
            default:
            {
                result = UnhandledProperty(property);
                break;
            }
        }
    }
    return result;
}

rocprofvis_result_t Workload::SetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(property)
    {
        case kRPVControllerWorkloadId:
        {
            m_id = (uint32_t)value;
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerWorkloadSystemInfoNumEntries:
        {
            m_system_info.keys.resize(value);
            m_system_info.values.resize(value);
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerWorkloadConfigurationNumEntries:
        {
            m_profiling_config.keys.resize(value);
            m_profiling_config.values.resize(value);
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerWorkloadNumAvailableMetrics:
        {
            m_available_metrics.resize(value);
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerWorkloadAvailableMetricCategoryIdIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].category_id = (uint32_t)value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricTableIdIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].table_id = (uint32_t)value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricEntryIdIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].entry_id = (uint32_t)value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricUuidIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].uuid = value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadNumMetricValueNames:
        {
            m_metric_value_names.resize(value);
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerWorkloadMetricValueNameCategoryIdIndexed:
        {
            if(index < m_metric_value_names.size())
            {
                m_metric_value_names[index].category_id = (uint32_t)value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadMetricValueNameTableIdIndexed:
        {
            if(index < m_metric_value_names.size())
            {
                m_metric_value_names[index].table_id = (uint32_t)value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadNumKernels:
        {
            const size_t previous_count = m_kernels.size();
            for(uint64_t removed = value; removed < previous_count; ++removed)
            {
                if(Kernel* kernel = m_kernels[removed])
                {
                    kernel->m_workload = nullptr;
                }
            }
            m_kernels.resize(value);
            if(value < previous_count)
            {
                RebuildKernelIndex();
            }
            else if(value > previous_count)
            {
                m_kernel_indices.reserve(m_kernels.size());
            }
            result = kRocProfVisResultSuccess;
            break;
        }
        default:
        {
            result = UnhandledProperty(property);
            break;
        }
    }
    return result;
}

rocprofvis_result_t Workload::SetObject(rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t* value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(property)
    {
        case kRPVControllerWorkloadKernelIndexed:
        {
            if(m_kernels.size() > index)
            {
                KernelRef ref(value);
                if(ref.IsValid())
                {
                    const size_t kernel_index = static_cast<size_t>(index);
                    Kernel* kernel = ref.Get();
                    Kernel* previous = m_kernels[kernel_index];
                    m_kernels[kernel_index] = kernel;
                    kernel->m_workload = this;
                    if(previous && previous != kernel)
                    {
                        previous->m_workload = nullptr;
                        RebuildKernelIndex();
                    }
                    else
                    {
                        // Duplicate IDs resolve to the first kernel in workload order.
                        const auto entry = m_kernel_indices.try_emplace(kernel->m_id, kernel_index).first;
                        entry->second = std::min(entry->second, kernel_index);
                    }
                    result = kRocProfVisResultSuccess;
                }
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadRoofline:
        {
            RooflineRef ref(value);
            if(ref.IsValid())
            {
                // delete previous roofline (work load only owns one roofline at a time)
                if(m_roofline)
                {
                    delete m_roofline;
                }                
                m_roofline = ref.Get();
                result = kRocProfVisResultSuccess;
            }
            break;
        }
        default:
        {
            result = UnhandledProperty(property);
            break;
        }
    }
    return result;
}

rocprofvis_result_t Workload::SetString(rocprofvis_property_t property, uint64_t index, char const* value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(property)
    {
        case kRPVControllerWorkloadName:
        {
            m_name = value;
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerWorkloadMemoryChartLayout:
        {
            m_memory_chart_layout = value;
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerWorkloadSystemInfoEntryNameIndexed:
        {
            if(index < m_system_info.keys.size())
            {
                m_system_info.keys[index] = value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadSystemInfoEntryValueIndexed:
        {
            if(index < m_system_info.values.size())
            {
                m_system_info.values[index] = value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadConfigurationEntryNameIndexed:
        {
            if(index < m_profiling_config.keys.size())
            {
                m_profiling_config.keys[index] = value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadConfigurationEntryValueIndexed:
        {
            if(index < m_profiling_config.values.size())
            {
                m_profiling_config.values[index] = value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricCategoryNameIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].category_name_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricTableNameIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].table_name_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricNameIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].name_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricIdIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].id_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricLibraryIdIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].library_id_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricDescriptionIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].description_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadAvailableMetricUnitIndexed:
        {
            if(index < m_available_metrics.size())
            {
                m_available_metrics[index].unit_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerWorkloadMetricValueNameStringIndexed:
        {
            if(index < m_metric_value_names.size())
            {
                m_metric_value_names[index].value_name_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        default:
        {
            result = UnhandledProperty(property);
            break;
        }
    }
    return result;
}

bool Workload::QueryToPropertyEnum(rocprofvis_db_compute_column_enum_t in, rocprofvis_property_t& property, rocprofvis_controller_primitive_type_t& type) const
{
    bool valid = true;
    switch(in)
    {
        case kRPVComputeColumnWorkloadId:
        {
            property = kRPVControllerWorkloadId;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnWorkloadName:
        {
            property = kRPVControllerWorkloadName;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnMetricId:
        {
            property = kRPVControllerWorkloadAvailableMetricIdIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnMetricLibraryId:
        {
            property = kRPVControllerWorkloadAvailableMetricLibraryIdIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnMetricUuid:
        {
            property = kRPVControllerWorkloadAvailableMetricUuidIndexed;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnMetricTableName:
        {
            property = kRPVControllerWorkloadAvailableMetricCategoryNameIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnMetricSubTableName:
        {
            property = kRPVControllerWorkloadAvailableMetricTableNameIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnMetricName:
        {
            property = kRPVControllerWorkloadAvailableMetricNameIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnMetricDescription:
        {
            property = kRPVControllerWorkloadAvailableMetricDescriptionIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnMetricUnit:
        {
            property = kRPVControllerWorkloadAvailableMetricUnitIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        default:
        {
            valid = false;
            break;
        }
    }
    return valid;
}

}
}
