// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_markdown.h"
#include "rocprofvis_markdown_layout.h"
#include "rocprofvis_markdown_parser.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <vector>

#include "imgui_internal.h"

namespace RocProfVis
{
namespace View
{

// ImGui reports 1 for a click, 2 for a double-click, 3 for a triple-click.
constexpr int32_t CLICKS_PER_WORD = 2;
constexpr int32_t CLICKS_PER_LINE = 3;

static_assert(sizeof(MarkdownStyle::heading_scale) /
                      sizeof(MarkdownStyle::heading_scale[0]) ==
                  MARKDOWN_MAX_HEADING_LEVEL,
              "one scale per heading level");

constexpr unsigned char FIRST_NON_ASCII = 0x80;

static bool
is_word_char(char c)
{
    const unsigned char byte = static_cast<unsigned char>(c);
    return std::isalnum(byte) != 0 || c == '_' || byte >= FIRST_NON_ASCII;
}

static MarkdownFonts
resolve_fonts(const MarkdownStyle& style)
{
    MarkdownFonts fonts;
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

static ImU32
pick_color(ImU32 color, ImU32 fallback)
{
    return color != 0 ? color : fallback;
}

static MarkdownPalette
resolve_palette(const MarkdownStyle& style)
{
    MarkdownPalette palette;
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

bool     MarkdownView::s_selection_enabled = true;
uint64_t MarkdownView::s_active_view       = 0;
uint64_t MarkdownView::s_view_count        = 0;

struct MarkdownView::Impl
{
    std::string      source;
    uint32_t         flags  = MARKDOWN_SELECTABLE;
    bool             parsed = false;
    MarkdownDocument document;
    MarkdownLayout   layout;
    // Per document link, whether the style's callback will open it. Asked
    // again every frame the view is drawn.
    std::vector<bool> link_opens;
    // The selection, as offsets into document.text; empty when they match.
    uint32_t anchor       = 0;
    uint32_t caret        = 0;
    bool     dragging     = false;
    int32_t  pressed_link = -1;
    uint64_t id           = 0;

    uint32_t Begin() const { return std::min(anchor, caret); }
    uint32_t End() const { return std::max(anchor, caret); }

    void UpdateLinkOpens(const MarkdownStyle& style)
    {
        link_opens.assign(document.links.size(), false);
        if(style.open_link)
        {
            for(size_t link = 0; link < document.links.size(); ++link)
            {
                link_opens[link] = style.open_link(document.links[link], false);
            }
        }
    }

    bool LinkOpens(int32_t link) const
    {
        return link >= 0 && static_cast<size_t>(link) < link_opens.size() &&
               link_opens[static_cast<size_t>(link)];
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

    bool Interact(const ImRect& bb, ImGuiID item, const MarkdownStyle& style,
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
        const int32_t  link  = hovered ? layout.LinkAt(point) : -1;
        const bool     opens = LinkOpens(link);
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
            const uint32_t at     = layout.OffsetAt(document, point);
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
                caret = layout.OffsetAt(document, point);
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
        state.parsed = true;
        state.layout.Invalidate();
        state.anchor   = 0;
        state.caret    = 0;
        state.dragging = false;
    }
}

bool
MarkdownView::Render(const MarkdownStyle& style)
{
    Impl&        state  = *m_impl;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    bool         copied = false;
    if(!window->SkipItems)
    {
        const ImVec2 origin = window->DC.CursorPos;
        const float  width  = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
        state.layout.Update(state.document, resolve_fonts(style), width);

        const ImRect  bb(origin,
                         ImVec2(origin.x + width, origin.y + state.layout.Height()));
        const ImGuiID item = window->GetID(m_impl.get());
        ImGui::ItemSize(bb);
        if(ImGui::ItemAdd(bb, item))
        {
            state.UpdateLinkOpens(style);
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
            state.layout.Draw(window->DrawList, origin, state.document,
                              resolve_palette(style), state.Begin(), state.End(),
                              state.link_opens);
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
