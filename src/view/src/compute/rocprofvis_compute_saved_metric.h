// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once
#include "json.h"
#include "model/compute/rocprofvis_compute_data_model.h"

#include <cstdint>
#include <optional>
#include <string>

namespace RocProfVis
{
namespace View
{

// How presets name a metric, so they hold across traces and schema versions: by
// its id as the database has it, plus its name and where it is listed, as ids
// may be shared or change. Handles (MetricId) are only good for the open trace.
struct SavedMetric
{
    std::string id;
    std::string name;
    std::string category;
    std::string table;
    // A comparison's row of a metric only B has.
    bool only_in_b = false;
    // Presets from before string ids: what the ids of the metric's table start
    // with, "category.table.". Empty for newer ones.
    std::string legacy_table_prefix;
};

struct SavedTable
{
    std::string category;
    std::string table;
    // As SavedMetric's.
    std::string legacy_table_prefix;
};

// Names `entry` of `workload`.
SavedMetric MakeSavedMetric(const WorkloadInfo&            workload,
                            const AvailableMetrics::Entry& entry);

void WriteSavedMetric(const SavedMetric& metric, jt::Json& json);
// Also reads the older form, an id of three numbers and maybe a name. Returns
// false when `json` is neither.
bool ReadSavedMetric(jt::Json& json, SavedMetric& metric);

void WriteSavedTable(const SavedTable& table, jt::Json& json);
// Also reads the older form, two numbers. Returns false when `json` is neither.
bool ReadSavedTable(jt::Json& json, SavedTable& table);

// The metric `saved` names, looked for in `preferred_workload_id` and then the
// other workloads: by id, else by name in the same table. A metric of the same
// id but another name is not it. Null when there is none.
const AvailableMetrics::Entry* FindSavedMetric(const ComputeDataModel& model,
                                               uint32_t           preferred_workload_id,
                                               const SavedMetric& saved);

// MetricId::GetTableKey of the table `saved` names, looked for likewise.
std::optional<uint64_t> FindSavedTable(const ComputeDataModel& model,
                                       uint32_t                preferred_workload_id,
                                       const SavedTable&       saved);

}  // namespace View
}  // namespace RocProfVis
