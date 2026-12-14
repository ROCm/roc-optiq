// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_widget.h"

#include <optional>

namespace RocProfVis
{
namespace View
{

struct FlexItem
{
    static constexpr float DEFAULT_MIN_WIDTH = 500.0f;
    static constexpr float DEFAULT_HEIGHT    = 0.0f;
    static constexpr float DEFAULT_FLEX_GROW = 1.0f;

    std::string                id;
    std::shared_ptr<RocWidget> widget;
    float                      min_width = DEFAULT_MIN_WIDTH;
    float                      height    = DEFAULT_HEIGHT;
    float                      flex_grow = DEFAULT_FLEX_GROW;
    bool                       full_row  = false;
};

class FlexContainer : public RocWidget
{
public:
    static constexpr float DEFAULT_GAP = 8.0f;

    void      Render() override;
    FlexItem* GetItem(const std::string& id);

    std::vector<FlexItem> items;
    float                 gap = DEFAULT_GAP;
    // Space between wrapped rows, on top of the item spacing; gap when unset.
    std::optional<float> row_gap;

    // True: transparent items with a separator between siblings (one outer card).
    // False (default): each item paints its own card.
    bool subcomponent_layout = false;
    // True: rows and items join the parent's keyboard navigation instead of being
    // stops of their own, so navigation does not outline them.
    bool nav_flattened = false;
};

}  // namespace View
}  // namespace RocProfVis
