// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace RocProfVis
{
namespace View
{

// Relational memory-chart layout ("nodes + edges"), mirroring the shape stored
// in the compute_workload table: a set of block rows and arrow (relation) rows.
// Blocks are keyed by a unique string id (e.g. "l2", "data_fabric"), arrows name
// their endpoints by those ids, and both reference metrics by their id (see
// MemChartMetricRef).

// Direction of an arrow relative to its declared (from -> to) endpoints.
enum class MemChartArrowDir : uint8_t
{
    kForward,   // from -> to
    kBackward,  // to -> from
    kBoth,      // bidirectional
};

// Theme-independent color slot for a content row or arrow. Resolved from the
// layout `category` (or inferred from the label). Mapped to an ImU32 via the
// chart palette, which is rebuilt on theme change.
enum class MemChartColorKind : uint8_t
{
    kNeutral = 0,
    kRead,
    kWrite,
    kAtomic,
    kUtil,
    kHit,
    kStall,
};

// The memory chart metrics' category, looked up by name.
constexpr const char* METRIC_CATEGORY_MEMORY_CHART = "Memory Chart";

// First layout version whose `scope` lists column ranges. Earlier versions
// split one list of labels at block ids.
constexpr int32_t kMemChartColumnScopeVersion = 2;

// A reference to a metric by its id or metric library id (e.g. "3.1.0" or
// "vl1d.hit_rate"), held in `metric_id` when `valid` is true. `metric_name` is
// the database name used to find the real metric when remapping is enabled.
struct MemChartMetricRef
{
    bool        valid = false;
    std::string metric_id;
    std::string metric_name;
    // The database key of the metric the ref names in the open workload; none
    // until it is looked up, or when the workload lacks it.
    std::optional<uint64_t> metric_uuid;
};

// Result of looking up one template metric by name.
enum class MemChartRemapStatus : uint8_t
{
    kReplaced = 0,  // `metric_id` was replaced with the matching metric's.
    kEmptyName,     // The template metric has no metric_name.
    kNoMatch,       // No memory chart metric has that name.
    kAmbiguous,     // More than one memory chart metric has that name.
};

// A template metric that was not remapped. `template_id` is the id read
// from the template. A miss or an ambiguous name also clears the ref's `valid`
// flag; an empty metric_name leaves that id valid. `match_ids` lists the
// matching ids when ambiguous.
struct MemChartRemapFailure
{
    std::string              template_id;
    std::string              metric_name;
    MemChartRemapStatus      status = MemChartRemapStatus::kNoMatch;
    std::vector<std::string> match_ids;
};

// Metric names of the open workload's "Memory Chart" category. Entries in other
// categories are ignored, so a name that also exists outside it still resolves
// to the single memory chart row.
class MemChartMetricNameIndex
{
public:
    struct Metric
    {
        std::string metric_id;
        uint64_t    metric_uuid = 0;
    };

    void Add(const std::string& name, const std::string& category_name,
             const std::string& metric_id, uint64_t metric_uuid);

    // Clears `metric` and `match_ids`. Returns kReplaced, kNoMatch, or
    // kAmbiguous. An empty name is the caller's concern (kEmptyName).
    MemChartRemapStatus Lookup(const std::string& metric_name, Metric& metric,
                               std::vector<std::string>& match_ids) const;

private:
    std::unordered_map<std::string, std::vector<Metric>> m_by_name;
};

// One line inside a block. All fields optional: `title` overrides the metric's
// name, `unit` overrides the entry's unit suffix, and `category`
// (read/write/atomic/util/hit/stall/neutral) sets the accent color (else inferred
// from the label).
struct MemChartContentItem
{
    MemChartMetricRef metric;
    std::string       title;
    std::string       category;
    std::string       unit;

    // Render cache: resolved label/value strings, refreshed on layout load and
    // on metric fetch (not recomputed per frame).
    std::string       cached_label;
    std::string       cached_value;
    MemChartColorKind cached_color_kind = MemChartColorKind::kNeutral;
    uint32_t          cached_color      = 0;  // Palette ImU32 for cached_color_kind.
};

struct MemChartBlock
{
    std::string                      id;           // Unique, non-empty; arrows reference blocks by it.
    int32_t                          column = 0;   // Meaningful for top-level blocks; propagated to children at layout.
    int32_t                          row    = 0;   // Grid row band: 0 = main row, <0 above it, >0 below it. Propagated to children at layout.
    int32_t                          order  = -1;  // Sort key within a column/parent; -1 = declaration order.
    std::string                      title;
    std::vector<MemChartContentItem> content;   // Leaf metric rows.
    std::vector<MemChartBlock>       children;  // Nested blocks: a block with children is a container box.

    // Geometry assigned during layout (local canvas space).
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;

    // X positions where arrows attach: the top-level ancestor's box edges, so a
    // connection to a nested block terminates at the outer box rather than
    // entering it. For a top-level block these are its own edges.
    float conn_left = 0.0f, conn_right = 0.0f;

    bool IsContainer() const { return !children.empty(); }

    float Right() const { return x + w; }
    float Bottom() const { return y + h; }
    float MidX() const { return x + (w * 0.5f); }
    float MidY() const { return y + (h * 0.5f); }
};

struct MemChartArrow
{
    std::string       from;      // Source block id.
    std::string       to;        // Destination block id.
    MemChartArrowDir  direction = MemChartArrowDir::kForward;
    MemChartMetricRef metric;
    std::string       title;     // Optional label override; else the metric name.
    std::string       category;  // read/write/atomic/... selects color; else inferred.
    // Optional. Arrows between the same two columns that share a group name are
    // drawn inside one box titled with it.
    std::string       group;

    // Render cache: resolved label/value strings, refreshed on layout load and
    // on metric fetch (not recomputed per frame).
    std::string       cached_label;
    std::string       cached_value;
    MemChartColorKind cached_color_kind = MemChartColorKind::kNeutral;
    uint32_t          cached_color      = 0;  // Palette ImU32 for cached_color_kind.

    // Endpoints resolved from `from`/`to` by the view on layout load. They point
    // into the view's own copy of the blocks and are rebuilt on every load, so
    // they must not be used from any other copy of the layout.
    const MemChartBlock* from_block = nullptr;
    const MemChartBlock* to_block   = nullptr;
};

// A titled box drawn around a container block's children. Populated during
// layout (one per container block).
struct MemChartGroupBox
{
    std::string title;
    float       x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

// A labelled bracket drawn above the main row across the columns
// [first_column, last_column], e.g. "GPU (XCD)" over the cache columns. Both
// scope formats parse into this.
struct MemChartScope
{
    std::string label;
    int32_t     first_column = 0;
    int32_t     last_column  = 0;
};

struct MemChartLayout
{
    // Major version. A string version such as "1.0.0" reads as its leading number.
    int version = 1;

    std::vector<MemChartBlock> blocks;
    std::vector<MemChartArrow> arrows;
    std::vector<MemChartScope> scopes;

    // Parse a layout from JSON text. On success returns true and fills `out`;
    // on failure returns false and (when non-null) sets `error`. Fails when a
    // block's id is missing, not a string, or duplicated, or when an arrow's
    // `from`/`to` doesn't name an existing block. A `scope` that can't be
    // resolved is dropped instead, since the chart is still correct without it.
    static bool ParseFromString(const std::string& json_text, MemChartLayout& out,
                                std::string* error);

    MemChartBlock*       FindBlock(const std::string& id);
    const MemChartBlock* FindBlock(const std::string& id) const;

    // Point each metric at the memory chart metric of its metric_name. Refs with no metric are skipped. A miss or an ambiguous name
    // invalidates the ref so a reused template id cannot resolve. An empty
    // metric_name keeps the authored id. Every unsuccessful lookup is appended
    // to `failures`.
    void RemapMetricIds(const MemChartMetricNameIndex&     index,
                        std::vector<MemChartRemapFailure>& failures);
};

}  // namespace View
}  // namespace RocProfVis
