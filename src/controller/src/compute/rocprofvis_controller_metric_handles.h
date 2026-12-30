// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <unordered_set>
#include <utility>

namespace RocProfVis
{
namespace Controller
{

/*
 * Numbers a trace's metric tables, and the metrics in them, for use as handles.
 *
 * Metric ids are opaque strings and their format depends on the schema, so a
 * metric's place in the tables comes from its table names instead. Handles are
 * numbered from 1 in the order they are first seen and are shared by all of the
 * trace's workloads: a metric with the same tables, id and name in two workloads
 * has the same handles in both. They are not stable between traces.
 */
class MetricHandleAssigner
{
public:
    struct Handles
    {
        uint32_t category_id = 0;
        uint32_t table_id    = 0;
        uint32_t entry_id    = 0;
        // The table's name, numbered when the category has several of that name.
        std::string table_name;
    };

    // Call before a workload's first metric.
    void BeginWorkload();

    // Metrics must come in database order. A metric name that its table already
    // has starts another table of the same name: older schemas have two
    // "L2 Requests (per normUnit)" tables, one after the other.
    Handles Assign(const std::string& category_name, const std::string& table_name,
                   const std::string& metric_id, const std::string& metric_name);

private:
    struct OpenTable
    {
        uint32_t                        repeat = 0;
        std::unordered_set<std::string> metric_names;
    };

    // Category handle and table name.
    typedef std::pair<uint32_t, std::string> TableKey;
    // Category handle and table handle.
    typedef std::pair<uint32_t, uint32_t> TableHandles;
    // Metric id and metric name.
    typedef std::pair<std::string, std::string> EntryKey;

    std::map<std::string, uint32_t>                      m_categories;
    std::map<uint32_t, std::map<std::string, uint32_t>>  m_tables;
    std::map<TableHandles, std::map<EntryKey, uint32_t>> m_entries;
    // Tables of the current workload.
    std::map<TableKey, OpenTable> m_open_tables;
};

}  // namespace Controller
}  // namespace RocProfVis
