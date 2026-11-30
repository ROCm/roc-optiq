// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_markdown_layout.h"

#include <algorithm>
#include <cassert>
#include <cfloat>
#include <iterator>

#include "imgui_internal.h"

namespace RocProfVis
{
namespace View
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

constexpr float HALF  = 0.5f;
constexpr float TWICE = 2.0f;

static ImVec2
offset_pos(const ImVec2& origin, float x, float y)
{
    return ImVec2(origin.x + x, origin.y + y);
}

static bool
same_fonts(const MarkdownFonts& a, const MarkdownFonts& b)
{
    bool same = a.regular == b.regular && a.bold == b.bold && a.italic == b.italic &&
                a.code == b.code && a.size == b.size;
    for(size_t level = 0; level < MARKDOWN_MAX_HEADING_LEVEL; ++level)
    {
        same = same && a.heading_scale[level] == b.heading_scale[level];
    }
    return same;
}

static ImU32
paint_color(const MarkdownPalette& palette, MarkdownPaint paint)
{
    ImU32 color = palette.line;
    if(paint == MarkdownPaint::kText)
    {
        color = palette.text;
    }
    else if(paint == MarkdownPaint::kQuote)
    {
        color = palette.quote;
    }
    else if(paint == MarkdownPaint::kCodeBackground)
    {
        color = palette.code_background;
    }
    else if(paint == MarkdownPaint::kHeaderBackground)
    {
        color = palette.header_background;
    }
    return color;
}

static ImU32
fragment_color(const MarkdownPalette& palette, const MarkdownFragment& fragment,
               bool linked)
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
    else if(fragment.role == MarkdownRole::kHeading)
    {
        color = palette.heading;
    }
    else if(fragment.role == MarkdownRole::kQuote)
    {
        color = palette.quote;
    }
    return color;
}

static bool
is_background(MarkdownPaint paint)
{
    return paint == MarkdownPaint::kCodeBackground ||
           paint == MarkdownPaint::kHeaderBackground;
}

// Fills a layout from a document, one block at a time, top to bottom.
class MarkdownLayout::Builder
{
public:
    Builder(const MarkdownDocument& document, const MarkdownFonts& fonts, float width,
            MarkdownLayout& layout)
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
            const size_t first = m_layout.m_fragments.size();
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
                AddShape(MarkdownShapeKind::kRect, MarkdownPaint::kLine,
                         ImVec2(bar, joined ? top - gap : top),
                         ImVec2(bar + Em(QUOTE_BAR_WIDTH), y));
            }
            previous = &block;
        }
        m_layout.m_height = y;
    }

private:
    // How a piece of text is drawn.
    struct Ink
    {
        ImFont*      font   = nullptr;
        float        ascent = 0.0f;
        uint32_t     flags  = 0;
        int32_t      link   = -1;
        MarkdownRole role   = MarkdownRole::kText;
    };

    // Spaces held back until the next word lands on the same line, so a line
    // never ends in them.
    struct Pending
    {
        Ink      ink;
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

    static MarkdownRole TextRole(const MarkdownBlock& block)
    {
        return block.quote > 0 ? MarkdownRole::kQuote : MarkdownRole::kText;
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
            bottom = Inline(block.spans, x0, x1, y, size, MarkdownRole::kHeading,
                            kMarkdownBold, MarkdownAlignment::kLeft);
        }
        else if(block.kind == MarkdownBlockKind::kCode)
        {
            const float pad = Em(CODE_PADDING);
            bottom = Inline(block.spans, x0 + pad, x1 - pad, y + pad, m_fonts.size,
                            MarkdownRole::kCodeBlock, 0, MarkdownAlignment::kLeft) +
                     pad;
            AddShape(MarkdownShapeKind::kRect, MarkdownPaint::kCodeBackground,
                     ImVec2(x0, y), ImVec2(x1, bottom));
        }
        else if(block.kind == MarkdownBlockKind::kRule)
        {
            const float middle = y + Em(RULE_HEIGHT) * HALF;
            AddShape(MarkdownShapeKind::kRect, MarkdownPaint::kLine, ImVec2(x0, middle),
                     ImVec2(x1, middle + LINE_THICKNESS));
            bottom = y + Em(RULE_HEIGHT);
        }
        else
        {
            bottom = Table(block, x0, x1, y);
        }
        return bottom;
    }

    Ink InkFor(uint32_t flags, int32_t link, MarkdownRole role, float size) const
    {
        const bool bold   = (flags & kMarkdownBold) != 0;
        const bool italic = (flags & kMarkdownItalic) != 0;
        Ink        ink;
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

    float Measure(const Ink& ink, uint32_t begin, uint32_t end) const
    {
        const char* text = m_doc.text.data();
        return ink.font->CalcTextSizeA(m_size, FLT_MAX, 0.0f, text + begin, text + end).x;
    }

    // Lays spans out from (x0, y), wrapping at x1, and returns the bottom.
    float Inline(const std::vector<MarkdownSpan>& spans, float x0, float x1, float y,
                 float size, MarkdownRole role, uint32_t extra, MarkdownAlignment align)
    {
        m_x0             = x0;
        m_x1             = x1;
        m_x              = x0;
        m_y              = y;
        m_size           = size;
        m_align          = align;
        m_line_first     = m_layout.m_fragments.size();
        m_line_empty     = true;
        m_soft           = false;
        m_pending        = Pending();
        const char* text = m_doc.text.data();
        for(const MarkdownSpan& span : spans)
        {
            const Ink ink = InkFor(span.flags | extra, span.link, role, size);
            uint32_t  at  = span.begin;
            while(at < span.end)
            {
                uint32_t stop = at;
                while(stop < span.end && text[stop] != ' ' && text[stop] != '\n')
                {
                    ++stop;
                }
                if(text[at] == '\n')
                {
                    m_pending = Pending();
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
        m_pending = Pending();
        EndLine(false);
        return m_y;
    }

    void Spaces(const Ink& ink, uint32_t begin, uint32_t end)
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
    uint32_t Word(const Ink& ink, uint32_t begin, uint32_t end)
    {
        const float width = Measure(ink, begin, end);
        if(!m_line_empty && m_x + m_pending.width + width > m_x1)
        {
            m_pending = Pending();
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
        m_pending = Pending();
    }

    void Piece(const Ink& ink, uint32_t begin, uint32_t end, float width)
    {
        MarkdownFragment* last = m_line_empty ? nullptr : &m_layout.m_fragments.back();
        if(last != nullptr && last->end == begin && last->font == ink.font &&
           last->flags == ink.flags && last->link == ink.link && last->role == ink.role)
        {
            last->end = end;
            last->width += width;
        }
        else if(begin < end)
        {
            MarkdownFragment& fragment = m_layout.m_fragments.emplace_back();
            fragment.x                 = m_x;
            fragment.width             = width;
            fragment.ascent            = ink.ascent;
            fragment.size              = m_size;
            fragment.font              = ink.font;
            fragment.begin             = begin;
            fragment.end               = end;
            fragment.flags             = ink.flags;
            fragment.link              = ink.link;
            fragment.role              = ink.role;
            m_line_empty               = false;
        }
        m_x += width;
    }

    void EndLine(bool soft)
    {
        std::vector<MarkdownFragment>& fragments = m_layout.m_fragments;
        float                          ascent    = 0.0f;
        float                          height    = m_line_empty ? m_size : 0.0f;
        for(size_t i = m_line_first; i < fragments.size(); ++i)
        {
            ascent = std::max(ascent, fragments[i].ascent);
            height = std::max(height, fragments[i].size);
        }
        float shift = 0.0f;
        if(m_align != MarkdownAlignment::kLeft)
        {
            const float room = std::max(m_x1 - m_x, 0.0f);
            shift            = m_align == MarkdownAlignment::kCenter ? room * HALF : room;
        }
        for(size_t i = m_line_first; i < fragments.size(); ++i)
        {
            MarkdownFragment& fragment = fragments[i];
            fragment.x += shift;
            fragment.y      = m_y + ascent - fragment.ascent;
            fragment.top    = m_y;
            fragment.bottom = m_y + height;
        }
        m_y += height;
        m_x          = m_x0;
        m_line_first = fragments.size();
        m_line_empty = true;
        m_soft       = soft;
    }

    void AddShape(MarkdownShapeKind kind, MarkdownPaint paint, ImVec2 min, ImVec2 max)
    {
        MarkdownShape& shape = m_layout.m_shapes.emplace_back();
        shape.kind           = kind;
        shape.paint          = paint;
        shape.min            = min;
        shape.max            = max;
    }

    // The marker hangs in the indent, centered on the item's first line.
    void AddMarker(const MarkdownBlock& block, float x0, float top, size_t first)
    {
        std::vector<MarkdownFragment>& fragments = m_layout.m_fragments;
        const bool                     has_lead  = first < fragments.size();
        const float                    line_top  = has_lead ? fragments[first].top : top;
        const float line_bottom = has_lead ? fragments[first].bottom : top + m_fonts.size;
        const float middle      = (line_top + line_bottom) * HALF;
        const float right       = x0 - Em(MARKER_GAP);
        const MarkdownPaint paint =
            block.quote > 0 ? MarkdownPaint::kQuote : MarkdownPaint::kText;
        if(block.marker == MarkdownMarker::kBullet)
        {
            const float radius = Em(BULLET_RADIUS);
            AddShape(block.list % 2 == 1 ? MarkdownShapeKind::kDisc
                                         : MarkdownShapeKind::kCircle,
                     paint, ImVec2(right - TWICE * radius, middle - radius),
                     ImVec2(right, middle + radius));
        }
        else if(block.marker == MarkdownMarker::kNumber)
        {
            m_size                 = m_fonts.size;
            const Ink         ink  = InkFor(0, -1, TextRole(block), m_fonts.size);
            const uint32_t    end  = block.marker_span.end - 1;  // without its space
            const float       wide = Measure(ink, block.marker_span.begin, end);
            MarkdownFragment& mark = fragments.emplace_back();
            mark.x                 = right - wide;
            mark.width             = wide;
            mark.top               = line_top;
            mark.bottom            = line_bottom;
            mark.ascent            = ink.ascent;
            mark.size              = m_fonts.size;
            mark.font              = ink.font;
            mark.begin             = block.marker_span.begin;
            mark.end               = end;
            mark.role              = ink.role;
            mark.y = has_lead ? fragments[first].y + fragments[first].ascent - ink.ascent
                              : line_top;
        }
        else
        {
            const float box = Em(TASK_BOX_SIZE);
            AddShape(block.marker == MarkdownMarker::kTask
                         ? MarkdownShapeKind::kBox
                         : MarkdownShapeKind::kCheckedBox,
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
            width += Measure(
                InkFor(span.flags | extra, span.link, MarkdownRole::kText, m_size),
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
                AddShape(MarkdownShapeKind::kRect, MarkdownPaint::kHeaderBackground,
                         ImVec2(x0, y), ImVec2(x, bottom));
            }
            AddShape(MarkdownShapeKind::kRect, MarkdownPaint::kLine,
                     ImVec2(x0, bottom - LINE_THICKNESS), ImVec2(x, bottom));
            right = x;
            y     = bottom;
        }
        AddShape(MarkdownShapeKind::kRect, MarkdownPaint::kLine, ImVec2(x0, top),
                 ImVec2(right, top + LINE_THICKNESS));
        float x = x0;
        for(size_t column = 0; column <= columns; ++column)
        {
            AddShape(MarkdownShapeKind::kRect, MarkdownPaint::kLine, ImVec2(x, top),
                     ImVec2(x + LINE_THICKNESS, y));
            x += column < columns ? widths[column] : 0.0f;
        }
        return y;
    }

    const MarkdownDocument& m_doc;
    const MarkdownFonts&    m_fonts;
    const float             m_width;
    MarkdownLayout&         m_layout;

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
    Pending           m_pending;
};

void
MarkdownLayout::Update(const MarkdownDocument& document, const MarkdownFonts& fonts,
                       float width)
{
    if(!m_valid || m_width != width || !same_fonts(m_fonts, fonts))
    {
        m_fragments.clear();
        m_shapes.clear();
        m_height = 0.0f;
        m_fonts  = fonts;
        m_width  = width;
        Builder(document, m_fonts, m_width, *this).Run();
        m_valid = true;
    }
}

void
MarkdownLayout::Invalidate()
{
    m_valid = false;
}

float
MarkdownLayout::Height() const
{
    return m_height;
}

uint32_t
MarkdownLayout::OffsetAt(const MarkdownDocument& document, const ImVec2& point) const
{
    const MarkdownFragment* best    = nullptr;
    float                   best_dy = FLT_MAX;
    float                   best_dx = FLT_MAX;
    for(const MarkdownFragment& fragment : m_fragments)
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

int32_t
MarkdownLayout::LinkAt(const ImVec2& point) const
{
    int32_t link = -1;
    for(const MarkdownFragment& fragment : m_fragments)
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

void
MarkdownLayout::Draw(ImDrawList* draw, const ImVec2& origin,
                     const MarkdownDocument& document, const MarkdownPalette& palette,
                     uint32_t select_begin, uint32_t select_end,
                     const std::vector<bool>& link_opens) const
{
    const char* text = document.text.data();
    for(const MarkdownShape& shape : m_shapes)
    {
        if(is_background(shape.paint))
        {
            draw->AddRectFilled(offset_pos(origin, shape.min.x, shape.min.y),
                                offset_pos(origin, shape.max.x, shape.max.y),
                                paint_color(palette, shape.paint), BOX_ROUNDING);
        }
    }
    for(const MarkdownFragment& fragment : m_fragments)
    {
        if((fragment.flags & kMarkdownCode) != 0 &&
           fragment.role != MarkdownRole::kCodeBlock)
        {
            const float pad = fragment.size * INLINE_CODE_PADDING;
            draw->AddRectFilled(
                offset_pos(origin, fragment.x - pad, fragment.top),
                offset_pos(origin, fragment.x + fragment.width + pad, fragment.bottom),
                palette.code_background, BOX_ROUNDING);
        }
    }
    if(select_begin < select_end)
    {
        for(const MarkdownFragment& fragment : m_fragments)
        {
            const uint32_t begin = std::max(fragment.begin, select_begin);
            const uint32_t end   = std::min(fragment.end, select_end);
            if(begin < end)
            {
                const char* first = text + fragment.begin;
                const float x0 =
                    fragment.font
                        ->CalcTextSizeA(fragment.size, FLT_MAX, 0.0f, first, text + begin)
                        .x;
                const float x1 =
                    fragment.font
                        ->CalcTextSizeA(fragment.size, FLT_MAX, 0.0f, first, text + end)
                        .x;
                draw->AddRectFilled(offset_pos(origin, fragment.x + x0, fragment.top),
                                    offset_pos(origin, fragment.x + x1, fragment.bottom),
                                    palette.selection);
            }
        }
    }
    for(const MarkdownFragment& fragment : m_fragments)
    {
        const size_t link = static_cast<size_t>(fragment.link);
        const bool   linked =
            fragment.link >= 0 && link < link_opens.size() && link_opens[link];
        const ImU32  color    = fragment_color(palette, fragment, linked);
        const ImVec2 position = offset_pos(origin, fragment.x, fragment.y);
        const char*  begin    = text + fragment.begin;
        const char*  end      = text + fragment.end;
        const int    first    = draw->VtxBuffer.Size;
        draw->AddText(fragment.font, fragment.size, position, color, begin, end);
        if((fragment.flags & kMarkdownFauxBold) != 0)
        {
            draw->AddText(fragment.font, fragment.size,
                          ImVec2(position.x + FAUX_BOLD_OFFSET, position.y), color, begin,
                          end);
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
            draw->AddLine(ImVec2(position.x, y), ImVec2(position.x + fragment.width, y),
                          color, LINE_THICKNESS);
        }
        if(linked)
        {
            const float y = position.y + fragment.ascent + LINE_THICKNESS;
            draw->AddLine(ImVec2(position.x, y), ImVec2(position.x + fragment.width, y),
                          color, LINE_THICKNESS);
        }
    }
    for(const MarkdownShape& shape : m_shapes)
    {
        const ImVec2 min = offset_pos(origin, shape.min.x, shape.min.y);
        const ImVec2 max = offset_pos(origin, shape.max.x, shape.max.y);
        const ImVec2 center((min.x + max.x) * HALF, (min.y + max.y) * HALF);
        const ImU32  color = paint_color(palette, shape.paint);
        if(shape.kind == MarkdownShapeKind::kRect && !is_background(shape.paint))
        {
            draw->AddRectFilled(min, max, color);
        }
        else if(shape.kind == MarkdownShapeKind::kDisc)
        {
            draw->AddCircleFilled(center, (max.x - min.x) * HALF, color);
        }
        else if(shape.kind == MarkdownShapeKind::kCircle)
        {
            draw->AddCircle(center, (max.x - min.x) * HALF, color, 0, LINE_THICKNESS);
        }
        else if(shape.kind == MarkdownShapeKind::kBox ||
                shape.kind == MarkdownShapeKind::kCheckedBox)
        {
            draw->AddRect(min, max, color, BOX_ROUNDING, 0, LINE_THICKNESS);
        }
        if(shape.kind == MarkdownShapeKind::kCheckedBox)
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

}  // namespace View
}  // namespace RocProfVis
