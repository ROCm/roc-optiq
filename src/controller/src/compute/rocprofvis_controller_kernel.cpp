// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_controller_kernel.h"
#include "rocprofvis_controller_workload.h"

namespace RocProfVis
{
namespace Controller
{

Kernel::Kernel()
: Handle(__kRPVControllerKernelPropertiesFirst, __kRPVControllerKernelPropertiesLast) 
, m_id(0)
, m_invocation_count(0)
, m_duration_total(0)
, m_duration_min(0)
, m_duration_max(0)
, m_duration_median(0)
, m_duration_mean(0)
, m_has_isa_lines(false)
{}

Kernel::~Kernel()
{}

rocprofvis_controller_object_type_t Kernel::GetType(void) 
{
    return kRPVControllerObjectTypeKernel;
}

rocprofvis_result_t Kernel::GetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t* value) 
{
    (void)index;
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(value)
    {
        switch(property)
        {
            case kRPVControllerCommonMemoryUsageInclusive:
            case kRPVControllerCommonMemoryUsageExclusive:
            {
                *value = sizeof(Kernel);
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerKernelId:
            {
                *value = (uint64_t)m_id;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerKernelInvocationCount:
            {
                *value = m_invocation_count;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerKernelDurationTotal:
            {
                *value = m_duration_total;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerKernelDurationMin:
            {
                *value = m_duration_min;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerKernelDurationMax:
            {
                *value = m_duration_max;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerKernelDurationMedian:
            {
                *value = m_duration_median;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerKernelDurationMean:
            {
                *value = m_duration_mean;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerKernelHasIsaLines:
            {
                *value = m_has_isa_lines ? 1 : 0;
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

rocprofvis_result_t Kernel::GetObject(rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t** value)
{
    (void)index;
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(value)
    {
        if(property == kRPVControllerKernelPcSampling)
        {
            *value = (rocprofvis_handle_t*)&m_pc_sampling_data;
            result = kRocProfVisResultSuccess;
        }
        else
        {
            result = UnhandledProperty(property);
        }
    }
    return result;
}

rocprofvis_result_t Kernel::GetString(rocprofvis_property_t property, uint64_t index, char* value, uint32_t* length)
{
    (void)index;
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(length)
    {
        switch(property)
        {
            case kRPVControllerKernelName:
            {
                result = GetStdStringImpl(value, length, m_name);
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

rocprofvis_result_t Kernel::SetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t value)
{
    (void)index;
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(property)
    {
        case kRPVControllerKernelId:
        {
            const uint32_t id = static_cast<uint32_t>(value);
            if(id != m_id)
            {
                m_id = id;
                if(m_workload)
                {
                    m_workload->RebuildKernelIndex();
                }
            }
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerKernelInvocationCount:
        {
            m_invocation_count = value;
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerKernelDurationTotal:
        {
            m_duration_total = value;
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerKernelDurationMin:
        {
            m_duration_min = value;
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerKernelDurationMax:
        {
            m_duration_max = value;
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerKernelDurationMedian:
        {
            m_duration_median = value;
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerKernelDurationMean:
        {
            m_duration_mean = value;
            result = kRocProfVisResultSuccess;
            break;
        }
        case kRPVControllerKernelHasIsaLines:
        {
            m_has_isa_lines = value != 0;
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

rocprofvis_result_t Kernel::SetString(rocprofvis_property_t property, uint64_t index, char const* value)
{
    (void)index;
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(property)
    {
        case kRPVControllerKernelName:
        {
            m_name = value;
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

bool Kernel::QueryToPropertyEnum(rocprofvis_db_compute_column_enum_t in, rocprofvis_property_t& property, rocprofvis_controller_primitive_type_t& type) const
{
    bool valid = true;
    switch(in)
    {
        case kRPVComputeColumnKernelUUID:
        {
            property = kRPVControllerKernelId;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnKernelName:
        {
            property = kRPVControllerKernelName;
            type = kRPVControllerPrimitiveTypeString;
            break;
        }
        case kRPVComputeColumnKernelsCount:
        {
            property = kRPVControllerKernelInvocationCount;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnKernelDurationsSum:
        {
            property = kRPVControllerKernelDurationTotal;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnKernelDurationsAvg:
        {
            property = kRPVControllerKernelDurationMean;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnKernelDurationsMedian:
        {
            property = kRPVControllerKernelDurationMedian;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnKernelDurationsMin:
        {
            property = kRPVControllerKernelDurationMin;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnKernelDurationsMax:
        {
            property = kRPVControllerKernelDurationMax;
            type = kRPVControllerPrimitiveTypeUInt64;
            break;
        }
        case kRPVComputeColumnKernelHasIsaLines:
        {
            property = kRPVControllerKernelHasIsaLines;
            type = kRPVControllerPrimitiveTypeUInt64;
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
