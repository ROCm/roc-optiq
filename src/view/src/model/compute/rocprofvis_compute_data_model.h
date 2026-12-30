// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_compute_model_types.h"
#include <map>
#include <memory>
#include <unordered_map>

namespace RocProfVis
{
namespace View
{

class ComputeKernelSelectionTable
{
public:
    ComputeKernelSelectionTable();
    ~ComputeKernelSelectionTable() = default;

    const std::vector<std::string>&              GetTableHeader() const;
    const std::vector<std::vector<std::string>>& GetTableData() const;

    const ComputeTableInfo& GetTableInfo() const;
    ComputeTableInfo& GetTableInfoMutable();

    void SetTableInfo(const ComputeTableInfo& info);

    void Clear();

private:
    ComputeTableInfo m_table_info;
};

class ComputeDataModel
{
public:
    using MetricValuesByEntryId = std::map<uint32_t, std::shared_ptr<MetricValue>>;

    ComputeDataModel();
    ~ComputeDataModel() = default;

    const std::vector<const WorkloadInfo*>& GetWorkloadList() const;
    const WorkloadInfo* GetWorkload(uint32_t workload_id) const;
    WorkloadInfo* GetWorkloadMutable(uint32_t workload_id);

    const AnalysisInfo& GetAnalysisInfo() const;
    void                SetAnalysisInfo(AnalysisInfo& analysis_info);

    const std::vector<std::shared_ptr<MetricValue>>* GetKernelMetricsData(
        uint64_t store_id, uint32_t kernel_id) const;

    void AddWorkload(WorkloadInfo& workload);
    bool AddMetricValue(uint64_t                                   store_id,
                        rocprofvis_controller_metric_source_type_t source_type,
                        uint32_t workload_id, uint32_t kernel_id, uint32_t category_id,
                        uint32_t table_id, uint32_t entry_id, std::string& value_name,
                        double value);

    // Accessor methods for metric values, by workload or kernel.

    // Workload metric accessors
    std::shared_ptr<MetricValue> GetWorkloadMetricValue(uint64_t store_id,
                                                        uint32_t workload_id,
                                                        uint32_t category_id,
                                                        uint32_t table_id,
                                                        uint32_t entry_id) const;
    std::shared_ptr<MetricValue> GetWorkloadMetricValue(uint64_t store_id,
                                                        uint32_t workload_id,
                                                        MetricId metric_id) const;

    // Kernel metric accessors
    std::shared_ptr<MetricValue> GetKernelMetricValue(uint64_t store_id,
                                                      uint32_t kernel_id,
                                                      uint32_t category_id,
                                                      uint32_t table_id,
                                                      uint32_t entry_id) const;
    std::shared_ptr<MetricValue> GetKernelMetricValue(uint64_t store_id,
                                                      uint32_t kernel_id,
                                                      MetricId metric_id) const;

    MetricValuesByEntryId* GetKernelMetricValuesByTable(uint64_t store_id,
                                                        uint32_t kernel_id,
                                                        uint32_t category_id,
                                                        uint32_t table_id);
    MetricValuesByEntryId* GetKernelMetricValuesByTable(uint64_t store_id,
                                                        uint32_t kernel_id,
                                                        uint64_t table_key);

    const AvailableMetrics::Entry* GetMetricInfo(uint32_t workload_id,
                                                 uint32_t category_id, uint32_t table_id,
                                                 uint32_t entry_id) const;

    const AvailableMetrics::Entry* GetMetricInfo(uint32_t        workload_id,
                                                 const MetricId& id) const;

    static const AvailableMetrics::Entry* GetMetricInfo(const WorkloadInfo& workload,
                                                        uint32_t            category_id,
                                                        uint32_t            table_id,
                                                        uint32_t            entry_id);

    static const AvailableMetrics::Entry* GetMetricInfo(const WorkloadInfo& workload,
                                                        const MetricId&     id);

    // The metric whose database key is `metric_uuid`; null when there is none.
    static const AvailableMetrics::Entry* FindMetricByUuid(const WorkloadInfo& workload,
                                                           uint64_t metric_uuid);

    // Every metric whose id is `id`, in listing order; when there is none, those
    // whose metric library id it is. Ids are compared whole.
    static std::vector<const AvailableMetrics::Entry*> FindMetrics(
        const WorkloadInfo& workload, const std::string& id);

    // `workload`'s category / table of this name; null when there is none.
    static const AvailableMetrics::Category* FindCategory(const WorkloadInfo& workload,
                                                          const std::string&  name);
    static const AvailableMetrics::Table*    FindTable(
        const AvailableMetrics::Category& category, const std::string& name);

    // The category / table `entry` is listed in; null when `workload` lacks it.
    static const AvailableMetrics::Category* CategoryOf(
        const WorkloadInfo& workload, const AvailableMetrics::Entry& entry);
    static const AvailableMetrics::Table* TableOf(const WorkloadInfo&            workload,
                                                  const AvailableMetrics::Entry& entry);

    // The workload to look a metric handle up in: `preferred_workload_id` when
    // it has the metric, else the first that does; null when none does.
    const WorkloadInfo* FindWorkloadWithMetric(uint32_t        preferred_workload_id,
                                               const MetricId& id) const;

    // MetricId::GetTableKey of the headline table: the first one of the "System
    // Speed-of-Light" category. A key no table has when there is none.
    uint64_t GetSpeedOfLightTableKey() const;

    // Clear entire model (workloads, metrics, tables, etc)
    void Clear();
    // Clear all kernel and workload metric values for all stores (clients)
    void ClearAllMetricValues();

    // Clear metric values for a specific store (client)
    void ClearKernelMetricValues(uint64_t store_id);
    // Clear metric values for a specific store and kernel
    void ClearKernelMetricValues(uint64_t store_id, uint32_t kernel_id);

    // Clear metric values for a specific store (client)
    void ClearWorkloadMetricValues(uint64_t store_id);
    // Clear metric values for a specific store and workload
    void ClearWorkloadMetricValues(uint64_t store_id, uint32_t workload_id);

    ComputeKernelSelectionTable& GetKernelSelectionTable();

    std::vector<const KernelInfo*> GetKernelInfoList(uint32_t workload_id) const;

    const KernelInfo* GetKernelInfo(uint32_t workload_id, uint32_t kernel_id) const;
    KernelInfo*       GetKernelInfoMutable(uint32_t workload_id, uint32_t kernel_id);

private:
    void OrderAvailableMetrics(WorkloadInfo& workload);
    void OrderKernels(WorkloadInfo& workload);
    void OrderWorkloads();

    std::unordered_map<uint32_t, WorkloadInfo> m_workloads;
    std::vector<const WorkloadInfo*>           m_ordered_workloads;  // built from map values; never null
    AnalysisInfo                               m_analysis_info;

    struct MetricStore
    {
        std::vector<std::shared_ptr<MetricValue>> m_metrics_data;

        // Look up map to find metric by its handles, key is generated by
        // MetricId struct
        std::unordered_map<MetricId, std::shared_ptr<MetricValue>, MetricIdHash>
            m_metrics_map;

        // Look up map to find list of metric by table, key is generated by
        // MetricId struct
        std::unordered_map<uint64_t, MetricValuesByEntryId> m_metrics_by_table_id;
    };

    // Map of metrics organized by kernel_id
    using IdToMetricStoreMap = std::unordered_map<uint32_t, MetricStore>;

    // Maps of metrics organized by store_id (client id)
    std::unordered_map<uint64_t, IdToMetricStoreMap> m_kernel_metrics;
    std::unordered_map<uint64_t, IdToMetricStoreMap> m_workload_metrics;

    ComputeKernelSelectionTable m_kernel_selection_table;
};

}  // namespace View
}  // namespace RocProfVis
