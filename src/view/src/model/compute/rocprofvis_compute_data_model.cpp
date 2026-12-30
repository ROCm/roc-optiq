// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_compute_data_model.h"
#include <algorithm>
#include "spdlog/spdlog.h"

namespace RocProfVis
{
namespace View
{

ComputeKernelSelectionTable::ComputeKernelSelectionTable() {}

const std::vector<std::string>&
ComputeKernelSelectionTable::GetTableHeader() const
{
    return m_table_info.table_header;
}

const std::vector<std::vector<std::string>>&
ComputeKernelSelectionTable::GetTableData() const
{
    return m_table_info.table_data;
}

const ComputeTableInfo&
ComputeKernelSelectionTable::GetTableInfo() const
{
    return m_table_info;
}

ComputeTableInfo&
ComputeKernelSelectionTable::GetTableInfoMutable()
{
    return m_table_info;
}

void
ComputeKernelSelectionTable::Clear()
{
    m_table_info.table_header.clear();
    m_table_info.table_data.clear();
    m_table_info.table_params = nullptr;
}

ComputeDataModel::ComputeDataModel() {}

const std::vector<const WorkloadInfo*>&
ComputeDataModel::GetWorkloadList() const
{
    return m_ordered_workloads;
}

const WorkloadInfo*
ComputeDataModel::GetWorkload(uint32_t workload_id) const
{
    if(m_workloads.count(workload_id))
    {
        return &m_workloads.at(workload_id);
    }
    return nullptr;
}

WorkloadInfo*
ComputeDataModel::GetWorkloadMutable(uint32_t workload_id)
{
    const auto workload = m_workloads.find(workload_id);
    return workload == m_workloads.end() ? nullptr : &workload->second;
}

const AnalysisInfo&
ComputeDataModel::GetAnalysisInfo() const
{
    return m_analysis_info;
}

void
ComputeDataModel::SetAnalysisInfo(AnalysisInfo& analysis_info)
{
    m_analysis_info = std::move(analysis_info);
}

const std::vector<std::shared_ptr<MetricValue>>*
ComputeDataModel::GetKernelMetricsData(uint64_t store_id, uint32_t kernel_id) const
{
    if(m_kernel_metrics.count(store_id) && m_kernel_metrics.at(store_id).count(kernel_id))
    {
        return &m_kernel_metrics.at(store_id).at(kernel_id).m_metrics_data;
    }
    return nullptr;
}

void
ComputeDataModel::AddWorkload(WorkloadInfo& workload)
{
    uint32_t id = workload.id;
    m_workloads[id] = std::move(workload);
    OrderAvailableMetrics(m_workloads[id]);
    OrderKernels(m_workloads[id]);
    OrderWorkloads();
}

void
ComputeDataModel::OrderKernels(WorkloadInfo& workload)
{
    workload.ordered_kernels.clear();
    workload.ordered_kernels.reserve(workload.kernels.size());
    for(const std::pair<const uint32_t, KernelInfo>& kernel_pair : workload.kernels)
    {
        workload.ordered_kernels.push_back(&kernel_pair.second);
    }
    std::sort(workload.ordered_kernels.begin(), workload.ordered_kernels.end(),
              [](const KernelInfo* a, const KernelInfo* b) { return a->id < b->id; });
}

void
ComputeDataModel::OrderWorkloads()
{
    m_ordered_workloads.clear();
    m_ordered_workloads.reserve(m_workloads.size());
    for(const std::pair<const uint32_t, WorkloadInfo>& workload_pair : m_workloads)
    {
        m_ordered_workloads.push_back(&workload_pair.second);
    }
    std::sort(m_ordered_workloads.begin(), m_ordered_workloads.end(),
              [](const WorkloadInfo* a, const WorkloadInfo* b) { return a->id < b->id; });
}

// Whether `a` is listed before `b`: in the order the database lists them, by
// handle when that is unknown.
static bool
IsListedBefore(const AvailableMetrics::Entry& a, const AvailableMetrics::Entry& b)
{
    if(a.index != b.index)
    {
        return a.index < b.index;
    }
    return a.id < b.id;
}

// A table or category is listed where its first metric is.
static bool
IsTableListedBefore(const AvailableMetrics::Table* a, const AvailableMetrics::Table* b)
{
    if(!a->ordered_entries.empty() && !b->ordered_entries.empty() &&
       a->ordered_entries.front()->index != b->ordered_entries.front()->index)
    {
        return a->ordered_entries.front()->index < b->ordered_entries.front()->index;
    }
    return a->id < b->id;
}

static bool
IsCategoryListedBefore(const AvailableMetrics::Category* a,
                       const AvailableMetrics::Category* b)
{
    if(!a->ordered_tables.empty() && !b->ordered_tables.empty())
    {
        const AvailableMetrics::Table* a_table = a->ordered_tables.front();
        const AvailableMetrics::Table* b_table = b->ordered_tables.front();
        if(!a_table->ordered_entries.empty() && !b_table->ordered_entries.empty() &&
           a_table->ordered_entries.front()->index != b_table->ordered_entries.front()->index)
        {
            return a_table->ordered_entries.front()->index <
                   b_table->ordered_entries.front()->index;
        }
    }
    return a->id < b->id;
}

void
ComputeDataModel::OrderAvailableMetrics(WorkloadInfo& workload)
{
    AvailableMetrics& available_metrics = workload.available_metrics;
    available_metrics.by_uuid.clear();
    available_metrics.by_uuid.reserve(available_metrics.list.size());
    for(const AvailableMetrics::Entry& entry : available_metrics.list)
    {
        available_metrics.by_uuid.emplace(entry.metric_uuid, &entry);
    }
    available_metrics.ordered_categories.clear();
    available_metrics.ordered_categories.reserve(available_metrics.tree.size());
    for(std::pair<const uint32_t, AvailableMetrics::Category>& tree_category :
        available_metrics.tree)
    {
        AvailableMetrics::Category& category = tree_category.second;
        available_metrics.ordered_categories.push_back(&tree_category.second);
        category.ordered_tables.clear();
        category.ordered_tables.reserve(category.tables.size());
        for(std::pair<const uint32_t, AvailableMetrics::Table>& tree_table :
            category.tables)
        {
            AvailableMetrics::Table& table = tree_table.second;
            category.ordered_tables.push_back(&table);
            table.ordered_entries.clear();
            table.ordered_entries.reserve(table.entries.size());
            for(const std::pair<const uint32_t, AvailableMetrics::Entry&>& tree_entry :
                table.entries)
            {
                table.ordered_entries.push_back(&tree_entry.second);
            }
            std::sort(table.ordered_entries.begin(), table.ordered_entries.end(),
                      [](const AvailableMetrics::Entry* a,
                         const AvailableMetrics::Entry* b) { return IsListedBefore(*a, *b); });
        }
        std::sort(category.ordered_tables.begin(), category.ordered_tables.end(),
                  IsTableListedBefore);
    }
    std::sort(available_metrics.ordered_categories.begin(),
              available_metrics.ordered_categories.end(), IsCategoryListedBefore);
}
bool
ComputeDataModel::AddMetricValue(uint64_t                                   store_id,
                                 rocprofvis_controller_metric_source_type_t source_type,
                                 uint32_t workload_id, uint32_t kernel_id,
                                 uint32_t category_id, uint32_t table_id,
                                 uint32_t entry_id, std::string& value_name, double value)
{
    bool valid = false;
    if(m_workloads.count(workload_id))
    {
        WorkloadInfo& workload = m_workloads.at(workload_id);
        if(source_type == kRPVControllerMetricSourceTypeWorkload)
        {
            valid = true;
        }
        else if(source_type == kRPVControllerMetricSourceTypeKernel)
        {
            valid = workload.kernels.count(kernel_id) > 0;
        }

        if(valid)
        {
            valid =
                workload.available_metrics.tree.count(category_id) > 0 &&
                workload.available_metrics.tree.at(category_id).tables.count(table_id) >
                    0 &&
                workload.available_metrics.tree.at(category_id)
                        .tables.at(table_id)
                        .entries.count(entry_id) > 0;
            if(valid)
            {
                AvailableMetrics::Entry& entry =
                    workload.available_metrics.tree.at(category_id)
                        .tables.at(table_id)
                        .entries.at(entry_id);
                MetricId metric_id{ category_id, table_id, entry_id };

                if(source_type == kRPVControllerMetricSourceTypeWorkload)
                {
                    MetricStore& ms = m_workload_metrics[store_id][workload_id];
                    // Check if metric value already exists for the given metric ID
                    if(ms.m_metrics_map.count(metric_id))
                    {
                        // Update existing metric value
                        ms.m_metrics_map[metric_id]->values[value_name] = value;
                        ms.m_metrics_map[metric_id]->entry              = &entry;
                        ms.m_metrics_map[metric_id]->source_type        = source_type;
                        ms.m_metrics_map[metric_id]->workload           = &workload;
                        ms.m_metrics_map[metric_id]->kernel             = nullptr;
                    }
                    else
                    {
                        // Create new workload metric value and add to the map and vector
                        auto metric = std::make_shared<MetricValue>(
                            MetricValue{ &entry,
                                         source_type,
                                         &workload,
                                         nullptr,
                                         { { value_name, value } } });

                        ms.m_metrics_data.push_back(metric);
                        ms.m_metrics_map[metric_id] = metric;

                        // Also add to the table ID map for easy lookup by table

                        ms.m_metrics_by_table_id[metric_id.GetTableKey()][entry_id] =
                            metric;
                    }
                }
                else if(source_type == kRPVControllerMetricSourceTypeKernel)
                {
                    MetricStore& ms = m_kernel_metrics[store_id][kernel_id];
                    // Check if metric value already exists for the given metric ID
                    if(ms.m_metrics_map.count(metric_id))
                    {
                        // Update existing metric value
                        ms.m_metrics_map[metric_id]->values[value_name] = value;
                        ms.m_metrics_map[metric_id]->entry              = &entry;
                        ms.m_metrics_map[metric_id]->source_type        = source_type;
                        ms.m_metrics_map[metric_id]->workload           = nullptr;
                        ms.m_metrics_map[metric_id]->kernel =
                            &workload.kernels.at(kernel_id);
                    }
                    else
                    {
                        // Create new metric value and add to the map and vector
                        auto metric = std::make_shared<MetricValue>(
                            MetricValue{ &entry,
                                         source_type,
                                         nullptr,
                                         &workload.kernels.at(kernel_id),
                                         { { value_name, value } } });

                        ms.m_metrics_data.push_back(metric);
                        ms.m_metrics_map[metric_id] = metric;

                        // Also add to the table ID map for easy lookup by table

                        ms.m_metrics_by_table_id[metric_id.GetTableKey()][entry_id] =
                            metric;
                    }
                }
            }
        }
        else
        {
            spdlog::warn("Could not add metric. Invalid kernel ID {} for workload {}",
                         kernel_id, workload.name);
        }
    }
    else
    {
        spdlog::warn("Could not add metric. Invalid workload ID {}", workload_id);
    }
    return valid;
}


const AvailableMetrics::Entry*
ComputeDataModel::GetMetricInfo(uint32_t workload_id, uint32_t category_id,
                                uint32_t table_id, uint32_t entry_id) const
{
    if(m_workloads.count(workload_id))
    {
        const WorkloadInfo& workload = m_workloads.at(workload_id);
        return GetMetricInfo(workload, category_id, table_id, entry_id);
    }
    return nullptr;
}

const AvailableMetrics::Entry*
ComputeDataModel::GetMetricInfo(uint32_t workload_id, const MetricId& id) const
{
    return GetMetricInfo(workload_id, id.category_id, id.table_id, id.entry_id);
}   

const AvailableMetrics::Entry*
ComputeDataModel::GetMetricInfo(const WorkloadInfo& workload, uint32_t category_id,
                                uint32_t table_id, uint32_t entry_id)
{
    if(workload.available_metrics.tree.count(category_id))
    {
        const AvailableMetrics::Category& category =
            workload.available_metrics.tree.at(category_id);
        if(category.tables.count(table_id) &&
           category.tables.at(table_id).entries.count(entry_id))
        {
            return &category.tables.at(table_id).entries.at(entry_id);
        }
    }
    return nullptr;
}

const AvailableMetrics::Entry*
ComputeDataModel::GetMetricInfo(const WorkloadInfo& workload, const MetricId& id)
{
    return GetMetricInfo(workload, id.category_id, id.table_id, id.entry_id);
}

void
ComputeDataModel::Clear()
{
    ClearAllMetricValues();
    m_workloads.clear();
    m_ordered_workloads.clear();
    m_analysis_info = AnalysisInfo();
    m_kernel_selection_table.Clear();
}

void
ComputeDataModel::ClearAllMetricValues()
{
    for (auto& store_pair : m_kernel_metrics) {
        for (auto& kernel_pair : store_pair.second) {
            kernel_pair.second.m_metrics_data.clear();
            kernel_pair.second.m_metrics_map.clear();
            kernel_pair.second.m_metrics_by_table_id.clear();
        }
        store_pair.second.clear();
    }
    m_kernel_metrics.clear();

    for (auto& store_pair : m_workload_metrics) {
        for (auto& workload_pair : store_pair.second) {
            workload_pair.second.m_metrics_data.clear();
            workload_pair.second.m_metrics_map.clear();
            workload_pair.second.m_metrics_by_table_id.clear();
        }
        store_pair.second.clear();
    }
    m_workload_metrics.clear();
}

void
ComputeDataModel::ClearKernelMetricValues(uint64_t store_id)
{
    if (m_kernel_metrics.count(store_id)){
        for (auto& kernel_pair : m_kernel_metrics.at(store_id)) {
            kernel_pair.second.m_metrics_data.clear();
            kernel_pair.second.m_metrics_map.clear();
            kernel_pair.second.m_metrics_by_table_id.clear();
        }
        m_kernel_metrics.at(store_id).clear();
    }
}

void
ComputeDataModel::ClearWorkloadMetricValues(uint64_t store_id)
{
    if (m_workload_metrics.count(store_id)){
        for (auto& workload_pair : m_workload_metrics.at(store_id)) {
            workload_pair.second.m_metrics_data.clear();
            workload_pair.second.m_metrics_map.clear();
            workload_pair.second.m_metrics_by_table_id.clear();
        }
        m_workload_metrics.at(store_id).clear();
    }
}

void
ComputeDataModel::ClearKernelMetricValues(uint64_t store_id, uint32_t kernel_id)
{
    if (m_kernel_metrics.count(store_id)){
        if( m_kernel_metrics.at(store_id).count(kernel_id)) {
            MetricStore& ms = m_kernel_metrics.at(store_id).at(kernel_id);
            ms.m_metrics_data.clear();
            ms.m_metrics_map.clear();
            ms.m_metrics_by_table_id.clear();
        
            m_kernel_metrics.at(store_id).erase(kernel_id);
        }
    }
}


void
ComputeDataModel::ClearWorkloadMetricValues(uint64_t store_id, uint32_t workload_id)
{
    if (m_workload_metrics.count(store_id)){
        if( m_workload_metrics.at(store_id).count(workload_id)) {
            MetricStore& ms = m_workload_metrics.at(store_id).at(workload_id);
            ms.m_metrics_data.clear();
            ms.m_metrics_map.clear();
            ms.m_metrics_by_table_id.clear();
        
            m_workload_metrics.at(store_id).erase(workload_id);
        }
    }
}

std::shared_ptr<MetricValue>
ComputeDataModel::GetWorkloadMetricValue(uint64_t store_id, uint32_t workload_id,
                                 uint32_t category_id, uint32_t table_id,
                                 uint32_t entry_id) const
{
    MetricId metric_id{ category_id , table_id, entry_id};

    return GetWorkloadMetricValue(store_id, workload_id, metric_id);
}

std::shared_ptr<MetricValue>
ComputeDataModel::GetWorkloadMetricValue(uint64_t store_id, uint32_t workload_id,
                                         MetricId metric_id) const
{
    if(m_workload_metrics.count(store_id) &&
       m_workload_metrics.at(store_id).count(workload_id) &&
       m_workload_metrics.at(store_id).at(workload_id).m_metrics_map.count(metric_id))
    {
        return m_workload_metrics.at(store_id)
            .at(workload_id)
            .m_metrics_map.at(metric_id);
    }

    return nullptr;
}

std::shared_ptr<MetricValue>
ComputeDataModel::GetKernelMetricValue(uint64_t store_id, uint32_t kernel_id,
                                 uint32_t category_id, uint32_t table_id,
                                 uint32_t entry_id) const
{
    MetricId metric_id{ category_id , table_id, entry_id};

    return GetKernelMetricValue(store_id, kernel_id, metric_id);
}

std::shared_ptr<MetricValue>
ComputeDataModel::GetKernelMetricValue(uint64_t store_id, uint32_t kernel_id,
                                 MetricId metric_id) const
{
    if(m_kernel_metrics.count(store_id) &&
       m_kernel_metrics.at(store_id).count(kernel_id) &&
       m_kernel_metrics.at(store_id).at(kernel_id).m_metrics_map.count(metric_id))
    {
        return m_kernel_metrics.at(store_id).at(kernel_id).m_metrics_map.at(metric_id);
    }

    return nullptr;
}

ComputeDataModel::MetricValuesByEntryId*
ComputeDataModel::GetKernelMetricValuesByTable(uint64_t store_id, uint32_t kernel_id,
                                         uint32_t category_id, uint32_t table_id)
{
    uint64_t table_key = MetricId::GetTableKey(category_id, table_id);
    return GetKernelMetricValuesByTable(store_id, kernel_id, table_key);
}

ComputeDataModel::MetricValuesByEntryId*
ComputeDataModel::GetKernelMetricValuesByTable(uint64_t store_id, uint32_t kernel_id,
                                               uint64_t table_key)
{
    if(m_kernel_metrics.count(store_id) &&
       m_kernel_metrics.at(store_id).count(kernel_id) &&
       m_kernel_metrics.at(store_id).at(kernel_id).m_metrics_by_table_id.count(table_key))
    {
        return &m_kernel_metrics.at(store_id).at(kernel_id).m_metrics_by_table_id.at(
            table_key);
    }
    return nullptr;
}

std::vector<const KernelInfo*>
ComputeDataModel::GetKernelInfoList(uint32_t workload_id) const
{
    std::vector<const KernelInfo*> kernel_info_list;
    if(m_workloads.count(workload_id))
    {
        kernel_info_list = m_workloads.at(workload_id).ordered_kernels;
    }
    return kernel_info_list;
}

const KernelInfo*
ComputeDataModel::GetKernelInfo(uint32_t workload_id, uint32_t kernel_id) const
{
    if(m_workloads.count(workload_id))
    {
        const WorkloadInfo& workload = m_workloads.at(workload_id);
        if(workload.kernels.count(kernel_id))
            return &workload.kernels.at(kernel_id);
    }
    return nullptr;
}

KernelInfo*
ComputeDataModel::GetKernelInfoMutable(uint32_t workload_id, uint32_t kernel_id)
{
    if(m_workloads.count(workload_id))
    {
        WorkloadInfo& workload = m_workloads.at(workload_id);
        if(workload.kernels.count(kernel_id))
            return &workload.kernels.at(kernel_id);
    }
    return nullptr;
}

ComputeKernelSelectionTable&
ComputeDataModel::GetKernelSelectionTable()
{
    return m_kernel_selection_table;
}

const AvailableMetrics::Entry*
ComputeDataModel::FindMetricByUuid(const WorkloadInfo& workload, uint64_t metric_uuid)
{
    std::unordered_map<uint64_t, const AvailableMetrics::Entry*>::const_iterator it =
        workload.available_metrics.by_uuid.find(metric_uuid);
    return it != workload.available_metrics.by_uuid.end() ? it->second : nullptr;
}

std::vector<const AvailableMetrics::Entry*>
ComputeDataModel::FindMetrics(const WorkloadInfo& workload, const std::string& id)
{
    std::vector<const AvailableMetrics::Entry*> matches;
    if(id.empty())
    {
        return matches;
    }
    std::vector<const AvailableMetrics::Entry*> library_matches;
    for(const AvailableMetrics::Entry& entry : workload.available_metrics.list)
    {
        if(entry.metric_id == id)
        {
            matches.push_back(&entry);
        }
        else if(entry.library_id == id)
        {
            library_matches.push_back(&entry);
        }
    }
    return matches.empty() ? library_matches : matches;
}

const AvailableMetrics::Category*
ComputeDataModel::FindCategory(const WorkloadInfo& workload, const std::string& name)
{
    for(const AvailableMetrics::Category* category :
        workload.available_metrics.ordered_categories)
    {
        if(category->name == name)
        {
            return category;
        }
    }
    return nullptr;
}

const AvailableMetrics::Table*
ComputeDataModel::FindTable(const AvailableMetrics::Category& category,
                            const std::string&                name)
{
    for(const AvailableMetrics::Table* table : category.ordered_tables)
    {
        if(table->name == name)
        {
            return table;
        }
    }
    return nullptr;
}

const AvailableMetrics::Category*
ComputeDataModel::CategoryOf(const WorkloadInfo&            workload,
                             const AvailableMetrics::Entry& entry)
{
    std::unordered_map<uint32_t, AvailableMetrics::Category>::const_iterator it =
        workload.available_metrics.tree.find(entry.category_id);
    return it != workload.available_metrics.tree.end() ? &it->second : nullptr;
}

const AvailableMetrics::Table*
ComputeDataModel::TableOf(const WorkloadInfo&            workload,
                          const AvailableMetrics::Entry& entry)
{
    const AvailableMetrics::Category* category = CategoryOf(workload, entry);
    if(!category)
    {
        return nullptr;
    }
    std::unordered_map<uint32_t, AvailableMetrics::Table>::const_iterator it =
        category->tables.find(entry.table_id);
    return it != category->tables.end() ? &it->second : nullptr;
}

const WorkloadInfo*
ComputeDataModel::FindWorkloadWithMetric(uint32_t        preferred_workload_id,
                                         const MetricId& id) const
{
    const WorkloadInfo* preferred = GetWorkload(preferred_workload_id);
    if(preferred && GetMetricInfo(*preferred, id))
    {
        return preferred;
    }
    for(const WorkloadInfo* workload : m_ordered_workloads)
    {
        if(GetMetricInfo(*workload, id))
        {
            return workload;
        }
    }
    return nullptr;
}

uint64_t
ComputeDataModel::GetSpeedOfLightTableKey() const
{
    for(const WorkloadInfo* workload : m_ordered_workloads)
    {
        const AvailableMetrics::Category* category =
            FindCategory(*workload, METRIC_CATEGORY_SPEED_OF_LIGHT);
        if(category && !category->ordered_tables.empty())
        {
            return MetricId::GetTableKey(category->id, category->ordered_tables.front()->id);
        }
    }
    // The controller's handles start at 1.
    return MetricId::GetTableKey(0, 0);
}
}  // namespace View
}  // namespace RocProfVis
