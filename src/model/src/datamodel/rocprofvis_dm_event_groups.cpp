// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_dm_event_groups.h"
#include "rocprofvis_dm_trace.h"

namespace RocProfVis
{
namespace DataModel
{

EventGroups::EventGroups(Trace* ctx, rocprofvis_dm_event_groups_id_t id,
                         rocprofvis_db_event_groups_data_t& data)
: m_ctx(ctx)
, m_id(id)
, m_matched_count(data.matched_count)
, m_groups(std::move(data.groups))
, m_members(std::move(data.members))
{}

rocprofvis_dm_size_t
EventGroups::GetMemoryFootprint()
{
    return sizeof(EventGroups) +
           sizeof(rocprofvis_db_event_group_data_t) * m_groups.size() +
           sizeof(rocprofvis_db_event_group_member_data_t) * m_members.size();
}

rocprofvis_dm_result_t
EventGroups::GetGroupPropertyAt(rocprofvis_dm_property_t       property,
                                rocprofvis_dm_property_index_t index, uint64_t& value)
{
    ROCPROFVIS_ASSERT_MSG_RETURN(index < m_groups.size(), ERROR_INDEX_OUT_OF_RANGE,
                                 kRocProfVisDmResultNotLoaded);
    const rocprofvis_db_event_group_data_t& group = m_groups[index];
    switch(property)
    {
        case kRPVDMEventGroupIdUInt64Indexed: value = group.group_id; break;
        case kRPVDMEventGroupNodeUInt64Indexed: value = group.node; break;
        case kRPVDMEventGroupFirstMemberUInt64Indexed: value = group.first_member; break;
        case kRPVDMEventGroupNumMembersUInt64Indexed: value = group.num_members; break;
        default:
            ROCPROFVIS_ASSERT_ALWAYS_MSG_RETURN(ERROR_INVALID_PROPERTY_GETTER,
                                                kRocProfVisDmResultInvalidProperty);
    }
    return kRocProfVisDmResultSuccess;
}

rocprofvis_dm_result_t
EventGroups::GetMemberPropertyAt(rocprofvis_dm_property_t       property,
                                 rocprofvis_dm_property_index_t index, uint64_t& value)
{
    ROCPROFVIS_ASSERT_MSG_RETURN(index < m_members.size(), ERROR_INDEX_OUT_OF_RANGE,
                                 kRocProfVisDmResultNotLoaded);
    const rocprofvis_db_event_group_member_data_t& member = m_members[index];
    switch(property)
    {
        case kRPVDMEventGroupMemberIdUInt64Indexed: value = member.id.value; break;
        case kRPVDMEventGroupMemberTrackIdUInt64Indexed: value = member.track_id; break;
        case kRPVDMEventGroupMemberTimestampUInt64Indexed: value = member.time; break;
        case kRPVDMEventGroupMemberEndTimestampUInt64Indexed:
            value = member.end_time;
            break;
        case kRPVDMEventGroupMemberLevelUInt64Indexed: value = member.level; break;
        case kRPVDMEventGroupMemberGroupIndexUInt64Indexed:
            value = member.group_index;
            break;
        case kRPVDMEventGroupMemberFlagsUInt64Indexed: value = member.flags; break;
        default:
            ROCPROFVIS_ASSERT_ALWAYS_MSG_RETURN(ERROR_INVALID_PROPERTY_GETTER,
                                                kRocProfVisDmResultInvalidProperty);
    }
    return kRocProfVisDmResultSuccess;
}

rocprofvis_dm_result_t
EventGroups::GetPropertyAsUint64(rocprofvis_dm_property_t       property,
                                 rocprofvis_dm_property_index_t index, uint64_t* value)
{
    ROCPROFVIS_ASSERT_MSG_RETURN(value, ERROR_REFERENCE_POINTER_CANNOT_BE_NULL,
                                 kRocProfVisDmResultInvalidParameter);
    switch(property)
    {
        case kRPVDMEventGroupsIdUInt64: *value = m_id; return kRocProfVisDmResultSuccess;
        case kRPVDMNumberOfEventGroupsUInt64:
            *value = m_groups.size();
            return kRocProfVisDmResultSuccess;
        case kRPVDMNumberOfMatchedEventGroupsUInt64:
            *value = m_matched_count;
            return kRocProfVisDmResultSuccess;
        case kRPVDMNumberOfEventGroupMembersUInt64:
            *value = m_members.size();
            return kRocProfVisDmResultSuccess;
        case kRPVDMEventGroupIdUInt64Indexed:
        case kRPVDMEventGroupNodeUInt64Indexed:
        case kRPVDMEventGroupFirstMemberUInt64Indexed:
        case kRPVDMEventGroupNumMembersUInt64Indexed:
            return GetGroupPropertyAt(property, index, *value);
        case kRPVDMEventGroupMemberIdUInt64Indexed:
        case kRPVDMEventGroupMemberTrackIdUInt64Indexed:
        case kRPVDMEventGroupMemberTimestampUInt64Indexed:
        case kRPVDMEventGroupMemberEndTimestampUInt64Indexed:
        case kRPVDMEventGroupMemberLevelUInt64Indexed:
        case kRPVDMEventGroupMemberGroupIndexUInt64Indexed:
        case kRPVDMEventGroupMemberFlagsUInt64Indexed:
            return GetMemberPropertyAt(property, index, *value);
        default:
            ROCPROFVIS_ASSERT_ALWAYS_MSG_RETURN(ERROR_INVALID_PROPERTY_GETTER,
                                                kRocProfVisDmResultInvalidProperty);
    }
}

rocprofvis_dm_result_t
EventGroups::GetPropertyAsCharPtr(rocprofvis_dm_property_t       property,
                                  rocprofvis_dm_property_index_t index, char** value)
{
    ROCPROFVIS_ASSERT_MSG_RETURN(value, ERROR_REFERENCE_POINTER_CANNOT_BE_NULL,
                                 kRocProfVisDmResultInvalidParameter);
    switch(property)
    {
        case kRPVDMEventGroupMemberSymbolCharPtrIndexed:
        {
            ROCPROFVIS_ASSERT_MSG_RETURN(index < m_members.size(),
                                         ERROR_INDEX_OUT_OF_RANGE,
                                         kRocProfVisDmResultNotLoaded);
            ROCPROFVIS_ASSERT_MSG_RETURN(Ctx(), ERROR_TRACE_CANNOT_BE_NULL,
                                         kRocProfVisDmResultNotLoaded);
            *value = (char*) Ctx()->GetStringAt(m_members[index].symbol_id);
            return kRocProfVisDmResultSuccess;
        }
        default:
            ROCPROFVIS_ASSERT_ALWAYS_MSG_RETURN(ERROR_INVALID_PROPERTY_GETTER,
                                                kRocProfVisDmResultInvalidProperty);
    }
}

#ifdef TEST
const char*
EventGroups::GetPropertySymbol(rocprofvis_dm_property_t property)
{
    switch(property)
    {
        case kRPVDMEventGroupsIdUInt64: return "kRPVDMEventGroupsIdUInt64";
        case kRPVDMNumberOfEventGroupsUInt64: return "kRPVDMNumberOfEventGroupsUInt64";
        case kRPVDMNumberOfMatchedEventGroupsUInt64:
            return "kRPVDMNumberOfMatchedEventGroupsUInt64";
        case kRPVDMEventGroupIdUInt64Indexed: return "kRPVDMEventGroupIdUInt64Indexed";
        case kRPVDMEventGroupNodeUInt64Indexed:
            return "kRPVDMEventGroupNodeUInt64Indexed";
        case kRPVDMEventGroupFirstMemberUInt64Indexed:
            return "kRPVDMEventGroupFirstMemberUInt64Indexed";
        case kRPVDMEventGroupNumMembersUInt64Indexed:
            return "kRPVDMEventGroupNumMembersUInt64Indexed";
        case kRPVDMNumberOfEventGroupMembersUInt64:
            return "kRPVDMNumberOfEventGroupMembersUInt64";
        case kRPVDMEventGroupMemberIdUInt64Indexed:
            return "kRPVDMEventGroupMemberIdUInt64Indexed";
        case kRPVDMEventGroupMemberTrackIdUInt64Indexed:
            return "kRPVDMEventGroupMemberTrackIdUInt64Indexed";
        case kRPVDMEventGroupMemberTimestampUInt64Indexed:
            return "kRPVDMEventGroupMemberTimestampUInt64Indexed";
        case kRPVDMEventGroupMemberEndTimestampUInt64Indexed:
            return "kRPVDMEventGroupMemberEndTimestampUInt64Indexed";
        case kRPVDMEventGroupMemberLevelUInt64Indexed:
            return "kRPVDMEventGroupMemberLevelUInt64Indexed";
        case kRPVDMEventGroupMemberGroupIndexUInt64Indexed:
            return "kRPVDMEventGroupMemberGroupIndexUInt64Indexed";
        case kRPVDMEventGroupMemberFlagsUInt64Indexed:
            return "kRPVDMEventGroupMemberFlagsUInt64Indexed";
        case kRPVDMEventGroupMemberSymbolCharPtrIndexed:
            return "kRPVDMEventGroupMemberSymbolCharPtrIndexed";
        default: return "Unknown property";
    }
}
#endif

}  // namespace DataModel
}  // namespace RocProfVis
