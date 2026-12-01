// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_markdown_parser.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

namespace
{

constexpr size_t  MIN_FENCE_LENGTH   = 3;
constexpr size_t  MIN_RULE_LENGTH    = 3;
constexpr size_t  MAX_ORDERED_DIGITS = 9;
constexpr size_t  MAX_LIST_SPACES    = 4;
constexpr size_t  TASK_MARKER_LENGTH = 3;
constexpr uint8_t MAX_NESTING        = 16;
// Link labels parse inside the surrounding text. This caps that nesting.
constexpr int32_t MAX_INLINE_DEPTH = 16;
// Two markers are bold, or strike when the marker is '~'. One is italic.
constexpr size_t STRONG_RUN = 2;
// One lower bound per marker, per whether it can open, per length mod 3.
constexpr int32_t EMPHASIS_LENGTH_MOD    = 3;
constexpr int32_t EMPHASIS_FLANK_CLASSES = 2;
constexpr int32_t EMPHASIS_MARKER_KINDS  = 3;
constexpr int32_t EMPHASIS_OPENERS_BOTTOM =
    EMPHASIS_MARKER_KINDS * EMPHASIS_FLANK_CLASSES * EMPHASIS_LENGTH_MOD;
constexpr int32_t DECIMAL_BASE = 10;
// A tab advances to the next multiple of this many columns.
constexpr int32_t TAB_COLUMNS             = 4;
constexpr int32_t INDENTED_CODE_COLUMNS   = 4;
constexpr int32_t QUOTE_MARKER_MAX_INDENT = 3;
// Offsets into the drawn text are uint32_t.
constexpr size_t MAX_MARKDOWN_BYTES = 0xffffffffu;
// Past this many steps the parse stops and the view draws the source as plain
// text, so a hostile reply cannot stall the UI thread. A scan that reads ahead
// pays a step per byte it reads, and a match a step per piece it restyles.
constexpr size_t MIN_PARSE_STEPS      = 100000;
constexpr size_t PARSE_STEPS_PER_BYTE = 64;

constexpr size_t      NPOS        = std::string_view::npos;
constexpr const char* BULLET_TEXT = "\xE2\x80\xA2 ";  // U+2022 and a space

bool
is_blank(char c)
{
    return c == ' ' || c == '\t';
}

// The ends of the text count as whitespace.
bool
is_space(char c)
{
    return c == '\0' || c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

bool
is_punct(char c)
{
    return std::ispunct(static_cast<unsigned char>(c)) != 0;
}

bool
starts_with(std::string_view text, std::string_view prefix)
{
    return text.substr(0, prefix.size()) == prefix;
}

size_t
run_length(std::string_view text, size_t at)
{
    size_t length = 0;
    while(at + length < text.size() && text[at + length] == text[at])
    {
        ++length;
    }
    return length;
}

// Bytes of leading spaces and tabs, and the column they reach. A tab advances
// to the next multiple of TAB_COLUMNS, so a list nested with tabs keeps its
// depth.
struct ColumnIndent
{
    size_t  bytes   = 0;
    int32_t columns = 0;
};

ColumnIndent
measure_indent(std::string_view text)
{
    ColumnIndent out;
    while(out.bytes < text.size())
    {
        const char c = text[out.bytes];
        if(c == ' ')
        {
            ++out.columns;
            ++out.bytes;
        }
        else if(c == '\t')
        {
            const int32_t stop = TAB_COLUMNS - (out.columns % TAB_COLUMNS);
            out.columns += stop;
            ++out.bytes;
        }
        else
        {
            break;
        }
    }
    return out;
}

std::string_view
strip_columns(std::string_view text, int32_t columns)
{
    int32_t got   = 0;
    size_t  bytes = 0;
    while(bytes < text.size() && got < columns)
    {
        if(text[bytes] == ' ')
        {
            ++got;
            ++bytes;
        }
        else if(text[bytes] == '\t')
        {
            const int32_t stop = TAB_COLUMNS - (got % TAB_COLUMNS);
            got += stop;
            ++bytes;
        }
        else
        {
            break;
        }
    }
    return text.substr(bytes);
}

std::string_view
trim(std::string_view text)
{
    const size_t first = std::min(text.find_first_not_of(" \t"), text.size());
    const size_t last  = text.find_last_not_of(" \t");
    return last == NPOS ? std::string_view() : text.substr(first, last + 1 - first);
}

// Strips up to max_depth block quote markers and reports how many there were.
std::string_view
strip_quotes(std::string_view line, uint8_t max_depth, uint8_t& depth)
{
    depth = 0;
    while(depth < max_depth)
    {
        const ColumnIndent indent = measure_indent(line);
        if(indent.columns > QUOTE_MARKER_MAX_INDENT || indent.bytes >= line.size() ||
           line[indent.bytes] != '>')
        {
            break;
        }
        ++depth;
        line.remove_prefix(indent.bytes + 1);
        if(!line.empty() && (line[0] == ' ' || line[0] == '\t'))
        {
            line.remove_prefix(1);
        }
    }
    return line;
}

// Three or more of one of - * _, with nothing else but spaces.
bool
is_rule(std::string_view text)
{
    const std::string_view trimmed   = trim(text);
    const char             marker    = trimmed.empty() ? '\0' : trimmed[0];
    const char             allowed[] = { marker, ' ', '\0' };
    return (marker == '-' || marker == '*' || marker == '_') &&
           trimmed.find_first_not_of(allowed) == NPOS &&
           static_cast<size_t>(std::count(trimmed.begin(), trimmed.end(), marker)) >=
               MIN_RULE_LENGTH;
}

// The heading level an underline of = or - gives the paragraph above, or 0.
size_t
setext_level(std::string_view text)
{
    const std::string_view trimmed = trim(text);
    const char             marker  = trimmed.empty() ? '\0' : trimmed[0];
    size_t                 level   = 0;
    if((marker == '=' || marker == '-') && trimmed.find_first_not_of(marker) == NPOS)
    {
        level = marker == '=' ? 1 : 2;
    }
    return level;
}

// The length of a list marker and the space after it, or 0.
size_t
list_marker(std::string_view text, bool& ordered, int32_t& number)
{
    size_t digits = 0;
    number        = 0;
    // Nine digits at most, so number fits an int32_t. A tenth fails the check below.
    while(digits < text.size() && digits < MAX_ORDERED_DIGITS &&
          std::isdigit(static_cast<unsigned char>(text[digits])) != 0)
    {
        number = number * DECIMAL_BASE + static_cast<int32_t>(text[digits] - '0');
        ++digits;
    }
    ordered = digits > 0 && digits < text.size() &&
              (text[digits] == '.' || text[digits] == ')');
    const bool bullet =
        !text.empty() && (text[0] == '-' || text[0] == '*' || text[0] == '+');
    size_t marker = 0;
    if(ordered)
    {
        marker = digits + 1;
    }
    else if(bullet)
    {
        marker = 1;
    }
    const bool spaced = marker > 0 && (marker == text.size() || is_blank(text[marker]));
    return spaced && !is_rule(text) ? marker : 0;
}

std::string_view
heading_text(std::string_view text)
{
    text = trim(text);
    // A closing run of # counts only after a space.
    const size_t last = text.find_last_not_of('#');
    if(last == NPOS)
    {
        text = std::string_view();
    }
    else if(last + 1 < text.size() && is_blank(text[last]))
    {
        text = trim(text.substr(0, last));
    }
    return text;
}

void
split_row(std::string_view row, std::vector<std::string_view>& cells)
{
    cells.clear();
    row = trim(row);
    if(!row.empty() && row.front() == '|')
    {
        row.remove_prefix(1);
    }
    if(!row.empty() && row.back() == '|' &&
       (row.size() < 2 || row[row.size() - 2] != '\\'))
    {
        row.remove_suffix(1);
    }
    size_t start = 0;
    for(size_t at = 0; at <= row.size(); ++at)
    {
        if(at == row.size() || (row[at] == '|' && (at == 0 || row[at - 1] != '\\')))
        {
            cells.push_back(trim(row.substr(start, at - start)));
            start = at + 1;
        }
    }
}

// A table's delimiter row, such as |---|:-:|--:|, and its alignments.
bool
delimiter_row(std::string_view row, std::vector<MarkdownAlignment>& align,
              std::vector<std::string_view>& cells)
{
    align.clear();
    split_row(row, cells);
    bool valid = row.find_first_of("|-") != NPOS;
    for(std::string_view cell : cells)
    {
        const bool             left  = !cell.empty() && cell.front() == ':';
        const bool             right = cell.size() > 1 && cell.back() == ':';
        const std::string_view dashes =
            cell.substr(left ? 1 : 0, cell.size() - (left ? 1 : 0) - (right ? 1 : 0));
        valid = valid && !dashes.empty() && dashes.find_first_not_of('-') == NPOS;
        if(left && right)
        {
            align.push_back(MarkdownAlignment::kCenter);
        }
        else if(right)
        {
            align.push_back(MarkdownAlignment::kRight);
        }
        else
        {
            align.push_back(MarkdownAlignment::kLeft);
        }
    }
    return valid;
}

struct Flanking
{
    bool open  = false;
    bool close = false;
};

// CommonMark's rule for a run of * _ or ~: it opens emphasis when the text it
// wraps starts right after it, and closes when that text ends right before
// it, which keeps `a * b` and `float*, int*` as written. An underscore also
// refuses to open or close inside a word, so snake_case stays whole.
Flanking
flank(std::string_view text, size_t at, size_t length)
{
    const char before = at > 0 ? text[at - 1] : '\0';
    const char after  = at + length < text.size() ? text[at + length] : '\0';
    const bool left =
        !is_space(after) && (!is_punct(after) || is_space(before) || is_punct(before));
    const bool right =
        !is_space(before) && (!is_punct(before) || is_space(after) || is_punct(after));
    Flanking result;
    result.open  = left;
    result.close = right;
    if(text[at] == '_')
    {
        result.open  = left && (!right || is_punct(before));
        result.close = right && (!left || is_punct(after));
    }
    return result;
}

bool
charge(MarkdownParserState& state, size_t steps = 1)
{
    state.steps += steps;
    if(state.steps > state.limit)
    {
        state.failed = true;
        return false;
    }
    return true;
}

void
index_ticks(MarkdownParserState& state, std::string_view text)
{
    if(state.tick_data == text.data() && state.tick_size == text.size())
    {
        return;
    }
    state.tick_runs.clear();
    state.tick_data = text.data();
    state.tick_size = text.size();
    size_t at       = 0;
    while(at < text.size() && !state.failed)
    {
        if(!charge(state))
        {
            return;
        }
        if(text[at] != '`')
        {
            ++at;
            continue;
        }
        size_t length = 0;
        while(at + length < text.size() && text[at + length] == '`')
        {
            ++length;
        }
        state.tick_runs[length].push_back(at);
        at += length;
    }
}

// Where a run of exactly `ticks` backticks starts, at or after `from`.
// The search starts after an opening run, so a longer run is not matched by
// a suffix of itself.
size_t
find_ticks(MarkdownParserState& state, std::string_view text, size_t from, size_t ticks)
{
    if(state.failed)
    {
        return NPOS;
    }
    index_ticks(state, text);
    const std::unordered_map<size_t, std::vector<size_t>>::const_iterator found =
        state.tick_runs.find(ticks);
    if(found == state.tick_runs.end())
    {
        return NPOS;
    }
    const std::vector<size_t>::const_iterator at =
        std::lower_bound(found->second.begin(), found->second.end(), from);
    return at == found->second.end() ? NPOS : *at;
}

// Past the code span starting at `at`, or past its backticks if it never
// closes.
size_t
skip_code_span(MarkdownParserState& state, std::string_view text, size_t at)
{
    const size_t ticks = run_length(text, at);
    const size_t close = find_ticks(state, text, at + ticks, ticks);
    return close == NPOS ? at + ticks : close + ticks;
}

// The ']' closing the '[' at `open`, past nested brackets, escapes, and code.
size_t
find_bracket(MarkdownParserState& state, std::string_view text, size_t open)
{
    int32_t level = 0;
    size_t  at    = open;
    size_t  close = NPOS;
    while(close == NPOS && at < text.size())
    {
        if(!charge(state))
        {
            return NPOS;
        }
        if(text[at] == '\\')
        {
            at += 2;
        }
        else if(text[at] == '`')
        {
            at = skip_code_span(state, text, at);
        }
        else
        {
            if(text[at] == '[')
            {
                ++level;
            }
            else if(text[at] == ']')
            {
                --level;
                if(level == 0)
                {
                    close = at;
                }
            }
            ++at;
        }
    }
    return close;
}

struct Destination
{
    size_t begin = 0;
    size_t end   = 0;
    // Just past the closing parenthesis.
    size_t after = 0;
};

size_t
skip_link_space(std::string_view text, size_t at)
{
    return std::min(text.find_first_not_of(" \t\n", at), text.size());
}

// The (destination "title") after a link label, starting at `at`.
bool
parse_destination(MarkdownParserState& state, std::string_view text, size_t at,
                  Destination& out)
{
    bool   valid = at < text.size() && text[at] == '(';
    size_t i     = valid ? skip_link_space(text, at + 1) : at;
    if(valid && i < text.size() && text[i] == '<')
    {
        // An angle destination holds no line break and no second '<'.
        const size_t close = std::min(text.find_first_of("<>\n", i + 1), text.size());
        valid              = close < text.size() && text[close] == '>';
        out.begin          = i + 1;
        out.end            = valid ? close : i + 1;
        i                  = valid ? close + 1 : close;
    }
    else if(valid)
    {
        out.begin      = i;
        int32_t parens = 0;
        while(i < text.size() && !is_space(text[i]) && (text[i] != ')' || parens > 0))
        {
            if(text[i] == '(')
            {
                ++parens;
            }
            else if(text[i] == ')')
            {
                --parens;
            }
            i += text[i] == '\\' ? 2 : 1;
        }
        i       = std::min(i, text.size());
        out.end = i;
    }
    if(valid)
    {
        i = skip_link_space(text, i);
    }
    if(valid && i < text.size() && (text[i] == '"' || text[i] == '\''))
    {
        const size_t close = text.find(text[i], i + 1);
        valid              = close != NPOS;
        i                  = valid ? skip_link_space(text, close + 1) : text.size();
    }
    valid     = valid && i < text.size() && text[i] == ')';
    out.after = i + 1;
    return charge(state, i - at) && valid;
}

// The length of a bare http://, https://, or www. URL at `at`, or 0. Trailing
// punctuation and an unmatched ')' belong to the sentence around it.
size_t
bare_url_length(MarkdownParserState& state, std::string_view text, size_t at)
{
    const std::string_view rest = text.substr(at);
    const bool starts = starts_with(rest, "https://") || starts_with(rest, "http://") ||
                        starts_with(rest, "www.");
    const bool bounded = at == 0 || is_space(text[at - 1]) || text[at - 1] == '(' ||
                         text[at - 1] == '*' || text[at - 1] == '_';
    size_t end = 0;
    if(starts && bounded)
    {
        while(end < rest.size() && !is_space(rest[end]) && rest[end] != '<')
        {
            ++end;
        }
        if(!charge(state, end))
        {
            end = 0;
        }
        size_t opened =
            static_cast<size_t>(std::count(rest.begin(), rest.begin() + end, '('));
        size_t closed =
            static_cast<size_t>(std::count(rest.begin(), rest.begin() + end, ')'));
        while(end > 0 && (std::strchr("?!.,:;*_~'\"", rest[end - 1]) != nullptr ||
                          (rest[end - 1] == ')' && closed > opened)))
        {
            if(rest[end - 1] == ')')
            {
                --closed;
            }
            --end;
        }
        end = rest.substr(0, end).find('.') != NPOS ? end : 0;
    }
    return end;
}

bool
is_autolink(std::string_view inner)
{
    const bool spaced = inner.find_first_of(" \t\n<") != NPOS;
    const bool scheme = starts_with(inner, "http://") || starts_with(inner, "https://") ||
                        starts_with(inner, "mailto:");
    const bool email = inner.find('@') != NPOS && inner.find('.') != NPOS;
    return !inner.empty() && !spaced && (scheme || email);
}

bool
equals_ignore_case(std::string_view text, std::string_view lower)
{
    if(text.size() != lower.size())
    {
        return false;
    }
    for(size_t i = 0; i < text.size(); ++i)
    {
        const unsigned char byte = static_cast<unsigned char>(text[i]);
        const char          folded =
            byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte - 'A' + 'a') : text[i];
        if(folded != lower[i])
        {
            return false;
        }
    }
    return true;
}

bool
is_break_tag(std::string_view inner)
{
    const std::string_view trimmed = trim(inner);
    return equals_ignore_case(trimmed, "br") || equals_ignore_case(trimmed, "br/") ||
           equals_ignore_case(trimmed, "br /");
}

struct Entity
{
    std::string_view name;
    std::string_view text;
};

constexpr Entity ENTITIES[] = {
    { "&amp;", "&" }, { "&lt;", "<" },   { "&gt;", ">" },   { "&quot;", "\"" },
    { "&#39;", "'" }, { "&apos;", "'" }, { "&nbsp;", " " },
};

}  // namespace

MarkdownParser::MarkdownParser(MarkdownDocument& document)
: m_doc(document)
{}

// False when the text is too large to index or the step budget runs out.
// The caller then draws the source as plain text.
bool
MarkdownParser::Parse(std::string_view source)
{
    assert(source.size() <= MAX_MARKDOWN_BYTES);
    if(source.size() > MAX_MARKDOWN_BYTES)
    {
        m_state.failed = true;
        return false;
    }
    m_state.limit = std::max(source.size() * PARSE_STEPS_PER_BYTE, MIN_PARSE_STEPS);
    size_t start  = 0;
    while(start <= source.size() && !m_state.failed)
    {
        if(!charge(m_state))
        {
            break;
        }
        const size_t     end  = std::min(source.find('\n', start), source.size());
        std::string_view line = source.substr(start, end - start);
        if(!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1);
        }
        Line(line);
        start = end + 1;
    }
    Flush();
    return !m_state.failed;
}

void
MarkdownParser::Line(std::string_view line)
{
    if(m_state.failed)
    {
        return;
    }
    if(m_fence_length > 0 && !CodeLine(line))
    {
        return;
    }
    if(m_indented)
    {
        if(ContinueIndented(line))
        {
            return;
        }
        m_indented = false;
    }

    uint8_t            quote   = 0;
    std::string_view   rest    = strip_quotes(line, MAX_NESTING, quote);
    const ColumnIndent indent  = measure_indent(rest);
    std::string_view   content = rest.substr(indent.bytes);
    if(trim(content).empty())
    {
        Flush();
        m_table = -1;
        m_blank = true;
        return;
    }

    // A paragraph carries on through a line with fewer quote markers,
    // unless that line starts a block of its own.
    if(m_open && quote < m_quote && !StartsBlock(content))
    {
        Continue(content);
        return;
    }
    if(quote != m_quote)
    {
        Flush();
        m_table = -1;
        m_lists.clear();
        m_quote = quote;
    }
    if(m_table >= 0 && content.find('|') != NPOS)
    {
        AddRow(m_doc.blocks[static_cast<size_t>(m_table)], content);
        m_blank = false;
        return;
    }
    m_table = -1;

    // Four columns of indent at the root is a code block. It does not
    // interrupt a paragraph, and a list item keeps its own indent.
    if(!m_open && m_lists.empty() && indent.columns >= INDENTED_CODE_COLUMNS)
    {
        Flush();
        Open(MarkdownBlockKind::kCode);
        m_indented   = true;
        m_code_lines = 0;
        ContinueIndented(line);
        m_blank = false;
        return;
    }

    const bool in_item =
        m_lists.empty() || indent.columns >= m_lists.back().content_indent;
    if(m_open && in_item && setext_level(content) > 0)
    {
        MarkdownBlock& heading = Open(MarkdownBlockKind::kHeading);
        heading.level          = static_cast<uint8_t>(setext_level(content));
        assert(heading.level >= 1 && heading.level <= MARKDOWN_MAX_HEADING_LEVEL);
        Inline(heading.spans, m_paragraph, 0, -1, 0);
        m_paragraph.clear();
        m_open  = false;
        m_blank = false;
        return;
    }

    int32_t content_indent = indent.columns;
    if(!ListItem(content, indent.columns, content_indent))
    {
        if(m_open && !StartsBlock(content))
        {
            Continue(content);
            m_blank = false;
            return;
        }
        while(!m_lists.empty() && indent.columns < m_lists.back().content_indent)
        {
            m_lists.pop_back();
        }
    }
    Content(content, content_indent);
    m_blank = false;
}

// True when this line belongs to the open indented code block.
bool
MarkdownParser::ContinueIndented(std::string_view line)
{
    uint8_t          quote = 0;
    std::string_view rest  = strip_quotes(line, m_quote, quote);
    if(quote < m_quote)
    {
        return false;
    }
    MarkdownBlock& code = m_doc.blocks.back();
    if(trim(rest).empty())
    {
        if(m_code_lines > 0)
        {
            Append(code.spans, "\n", kMarkdownCode, -1);
        }
        ++m_code_lines;
        return true;
    }
    const ColumnIndent indent = measure_indent(rest);
    if(indent.columns < INDENTED_CODE_COLUMNS)
    {
        return false;
    }
    if(m_code_lines > 0)
    {
        Append(code.spans, "\n", kMarkdownCode, -1);
    }
    Append(code.spans, strip_columns(rest, INDENTED_CODE_COLUMNS), kMarkdownCode, -1);
    ++m_code_lines;
    return true;
}

// Returns true when the line closed the fence and still needs reading.
bool
MarkdownParser::CodeLine(std::string_view line)
{
    uint8_t            quote        = 0;
    std::string_view   rest         = strip_quotes(line, m_fence_quote, quote);
    bool               done         = quote < m_fence_quote;
    const ColumnIndent fence_indent = measure_indent(rest);
    const int32_t      strip        = std::min(fence_indent.columns, m_fence_indent);
    rest                            = strip_columns(rest, strip);
    const std::string_view trimmed  = trim(rest);
    const size_t           run =
        !trimmed.empty() && trimmed[0] == m_fence ? run_length(trimmed, 0) : 0;
    if(!done && run >= m_fence_length && run == trimmed.size())
    {
        m_fence_length = 0;
    }
    else if(!done)
    {
        MarkdownBlock& code = m_doc.blocks.back();
        if(m_code_lines > 0)
        {
            Append(code.spans, "\n", kMarkdownCode, -1);
        }
        Append(code.spans, rest, kMarkdownCode, -1);
        ++m_code_lines;
    }
    if(done)
    {
        m_fence_length = 0;
    }
    return done;
}

// Opens a list item when the line starts with a marker, leaving its text
// in `content`.
bool
MarkdownParser::ListItem(std::string_view& content, int32_t indent,
                         int32_t& content_indent)
{
    bool         ordered = false;
    int32_t      number  = 0;
    const size_t marker  = list_marker(content, ordered, number);
    if(marker == 0)
    {
        return false;
    }

    Flush();
    m_table = -1;
    ListLevel sibling;
    bool      has_sibling = false;
    while(!m_lists.empty() && indent < m_lists.back().content_indent)
    {
        sibling     = m_lists.back();
        has_sibling = true;
        m_lists.pop_back();
    }
    const ColumnIndent spaces = measure_indent(content.substr(marker));
    ListLevel          level;
    level.marker_indent = indent;
    const int32_t gap   = std::max(
        std::min(spaces.columns, static_cast<int32_t>(MAX_LIST_SPACES)), int32_t{ 1 });
    level.content_indent = indent + static_cast<int32_t>(marker) + gap;
    level.ordered        = ordered;
    level.number         = number;
    // A list counts on from its first number, whatever the next ones say.
    if(ordered && has_sibling && sibling.ordered && sibling.marker_indent == indent)
    {
        level.number = sibling.number + 1;
    }
    if(m_lists.size() < MAX_NESTING)
    {
        m_lists.push_back(level);
    }
    content        = content.substr(std::min(marker + spaces.bytes, content.size()));
    content_indent = level.content_indent;
    m_marker       = ordered ? MarkdownMarker::kNumber : MarkdownMarker::kBullet;
    m_number       = level.number;

    const bool task =
        content.size() >= TASK_MARKER_LENGTH && content[0] == '[' && content[2] == ']' &&
        (content[1] == ' ' || content[1] == 'x' || content[1] == 'X') &&
        (content.size() == TASK_MARKER_LENGTH || is_blank(content[TASK_MARKER_LENGTH]));
    if(task)
    {
        m_marker = content[1] == ' ' ? MarkdownMarker::kTask : MarkdownMarker::kTaskDone;
        content  = trim(content.substr(TASK_MARKER_LENGTH));
    }
    return true;
}

// Whether a line, quote markers and indent gone, interrupts a paragraph.
bool
MarkdownParser::StartsBlock(std::string_view content) const
{
    bool         ordered = false;
    int32_t      number  = 0;
    const size_t hashes =
        !content.empty() && content[0] == '#' ? run_length(content, 0) : 0;
    const bool heading = hashes > 0 && hashes <= MARKDOWN_MAX_HEADING_LEVEL &&
                         (hashes == content.size() || is_blank(content[hashes]));
    const bool fence = !content.empty() && (content[0] == '`' || content[0] == '~') &&
                       run_length(content, 0) >= MIN_FENCE_LENGTH;
    return heading || fence || is_rule(content) ||
           list_marker(content, ordered, number) > 0 || TableStarts(content);
}

// Whether the open paragraph is a table header and this its delimiter row.
bool
MarkdownParser::TableStarts(std::string_view content) const
{
    if(!(m_open && m_maybe_header))
    {
        return false;
    }
    if(!delimiter_row(content, m_align_scratch, m_cells))
    {
        return false;
    }
    split_row(m_paragraph, m_header_cells);
    return m_align_scratch.size() == m_header_cells.size();
}

void
MarkdownParser::Content(std::string_view content, int32_t indent)
{
    const char   first  = content.empty() ? '\0' : content[0];
    const size_t fence  = (first == '`' || first == '~') ? run_length(content, 0) : 0;
    const size_t hashes = first == '#' ? run_length(content, 0) : 0;
    if(fence >= MIN_FENCE_LENGTH && (first == '~' || content.find('`', fence) == NPOS))
    {
        Flush();
        Open(MarkdownBlockKind::kCode);
        m_fence        = first;
        m_fence_length = fence;
        m_fence_indent = indent;
        m_fence_quote  = m_quote;
        m_code_lines   = 0;
    }
    else if(is_rule(content))
    {
        Flush();
        Open(MarkdownBlockKind::kRule);
    }
    else if(hashes > 0 && hashes <= MARKDOWN_MAX_HEADING_LEVEL &&
            (hashes == content.size() || is_blank(content[hashes])))
    {
        Flush();
        MarkdownBlock& heading = Open(MarkdownBlockKind::kHeading);
        heading.level          = static_cast<uint8_t>(hashes);
        assert(heading.level >= 1 && heading.level <= MARKDOWN_MAX_HEADING_LEVEL);
        Inline(heading.spans, heading_text(content.substr(hashes)), 0, -1, 0);
    }
    else if(TableStarts(content))
    {
        const std::string header = m_paragraph;
        m_paragraph.clear();
        m_open               = false;
        MarkdownBlock& table = Open(MarkdownBlockKind::kTable);
        table.align          = m_align_scratch;
        m_table              = static_cast<int32_t>(m_doc.blocks.size() - 1);
        AddRow(table, header);
    }
    else if(m_open)
    {
        Continue(content);
    }
    else
    {
        m_paragraph.assign(content.data(), content.size());
        m_open            = true;
        m_paragraph_blank = m_blank;
        m_maybe_header    = content.find('|') != NPOS;
    }
}

void
MarkdownParser::Continue(std::string_view content)
{
    m_paragraph += '\n';
    m_paragraph.append(content.data(), content.size());
    m_maybe_header = false;
}

void
MarkdownParser::Flush()
{
    if(m_open)
    {
        MarkdownBlock& block = Open(MarkdownBlockKind::kParagraph);
        Inline(block.spans, m_paragraph, 0, -1, 0);
        m_paragraph.clear();
        m_open = false;
    }
}

MarkdownBlock&
MarkdownParser::Open(MarkdownBlockKind kind)
{
    const bool blank        = m_open ? m_paragraph_blank : m_blank;
    const bool follows_item = !m_doc.blocks.empty() && m_doc.blocks.back().list > 0;
    if(!m_doc.text.empty())
    {
        m_doc.text += '\n';
    }
    MarkdownBlock& block = m_doc.blocks.emplace_back();
    block.kind           = kind;
    block.quote          = m_quote;
    block.list           = static_cast<uint8_t>(m_lists.size());
    block.tight          = !blank && follows_item && block.list > 0;
    block.marker         = m_marker;
    if(m_marker != MarkdownMarker::kNone)
    {
        std::string marker = BULLET_TEXT;
        if(m_marker == MarkdownMarker::kNumber)
        {
            marker = std::to_string(m_number) + ". ";
        }
        else if(m_marker == MarkdownMarker::kTask)
        {
            marker = "[ ] ";
        }
        else if(m_marker == MarkdownMarker::kTaskDone)
        {
            marker = "[x] ";
        }
        block.marker_span.begin = static_cast<uint32_t>(m_doc.text.size());
        m_doc.text += marker;
        block.marker_span.end = static_cast<uint32_t>(m_doc.text.size());
        m_marker              = MarkdownMarker::kNone;
    }
    return block;
}

void
MarkdownParser::AddRow(MarkdownBlock& table, std::string_view row)
{
    split_row(row, m_cells);
    m_cells.resize(table.align.size());
    assert(m_cells.size() == table.align.size());
    if(!table.rows.empty())
    {
        m_doc.text += '\n';
    }
    std::vector<MarkdownCell>& out = table.rows.emplace_back();
    out.resize(m_cells.size());
    for(size_t column = 0; column < m_cells.size(); ++column)
    {
        if(column > 0)
        {
            m_doc.text += '\t';
        }
        Inline(out[column].spans, m_cells[column], 0, -1, 0);
    }
}

void
MarkdownParser::Append(std::vector<MarkdownSpan>& spans, std::string_view text,
                       uint32_t flags, int32_t link)
{
    if(text.empty() || m_state.failed)
    {
        return;
    }
    assert(m_doc.text.size() + text.size() <= MAX_MARKDOWN_BYTES);
    if(m_doc.text.size() + text.size() > MAX_MARKDOWN_BYTES)
    {
        m_state.failed = true;
        return;
    }
    const uint32_t begin = static_cast<uint32_t>(m_doc.text.size());
    m_doc.text.append(text.data(), text.size());
    const uint32_t end = static_cast<uint32_t>(m_doc.text.size());
    if(!spans.empty() && spans.back().end == begin && spans.back().flags == flags &&
       spans.back().link == link)
    {
        spans.back().end = end;
    }
    else
    {
        MarkdownSpan span;
        span.begin = begin;
        span.end   = end;
        span.flags = flags;
        span.link  = link;
        assert(span.begin <= span.end && span.end <= m_doc.text.size());
        spans.push_back(span);
    }
}

int32_t
MarkdownParser::AddLink(std::string_view target)
{
    m_doc.links.emplace_back(target);
    return static_cast<int32_t>(m_doc.links.size() - 1);
}

// Newlines in a code span read as spaces, and one space either side goes
// when both are there.
std::string
MarkdownParser::NormalizedCode(std::string_view code)
{
    std::string text(code);
    std::replace(text.begin(), text.end(), '\n', ' ');
    if(text.size() > 2 && text.front() == ' ' && text.back() == ' ' &&
       text.find_first_not_of(' ') != std::string::npos)
    {
        text = text.substr(1, text.size() - 2);
    }
    return text;
}

bool
MarkdownParser::PushPiece(std::vector<Piece>& pieces, std::string_view text,
                          uint32_t flags, int32_t link)
{
    bool ok = !text.empty() && !m_state.failed;
    if(ok && m_inline_buf.size() + text.size() > MAX_MARKDOWN_BYTES)
    {
        m_state.failed = true;
        ok             = false;
    }
    if(ok)
    {
        Piece piece;
        piece.begin = static_cast<uint32_t>(m_inline_buf.size());
        m_inline_buf.append(text.data(), text.size());
        piece.shown = static_cast<uint32_t>(text.size());
        piece.flags = flags;
        piece.link  = link;
        pieces.push_back(piece);
    }
    return ok || text.empty();
}

void
MarkdownParser::PushDelim(std::vector<Piece>& pieces, std::vector<Delim>& delims,
                          char marker, size_t run, bool can_open, bool can_close)
{
    Delim delim;
    delim.prev           = delims.empty() ? -1 : static_cast<int32_t>(delims.size() - 1);
    delim.piece          = static_cast<int32_t>(pieces.size() - 1);
    delim.marker         = marker;
    delim.orig           = run;
    delim.can_open       = can_open;
    delim.can_close      = can_close;
    pieces.back().marker = marker;
    if(!delims.empty())
    {
        delims.back().next = static_cast<int32_t>(delims.size());
    }
    delims.push_back(delim);
}

void
MarkdownParser::UnlinkDelim(std::vector<Delim>& delims, int32_t index)
{
    Delim& delim = delims[static_cast<size_t>(index)];
    if(delim.prev >= 0)
    {
        delims[static_cast<size_t>(delim.prev)].next = delim.next;
    }
    if(delim.next >= 0)
    {
        delims[static_cast<size_t>(delim.next)].prev = delim.prev;
    }
    delim.prev = -1;
    delim.next = -1;
}

// Lower bound index for one closer: marker, whether it can also open,
// and its original length mod 3. A failed search records the closer, and
// later closers of that class never look back past it.
int32_t
MarkdownParser::EmphasisSlot(char marker, bool can_open, size_t length)
{
    int32_t kind = 0;
    if(marker == '*')
    {
        kind = 1;
    }
    else if(marker == '~')
    {
        kind = 2;
    }
    const int32_t per_kind = EMPHASIS_FLANK_CLASSES * EMPHASIS_LENGTH_MOD;
    const int32_t flank    = can_open ? EMPHASIS_LENGTH_MOD : 0;
    return kind * per_kind + flank +
           static_cast<int32_t>(length % static_cast<size_t>(EMPHASIS_LENGTH_MOD));
}

bool
MarkdownParser::EmphasisMatches(const Delim& opener, const Delim& closer)
{
    const bool same = opener.can_open && opener.marker == closer.marker;
    const bool both = closer.can_open || opener.can_close;
    const bool rule =
        closer.orig % static_cast<size_t>(EMPHASIS_LENGTH_MOD) == 0 ||
        (opener.orig + closer.orig) % static_cast<size_t>(EMPHASIS_LENGTH_MOD) != 0;
    return same && (!both || rule);
}

// Pair this closer, or leave it and report the next one. Two markers
// left on both sides are bold, or strike for '~'. One is italic.
int32_t
MarkdownParser::TakeMatch(std::vector<Piece>& pieces, std::vector<Delim>& delims,
                          int32_t opener, int32_t closer)
{
    Piece&         open_piece  = pieces[static_cast<size_t>(delims[opener].piece)];
    Piece&         close_piece = pieces[static_cast<size_t>(delims[closer].piece)];
    const size_t   use = open_piece.shown >= STRONG_RUN && close_piece.shown >= STRONG_RUN
                             ? STRONG_RUN
                             : 1;
    const uint32_t flag = delims[opener].marker == '~' ? kMarkdownStrike
                          : use == STRONG_RUN          ? kMarkdownBold
                                                       : kMarkdownItalic;
    open_piece.shown -= static_cast<uint32_t>(use);
    close_piece.skip += static_cast<uint32_t>(use);
    close_piece.shown -= static_cast<uint32_t>(use);

    const int32_t left  = delims[opener].piece;
    const int32_t right = delims[closer].piece;
    if(charge(m_state, static_cast<size_t>(right - left)))
    {
        for(int32_t i = left + 1; i < right; ++i)
        {
            pieces[static_cast<size_t>(i)].flags |= flag;
        }
    }

    int32_t between = delims[closer].prev;
    while(between >= 0 && between != opener)
    {
        const int32_t previous = delims[between].prev;
        UnlinkDelim(delims, between);
        between = previous;
    }

    int32_t next = closer;
    if(open_piece.shown == 0)
    {
        UnlinkDelim(delims, opener);
    }
    if(close_piece.shown == 0)
    {
        next = delims[closer].next;
        UnlinkDelim(delims, closer);
    }
    return next;
}

// CommonMark's emphasis pass: each closer takes the nearest opener of
// the same marker. The lower bounds make that linear. Unmatched markers
// stay text.
void
MarkdownParser::MatchEmphasis(std::vector<Piece>& pieces, std::vector<Delim>& delims)
{
    int32_t bottoms[EMPHASIS_OPENERS_BOTTOM];
    for(int32_t& bottom : bottoms)
    {
        bottom = -1;
    }
    int32_t closer = delims.empty() ? -1 : 0;
    while(closer >= 0 && !m_state.failed)
    {
        Delim& current = delims[static_cast<size_t>(closer)];
        if(!current.can_close)
        {
            closer = current.next;
            continue;
        }
        const int32_t slot = EmphasisSlot(current.marker, current.can_open, current.orig);
        int32_t       opener = current.prev;
        bool          found  = false;
        while(opener >= 0 && opener >= bottoms[slot] && !m_state.failed)
        {
            if(!charge(m_state))
            {
                return;
            }
            if(EmphasisMatches(delims[static_cast<size_t>(opener)], current))
            {
                found = true;
                break;
            }
            opener = delims[static_cast<size_t>(opener)].prev;
        }
        const int32_t old = closer;
        if(m_state.failed)
        {
            return;
        }
        if(found)
        {
            closer = TakeMatch(pieces, delims, opener, closer);
        }
        else
        {
            closer        = current.next;
            bottoms[slot] = old;
            if(!delims[static_cast<size_t>(old)].can_open)
            {
                UnlinkDelim(delims, old);
            }
        }
    }
}

void
MarkdownParser::EmitPieces(std::vector<MarkdownSpan>& spans,
                           const std::vector<Piece>& pieces, uint32_t flags, int32_t link)
{
    for(const Piece& piece : pieces)
    {
        if(piece.shown == 0 || m_state.failed)
        {
            continue;
        }
        const size_t from = static_cast<size_t>(piece.begin) + piece.skip;
        assert(from + piece.shown <= m_inline_buf.size());
        const int32_t use_link = piece.link >= 0 ? piece.link : link;
        Append(spans, std::string_view(m_inline_buf.data() + from, piece.shown),
               piece.flags | flags, use_link);
    }
}

void
MarkdownParser::Inline(std::vector<MarkdownSpan>& spans, std::string_view s,
                       uint32_t flags, int32_t link, int32_t depth)
{
    if(m_state.failed)
    {
        return;
    }
    // Each block owns its buffer. A link label parses into the same one,
    // so its pieces can take emphasis from the text around the link.
    m_inline_buf.clear();
    m_state.tick_runs.clear();
    m_state.tick_data = nullptr;
    m_state.tick_size = 0;
    std::vector<Piece> pieces;
    std::vector<Delim> delims;
    if(Collect(pieces, delims, s, link, depth))
    {
        MatchEmphasis(pieces, delims);
    }
    if(!m_state.failed)
    {
        EmitPieces(spans, pieces, flags, link);
    }
}

// Scans one inline string into pieces. Link labels are matched on their
// own stack and then spliced in, so a marker inside the label cannot
// close one outside it, while emphasis around the link still styles it.
bool
MarkdownParser::Collect(std::vector<Piece>& pieces, std::vector<Delim>& delims,
                        std::string_view s, int32_t link, int32_t depth)
{
    size_t plain = 0;
    size_t i     = 0;
    while(i < s.size() && !m_state.failed)
    {
        if(!charge(m_state))
        {
            return false;
        }
        const char   c        = s[i];
        const char   next     = i + 1 < s.size() ? s[i + 1] : '\0';
        const size_t consumed = Construct(pieces, delims, s, i, link, depth, plain);
        if(m_state.failed)
        {
            return false;
        }
        if(consumed > i)
        {
            i = consumed;
        }
        else if(c == '\\' && is_punct(next))
        {
            // The escaped character starts the next literal run.
            if(!PushPiece(pieces, s.substr(plain, i - plain), 0, link))
            {
                return false;
            }
            plain = i + 1;
            i += 2;
        }
        else
        {
            ++i;
        }
    }
    return !m_state.failed &&
           PushPiece(pieces, s.substr(std::min(plain, s.size())), 0, link);
}

// Handles the inline construct at `at`, if one starts there, and returns
// where the text resumes; 0 when there is none. `plain` is where the
// pending literal text starts, and moves only past what was consumed.
// A run that is not a construct is still returned whole, so its
// characters are not tried again one by one.
size_t
MarkdownParser::Construct(std::vector<Piece>& pieces, std::vector<Delim>& delims,
                          std::string_view s, size_t at, int32_t link, int32_t depth,
                          size_t& plain)
{
    const char c      = s[at];
    const char next   = at + 1 < s.size() ? s[at + 1] : '\0';
    size_t     resume = 0;
    bool       took   = false;  // [plain, resume) is done with
    if(c == '\n' || (c == '\\' && next == '\n'))
    {
        // Two trailing spaces or a backslash end the line; otherwise the
        // line break is just a space.
        size_t end = at;
        while(end > plain && s[end - 1] == ' ')
        {
            --end;
        }
        const bool hard = c == '\\' || at - end >= 2;
        took            = PushPiece(pieces, s.substr(plain, end - plain), 0, link) &&
               PushPiece(pieces, hard ? "\n" : " ", 0, link);
        resume = at + (c == '\\' ? 2 : 1);
        resume += measure_indent(s.substr(resume)).bytes;
    }
    else if(c == '`')
    {
        // An unmatched run stays text, but whole, so its backticks never
        // pair up among themselves.
        const size_t ticks = run_length(s, at);
        const size_t close = find_ticks(m_state, s, at + ticks, ticks);
        resume             = close == NPOS ? at + ticks : close + ticks;
        took               = close != NPOS;
        if(took)
        {
            const std::string code =
                NormalizedCode(s.substr(at + ticks, close - at - ticks));
            took = PushPiece(pieces, s.substr(plain, at - plain), 0, link) &&
                   PushPiece(pieces, code, kMarkdownCode, link);
        }
    }
    else if(c == '*' || c == '_' || c == '~')
    {
        const size_t   run  = run_length(s, at);
        const Flanking side = flank(s, at, run);
        // A tilde run is strike only at length two. Any other length
        // stays text.
        const bool marker = (side.open || side.close) && (c != '~' || run == STRONG_RUN);
        resume            = at + run;
        if(marker)
        {
            took = PushPiece(pieces, s.substr(plain, at - plain), 0, link) &&
                   PushPiece(pieces, s.substr(at, run), 0, link);
            if(took)
            {
                PushDelim(pieces, delims, c, run, side.open, side.close);
            }
        }
    }
    else if((c == '[' || (c == '!' && next == '[')) && link < 0 &&
            depth < MAX_INLINE_DEPTH)
    {
        const size_t label = c == '!' ? at + 1 : at;
        const size_t close = find_bracket(m_state, s, label);
        Destination  target;
        if(close != NPOS && parse_destination(m_state, s, close + 1, target))
        {
            const std::string_view url =
                s.substr(target.begin, target.end - target.begin);
            std::string_view text = s.substr(label + 1, close - label - 1);
            if(text.empty())
            {
                text = url;
            }
            std::vector<Piece> inner_pieces;
            std::vector<Delim> inner_delims;
            const int32_t      id = AddLink(url);
            took = PushPiece(pieces, s.substr(plain, at - plain), 0, link) &&
                   Collect(inner_pieces, inner_delims, text, id, depth + 1);
            if(took)
            {
                MatchEmphasis(inner_pieces, inner_delims);
                pieces.insert(pieces.end(), inner_pieces.begin(), inner_pieces.end());
                resume = target.after;
            }
        }
    }
    else if(c == '<')
    {
        // Neither an autolink nor <br> holds a second '<', so the search stops
        // at one and a run of '<' reads each byte once.
        size_t close = std::min(s.find_first_of("<>", at + 1), s.size());
        if(!charge(m_state, close - at) || close == s.size() || s[close] != '>')
        {
            close = NPOS;
        }
        const std::string_view inner =
            close == NPOS ? std::string_view() : s.substr(at + 1, close - at - 1);
        if(close != NPOS && is_break_tag(inner))
        {
            took = PushPiece(pieces, s.substr(plain, at - plain), 0, link) &&
                   PushPiece(pieces, "\n", 0, link);
            resume = close + 1;
        }
        else if(close != NPOS && link < 0 && is_autolink(inner))
        {
            const bool        email = inner.find(':') == NPOS;
            const std::string target =
                email ? "mailto:" + std::string(inner) : std::string(inner);
            took = PushPiece(pieces, s.substr(plain, at - plain), 0, link) &&
                   PushPiece(pieces, inner, 0, AddLink(target));
            resume = close + 1;
        }
    }
    else if(c == '&')
    {
        for(const Entity& entity : ENTITIES)
        {
            if(!took && starts_with(s.substr(at), entity.name))
            {
                took = PushPiece(pieces, s.substr(plain, at - plain), 0, link) &&
                       PushPiece(pieces, entity.text, 0, link);
                resume = at + entity.name.size();
            }
        }
    }
    else if((c == 'h' || c == 'w') && link < 0)
    {
        const size_t length = bare_url_length(m_state, s, at);
        if(length > 0)
        {
            const std::string_view url    = s.substr(at, length);
            const std::string      target = starts_with(url, "www.")
                                                ? "http://" + std::string(url)
                                                : std::string(url);
            took = PushPiece(pieces, s.substr(plain, at - plain), 0, link) &&
                   PushPiece(pieces, url, 0, AddLink(target));
            resume = at + length;
        }
    }
    if(took)
    {
        plain = resume;
    }
    return m_state.failed ? 0 : resume;
}

void
MarkdownParser::BuildPlain(MarkdownDocument& document, std::string_view text)
{
    assert(text.size() <= MAX_MARKDOWN_BYTES);
    document.text.clear();
    document.text.reserve(std::min(text.size(), MAX_MARKDOWN_BYTES));
    for(char c : text)
    {
        if(c != '\r' && document.text.size() < MAX_MARKDOWN_BYTES)
        {
            document.text.push_back(c);
        }
    }
    MarkdownBlock& block = document.blocks.emplace_back();
    if(!document.text.empty())
    {
        MarkdownSpan span;
        span.end = static_cast<uint32_t>(document.text.size());
        assert(span.end <= document.text.size());
        block.spans.push_back(span);
    }
}

}  // namespace View
}  // namespace RocProfVis
