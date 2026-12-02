// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_controller_event_group.h"
#include "rocprofvis_c_interface.h"

namespace RocProfVis
{
namespace Controller
{

EventGroup::EventGroup(uint64_t group_id, uint64_t node_index,
                       std::vector<Member>&& members)
: Handle(__kRPVControllerEventGroupPropertiesFirst,
         __kRPVControllerEventGroupPropertiesLast)
, m_group_id(group_id)
, m_node_index(node_index)
, m_members(std::move(members))
{}

EventGroup::~EventGroup() {}

rocprofvis_controller_object_type_t
EventGroup::GetType(void)
{
    return kRPVControllerObjectTypeEventGroup;
}

rocprofvis_result_t
EventGroup::GetUInt64(rocprofvis_property_t property, uint64_t index, uint64_t* value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(value)
    {
        switch(property)
        {
            case kRPVControllerCommonMemoryUsageInclusive:
            case kRPVControllerCommonMemoryUsageExclusive:
            {
                *value = sizeof(EventGroup) + m_members.size() * sizeof(Member);
                for(const Member& member : m_members)
                {
                    *value += member.name.capacity();
                }
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerEventGroupId:
            {
                *value = m_group_id;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerEventGroupNodeIndex:
            {
                *value = m_node_index;
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerEventGroupNumMembers:
            {
                *value = m_members.size();
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerEventGroupMemberIdIndexed:
            case kRPVControllerEventGroupMemberTrackIdIndexed:
            case kRPVControllerEventGroupMemberOperationIndexed:
            case kRPVControllerEventGroupMemberLevelIndexed:
            case kRPVControllerEventGroupMemberFlagsIndexed:
            {
                if(index >= m_members.size())
                {
                    result = kRocProfVisResultOutOfRange;
                    break;
                }
                const Member& member = m_members[index];
                switch(property)
                {
                    case kRPVControllerEventGroupMemberIdIndexed:
                        *value = member.id;
                        break;
                    case kRPVControllerEventGroupMemberTrackIdIndexed:
                        *value = member.track_id;
                        break;
                    case kRPVControllerEventGroupMemberOperationIndexed:
                    {
                        rocprofvis_dm_event_id_t event_id;
                        event_id.value = member.id;
                        *value         = event_id.bitfield.event_op;
                        break;
                    }
                    case kRPVControllerEventGroupMemberLevelIndexed:
                        *value = member.level;
                        break;
                    default: *value = member.flags; break;
                }
                result = kRocProfVisResultSuccess;
                break;
            }
            case kRPVControllerEventGroupMemberStartTimestampIndexed:
            case kRPVControllerEventGroupMemberEndTimestampIndexed:
            case kRPVControllerEventGroupMemberNameIndexed:
            {
                result = kRocProfVisResultInvalidType;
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

rocprofvis_result_t
EventGroup::GetDouble(rocprofvis_property_t property, uint64_t index, double* value)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(value)
    {
        switch(property)
        {
            case kRPVControllerEventGroupMemberStartTimestampIndexed:
            case kRPVControllerEventGroupMemberEndTimestampIndexed:
            {
                if(index >= m_members.size())
                {
                    result = kRocProfVisResultOutOfRange;
                    break;
                }
                *value = property == kRPVControllerEventGroupMemberStartTimestampIndexed
                             ? m_members[index].start_timestamp
                             : m_members[index].end_timestamp;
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

rocprofvis_result_t
EventGroup::GetString(rocprofvis_property_t property, uint64_t index, char* value,
                      uint32_t* length)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    switch(property)
    {
        case kRPVControllerEventGroupMemberNameIndexed:
        {
            if(index >= m_members.size())
            {
                result = kRocProfVisResultOutOfRange;
                break;
            }
            result = GetStdStringImpl(value, length, m_members[index].name);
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

}  // namespace Controller
}  // namespace RocProfVis
