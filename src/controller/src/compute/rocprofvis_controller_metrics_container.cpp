// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_controller_metrics_container.h"
#include "rocprofvis_controller_string_table.h"

namespace RocProfVis
{
namespace Controller
{

MetricsContainer::MetricsContainer() 
: Handle(__kRPVControllerMetricsContainerPropertiesFirst, __kRPVControllerMetricsContainerPropertiesLast)
{}

MetricsContainer::~MetricsContainer() 
{}

rocprofvis_controller_object_type_t MetricsContainer::GetType(void) 
{
    return kRPVControllerObjectTypeMetricsContainer;
}

rocprofvis_result_t MetricsContainer::GetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t* value) 
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(value)
    {
        switch(property)
        {
            case kRPVControllerCommonMemoryUsageInclusive:
            case kRPVControllerCommonMemoryUsageExclusive:
            {
                *value = sizeof(MetricsContainer);
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerMetricsContainerNumMetrics:
            {
                *value = m_container.size();
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerMetricsContainerMetricUuidIndexed:
            {
                if(index < m_container.size())
                {
                    *value = m_container[index].uuid;
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerMetricsContainerMetricSourceTypeIndexed:
            {
                if(index < m_container.size())
                {
                    *value = m_container[index].source_type;
                    result = kRocProfVisResultSuccess;
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerMetricsContainerWorkloadIdIndexed:
            {
                if(index < m_container.size())
                {
                    if(m_container[index].source_type == kRPVControllerMetricSourceTypeWorkload)
                    {
                        *value = m_container[index].source_id;
                        result = kRocProfVisResultSuccess;
                    }
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVControllerMetricsContainerKernelIdIndexed:
            {
                if(index < m_container.size())
                {
                    if(m_container[index].source_type == kRPVControllerMetricSourceTypeKernel)
                    {
                        *value = m_container[index].source_id;
                        result = kRocProfVisResultSuccess;
                    }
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
    }
    return result;
}

rocprofvis_result_t MetricsContainer::GetDouble(rocprofvis_property_t property, uint64_t index, double* value) 
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(value)
    {
        switch(property)
        {
            case kRPVControllerMetricsContainerMetricValueValueIndexed:
            {
                if(index < m_container.size())
                {
                    *value = m_container[index].value;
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
    }
    return result;
}

rocprofvis_result_t MetricsContainer::GetString(rocprofvis_property_t property, uint64_t index, char* value, uint32_t* length)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(length)
    {
        switch(property)
        {
            case kRPVControllerMetricsContainerMetricIdIndexed:
            {
                if(index < m_container.size())
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_container[index].id_idx));
                else
                    result = kRocProfVisResultOutOfRange;
                break;
            }
            case kRPVControllerMetricsContainerMetricNameIndexed:
            {
                if(index < m_container.size())
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_container[index].name_idx));
                else
                    result = kRocProfVisResultOutOfRange;
                break;
            }
            case kRPVControllerMetricsContainerMetricValueNameIndexed:
            {
                if(index < m_container.size())
                    result = GetStdStringImpl(value, length, StringTable::Get().GetString(m_container[index].value_name_idx));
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

rocprofvis_result_t MetricsContainer::SetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(property)
    {
        case kRPVControllerMetricsContainerNumMetrics:
        {
            m_container.resize(value);
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerMetricsContainerMetricUuidIndexed:
        {
            if(index < m_container.size())
            {
                m_container[index].uuid = value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerMetricsContainerWorkloadIdIndexed:
        {
            if(index < m_container.size())
            {
                m_container[index].source_type = kRPVControllerMetricSourceTypeWorkload;
                m_container[index].source_id = (uint32_t) value;
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerMetricsContainerKernelIdIndexed:
        {
            if(index < m_container.size())
            {
                m_container[index].source_type = kRPVControllerMetricSourceTypeKernel;
                m_container[index].source_id = (uint32_t) value;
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

rocprofvis_result_t MetricsContainer::SetDouble(rocprofvis_property_t property, uint64_t index, double value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(property)
    {
        case kRPVControllerMetricsContainerMetricValueValueIndexed:
        {
            if(index < m_container.size())
            {
                m_container[index].value = value;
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
rocprofvis_result_t MetricsContainer::SetString(rocprofvis_property_t property, uint64_t index, char const* value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(property)
    {
        case kRPVControllerMetricsContainerMetricIdIndexed:
        {
            if(index < m_container.size())
            {
                m_container[index].id_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerMetricsContainerMetricNameIndexed:
        {
            if(index < m_container.size())
            {
                m_container[index].name_idx = StringTable::Get().AddString(value);
                result = kRocProfVisResultSuccess;
            }
            else
            {
                result = kRocProfVisResultOutOfRange;
            }
            break;
        }
        case kRPVControllerMetricsContainerMetricValueNameIndexed:
        {
            if(index < m_container.size())
            {
                m_container[index].value_name_idx = StringTable::Get().AddString(value);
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

bool MetricsContainer::QueryToPropertyEnum(rocprofvis_db_compute_column_enum_t in, rocprofvis_property_t& property, rocprofvis_controller_primitive_type_t& type) const
{
    bool valid = true;
    switch(in)
    {
        case kRPVComputeColumnMetricId:
        {
            property = kRPVControllerMetricsContainerMetricIdIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnMetricUuid:
        {
            property = kRPVControllerMetricsContainerMetricUuidIndexed;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnMetricName:
        {
            property = kRPVControllerMetricsContainerMetricNameIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnWorkloadId:
        {
            property = kRPVControllerMetricsContainerWorkloadIdIndexed;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnKernelUUID:
        {
            property = kRPVControllerMetricsContainerKernelIdIndexed;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnMetricValueName:
        {
            property = kRPVControllerMetricsContainerMetricValueNameIndexed;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnMetricValue:
        {
            property = kRPVControllerMetricsContainerMetricValueValueIndexed;
            type = kRPVControllerPrimitiveTypeDouble;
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

}  // namespace Controller
}
