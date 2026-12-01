// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// A parsed Markdown document placed at one width with one set of fonts: every
// run of text on its line, and the bullets, bars, rules, and backgrounds around
// it. Positions are offsets into MarkdownDocument::text, so the view that owns
// the layout keeps the selection as two offsets and the layout draws it.

#pragma once

#include <cstdint>
#include <vector>

#include "imgui.h"

#include "rocprofvis_markdown_parser.h"

namespace RocProfVis
{
namespace View
{

// Null bold or italic fonts are drawn by thickening or slanting the regular one.
struct MarkdownFonts
{
    ImFont* regular                                   = nullptr;
    ImFont* bold                                      = nullptr;
    ImFont* italic                                    = nullptr;
    ImFont* code                                      = nullptr;
    float   size                                      = 0.0f;
    float   heading_scale[MARKDOWN_MAX_HEADING_LEVEL] = {};
};

struct MarkdownPalette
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

class MarkdownLayout
{
public:
    // Lays the document out again only when the width or fonts changed since
    // the last call, or after Invalidate().
    void Update(const MarkdownDocument& document, const MarkdownFonts& fonts,
                float width);
    // Call when the document changes, so the next Update() lays it out.
    void Invalidate();

    float Height() const;
    // The text offset nearest a point relative to the layout.
    uint32_t OffsetAt(const MarkdownDocument& document, const ImVec2& point) const;
    // The link under a point relative to the layout, or -1.
    int32_t LinkAt(const ImVec2& point) const;
    // Highlights the text in [select_begin, select_end). Links whose entry in
    // link_opens is true are drawn as links; the rest as plain text.
    void Draw(ImDrawList* draw, const ImVec2& origin, const MarkdownDocument& document,
              const MarkdownPalette& palette, uint32_t select_begin, uint32_t select_end,
              const std::vector<bool>& link_opens) const;

private:
    // The block a fragment came from, which picks its color.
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

    // A run of text in one font and style on one line.
    struct Fragment
    {
        // Top left of the glyphs and the line box, relative to the layout.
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
        uint32_t flags  = 0;  // MarkdownSpanFlags from the parser
        // No face of its own for this style, so Draw thickens or shears the one it has.
        bool    faux_bold   = false;
        bool    faux_italic = false;
        int32_t link        = -1;
        Role    role        = Role::kText;
    };

    // A bullet, task box, quote bar, rule, table border, or background.
    struct Shape
    {
        ShapeKind kind  = ShapeKind::kRect;
        Paint     paint = Paint::kLine;
        ImVec2    min;
        ImVec2    max;
    };

    static ImU32 PaintColor(const MarkdownPalette& palette, Paint paint);
    static ImU32 FragmentColor(const MarkdownPalette& palette, const Fragment& fragment,
                               bool linked);
    static bool  IsBackground(Paint paint);

    class Builder;

    std::vector<Fragment> m_fragments;
    std::vector<Shape>    m_shapes;
    float                 m_height = 0.0f;
    MarkdownFonts         m_fonts;
    float                 m_width = -1.0f;
    bool                  m_valid = false;
};

}  // namespace View
}  // namespace RocProfVis
