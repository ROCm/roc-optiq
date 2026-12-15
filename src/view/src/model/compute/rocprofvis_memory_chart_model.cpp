// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_memory_chart_model.h"

#include "json.h"

#include <algorithm>
#include <charconv>
#include <unordered_set>

namespace RocProfVis
{
namespace View
{

namespace
{

std::string
ReadString(jt::Json& node, const char* key, const std::string& fallback = "")
{
    if(node.isObject() && node.contains(key))
    {
        jt::Json& value = node[key];
        if(value.isString())
        {
            return value.getString();
        }
    }
    return fallback;
}

int32_t
ReadInt(jt::Json& node, const char* key, int32_t fallback)
{
    if(node.isObject() && node.contains(key))
    {
        jt::Json& value = node[key];
        if(value.isNumber())
        {
            return static_cast<int32_t>(value.getNumber());
        }
    }
    return fallback;
}

// The layout's major version: a number, or the leading number of a string
// such as "1.0.0".
int32_t
ReadMajorVersion(jt::Json& node, int32_t fallback)
{
    if(node.isObject() && node.contains("version"))
    {
        jt::Json& value = node["version"];
        if(value.isNumber())
        {
            return static_cast<int32_t>(value.getNumber());
        }
        if(value.isString())
        {
            const std::string&     text  = value.getString();
            int32_t                major = 0;
            std::from_chars_result parsed =
                std::from_chars(text.data(), text.data() + text.size(), major);
            if(parsed.ec == std::errc() && parsed.ptr != text.data())
            {
                return major;
            }
        }
    }
    return fallback;
}

// A metric reference is the metric's full dotted id ("category.table.entry").
MemChartMetricRef
ParseMetricRef(jt::Json& value)
{
    MemChartMetricRef ref;
    if(value.isString())
    {
        ref.metric_id = value.getString();
        ref.valid     = !ref.metric_id.empty();
    }
    return ref;
}

MemChartMetricRef
ReadMetricRef(jt::Json& node, const char* key)
{
    if(node.isObject() && node.contains(key))
    {
        return ParseMetricRef(node[key]);
    }
    return MemChartMetricRef{};
}

MemChartArrowDir
ParseDirection(const std::string& text)
{
    if(text == "backward" || text == "2to1" || text == "reverse") return MemChartArrowDir::kBackward;
    if(text == "both" || text == "bi" || text == "bidirectional") return MemChartArrowDir::kBoth;
    return MemChartArrowDir::kForward;
}

// Content is an array whose elements are either a bare metric ref (a dotted-id
// string) or an object { "metric_id": <ref>, "title": <string> }.
MemChartContentItem
ParseContentItem(jt::Json& element)
{
    MemChartContentItem item;
    if(element.isObject())
    {
        item.metric             = ReadMetricRef(element, "metric_id");
        item.metric.metric_name = ReadString(element, "metric_name");
        item.title              = ReadString(element, "title");
        item.category = ReadString(element, "category");
        item.unit     = ReadString(element, "unit");
    }
    else
    {
        item.metric = ParseMetricRef(element);
    }
    return item;
}

MemChartBlock
ParseBlock(jt::Json& node)
{
    MemChartBlock block;
    block.id     = ReadString(node, "id");  // Non-string ids read as "" and are rejected.
    block.column = ReadInt(node, "column", 0);
    block.row    = ReadInt(node, "row", 0);
    block.order  = ReadInt(node, "order", -1);
    block.title  = ReadString(node, "title");

    if(node.isObject() && node.contains("content"))
    {
        jt::Json& content = node["content"];
        if(content.isArray())
        {
            for(jt::Json& element : content.getArray())
            {
                block.content.push_back(ParseContentItem(element));
            }
        }
    }

    // Nested blocks: a block with children is a container box.
    if(node.isObject() && node.contains("children"))
    {
        jt::Json& children = node["children"];
        if(children.isArray())
        {
            for(jt::Json& child : children.getArray())
            {
                block.children.push_back(ParseBlock(child));
            }
        }
    }
    return block;
}

MemChartArrow
ParseArrow(jt::Json& node)
{
    MemChartArrow arrow;
    arrow.from      = ReadString(node, "from");
    arrow.to        = ReadString(node, "to");
    arrow.direction = ParseDirection(ReadString(node, "direction", "forward"));
    arrow.metric             = ReadMetricRef(node, "metric_id");
    arrow.metric.metric_name = ReadString(node, "metric_name");
    arrow.title              = ReadString(node, "title");
    arrow.category  = ReadString(node, "category");
    arrow.group     = ReadString(node, "group");
    return arrow;
}

MemChartBlock*
FindInBlocks(std::vector<MemChartBlock>& blocks, const std::string& id)
{
    for(MemChartBlock& block : blocks)
    {
        if(block.id == id)
        {
            return &block;
        }
        MemChartBlock* found = FindInBlocks(block.children, id);
        if(found)
        {
            return found;
        }
    }
    return nullptr;
}

// Column of the top-level block that is, or contains, block `id`.
bool
TopLevelColumn(const std::vector<MemChartBlock>& blocks, const std::string& id,
               int32_t& column)
{
    for(const MemChartBlock& block : blocks)
    {
        if(block.id == id ||
           FindInBlocks(const_cast<std::vector<MemChartBlock>&>(block.children), id))
        {
            column = block.column;
            return true;
        }
    }
    return false;
}

// Version 1 scope: { "labels": [...], "split": "<block id>" or ["<id>", ...] }.
// Each split block starts the next label's columns; the first label starts at
// the leftmost column and the last runs to the rightmost.
void
ParseSplitScopes(jt::Json& scope, const std::vector<MemChartBlock>& blocks,
                 std::vector<MemChartScope>& out)
{
    if(!scope.isObject() || !scope.contains("labels") || !scope["labels"].isArray())
    {
        return;
    }

    std::vector<std::string> split_ids;
    if(scope.contains("split"))
    {
        jt::Json& split = scope["split"];
        if(split.isString())
        {
            split_ids.push_back(split.getString());
        }
        else if(split.isArray())
        {
            for(jt::Json& id : split.getArray())
            {
                split_ids.push_back(id.isString() ? id.getString() : std::string());
            }
        }
    }

    std::vector<int32_t> split_columns;
    for(const std::string& id : split_ids)
    {
        int32_t column = 0;
        if(!TopLevelColumn(blocks, id, column))
        {
            return;
        }
        split_columns.push_back(column);
    }
    std::sort(split_columns.begin(), split_columns.end());
    split_columns.erase(std::unique(split_columns.begin(), split_columns.end()),
                        split_columns.end());

    int32_t min_column = blocks.front().column;
    int32_t max_column = blocks.front().column;
    for(const MemChartBlock& block : blocks)
    {
        min_column = std::min(min_column, block.column);
        max_column = std::max(max_column, block.column);
    }

    std::vector<jt::Json>& labels = scope["labels"].getArray();
    int32_t                first  = min_column;
    for(size_t i = 0; i < labels.size() && i <= split_columns.size(); ++i)
    {
        int32_t last = i < split_columns.size() ? split_columns[i] - 1 : max_column;
        if(labels[i].isString() && first <= last)
        {
            out.push_back({labels[i].getString(), first, last});
        }
        if(i < split_columns.size())
        {
            first = split_columns[i];
        }
    }
}

// Later scopes: [ { "label": "...", "columns": [first, last] }, ... ], with an
// inclusive column range.
void
ParseColumnScopes(jt::Json& scope, std::vector<MemChartScope>& out)
{
    if(!scope.isArray())
    {
        return;
    }
    for(jt::Json& entry : scope.getArray())
    {
        if(!entry.isObject() || !entry.contains("columns") || !entry["columns"].isArray())
        {
            continue;
        }
        std::vector<jt::Json>& range = entry["columns"].getArray();
        if(range.empty() || !range.front().isNumber() || !range.back().isNumber())
        {
            continue;
        }
        int32_t first = static_cast<int32_t>(range.front().getNumber());
        int32_t last  = static_cast<int32_t>(range.back().getNumber());
        if(first > last)
        {
            std::swap(first, last);
        }
        out.push_back({ReadString(entry, "label"), first, last});
    }
}

// Gather every block id in the tree (nested blocks are arrow endpoints too),
// rejecting missing and duplicate ids.
bool
CollectBlockIds(const std::vector<MemChartBlock>& blocks, std::unordered_set<std::string>& ids,
                std::string& error)
{
    for(const MemChartBlock& block : blocks)
    {
        if(block.id.empty())
        {
            error = "block '" + block.title + "' has a missing or non-string id";
            return false;
        }
        if(!ids.insert(block.id).second)
        {
            error = "duplicate block id '" + block.id + "'";
            return false;
        }
        if(!CollectBlockIds(block.children, ids, error))
        {
            return false;
        }
    }
    return true;
}

bool
ValidateArrowEndpoint(const std::unordered_set<std::string>& ids, const std::string& id,
                      const char* key, size_t arrow_index, std::string& error)
{
    std::string where = "arrow " + std::to_string(arrow_index) + " '" + key + "'";
    if(id.empty())
    {
        error = where + " is missing or not a string";
        return false;
    }
    if(ids.count(id) == 0)
    {
        error = where + " references unknown block '" + id + "'";
        return false;
    }
    return true;
}

}  // namespace

bool
MemChartLayout::ParseFromString(const std::string& json_text, MemChartLayout& out,
                                std::string* error)
{
    std::pair<jt::Json::Status, jt::Json> parsed = jt::Json::parse(json_text);
    if(parsed.first != jt::Json::success)
    {
        if(error)
        {
            *error = jt::Json::StatusToString(parsed.first);
        }
        return false;
    }

    jt::Json& root = parsed.second;
    if(!root.isObject())
    {
        if(error)
        {
            *error = "root is not an object";
        }
        return false;
    }

    MemChartLayout layout;
    layout.version = ReadMajorVersion(root, 1);

    if(root.contains("blocks"))
    {
        jt::Json& blocks = root["blocks"];
        if(blocks.isArray())
        {
            for(jt::Json& block_json : blocks.getArray())
            {
                layout.blocks.push_back(ParseBlock(block_json));
            }
        }
    }

    if(root.contains("arrows"))
    {
        jt::Json& arrows = root["arrows"];
        if(arrows.isArray())
        {
            for(jt::Json& arrow_json : arrows.getArray())
            {
                layout.arrows.push_back(ParseArrow(arrow_json));
            }
        }
    }

    if(layout.blocks.empty())
    {
        if(error)
        {
            *error = "no blocks defined";
        }
        return false;
    }

    // Reject rather than render: a bad id would otherwise leave arrows silently
    // disconnected, and failing lets the caller fall back to the next layout.
    std::unordered_set<std::string> ids;
    std::string                     validation_error;
    bool                            valid = CollectBlockIds(layout.blocks, ids, validation_error);
    for(size_t i = 0; valid && i < layout.arrows.size(); ++i)
    {
        const MemChartArrow& arrow = layout.arrows[i];
        valid = ValidateArrowEndpoint(ids, arrow.from, "from", i, validation_error) &&
                ValidateArrowEndpoint(ids, arrow.to, "to", i, validation_error);
    }
    if(!valid)
    {
        if(error)
        {
            *error = validation_error;
        }
        return false;
    }

    if(root.contains("scope"))
    {
        if(layout.version < kMemChartColumnScopeVersion)
        {
            ParseSplitScopes(root["scope"], layout.blocks, layout.scopes);
        }
        else
        {
            ParseColumnScopes(root["scope"], layout.scopes);
        }
    }

    out = std::move(layout);
    return true;
}

MemChartBlock*
MemChartLayout::FindBlock(const std::string& id)
{
    return FindInBlocks(blocks, id);
}

const MemChartBlock*
MemChartLayout::FindBlock(const std::string& id) const
{
    return FindInBlocks(const_cast<std::vector<MemChartBlock>&>(blocks), id);
}

void
MemChartMetricNameIndex::Add(const std::string& name, uint32_t category_id, uint32_t table_id,
                             uint32_t entry_id)
{
    if(category_id != kMemChartMetricCategoryId || name.empty())
    {
        return;
    }
    std::string dotted_id = std::to_string(category_id) + "." + std::to_string(table_id) + "." +
                            std::to_string(entry_id);
    std::vector<std::string>& ids = m_by_name[name];
    for(const std::string& existing : ids)
    {
        if(existing == dotted_id)
        {
            return;
        }
    }
    ids.push_back(std::move(dotted_id));
}

MemChartRemapStatus
MemChartMetricNameIndex::Lookup(const std::string& metric_name, std::string& dotted_id,
                                std::vector<std::string>& match_ids) const
{
    dotted_id.clear();
    match_ids.clear();
    std::unordered_map<std::string, std::vector<std::string>>::const_iterator it =
        m_by_name.find(metric_name);
    if(it == m_by_name.end() || it->second.empty())
    {
        return MemChartRemapStatus::kNoMatch;
    }
    if(it->second.size() == 1)
    {
        dotted_id = it->second.front();
        return MemChartRemapStatus::kReplaced;
    }
    match_ids = it->second;
    return MemChartRemapStatus::kAmbiguous;
}

namespace
{

void
RemapRef(MemChartMetricRef& ref, const MemChartMetricNameIndex& index,
         std::vector<MemChartRemapFailure>& failures)
{
    // A row with no metric is not a lookup. Arrows often name endpoints only.
    if(!ref.valid)
    {
        return;
    }
    if(ref.metric_name.empty())
    {
        failures.push_back(
            { ref.metric_id, ref.metric_name, MemChartRemapStatus::kEmptyName, {} });
        return;
    }

    std::string              dotted_id;
    std::vector<std::string> match_ids;
    MemChartRemapStatus      status = index.Lookup(ref.metric_name, dotted_id, match_ids);
    if(status == MemChartRemapStatus::kReplaced)
    {
        ref.metric_id = std::move(dotted_id);
        return;
    }

    // The template id may now belong to a different metric. Drop the ref so the
    // row renders N/A instead of that metric's value. `metric_id` stays so the
    // failure log can still name the template id.
    ref.valid = false;
    failures.push_back(
        { ref.metric_id, ref.metric_name, status, std::move(match_ids) });
}

void
RemapBlock(MemChartBlock& block, const MemChartMetricNameIndex& index,
           std::vector<MemChartRemapFailure>& failures)
{
    for(MemChartContentItem& item : block.content)
    {
        RemapRef(item.metric, index, failures);
    }
    for(MemChartBlock& child : block.children)
    {
        RemapBlock(child, index, failures);
    }
}

}  // namespace

void
MemChartLayout::RemapMetricIds(const MemChartMetricNameIndex&     index,
                               std::vector<MemChartRemapFailure>& failures)
{
    for(MemChartBlock& block : blocks)
    {
        RemapBlock(block, index, failures);
    }
    for(MemChartArrow& arrow : arrows)
    {
        RemapRef(arrow.metric, index, failures);
    }
}

}  // namespace View
}  // namespace RocProfVis
