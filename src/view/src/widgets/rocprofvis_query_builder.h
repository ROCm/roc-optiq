// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "model/compute/rocprofvis_compute_model_types.h"
#include "rocprofvis_widget.h"
#include <optional>
#include <string>
#include <vector>
#include <functional>


namespace RocProfVis
{
namespace View
{

class QueryBuilder : public RocWidget
{
public:
    QueryBuilder();

    void Render() override;
    void Show(std::function<void(const std::string&)> on_confirm_callback,
              std::function<void()> on_cancel_callback = nullptr);

    void SetWorkload(const WorkloadInfo* workload);

    // The kernel table query for the picked metric, "metric_uuid:value_name";
    // empty until one is picked.
    std::string GetQueryString() const;
    std::string GetMetricName() const;
    std::string GetValueName() const;

    const AvailableMetrics::Entry* GetSelectedMetricInfo() const;

private:
    static constexpr int LEVEL_CATEGORY   = 0;
    static constexpr int LEVEL_TABLE      = 1;
    static constexpr int LEVEL_ENTRY      = 2;
    static constexpr int LEVEL_VALUE_NAME = 3;
    static constexpr int LEVEL_COUNT      = 4;

    struct LevelItem
    {
        uint32_t    id;
        std::string id_str;  // A metric's id; empty at the other levels.
        std::string label;
    };

    void                   RenderTags();
    void                   RenderList();
    std::vector<LevelItem> GetItems() const;
    void                   Select(int level, const LevelItem& item);
    void                   ClearFrom(int level);

    const WorkloadInfo* m_workload = nullptr;

    int                                   m_level         = 0;
    bool                                  m_should_open   = false;
    bool                                  m_scroll_to_end = false;
    std::string                           m_value_name;
    std::vector<std::optional<LevelItem>> m_selections;
    std::function<void(const std::string&)>             m_on_confirm;
    std::function<void()>                               m_on_cancel;
};

}  // namespace View
}  // namespace RocProfVis
