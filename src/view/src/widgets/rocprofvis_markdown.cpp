// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_markdown.h"
#include "rocprofvis_markdown_parser.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cfloat>
#include <cstdint>
#include <iterator>
#include <unordered_map>
#include <vector>

#include "imgui_internal.h"

namespace RocProfVis
{
namespace View
{

namespace
{

// Lengths in units of the text size, so the layout scales with the font.
constexpr float LIST_INDENT         = 1.6f;
constexpr float QUOTE_INDENT        = 1.0f;
constexpr float QUOTE_BAR_WIDTH     = 0.2f;
constexpr float BLOCK_GAP           = 0.6f;
constexpr float LIST_GAP            = 0.2f;
constexpr float HEADING_GAP         = 0.9f;
constexpr float RULE_HEIGHT         = 1.0f;
constexpr float CODE_PADDING        = 0.5f;
constexpr float INLINE_CODE_PADDING = 0.15f;
constexpr float CELL_PADDING        = 0.4f;
constexpr float MIN_COLUMN_WIDTH    = 3.0f;
constexpr float MARKER_GAP          = 0.4f;
constexpr float BULLET_RADIUS       = 0.17f;
constexpr float TASK_BOX_SIZE       = 0.7f;
// Fractions of a font's ascent, down from the top of the line.
constexpr float STRIKE_POSITION = 0.65f;
// Horizontal slant per pixel of height for faux italic.
constexpr float ITALIC_SHEAR = 0.2f;
// Pixels.
constexpr float LINE_THICKNESS   = 1.0f;
constexpr float FAUX_BOLD_OFFSET = 1.0f;
constexpr float BOX_ROUNDING     = 2.0f;
// The check mark in a done task box, as fractions of the box.
constexpr ImVec2 CHECK_MARK[] = { ImVec2(0.2f, 0.52f), ImVec2(0.42f, 0.74f),
                                  ImVec2(0.8f, 0.28f) };

// ImGui reports 1 for a click, 2 for a double-click, 3 for a triple-click.
constexpr int32_t CLICKS_PER_WORD = 2;
constexpr int32_t CLICKS_PER_LINE = 3;
constexpr float   HALF            = 0.5f;
constexpr float   TWICE           = 2.0f;

static_assert(sizeof(markdown_style_t::heading_scale) /
                      sizeof(markdown_style_t::heading_scale[0]) ==
                  MARKDOWN_MAX_HEADING_LEVEL,
              "one scale per heading level");

constexpr unsigned char FIRST_NON_ASCII = 0x80;

bool
is_word_char(char c)
{
    const unsigned char byte = static_cast<unsigned char>(c);
    return std::isalnum(byte) != 0 || c == '_' || byte >= FIRST_NON_ASCII;
}

ImVec2
offset_pos(const ImVec2& origin, float x, float y)
{
    return ImVec2(origin.x + x, origin.y + y);
}

// ------------------------------------------------------------------ layout

enum class Role : uint8_t
{
    kText,
    kHeading,
    kQuote,
    kCodeBlock
};

enum class ShapeKind : uint8_t
{
    kRect,
    kDisc,
    kCircle,
    kBox,
    kCheckedBox
};

enum class Paint : uint8_t
{
    kText,
    kQuote,
    kLine,
    kCodeBackground,
    kHeaderBackground
};

struct fragment_t
{
    // Top left of the glyphs and the line box, relative to the view.
    float    x      = 0.0f;
    float    y      = 0.0f;
    float    top    = 0.0f;
    float    bottom = 0.0f;
    float    width  = 0.0f;
    float    ascent = 0.0f;
    float    size   = 0.0f;
    ImFont*  font   = nullptr;
    uint32_t begin  = 0;  // the range of MarkdownDocument::text drawn
    uint32_t end    = 0;
    uint32_t flags  = 0;
    int32_t  link   = -1;
    Role     role   = Role::kText;
};

struct shape_t
{
    ShapeKind kind  = ShapeKind::kRect;
    Paint     paint = Paint::kLine;
    ImVec2    min;
    ImVec2    max;
};

struct layout_t
{
    std::vector<fragment_t> fragments;
    std::vector<shape_t>    shapes;
    float                   height = 0.0f;
};

struct fonts_t
{
    ImFont* regular                                   = nullptr;
    ImFont* bold                                      = nullptr;
    ImFont* italic                                    = nullptr;
    ImFont* code                                      = nullptr;
    float   size                                      = 0.0f;
    float   heading_scale[MARKDOWN_MAX_HEADING_LEVEL] = {};
};

bool
same_fonts(const fonts_t& a, const fonts_t& b)
{
    bool same = a.regular == b.regular && a.bold == b.bold && a.italic == b.italic &&
                a.code == b.code && a.size == b.size;
    for(size_t level = 0; level < MARKDOWN_MAX_HEADING_LEVEL; ++level)
    {
        same = same && a.heading_scale[level] == b.heading_scale[level];
    }
    return same;
}

fonts_t
resolve_fonts(const markdown_style_t& style)
{
    fonts_t fonts;
    fonts.regular = style.font != nullptr ? style.font : ImGui::GetFont();
    fonts.bold    = style.bold_font;
    fonts.italic  = style.italic_font;
    fonts.code    = style.code_font != nullptr ? style.code_font : fonts.regular;
    fonts.size    = style.font_size > 0.0f ? style.font_size : ImGui::GetFontSize();
    for(size_t level = 0; level < MARKDOWN_MAX_HEADING_LEVEL; ++level)
    {
        fonts.heading_scale[level] = style.heading_scale[level];
    }
    return fonts;
}

class Layouter
{
public:
    Layouter(const MarkdownDocument& document, const fonts_t& fonts, float width,
             layout_t& layout)
    : m_doc(document)
    , m_fonts(fonts)
    , m_width(width)
    , m_layout(layout)
    {}

    void Run()
    {
        float                y        = 0.0f;
        const MarkdownBlock* previous = nullptr;
        for(const MarkdownBlock& block : m_doc.blocks)
        {
            const float gap = previous != nullptr ? Em(Gap(block)) : 0.0f;
            y += gap;
            const float  x0  = Em(block.quote * QUOTE_INDENT + block.list * LIST_INDENT);
            const float  x1  = std::max(x0 + Em(MIN_COLUMN_WIDTH), m_width);
            const float  top = y;
            const size_t first = m_layout.fragments.size();
            y                  = Body(block, x0, x1, y);
            if(block.marker != MarkdownMarker::kNone)
            {
                AddMarker(block, x0, top, first);
            }
            for(uint8_t level = 0; level < block.quote; ++level)
            {
                // Bars run through the gap when the block above is in the quote.
                const bool  joined = previous != nullptr && previous->quote > level;
                const float bar    = Em(level * QUOTE_INDENT);
                AddShape(ShapeKind::kRect, Paint::kLine,
                         ImVec2(bar, joined ? top - gap : top),
                         ImVec2(bar + Em(QUOTE_BAR_WIDTH), y));
            }
            previous = &block;
        }
        m_layout.height = y;
    }

private:
    // How a piece of text is drawn.
    struct ink_t
    {
        ImFont*  font   = nullptr;
        float    ascent = 0.0f;
        uint32_t flags  = 0;
        int32_t  link   = -1;
        Role     role   = Role::kText;
    };

    // Spaces held back until the next word lands on the same line, so a line
    // never ends in them.
    struct pending_t
    {
        ink_t    ink;
        uint32_t begin = 0;
        uint32_t end   = 0;
        float    width = 0.0f;
    };

    float Em(float value) const { return value * m_fonts.size; }

    static float Gap(const MarkdownBlock& block)
    {
        float gap = BLOCK_GAP;
        if(block.kind == MarkdownBlockKind::kHeading)
        {
            gap = HEADING_GAP;
        }
        else if(block.tight)
        {
            gap = LIST_GAP;
        }
        return gap;
    }

    static Role TextRole(const MarkdownBlock& block)
    {
        return block.quote > 0 ? Role::kQuote : Role::kText;
    }

    float Body(const MarkdownBlock& block, float x0, float x1, float y)
    {
        float bottom = y;
        if(block.kind == MarkdownBlockKind::kParagraph)
        {
            bottom = Inline(block.spans, x0, x1, y, m_fonts.size, TextRole(block), 0,
                            MarkdownAlignment::kLeft);
        }
        else if(block.kind == MarkdownBlockKind::kHeading)
        {
            assert(block.level >= 1 && block.level <= MARKDOWN_MAX_HEADING_LEVEL);
            const float size = m_fonts.size * m_fonts.heading_scale[block.level - 1];
            bottom = Inline(block.spans, x0, x1, y, size, Role::kHeading, kMarkdownBold,
                            MarkdownAlignment::kLeft);
        }
        else if(block.kind == MarkdownBlockKind::kCode)
        {
            const float pad = Em(CODE_PADDING);
            bottom = Inline(block.spans, x0 + pad, x1 - pad, y + pad, m_fonts.size,
                            Role::kCodeBlock, 0, MarkdownAlignment::kLeft) +
                     pad;
            AddShape(ShapeKind::kRect, Paint::kCodeBackground, ImVec2(x0, y),
                     ImVec2(x1, bottom));
        }
        else if(block.kind == MarkdownBlockKind::kRule)
        {
            const float middle = y + Em(RULE_HEIGHT) * HALF;
            AddShape(ShapeKind::kRect, Paint::kLine, ImVec2(x0, middle),
                     ImVec2(x1, middle + LINE_THICKNESS));
            bottom = y + Em(RULE_HEIGHT);
        }
        else
        {
            bottom = Table(block, x0, x1, y);
        }
        return bottom;
    }

    ink_t InkFor(uint32_t flags, int32_t link, Role role, float size) const
    {
        const bool bold   = (flags & kMarkdownBold) != 0;
        const bool italic = (flags & kMarkdownItalic) != 0;
        ink_t      ink;
        ink.font = m_fonts.regular;
        if((flags & kMarkdownCode) != 0)
        {
            ink.font = m_fonts.code;
        }
        else if(bold && m_fonts.bold != nullptr)
        {
            ink.font = m_fonts.bold;
        }
        else if(italic && m_fonts.italic != nullptr)
        {
            ink.font = m_fonts.italic;
        }
        ink.flags = flags;
        if(bold && ink.font != m_fonts.bold)
        {
            ink.flags |= kMarkdownFauxBold;
        }
        if(italic && ink.font != m_fonts.italic)
        {
            ink.flags |= kMarkdownFauxItalic;
        }
        ink.link   = link;
        ink.role   = role;
        ink.ascent = ink.font->GetFontBaked(size)->Ascent;
        return ink;
    }

    float Measure(const ink_t& ink, uint32_t begin, uint32_t end) const
    {
        const char* text = m_doc.text.data();
        return ink.font->CalcTextSizeA(m_size, FLT_MAX, 0.0f, text + begin, text + end).x;
    }

    // Lays spans out from (x0, y), wrapping at x1, and returns the bottom.
    float Inline(const std::vector<MarkdownSpan>& spans, float x0, float x1, float y,
                 float size, Role role, uint32_t extra, MarkdownAlignment align)
    {
        m_x0             = x0;
        m_x1             = x1;
        m_x              = x0;
        m_y              = y;
        m_size           = size;
        m_align          = align;
        m_line_first     = m_layout.fragments.size();
        m_line_empty     = true;
        m_soft           = false;
        m_pending        = pending_t();
        const char* text = m_doc.text.data();
        for(const MarkdownSpan& span : spans)
        {
            const ink_t ink = InkFor(span.flags | extra, span.link, role, size);
            uint32_t    at  = span.begin;
            while(at < span.end)
            {
                uint32_t stop = at;
                while(stop < span.end && text[stop] != ' ' && text[stop] != '\n')
                {
                    ++stop;
                }
                if(text[at] == '\n')
                {
                    m_pending = pending_t();
                    EndLine(false);
                    ++at;
                }
                else if(stop == at)
                {
                    while(stop < span.end && text[stop] == ' ')
                    {
                        ++stop;
                    }
                    Spaces(ink, at, stop);
                    at = stop;
                }
                else
                {
                    at = Word(ink, at, stop);
                }
            }
        }
        m_pending = pending_t();
        EndLine(false);
        return m_y;
    }

    void Spaces(const ink_t& ink, uint32_t begin, uint32_t end)
    {
        const float width = Measure(ink, begin, end);
        if(m_line_empty && !m_soft)
        {
            // Indentation at the start of a hard line, as in code.
            Piece(ink, begin, end, width);
        }
        else if(!m_line_empty)
        {
            FlushPending();
            m_pending.ink   = ink;
            m_pending.begin = begin;
            m_pending.end   = end;
            m_pending.width = width;
        }
    }

    // Places a word, wrapping first when it does not fit, and returns where
    // the text resumes: before the end when the word was cut.
    uint32_t Word(const ink_t& ink, uint32_t begin, uint32_t end)
    {
        const float width = Measure(ink, begin, end);
        if(!m_line_empty && m_x + m_pending.width + width > m_x1)
        {
            m_pending = pending_t();
            EndLine(true);
        }
        FlushPending();
        uint32_t stop = end;
        if(m_line_empty && width > m_x1 - m_x0)
        {
            // Wider than a whole line: cut it where the line runs out.
            const char* text = m_doc.text.data();
            const char* cut  = ink.font->CalcWordWrapPosition(m_size, text + begin,
                                                              text + end, m_x1 - m_x0);
            if(cut <= text + begin)
            {
                cut =
                    text + begin + ImTextCountUtf8BytesFromChar(text + begin, text + end);
            }
            stop = static_cast<uint32_t>(cut - text);
        }
        Piece(ink, begin, stop, stop == end ? width : Measure(ink, begin, stop));
        if(stop < end)
        {
            EndLine(true);
        }
        return stop;
    }

    void FlushPending()
    {
        if(m_pending.end > m_pending.begin)
        {
            Piece(m_pending.ink, m_pending.begin, m_pending.end, m_pending.width);
        }
        m_pending = pending_t();
    }

    void Piece(const ink_t& ink, uint32_t begin, uint32_t end, float width)
    {
        fragment_t* last = m_line_empty ? nullptr : &m_layout.fragments.back();
        if(last != nullptr && last->end == begin && last->font == ink.font &&
           last->flags == ink.flags && last->link == ink.link && last->role == ink.role)
        {
            last->end = end;
            last->width += width;
        }
        else if(begin < end)
        {
            fragment_t& fragment = m_layout.fragments.emplace_back();
            fragment.x           = m_x;
            fragment.width       = width;
            fragment.ascent      = ink.ascent;
            fragment.size        = m_size;
            fragment.font        = ink.font;
            fragment.begin       = begin;
            fragment.end         = end;
            fragment.flags       = ink.flags;
            fragment.link        = ink.link;
            fragment.role        = ink.role;
            m_line_empty         = false;
        }
        m_x += width;
    }

    void EndLine(bool soft)
    {
        float ascent = 0.0f;
        float height = m_line_empty ? m_size : 0.0f;
        for(size_t i = m_line_first; i < m_layout.fragments.size(); ++i)
        {
            ascent = std::max(ascent, m_layout.fragments[i].ascent);
            height = std::max(height, m_layout.fragments[i].size);
        }
        float shift = 0.0f;
        if(m_align != MarkdownAlignment::kLeft)
        {
            const float room = std::max(m_x1 - m_x, 0.0f);
            shift            = m_align == MarkdownAlignment::kCenter ? room * HALF : room;
        }
        for(size_t i = m_line_first; i < m_layout.fragments.size(); ++i)
        {
            fragment_t& fragment = m_layout.fragments[i];
            fragment.x += shift;
            fragment.y      = m_y + ascent - fragment.ascent;
            fragment.top    = m_y;
            fragment.bottom = m_y + height;
        }
        m_y += height;
        m_x          = m_x0;
        m_line_first = m_layout.fragments.size();
        m_line_empty = true;
        m_soft       = soft;
    }

    void AddShape(ShapeKind kind, Paint paint, ImVec2 min, ImVec2 max)
    {
        shape_t& shape = m_layout.shapes.emplace_back();
        shape.kind     = kind;
        shape.paint    = paint;
        shape.min      = min;
        shape.max      = max;
    }

    // The marker hangs in the indent, centered on the item's first line.
    void AddMarker(const MarkdownBlock& block, float x0, float top, size_t first)
    {
        const bool  has_lead = first < m_layout.fragments.size();
        const float line_top = has_lead ? m_layout.fragments[first].top : top;
        const float line_bottom =
            has_lead ? m_layout.fragments[first].bottom : top + m_fonts.size;
        const float middle = (line_top + line_bottom) * HALF;
        const float right  = x0 - Em(MARKER_GAP);
        const Paint paint  = block.quote > 0 ? Paint::kQuote : Paint::kText;
        if(block.marker == MarkdownMarker::kBullet)
        {
            const float radius = Em(BULLET_RADIUS);
            AddShape(block.list % 2 == 1 ? ShapeKind::kDisc : ShapeKind::kCircle, paint,
                     ImVec2(right - TWICE * radius, middle - radius),
                     ImVec2(right, middle + radius));
        }
        else if(block.marker == MarkdownMarker::kNumber)
        {
            m_size              = m_fonts.size;
            const ink_t    ink  = InkFor(0, -1, TextRole(block), m_fonts.size);
            const uint32_t end  = block.marker_span.end - 1;  // without its space
            const float    wide = Measure(ink, block.marker_span.begin, end);
            fragment_t&    mark = m_layout.fragments.emplace_back();
            mark.x              = right - wide;
            mark.width          = wide;
            mark.top            = line_top;
            mark.bottom         = line_bottom;
            mark.ascent         = ink.ascent;
            mark.size           = m_fonts.size;
            mark.font           = ink.font;
            mark.begin          = block.marker_span.begin;
            mark.end            = end;
            mark.role           = ink.role;
            mark.y              = has_lead ? m_layout.fragments[first].y +
                                    m_layout.fragments[first].ascent - ink.ascent
                                           : line_top;
        }
        else
        {
            const float box = Em(TASK_BOX_SIZE);
            AddShape(block.marker == MarkdownMarker::kTask ? ShapeKind::kBox
                                                           : ShapeKind::kCheckedBox,
                     paint, ImVec2(right - box, middle - box * HALF),
                     ImVec2(right, middle + box * HALF));
        }
    }

    // A cell's width on one line.
    float Natural(const std::vector<MarkdownSpan>& spans, uint32_t extra)
    {
        float width = 0.0f;
        m_size      = m_fonts.size;
        for(const MarkdownSpan& span : spans)
        {
            width += Measure(InkFor(span.flags | extra, span.link, Role::kText, m_size),
                             span.begin, span.end);
        }
        return width;
    }

    float Table(const MarkdownBlock& table, float x0, float x1, float y)
    {
        const size_t       columns = table.align.size();
        const float        pad     = Em(CELL_PADDING);
        std::vector<float> widths(columns, 0.0f);
        float              total = 0.0f;
        for(size_t column = 0; column < columns; ++column)
        {
            for(size_t row = 0; row < table.rows.size(); ++row)
            {
                const float natural =
                    Natural(table.rows[row][column].spans, row == 0 ? kMarkdownBold : 0) +
                    TWICE * pad;
                widths[column] = std::max(widths[column], natural);
            }
            total += widths[column];
        }
        if(total > x1 - x0)
        {
            // Too wide: share the room by natural width and wrap inside cells.
            const float scale = (x1 - x0) / total;
            for(float& width : widths)
            {
                width = std::max(Em(MIN_COLUMN_WIDTH), width * scale);
            }
        }

        const float top   = y;
        float       right = x0;
        for(size_t row = 0; row < table.rows.size(); ++row)
        {
            float x      = x0;
            float bottom = y;
            assert(table.rows[row].size() == columns);
            for(size_t column = 0; column < columns; ++column)
            {
                const float cell_bottom = Inline(
                    table.rows[row][column].spans, x + pad, x + widths[column] - pad,
                    y + pad, m_fonts.size, TextRole(table), row == 0 ? kMarkdownBold : 0,
                    table.align[column]);
                bottom = std::max(bottom, cell_bottom + pad);
                x += widths[column];
            }
            if(row == 0)
            {
                AddShape(ShapeKind::kRect, Paint::kHeaderBackground, ImVec2(x0, y),
                         ImVec2(x, bottom));
            }
            AddShape(ShapeKind::kRect, Paint::kLine, ImVec2(x0, bottom - LINE_THICKNESS),
                     ImVec2(x, bottom));
            right = x;
            y     = bottom;
        }
        AddShape(ShapeKind::kRect, Paint::kLine, ImVec2(x0, top),
                 ImVec2(right, top + LINE_THICKNESS));
        float x = x0;
        for(size_t column = 0; column <= columns; ++column)
        {
            AddShape(ShapeKind::kRect, Paint::kLine, ImVec2(x, top),
                     ImVec2(x + LINE_THICKNESS, y));
            x += column < columns ? widths[column] : 0.0f;
        }
        return y;
    }

    const MarkdownDocument& m_doc;
    const fonts_t&          m_fonts;
    const float             m_width;
    layout_t&               m_layout;

    // The line being built.
    float             m_x0         = 0.0f;
    float             m_x1         = 0.0f;
    float             m_x          = 0.0f;
    float             m_y          = 0.0f;
    float             m_size       = 0.0f;
    MarkdownAlignment m_align      = MarkdownAlignment::kLeft;
    size_t            m_line_first = 0;
    bool              m_line_empty = true;
    bool              m_soft       = false;  // the line began where the one above wrapped
    pending_t         m_pending;
};

// ----------------------------------------------------------------- drawing

struct palette_t
{
    ImU32 text              = 0;
    ImU32 heading           = 0;
    ImU32 link              = 0;
    ImU32 code              = 0;
    ImU32 code_background   = 0;
    ImU32 quote             = 0;
    ImU32 line              = 0;
    ImU32 header_background = 0;
    ImU32 selection         = 0;
};

ImU32
pick_color(ImU32 color, ImU32 fallback)
{
    return color != 0 ? color : fallback;
}

palette_t
resolve_palette(const markdown_style_t& style)
{
    palette_t palette;
    palette.text    = pick_color(style.text_color, ImGui::GetColorU32(ImGuiCol_Text));
    palette.heading = pick_color(style.heading_color, palette.text);
    palette.link    = pick_color(style.link_color, ImGui::GetColorU32(ImGuiCol_TextLink));
    palette.code    = pick_color(style.code_color, palette.text);
    palette.code_background =
        pick_color(style.code_background, ImGui::GetColorU32(ImGuiCol_FrameBg));
    palette.quote =
        pick_color(style.quote_color, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    palette.line = pick_color(style.line_color, ImGui::GetColorU32(ImGuiCol_Separator));
    palette.header_background =
        pick_color(style.header_background, ImGui::GetColorU32(ImGuiCol_TableHeaderBg));
    palette.selection =
        pick_color(style.selection_color, ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
    return palette;
}

ImU32
paint_color(const palette_t& palette, Paint paint)
{
    ImU32 color = palette.line;
    if(paint == Paint::kText)
    {
        color = palette.text;
    }
    else if(paint == Paint::kQuote)
    {
        color = palette.quote;
    }
    else if(paint == Paint::kCodeBackground)
    {
        color = palette.code_background;
    }
    else if(paint == Paint::kHeaderBackground)
    {
        color = palette.header_background;
    }
    return color;
}

// True when the callback will open this link. Asking does not open it.
bool
link_opens(const markdown_style_t& style, const MarkdownDocument& document, int32_t link)
{
    if(link < 0 || !style.open_link)
    {
        return false;
    }
    return style.open_link(document.links[static_cast<size_t>(link)], false);
}

ImU32
fragment_color(const palette_t& palette, const fragment_t& fragment, bool linked)
{
    ImU32 color = palette.text;
    if(linked)
    {
        color = palette.link;
    }
    else if((fragment.flags & kMarkdownCode) != 0)
    {
        color = palette.code;
    }
    else if(fragment.role == Role::kHeading)
    {
        color = palette.heading;
    }
    else if(fragment.role == Role::kQuote)
    {
        color = palette.quote;
    }
    return color;
}

bool
is_background(Paint paint)
{
    return paint == Paint::kCodeBackground || paint == Paint::kHeaderBackground;
}

struct cached_view_t
{
    std::unique_ptr<MarkdownView> view;
    int                           frame = 0;
};

std::unordered_map<ImGuiID, cached_view_t>&
view_cache()
{
    static std::unordered_map<ImGuiID, cached_view_t> cache;
    return cache;
}

int g_cache_frame = -1;

}  // namespace

bool     MarkdownView::s_selection_enabled = true;
uint64_t MarkdownView::s_active_view       = 0;
uint64_t MarkdownView::s_view_count        = 0;

// -------------------------------------------------------------------- view

struct MarkdownView::Impl
{
    std::string      source;
    uint32_t         flags  = MARKDOWN_SELECTABLE;
    bool             parsed = false;
    MarkdownDocument document;
    layout_t         layout;
    fonts_t          layout_fonts;
    float            layout_width = -1.0f;
    bool             laid_out     = false;
    // The selection, as offsets into document.text; empty when they match.
    uint32_t anchor       = 0;
    uint32_t caret        = 0;
    bool     dragging     = false;
    int32_t  pressed_link = -1;
    uint64_t id           = 0;

    uint32_t Begin() const { return std::min(anchor, caret); }
    uint32_t End() const { return std::max(anchor, caret); }

    // The text offset nearest a point, relative to the view.
    uint32_t HitTest(const ImVec2& point) const
    {
        const fragment_t* best    = nullptr;
        float             best_dy = FLT_MAX;
        float             best_dx = FLT_MAX;
        for(const fragment_t& fragment : layout.fragments)
        {
            const float dy =
                std::max({ fragment.top - point.y, point.y - fragment.bottom, 0.0f });
            const float dx = std::max(
                { fragment.x - point.x, point.x - (fragment.x + fragment.width), 0.0f });
            if(dy < best_dy || (dy == best_dy && dx < best_dx))
            {
                best    = &fragment;
                best_dy = dy;
                best_dx = dx;
            }
        }
        uint32_t offset = 0;
        if(best != nullptr)
        {
            const char* text = document.text.data();
            const char* at   = text + best->begin;
            const char* end  = text + best->end;
            float       x    = best->x;
            bool        done = false;
            while(!done && at < end)
            {
                const char* next = at + ImTextCountUtf8BytesFromChar(at, end);
                const float advance =
                    best->font->CalcTextSizeA(best->size, FLT_MAX, 0.0f, at, next).x;
                done = point.x < x + advance * HALF;
                if(!done)
                {
                    x += advance;
                    at = next;
                }
            }
            offset = static_cast<uint32_t>(at - text);
        }
        return offset;
    }

    int32_t LinkAt(const ImVec2& point) const
    {
        int32_t link = -1;
        for(const fragment_t& fragment : layout.fragments)
        {
            if(fragment.link >= 0 && point.x >= fragment.x &&
               point.x < fragment.x + fragment.width && point.y >= fragment.top &&
               point.y < fragment.bottom)
            {
                link = fragment.link;
            }
        }
        return link;
    }

    void SelectWord(uint32_t at)
    {
        const std::string& text  = document.text;
        uint32_t           begin = std::min(at, static_cast<uint32_t>(text.size()));
        // Just past a word's end still means that word.
        if((begin == text.size() || !is_word_char(text[begin])) && begin > 0 &&
           is_word_char(text[begin - 1]))
        {
            --begin;
        }
        uint32_t end = begin;
        if(begin < text.size() && is_word_char(text[begin]))
        {
            while(begin > 0 && is_word_char(text[begin - 1]))
            {
                --begin;
            }
            while(end < text.size() && is_word_char(text[end]))
            {
                ++end;
            }
        }
        else if(begin < text.size())
        {
            end = begin + static_cast<uint32_t>(ImTextCountUtf8BytesFromChar(
                              text.data() + begin, text.data() + text.size()));
        }
        anchor = begin;
        caret  = end;
    }

    void SelectLine(uint32_t at)
    {
        const std::string& text   = document.text;
        const size_t       before = at > 0 ? text.rfind('\n', at - 1) : std::string::npos;
        const size_t       after  = text.find('\n', at);
        anchor = before == std::string::npos ? 0 : static_cast<uint32_t>(before + 1);
        caret  = static_cast<uint32_t>(after == std::string::npos ? text.size() : after);
    }

    bool Interact(const ImRect& bb, ImGuiID item, const markdown_style_t& style,
                  bool selectable)
    {
        bool hovered = false;
        bool held    = false;
        ImGui::ButtonBehavior(bb, item, &hovered, &held,
                              ImGuiButtonFlags_MouseButtonLeft |
                                  ImGuiButtonFlags_MouseButtonRight |
                                  ImGuiButtonFlags_PressedOnClick);
        const ImGuiIO& io = ImGui::GetIO();
        const ImVec2   point(io.MousePos.x - bb.Min.x, io.MousePos.y - bb.Min.y);
        const int32_t  link  = hovered ? LinkAt(point) : -1;
        const bool     opens = link_opens(style, document, link);
        if(hovered)
        {
            ImGui::SetMouseCursor(opens ? ImGuiMouseCursor_Hand
                                        : (selectable ? ImGuiMouseCursor_TextInput
                                                      : ImGuiMouseCursor_Arrow));
            if(opens && !dragging)
            {
                ImGui::SetTooltip("%s",
                                  document.links[static_cast<size_t>(link)].c_str());
            }
        }
        if(hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const uint32_t at     = HitTest(point);
            const int32_t  clicks = ImGui::GetMouseClickedCount(ImGuiMouseButton_Left);
            dragging              = false;
            pressed_link          = clicks == 1 ? link : -1;
            if(selectable)
            {
                MarkdownView::s_active_view = id;
                if(clicks % CLICKS_PER_LINE == 0)
                {
                    SelectLine(at);
                }
                else if(clicks % CLICKS_PER_WORD == 0)
                {
                    SelectWord(at);
                }
                else
                {
                    if(!io.KeyShift)
                    {
                        anchor = at;
                    }
                    caret = at;
                }
            }
            dragging = clicks == 1;
        }
        if(selectable && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        {
            MarkdownView::s_active_view = id;
        }
        if(dragging && held && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            pressed_link = -1;
            if(selectable)
            {
                caret = HitTest(point);
            }
        }
        if(dragging && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        {
            if(pressed_link >= 0 && pressed_link == link && anchor == caret && opens)
            {
                style.open_link(document.links[static_cast<size_t>(pressed_link)], true);
            }
            dragging     = false;
            pressed_link = -1;
        }

        bool copied = false;
        if(selectable && MarkdownView::s_active_view == id)
        {
            if(ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_A))
            {
                anchor = 0;
                caret  = static_cast<uint32_t>(document.text.size());
            }
            if(ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C) && anchor != caret)
            {
                ImGui::SetClipboardText(
                    document.text.substr(Begin(), End() - Begin()).c_str());
                copied = true;
            }
        }
        return copied;
    }

    void Draw(ImDrawList* draw, const ImVec2& origin, const palette_t& palette,
              const markdown_style_t& style) const
    {
        const char* text = document.text.data();
        for(const shape_t& shape : layout.shapes)
        {
            if(is_background(shape.paint))
            {
                draw->AddRectFilled(offset_pos(origin, shape.min.x, shape.min.y),
                                    offset_pos(origin, shape.max.x, shape.max.y),
                                    paint_color(palette, shape.paint), BOX_ROUNDING);
            }
        }
        for(const fragment_t& fragment : layout.fragments)
        {
            if((fragment.flags & kMarkdownCode) != 0 && fragment.role != Role::kCodeBlock)
            {
                const float pad = fragment.size * INLINE_CODE_PADDING;
                draw->AddRectFilled(offset_pos(origin, fragment.x - pad, fragment.top),
                                    offset_pos(origin, fragment.x + fragment.width + pad,
                                               fragment.bottom),
                                    palette.code_background, BOX_ROUNDING);
            }
        }
        if(anchor != caret)
        {
            for(const fragment_t& fragment : layout.fragments)
            {
                const uint32_t begin = std::max(fragment.begin, Begin());
                const uint32_t end   = std::min(fragment.end, End());
                if(begin < end)
                {
                    const char* first = text + fragment.begin;
                    const float x0    = fragment.font
                                         ->CalcTextSizeA(fragment.size, FLT_MAX, 0.0f,
                                                         first, text + begin)
                                         .x;
                    const float x1 = fragment.font
                                         ->CalcTextSizeA(fragment.size, FLT_MAX, 0.0f,
                                                         first, text + end)
                                         .x;
                    draw->AddRectFilled(
                        offset_pos(origin, fragment.x + x0, fragment.top),
                        offset_pos(origin, fragment.x + x1, fragment.bottom),
                        palette.selection);
                }
            }
        }
        for(const fragment_t& fragment : layout.fragments)
        {
            const bool   linked   = link_opens(style, document, fragment.link);
            const ImU32  color    = fragment_color(palette, fragment, linked);
            const ImVec2 position = offset_pos(origin, fragment.x, fragment.y);
            const char*  begin    = text + fragment.begin;
            const char*  end      = text + fragment.end;
            const int    first    = draw->VtxBuffer.Size;
            draw->AddText(fragment.font, fragment.size, position, color, begin, end);
            if((fragment.flags & kMarkdownFauxBold) != 0)
            {
                draw->AddText(fragment.font, fragment.size,
                              ImVec2(position.x + FAUX_BOLD_OFFSET, position.y), color,
                              begin, end);
            }
            if((fragment.flags & kMarkdownFauxItalic) != 0)
            {
                const float baseline = position.y + fragment.ascent;
                for(int vertex = first; vertex < draw->VtxBuffer.Size; ++vertex)
                {
                    ImVec2& point = draw->VtxBuffer[vertex].pos;
                    point.x += (baseline - point.y) * ITALIC_SHEAR;
                }
            }
            if((fragment.flags & kMarkdownStrike) != 0)
            {
                const float y = position.y + fragment.ascent * STRIKE_POSITION;
                draw->AddLine(ImVec2(position.x, y),
                              ImVec2(position.x + fragment.width, y), color,
                              LINE_THICKNESS);
            }
            if(linked)
            {
                const float y = position.y + fragment.ascent + LINE_THICKNESS;
                draw->AddLine(ImVec2(position.x, y),
                              ImVec2(position.x + fragment.width, y), color,
                              LINE_THICKNESS);
            }
        }
        for(const shape_t& shape : layout.shapes)
        {
            const ImVec2 min = offset_pos(origin, shape.min.x, shape.min.y);
            const ImVec2 max = offset_pos(origin, shape.max.x, shape.max.y);
            const ImVec2 center((min.x + max.x) * HALF, (min.y + max.y) * HALF);
            const ImU32  color = paint_color(palette, shape.paint);
            if(shape.kind == ShapeKind::kRect && !is_background(shape.paint))
            {
                draw->AddRectFilled(min, max, color);
            }
            else if(shape.kind == ShapeKind::kDisc)
            {
                draw->AddCircleFilled(center, (max.x - min.x) * HALF, color);
            }
            else if(shape.kind == ShapeKind::kCircle)
            {
                draw->AddCircle(center, (max.x - min.x) * HALF, color, 0, LINE_THICKNESS);
            }
            else if(shape.kind == ShapeKind::kBox || shape.kind == ShapeKind::kCheckedBox)
            {
                draw->AddRect(min, max, color, BOX_ROUNDING, 0, LINE_THICKNESS);
            }
            if(shape.kind == ShapeKind::kCheckedBox)
            {
                ImVec2 points[std::size(CHECK_MARK)];
                for(size_t i = 0; i < std::size(CHECK_MARK); ++i)
                {
                    points[i] = ImVec2(min.x + (max.x - min.x) * CHECK_MARK[i].x,
                                       min.y + (max.y - min.y) * CHECK_MARK[i].y);
                }
                draw->AddPolyline(points, static_cast<int>(std::size(CHECK_MARK)), color,
                                  ImDrawFlags_None, LINE_THICKNESS * TWICE);
            }
        }
    }
};

MarkdownView::MarkdownView()
: m_impl(std::make_unique<Impl>())
{
    m_impl->id = ++s_view_count;
}

MarkdownView::~MarkdownView() = default;

void
MarkdownView::SetText(std::string_view text, uint32_t flags)
{
    Impl& state = *m_impl;
    if(!state.parsed || state.flags != flags || state.source != text)
    {
        state.source.assign(text.data(), text.size());
        state.flags    = flags;
        state.document = MarkdownDocument();
        if((flags & MARKDOWN_PLAIN) != 0)
        {
            MarkdownParser::BuildPlain(state.document, text);
        }
        else if(!MarkdownParser(state.document).Parse(text))
        {
            state.document = MarkdownDocument();
            MarkdownParser::BuildPlain(state.document, text);
        }
        state.parsed   = true;
        state.laid_out = false;
        state.anchor   = 0;
        state.caret    = 0;
        state.dragging = false;
    }
}

bool
MarkdownView::Render(const markdown_style_t& style)
{
    Impl&        state  = *m_impl;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    bool         copied = false;
    if(!window->SkipItems)
    {
        const fonts_t fonts  = resolve_fonts(style);
        const ImVec2  origin = window->DC.CursorPos;
        const float   width  = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
        if(!state.laid_out || state.layout_width != width ||
           !same_fonts(state.layout_fonts, fonts))
        {
            state.layout = layout_t();
            Layouter(state.document, fonts, width, state.layout).Run();
            state.layout_fonts = fonts;
            state.layout_width = width;
            state.laid_out     = true;
        }

        const ImRect bb(origin, ImVec2(origin.x + width, origin.y + state.layout.height));
        const ImGuiID item = window->GetID(m_impl.get());
        ImGui::ItemSize(bb);
        if(ImGui::ItemAdd(bb, item))
        {
            const bool selectable = (state.flags & MARKDOWN_SELECTABLE) != 0 &&
                                    MarkdownView::s_selection_enabled;
            if(selectable || !state.document.links.empty())
            {
                copied = state.Interact(bb, item, style, selectable);
            }
            if((!selectable || MarkdownView::s_active_view != state.id) &&
               !state.dragging)
            {
                state.anchor = state.caret;
            }
            state.Draw(window->DrawList, origin, resolve_palette(style), style);
        }
    }
    return copied;
}

bool
MarkdownView::HasSelection() const
{
    return m_impl->anchor != m_impl->caret;
}

std::string
MarkdownView::GetSelectedText() const
{
    return m_impl->document.text.substr(m_impl->Begin(), m_impl->End() - m_impl->Begin());
}

const std::string&
MarkdownView::GetPlainText() const
{
    return m_impl->document.text;
}

void
MarkdownView::SelectAll()
{
    m_impl->anchor              = 0;
    m_impl->caret               = static_cast<uint32_t>(m_impl->document.text.size());
    MarkdownView::s_active_view = m_impl->id;
}

void
MarkdownView::ClearSelection()
{
    m_impl->anchor = m_impl->caret;
}

void
MarkdownView::Copy() const
{
    if(HasSelection())
    {
        ImGui::SetClipboardText(GetSelectedText().c_str());
    }
}

bool
render_markdown(const char* id, std::string_view text, uint32_t flags,
                const markdown_style_t& style)
{
    std::unordered_map<ImGuiID, cached_view_t>& cache = view_cache();
    const int                                   frame = ImGui::GetFrameCount();
    if(g_cache_frame != frame)
    {
        // Views not drawn last frame are gone from the screen.
        g_cache_frame = frame;
        for(std::unordered_map<ImGuiID, cached_view_t>::iterator it = cache.begin();
            it != cache.end();)
        {
            it = it->second.frame < frame - 1 ? cache.erase(it) : std::next(it);
        }
    }
    cached_view_t& entry = cache[ImGui::GetID(id)];
    if(entry.view == nullptr)
    {
        entry.view = std::make_unique<MarkdownView>();
    }
    entry.frame = frame;
    entry.view->SetText(text, flags);
    return entry.view->Render(style);
}

void
MarkdownView::SetSelectionEnabled(bool enabled)
{
    s_selection_enabled = enabled;
}

bool
MarkdownView::IsSelectionEnabled()
{
    return s_selection_enabled;
}

}  // namespace View
}  // namespace RocProfVis
