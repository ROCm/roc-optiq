// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_common_types.h"
#include "rocprofvis_dm_base.h"
#include <shared_mutex>

namespace RocProfVis
{
namespace DataModel
{

class Trace;

// EventGroups is a container object for one result of an event groups request:
// complete groups of related events and the members of every group
class EventGroups : public DmBase
{
public:
    // EventGroups class constructor
    // @param ctx - Trace object context
    // @param id - id of the event groups object
    // @param data - groups and members, moved into the object
    EventGroups(Trace* ctx, rocprofvis_dm_event_groups_id_t id,
                rocprofvis_db_event_groups_data_t& data);
    // EventGroups class destructor, not required unless declared as virtual
    ~EventGroups() {};
    // Method to get amount of memory used by EventGroups class object
    // @return used memory size
    rocprofvis_dm_size_t GetMemoryFootprint();
    // Return trace context pointer
    // @return context pointer
    Trace* Ctx() { return m_ctx; };
    // Returns event groups object id
    // @return id
    rocprofvis_dm_event_groups_id_t Id() { return m_id; }
    // Returns class mutex
    std::shared_mutex* Mutex() override { return &m_lock; }

    // Method to read EventGroups object property as uint64
    // @param property - property enumeration rocprofvis_dm_eventgroups_property_t
    // @param index - index of any indexed property
    // @param value - pointer reference to uint64_t return value
    // @return status of operation
    rocprofvis_dm_result_t GetPropertyAsUint64(rocprofvis_dm_property_t       property,
                                               rocprofvis_dm_property_index_t index,
                                               uint64_t* value) override;
    // Method to read EventGroups object property as char*
    // @param property - property enumeration rocprofvis_dm_eventgroups_property_t
    // @param index - index of any indexed property
    // @param value - pointer reference to char* return value
    // @return status of operation
    rocprofvis_dm_result_t GetPropertyAsCharPtr(rocprofvis_dm_property_t       property,
                                                rocprofvis_dm_property_index_t index,
                                                char** value) override;
#ifdef TEST
    // Method to get property symbol for testing/debugging
    // @param property - property enumeration rocprofvis_dm_eventgroups_property_t
    // @return pointer to property symbol string
    const char* GetPropertySymbol(rocprofvis_dm_property_t property) override;
#endif

private:
    // Method to read a group property at provided group index
    // @param property - group property enumeration
    // @param index - group index
    // @param value - reference to return value
    // @return status of operation
    rocprofvis_dm_result_t GetGroupPropertyAt(rocprofvis_dm_property_t       property,
                                              rocprofvis_dm_property_index_t index,
                                              uint64_t&                      value);
    // Method to read a member property at provided member index
    // @param property - member property enumeration
    // @param index - member index
    // @param value - reference to return value
    // @return status of operation
    rocprofvis_dm_result_t GetMemberPropertyAt(rocprofvis_dm_property_t       property,
                                               rocprofvis_dm_property_index_t index,
                                               uint64_t&                      value);

    // pointer to Trace context object
    Trace* m_ctx;
    // event groups object id
    rocprofvis_dm_event_groups_id_t m_id;
    // number of groups that matched before max_groups was applied
    uint64_t m_matched_count;
    // vector array of groups
    std::vector<rocprofvis_db_event_group_data_t> m_groups;
    // vector array of members of all groups
    std::vector<rocprofvis_db_event_group_member_data_t> m_members;
    // object mutex, for shared access
    mutable std::shared_mutex m_lock;
};

}  // namespace DataModel
}  // namespace RocProfVis
