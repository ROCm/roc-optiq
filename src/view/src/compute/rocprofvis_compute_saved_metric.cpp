// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_compute_saved_metric.h"
#include "widgets/rocprofvis_compute_widget.h"

#include <limits>
#include <vector>

namespace RocProfVis
{
namespace View
{

constexpr const char* JSON_KEY_ID        = "id";
constexpr const char* JSON_KEY_NAME      = "name";
constexpr const char* JSON_KEY_CATEGORY  = "category";
constexpr const char* JSON_KEY_TABLE     = "table";
constexpr const char* JSON_KEY_ONLY_IN_B = "only_in_b";

constexpr size_t LEGACY_METRIC_ID_PARTS = 3;
constexpr size_t LEGACY_TABLE_ID_PARTS  = 2;

// How well a metric fits a saved one; the best fit wins.
enum class SavedMetricFit : uint8_t
{
    kNone,
    // The id and name fit, in another table.
    kIdElsewhere,
    // The name fits in the same table, under another id.
    kNameInTable,
    // All that was saved fits.
    kFull,
};

// Reads an array of exactly `count` unsigned 32-bit numbers.
static bool
ReadNumbers(jt::Json& json, size_t count, std::vector<uint32_t>& numbers)
{
    numbers.clear();
    if(!json.isArray() || json.getArray().size() != count)
    {
        return false;
    }
    for(const jt::Json& value : json.getArray())
    {
        if(!value.isLong())
        {
            return false;
        }
        const long long raw = value.getLong();
        if(raw < 0 || raw > static_cast<long long>(std::numeric_limits<uint32_t>::max()))
        {
            return false;
        }
        numbers.push_back(static_cast<uint32_t>(raw));
    }
    return true;
}

// Reads the string `key` when there is one; false when it is not a string.
static bool
ReadOptionalString(jt::Json& json, const char* key, std::string& value)
{
    if(!json.contains(key))
    {
        return true;
    }
    if(!json[key].isString())
    {
        return false;
    }
    value = json[key].getString();
    return true;
}

static std::string
LegacyTablePrefix(const std::vector<uint32_t>& numbers)
{
    return std::to_string(numbers[0]) + "." + std::to_string(numbers[1]) + ".";
}

static bool
StartsWith(const std::string& text, const std::string& prefix)
{
    return text.compare(0, prefix.size(), prefix) == 0;
}

// `preferred_workload_id`'s workload first, then the others.
static std::vector<const WorkloadInfo*>
WorkloadsToSearch(const ComputeDataModel& model, uint32_t preferred_workload_id)
{
    std::vector<const WorkloadInfo*> workloads;
    const WorkloadInfo*              preferred = model.GetWorkload(preferred_workload_id);
    if(preferred)
    {
        workloads.push_back(preferred);
    }
    for(const WorkloadInfo* workload : model.GetWorkloadList())
    {
        if(workload != preferred)
        {
            workloads.push_back(workload);
        }
    }
    return workloads;
}

static SavedMetricFit
FitOf(const WorkloadInfo& workload, const AvailableMetrics::Entry& entry,
      const SavedMetric& saved)
{
    const bool has_name = !saved.name.empty();
    if(has_name && entry.name != saved.name)
    {
        return SavedMetricFit::kNone;
    }
    const bool id_fits =
        !saved.id.empty() && (entry.metric_id == saved.id || entry.library_id == saved.id);
    if(!saved.table.empty())
    {
        const AvailableMetrics::Category* category =
            ComputeDataModel::CategoryOf(workload, entry);
        const AvailableMetrics::Table* table = ComputeDataModel::TableOf(workload, entry);
        const bool in_table = category && table && category->name == saved.category &&
                              table->name == saved.table;
        if(in_table && id_fits)
        {
            return SavedMetricFit::kFull;
        }
        if(in_table && has_name)
        {
            return SavedMetricFit::kNameInTable;
        }
        return id_fits ? SavedMetricFit::kIdElsewhere : SavedMetricFit::kNone;
    }
    if(id_fits)
    {
        return SavedMetricFit::kFull;
    }
    const bool in_legacy_table = !saved.legacy_table_prefix.empty() &&
                                 StartsWith(entry.metric_id, saved.legacy_table_prefix);
    return in_legacy_table && has_name ? SavedMetricFit::kNameInTable : SavedMetricFit::kNone;
}

SavedMetric
MakeSavedMetric(const WorkloadInfo& workload, const AvailableMetrics::Entry& entry)
{
    SavedMetric saved;
    saved.id   = entry.metric_id;
    saved.name = entry.name;
    const AvailableMetrics::Category* category =
        ComputeDataModel::CategoryOf(workload, entry);
    const AvailableMetrics::Table* table = ComputeDataModel::TableOf(workload, entry);
    if(category && table)
    {
        saved.category = category->name;
        saved.table    = table->name;
    }
    return saved;
}

void
WriteSavedMetric(const SavedMetric& metric, jt::Json& json)
{
    json[JSON_KEY_ID]   = metric.id;
    json[JSON_KEY_NAME] = metric.name;
    if(!metric.table.empty())
    {
        json[JSON_KEY_CATEGORY] = metric.category;
        json[JSON_KEY_TABLE]    = metric.table;
    }
    if(metric.only_in_b)
    {
        json[JSON_KEY_ONLY_IN_B] = true;
    }
}

bool
ReadSavedMetric(jt::Json& json, SavedMetric& metric)
{
    metric = SavedMetric();
    if(!json.isObject() || !json.contains(JSON_KEY_ID) ||
       !ReadOptionalString(json, JSON_KEY_NAME, metric.name) ||
       !ReadOptionalString(json, JSON_KEY_CATEGORY, metric.category) ||
       !ReadOptionalString(json, JSON_KEY_TABLE, metric.table))
    {
        return false;
    }
    if(json.contains(JSON_KEY_ONLY_IN_B))
    {
        if(!json[JSON_KEY_ONLY_IN_B].isBool())
        {
            return false;
        }
        metric.only_in_b = json[JSON_KEY_ONLY_IN_B].getBool();
    }
    jt::Json& id = json[JSON_KEY_ID];
    if(id.isString())
    {
        metric.id = id.getString();
        return !metric.id.empty() || !metric.name.empty();
    }
    std::vector<uint32_t> numbers;
    if(!ReadNumbers(id, LEGACY_METRIC_ID_PARTS, numbers))
    {
        return false;
    }
    // Compare pins kept the B-only bit in the last number.
    metric.only_in_b           = (numbers[2] & COMPARE_B_ONLY_ENTRY_BIT) != 0;
    metric.legacy_table_prefix = LegacyTablePrefix(numbers);
    metric.id =
        metric.legacy_table_prefix + std::to_string(numbers[2] & ~COMPARE_B_ONLY_ENTRY_BIT);
    return true;
}

void
WriteSavedTable(const SavedTable& table, jt::Json& json)
{
    json[JSON_KEY_CATEGORY] = table.category;
    json[JSON_KEY_TABLE]    = table.table;
}

bool
ReadSavedTable(jt::Json& json, SavedTable& table)
{
    table = SavedTable();
    if(json.isObject())
    {
        return json.contains(JSON_KEY_CATEGORY) && json.contains(JSON_KEY_TABLE) &&
               ReadOptionalString(json, JSON_KEY_CATEGORY, table.category) &&
               ReadOptionalString(json, JSON_KEY_TABLE, table.table);
    }
    std::vector<uint32_t> numbers;
    if(!ReadNumbers(json, LEGACY_TABLE_ID_PARTS, numbers))
    {
        return false;
    }
    table.legacy_table_prefix = LegacyTablePrefix(numbers);
    return true;
}

const AvailableMetrics::Entry*
FindSavedMetric(const ComputeDataModel& model, uint32_t preferred_workload_id,
                const SavedMetric& saved)
{
    const AvailableMetrics::Entry* best     = nullptr;
    SavedMetricFit                 best_fit = SavedMetricFit::kNone;
    for(const WorkloadInfo* workload : WorkloadsToSearch(model, preferred_workload_id))
    {
        for(const AvailableMetrics::Entry& entry : workload->available_metrics.list)
        {
            const SavedMetricFit fit = FitOf(*workload, entry, saved);
            if(fit > best_fit)
            {
                best     = &entry;
                best_fit = fit;
            }
        }
    }
    return best;
}

std::optional<uint64_t>
FindSavedTable(const ComputeDataModel& model, uint32_t preferred_workload_id,
               const SavedTable& saved)
{
    for(const WorkloadInfo* workload : WorkloadsToSearch(model, preferred_workload_id))
    {
        if(saved.legacy_table_prefix.empty())
        {
            const AvailableMetrics::Category* category =
                ComputeDataModel::FindCategory(*workload, saved.category);
            const AvailableMetrics::Table* table =
                category ? ComputeDataModel::FindTable(*category, saved.table) : nullptr;
            if(table)
            {
                return MetricId::GetTableKey(category->id, table->id);
            }
            continue;
        }
        for(const AvailableMetrics::Entry& entry : workload->available_metrics.list)
        {
            if(StartsWith(entry.metric_id, saved.legacy_table_prefix))
            {
                return MetricId::GetTableKey(entry.category_id, entry.table_id);
            }
        }
    }
    return std::nullopt;
}

}  // namespace View
}  // namespace RocProfVis
