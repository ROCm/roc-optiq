// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_handle.h"
#include <string>
#include <vector>

namespace RocProfVis
{
namespace Controller
{

// One complete group of related events, as returned by
// rocprofvis_analysis_fetch_event_groups
class EventGroup : public Handle
{
public:
    // One member of the group
    struct Member
    {
        uint64_t    id;
        double      start_timestamp;
        double      end_timestamp;
        uint32_t    track_id;
        uint32_t    level;
        uint32_t    flags;
        std::string name;
    };

    EventGroup(uint64_t group_id, uint64_t node_index, std::vector<Member>&& members);

    virtual ~EventGroup();

    rocprofvis_controller_object_type_t GetType(void) override;

private:
    rocprofvis_result_t GetUInt64(rocprofvis_property_t property, uint64_t index,
                                  uint64_t* value) override;
    rocprofvis_result_t GetDouble(rocprofvis_property_t property, uint64_t index,
                                  double* value) override;
    rocprofvis_result_t GetString(rocprofvis_property_t property, uint64_t index,
                                  char* value, uint32_t* length) override;

    uint64_t            m_group_id;
    uint64_t            m_node_index;
    std::vector<Member> m_members;
};

}  // namespace Controller
}  // namespace RocProfVis
