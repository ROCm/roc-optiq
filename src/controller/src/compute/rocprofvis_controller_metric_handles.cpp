// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_controller_metric_handles.h"

namespace RocProfVis
{
namespace Controller
{

// The handle of `key`, or the next free one, counting from 1, when it is new.
template <typename Key>
static uint32_t
find_or_assign_handle(std::map<Key, uint32_t>& handles, const Key& key)
{
    const uint32_t next_handle = static_cast<uint32_t>(handles.size()) + 1;
    return handles.try_emplace(key, next_handle).first->second;
}

void
MetricHandleAssigner::BeginWorkload()
{
    m_open_tables.clear();
}

MetricHandleAssigner::Handles
MetricHandleAssigner::Assign(const std::string& category_name,
                             const std::string& table_name, const std::string& metric_id,
                             const std::string& metric_name)
{
    Handles handles;
    handles.category_id = find_or_assign_handle(m_categories, category_name);

    OpenTable& open_table = m_open_tables[TableKey(handles.category_id, table_name)];
    if(!open_table.metric_names.insert(metric_name).second)
    {
        open_table.repeat++;
        open_table.metric_names.clear();
        open_table.metric_names.insert(metric_name);
    }

    handles.table_name = table_name;
    if(open_table.repeat > 0)
    {
        handles.table_name += " (" + std::to_string(open_table.repeat + 1) + ")";
    }

    handles.table_id =
        find_or_assign_handle(m_tables[handles.category_id], handles.table_name);
    handles.entry_id = find_or_assign_handle(
        m_entries[TableHandles(handles.category_id, handles.table_id)],
        EntryKey(metric_id, metric_name));
    return handles;
}

}  // namespace Controller
}  // namespace RocProfVis
