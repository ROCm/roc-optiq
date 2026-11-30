// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// Parsed Markdown. The widget lays this document out and draws it, and copies
// from its text. Parsing covers ATX and setext headings, paragraphs, soft and
// hard breaks, bullet, numbered, and task lists (nested; a tab counts as
// indent), block quotes, fenced code, code indented by four spaces, thematic
// breaks, tables, emphasis, strikethrough, inline code, links, autolinks, and
// bare URLs. An image is a link whose text is the alt text, or the image URL
// when the alt text is empty. Backslash escapes and the common HTML entities
// are expanded. Other HTML is shown as text.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace RocProfVis
{
namespace View
{

// Heading levels run from 1 through this.
constexpr size_t MAX_HEADING_LEVEL = 6;

enum SpanFlags : uint32_t
{
    kBold   = 1u << 0,
    kItalic = 1u << 1,
    kStrike = 1u << 2,
    kCode   = 1u << 3,
    // Set by layout when no face of its own draws the style.
    kFauxBold   = 1u << 4,
    kFauxItalic = 1u << 5,
};

// A run of one style, as a range of document_t::text.
struct span_t
{
    uint32_t begin = 0;
    uint32_t end   = 0;
    uint32_t flags = 0;
    int32_t  link  = -1;
};

enum class BlockKind : uint8_t
{
    kParagraph,
    kHeading,
    kCode,
    kRule,
    kTable
};

enum class Alignment : uint8_t
{
    kLeft,
    kCenter,
    kRight
};

enum class Marker : uint8_t
{
    kNone,
    kBullet,
    kNumber,
    kTask,
    kTaskDone
};

struct cell_t
{
    std::vector<span_t> spans;
};

struct block_t
{
    BlockKind kind   = BlockKind::kParagraph;
    uint8_t   level  = 0;  // heading level, 1 to 6
    uint8_t   quote  = 0;  // block quote depth
    uint8_t   list   = 0;  // list nesting depth
    Marker    marker = Marker::kNone;
    // The marker as it copies: "• ", "3. ", "[x] ".
    span_t marker_span;
    // A list block straight after another, with no blank line between.
    bool                tight = false;
    std::vector<span_t> spans;
    // Tables: the header row first, then one alignment per column.
    std::vector<std::vector<cell_t>> rows;
    std::vector<Alignment>           align;
};

struct document_t
{
    // What selection copies: the text as drawn, blocks on their own lines and
    // table cells split by tabs.
    std::string              text;
    std::vector<block_t>     blocks;
    std::vector<std::string> links;
};

// Scratch for one parse. Tick runs are indexed once per inline string.
struct parse_state_t
{
    size_t                                          steps  = 0;
    size_t                                          limit  = 0;
    bool                                            failed = false;
    std::unordered_map<size_t, std::vector<size_t>> tick_runs;
    const char*                                     tick_data = nullptr;
    size_t                                          tick_size = 0;
};

class MarkdownParser
{
public:
    explicit MarkdownParser(document_t& document);
    bool Parse(std::string_view source);
    // The source as one block, with carriage returns removed. Used when the
    // source is too large to parse or the step budget runs out.
    static void BuildPlain(document_t& document, std::string_view text);

private:
    struct ListLevel
    {
        int32_t marker_indent  = 0;
        int32_t content_indent = 0;
        bool    ordered        = false;
        int32_t number         = 0;
    };
    void     Line(std::string_view line);
    bool     ContinueIndented(std::string_view line);
    bool     CodeLine(std::string_view line);
    bool     ListItem(std::string_view& content, int32_t indent, int32_t& content_indent);
    bool     StartsBlock(std::string_view content) const;
    bool     TableStarts(std::string_view content) const;
    void     Content(std::string_view content, int32_t indent);
    void     Continue(std::string_view content);
    void     Flush();
    block_t& Open(BlockKind kind);
    void     AddRow(block_t& table, std::string_view row);
    void     Append(std::vector<span_t>& spans, std::string_view text, uint32_t flags,
                    int32_t link);
    int32_t  AddLink(std::string_view target);

    // One slice of the inline text, stored in m_inline_buf. A delimiter keeps
    // the whole run there and emits `shown` characters starting `skip` in,
    // so markers consumed from the inside edge drop out.
    struct piece_t
    {
        uint32_t begin  = 0;
        uint32_t skip   = 0;
        uint32_t shown  = 0;
        uint32_t flags  = 0;
        int32_t  link   = -1;
        char     marker = 0;
    };

    // One delimiter-stack entry. `orig` stays the full run, because the rule
    // of 3 is about that length and not about markers already consumed.
    struct delim_t
    {
        int32_t prev      = -1;
        int32_t next      = -1;
        int32_t piece     = -1;
        char    marker    = 0;
        size_t  orig      = 0;
        bool    can_open  = false;
        bool    can_close = false;
    };
    static std::string NormalizedCode(std::string_view code);
    bool PushPiece(std::vector<piece_t>& pieces, std::string_view text, uint32_t flags,
                   int32_t link);
    void PushDelim(std::vector<piece_t>& pieces, std::vector<delim_t>& delims,
                   char marker, size_t run, bool can_open, bool can_close);
    static void    UnlinkDelim(std::vector<delim_t>& delims, int32_t index);
    static int32_t EmphasisSlot(char marker, bool can_open, size_t length);
    static bool    EmphasisMatches(const delim_t& opener, const delim_t& closer);
    int32_t        TakeMatch(std::vector<piece_t>& pieces, std::vector<delim_t>& delims,
                             int32_t opener, int32_t closer);
    void   MatchEmphasis(std::vector<piece_t>& pieces, std::vector<delim_t>& delims);
    void   EmitPieces(std::vector<span_t>& spans, const std::vector<piece_t>& pieces,
                      uint32_t flags, int32_t link);
    void   Inline(std::vector<span_t>& spans, std::string_view s, uint32_t flags,
                  int32_t link, int32_t depth);
    bool   Collect(std::vector<piece_t>& pieces, std::vector<delim_t>& delims,
                   std::string_view s, int32_t link, int32_t depth);
    size_t Construct(std::vector<piece_t>& pieces, std::vector<delim_t>& delims,
                     std::string_view s, size_t at, int32_t link, int32_t depth,
                     size_t& plain);

    document_t&            m_doc;
    std::string            m_paragraph;
    bool                   m_open            = false;  // m_paragraph is a paragraph
    bool                   m_paragraph_blank = false;  // a blank line came before it
    bool                   m_blank           = false;  // the last line was blank
    uint8_t                m_quote           = 0;
    std::vector<ListLevel> m_lists;
    // Owed to the next block opened.
    Marker        m_marker       = Marker::kNone;
    int32_t       m_number       = 0;
    int32_t       m_table        = -1;  // the open table, as a block index
    char          m_fence        = '\0';
    size_t        m_fence_length = 0;
    int32_t       m_fence_indent = 0;
    uint8_t       m_fence_quote  = 0;
    size_t        m_code_lines   = 0;
    bool          m_indented     = false;
    parse_state_t m_state;
    // Pieces of one inline string, cleared for each block. Link labels append.
    std::string m_inline_buf;
    // Reused so a line does not allocate a vector to ask what it starts.
    mutable std::vector<Alignment>        m_align_scratch;
    mutable std::vector<std::string_view> m_cells;
    mutable std::vector<std::string_view> m_header_cells;
};

}  // namespace View
}  // namespace RocProfVis
