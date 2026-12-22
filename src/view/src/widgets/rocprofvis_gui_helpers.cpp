// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_gui_helpers.h"
#include "icons/rocprovfis_icon_defines.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_utils.h"
#include "spdlog/spdlog.h"
#include "widgets/rocprofvis_notification_manager.h"
#include "widgets/rocprofvis_widget.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace RocProfVis
{

namespace View
{

// Font size the UI was laid out against. Sizes authored at this font render at
// 1:1; ImGui's DPI font scaling then scales them via ImGui::GetFontSize().
constexpr float BASE_DESIGN_FONT_SIZE = 13.0f;

namespace
{
int
StringResizeCallback(ImGuiInputTextCallbackData* data)
{
    if(data->EventFlag == ImGuiInputTextFlags_CallbackResize)
    {
        std::string* str = static_cast<std::string*>(data->UserData);
        str->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = str->data();
    }
    return 0;
}

// Byte length of the UTF-8 sequence at `begin` (from the lead byte), clamped to
// `end`. Returns >= 1 when begin < end so callers always advance.
size_t
Utf8SequenceLength(const char* begin, const char* end)
{
    if(begin >= end)
    {
        return 0;
    }
    const unsigned char lead = static_cast<unsigned char>(*begin);
    size_t              len  = 1;
    if((lead & 0x80u) == 0x00u)  // 0xxxxxxx
        len = 1;
    else if((lead & 0xE0u) == 0xC0u)  // 110xxxxx
        len = 2;
    else if((lead & 0xF0u) == 0xE0u)  // 1110xxxx
        len = 3;
    else if((lead & 0xF8u) == 0xF0u)  // 11110xxx
        len = 4;
    // A continuation/invalid lead byte falls through as a single byte.
    return std::min(len, static_cast<size_t>(end - begin));
}
}  // namespace

bool
InputTextString(const char* id, std::string& str, ImGuiInputTextFlags flags)
{
    str.reserve(std::max(str.size() + 1, static_cast<size_t>(256)));
    return ImGui::InputText(id, str.data(), str.capacity() + 1,
                            flags | ImGuiInputTextFlags_CallbackResize,
                            StringResizeCallback, static_cast<void*>(&str));
}

bool
InputTextStringWithHint(const char* id, const char* hint, std::string& str,
                        ImGuiInputTextFlags flags)
{
    // ImGui draws the hint inside the field, so the field stays the last item:
    // SameLine() and tooltips after this call line up against the field itself
    // rather than against a separate overlay.
    str.reserve(std::max(str.size() + 1, static_cast<size_t>(256)));
    bool input_changed = ImGui::InputTextWithHint(
        id, hint ? hint : "", str.data(), str.capacity() + 1,
        flags | ImGuiInputTextFlags_CallbackResize, StringResizeCallback,
        static_cast<void*>(&str));

    // A hint wider than the field is clipped. Offer it whole on hover, but not
    // while the field is focused, where the tooltip would cover the caret.
    if(str.empty() && hint && hint[0] && !ImGui::IsItemActive())
    {
        const float pad   = ImGui::GetStyle().FramePadding.x;
        const float avail = ImGui::GetItemRectSize().x - 2.0f * pad;
        if(ImGui::CalcTextSize(hint).x > avail && BeginItemTooltipStyled())
        {
            ImGui::TextUnformatted(hint);
            EndTooltipStyled();
        }
    }
    return input_changed;
}

bool
InputTextMultilineString(const char* id, std::string& str, const ImVec2& size,
                         ImGuiInputTextFlags flags)
{
    str.reserve(std::max(str.size() + 1, static_cast<size_t>(256)));
    return ImGui::InputTextMultiline(id, str.data(), str.capacity() + 1, size,
                                     flags | ImGuiInputTextFlags_CallbackResize,
                                     StringResizeCallback, static_cast<void*>(&str));
}

ImVec2
MeasureLoadingIndicatorDots(float dot_radius, int num_dots,
                                              float spacing)
{
    // Calculate total width needed
    float total_width = (num_dots * (dot_radius * 2.0f)) + ((num_dots - 1) * spacing);
    return ImVec2(total_width, dot_radius * 2.0f);
}

void
RenderLoadingIndicatorDots(float dot_radius, int num_dots,
                                             float spacing, ImU32 color, float speed)
{
    // Calculate total width needed
    float  total_width = MeasureLoadingIndicatorDots(dot_radius, num_dots, spacing).x;
    ImVec2 pos         = ImGui::GetCursorScreenPos();
    ImVec2 size(total_width, dot_radius * 2.0f);

    ImGui::Dummy(size);  // Reserve space

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    const float t         = (float) ImGui::GetTime();

    for(int i = 0; i < num_dots; ++i)
    {
        float current_dot_x = pos.x + dot_radius + i * (dot_radius * 2.0f + spacing);
        float current_dot_y = pos.y + dot_radius;

        // Offset each dot's animation phase
        float phase = (t * speed) - (i * (2.0f * PI / (float) num_dots) *
                                     0.5f);  // Adjust 0.5f for phase spread

        float alpha_multiplier = (sinf(phase) + 1.0f) * 0.5f;

        // Sharpen the pulse a bit
        alpha_multiplier = std::clamp(alpha_multiplier * 1.5f - 0.25f, 0.0f, 1.0f);

        ImU32        current_color = color;
        unsigned int alpha         = (current_color >> IM_COL32_A_SHIFT) & 0xFF;
        alpha                      = static_cast<unsigned int>(alpha * alpha_multiplier);
        current_color = (current_color & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);

        draw_list->AddCircleFilled(ImVec2(current_dot_x, current_dot_y), dot_radius,
                                   current_color, 12);
    }
}

void
RenderLoadingIndicator(ImU32 color, const char* window_id,
                       LoadingIndicatorCentering centering, float dot_radius,
                       int num_dots, float dot_spacing, float anim_speed)
{
    if(window_id)
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        // Create an overlay child window to display the loading indicator if requested
        ImGui::SetNextWindowPos(ImGui::GetWindowPos() + style.WindowPadding);

        // set transparent background for the overlay window
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild(window_id, ImGui::GetWindowSize() - style.WindowPadding * 2.0f, ImGuiChildFlags_None);
    }

    ImVec2 dot_size   = MeasureLoadingIndicatorDots(dot_radius, num_dots, dot_spacing);
    ImVec2 window_pos = ImGui::GetWindowPos();
    ImVec2 view_rect  = ImGui::GetWindowSize();
    ImVec2 draw_pos   = ImGui::GetCursorScreenPos();

    if(centering == kCenterHorizontal || centering == kCenterBoth)
    {
        draw_pos.x = window_pos.x + (view_rect.x - dot_size.x) * 0.5f;
    }
    if(centering == kCenterVertical || centering == kCenterBoth)
    {
        draw_pos.y = window_pos.y + (view_rect.y - dot_size.y) * 0.5f;
    }

    if(centering != kCenterNone)
    {
        //needed to position dummy in RenderLoadingIndicatorDots()
        ImGui::SetCursorScreenPos(draw_pos); 
    }
    RenderLoadingIndicatorDots(dot_radius, num_dots, dot_spacing, color, anim_speed);

    if(window_id)
    {
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
}
 

ImU32
ApplyAlpha(ImU32 color, float alpha)
{
    ImVec4 rgba = ImGui::ColorConvertU32ToFloat4(color);
    rgba.w      = std::clamp(alpha, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(rgba);
}

ImVec4
ThemeColor(SettingsManager& settings, Colors color, float alpha)
{
    ImVec4 rgba = ImGui::ColorConvertU32ToFloat4(settings.GetColor(color));
    rgba.w      = std::clamp(rgba.w * alpha, 0.0f, 1.0f);
    return rgba;
}

void
PushComboStyles()
{
    SettingsManager& settings = SettingsManager::GetInstance();
    ImGui::PushStyleColor(ImGuiCol_FrameBg, settings.GetColor(Colors::kComboFill));
}

void
PopComboStyles()
{
    ImGui::PopStyleColor();
}

ImVec2
GetResponsiveWindowSize(ImVec2 desired_size, ImVec2 min_size, float viewport_margin)
{
    const float scale = ImGui::GetFontSize() / BASE_DESIGN_FONT_SIZE;

    ImVec2 result(desired_size.x > 0.0f ? desired_size.x * scale : desired_size.x,
                  desired_size.y > 0.0f ? desired_size.y * scale : desired_size.y);
    const ImVec2 scaled_min(min_size.x > 0.0f ? min_size.x * scale : min_size.x,
                            min_size.y > 0.0f ? min_size.y * scale : min_size.y);

    if(result.x > 0.0f && scaled_min.x > 0.0f)
    {
        result.x = std::max(result.x, scaled_min.x);
    }
    if(result.y > 0.0f && scaled_min.y > 0.0f)
    {
        result.y = std::max(result.y, scaled_min.y);
    }

    if(const ImGuiViewport* viewport = ImGui::GetMainViewport())
    {
        const float margin = std::max(0.0f, viewport_margin * scale);
        const ImVec2 max_size(std::max(0.0f, viewport->WorkSize.x - margin * 2.0f),
                              std::max(0.0f, viewport->WorkSize.y - margin * 2.0f));
        if(result.x > 0.0f && max_size.x > 0.0f)
        {
            result.x = std::min(result.x, max_size.x);
        }
        if(result.y > 0.0f && max_size.y > 0.0f)
        {
            result.y = std::min(result.y, max_size.y);
        }
    }

    return result;
}

bool
IconButton(const char* icon, ImFont* icon_font, ImVec2 size, const char* tooltip,
           bool frameless, ImVec2 frame_padding, ImU32 bg_color, ImU32 bg_color_hover,
           ImU32 bg_color_active, const char* id, float font_size)
{
    if(id && strlen(id) > 0)
    {
        ImGui::PushID(id);
    }
    else
    {
        ImGui::PushID(icon);
    }
    if(frameless)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(0, 0, 0, 0));
    }
    else
    {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, frame_padding);
        ImGui::PushStyleColor(ImGuiCol_Button, bg_color);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg_color_hover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg_color_active);
    }
    ImGui::PushFont(icon_font, font_size);
    bool clicked = ImGui::Button(icon, size);
    ImGui::PopFont();
    if(tooltip && strlen(tooltip) > 0 && BeginItemTooltipStyled())
    {
        ImGui::TextUnformatted(tooltip);
        EndTooltipStyled();
    }
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    ImGui::PopID();
    return clicked;
}

bool
IsMouseReleasedWithDragCheck(ImGuiMouseButton button, float drag_threshold)
{
    if(ImGui::IsMouseReleased(button))
    {
        ImVec2 drag_delta = ImGui::GetMouseDragDelta(button);
        if((drag_delta.x * drag_delta.x + drag_delta.y * drag_delta.y) <
           (drag_threshold * drag_threshold))
        {
            // this is a click, not a drag
            return true;
        }
    }
    //the user is dragging. 
    return false;
}

std::pair<bool, bool>
InputTextWithClear(const char* id, const char* hint, std::string& str, ImFont* icon_font,
                   ImU32 bg_color, const ImGuiStyle& style, float width)
{
    bool        input_cleared = false;
    const float clear_width   = ImGui::GetTextLineHeight() + 2.0f * style.FramePadding.x;
    const float reserved_width =
        str.size() && width >= 2.0f * clear_width ? clear_width : 0.0f;
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(width, ImGui::GetFrameHeight()));
    ImGui::GetWindowDrawList()->AddRectFilled(
        ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), bg_color, style.FrameRounding);
    ImGui::SetCursorScreenPos(ImGui::GetItemRectMin());
    ImGui::SetNextItemAllowOverlap();
    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, bg_color);
    ImGui::SetNextItemWidth(width - reserved_width);
    bool input_changed = InputTextStringWithHint("##input_text_with_clear", hint, str,
                                                 ImGuiInputTextFlags_AutoSelectAll |
                                                     ImGuiInputTextFlags_ElideLeft);
    ImGui::PopStyleColor();
    if(reserved_width)
    {
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, style.FramePadding);
        input_cleared = IconButton(
            ICON_X_CIRCLED, icon_font, ImVec2(clear_width, ImGui::GetFrameHeight()),
            "Clear", false, style.FramePadding, bg_color, bg_color, bg_color);
        ImGui::PopStyleVar();
    }
    ImGui::PopID();
    ImGui::EndGroup();
    return std::make_pair(input_changed, input_cleared);
}

void
SetTooltipStyled(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);

    SettingsManager& settings = SettingsManager::GetInstance();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        settings.GetDefaultStyle().WindowPadding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,
                        settings.GetDefaultStyle().FrameRounding);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, settings.GetColor(Colors::kBgFrame));
    ImGui::SetTooltipV(fmt, args);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    va_end(args);
}

void
BeginTooltipStyled()
{
    SettingsManager& settings = SettingsManager::GetInstance();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        settings.GetDefaultStyle().WindowPadding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,
                        settings.GetDefaultStyle().FrameRounding);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, settings.GetColor(Colors::kBgFrame));
    ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kTextMain));
    ImGui::BeginTooltip();
}

bool
BeginItemTooltipStyled()
{
    SettingsManager& settings = SettingsManager::GetInstance();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        settings.GetDefaultStyle().WindowPadding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,
                        settings.GetDefaultStyle().FrameRounding);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, settings.GetColor(Colors::kBgFrame));
    ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kTextMain));
    if(ImGui::BeginItemTooltip())
    {
        return true;
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    return false;
}

void
EndTooltipStyled()
{
    ImGui::EndTooltip();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

bool
ElidedText(const char* text, float available_width, float tooltip_width,
           Alignment alignment, bool imgui_AlignTextToFramePadding, bool elide_left)
{
    ImGuiStyle       style      = ImGui::GetStyle();
    SettingsManager& settings   = SettingsManager::GetInstance();
    float            text_width = ImGui::CalcTextSize(text).x;
    ImVec2           elide_size = ImGui::CalcTextSize(" [...]");
    bool             elide      = text_width > available_width;
    ImVec2           elide_pos;
    // Dynamically sized containers do not adapt to clip rect...
    // Use a window to restrict our size and provide sizing hint to client.
    // Do not take input to avoid interfering with client.
    ImGui::BeginChild("elided",
                      ImVec2(available_width, imgui_AlignTextToFramePadding
                                                  ? ImGui::GetFrameHeight()
                                                  : ImGui::GetTextLineHeight()),
                      ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
                          ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse);

    if(imgui_AlignTextToFramePadding)
    {
        ImGui::AlignTextToFramePadding();
    }
    if(elide)
    {
        if(elide_left)
        {
            ImGui::PushClipRect(ImGui::GetCursorScreenPos() + ImVec2(elide_size.x, 0.0f),
                                ImGui::GetCursorScreenPos() +
                                    ImVec2(available_width, ImGui::GetFrameHeight()),
                                true);
            ImGui::SetCursorPosX(-text_width + available_width);
        }
        else
        {
            ImGui::PushClipRect(
                ImGui::GetCursorScreenPos(),
                ImGui::GetCursorScreenPos() +
                    ImVec2(available_width - elide_size.x, ImGui::GetFrameHeight()),
                true);
        }
    }
    else if(alignment == Alignment_Right)
    {
        ImGui::SetCursorPosX(available_width - text_width);
    }
    else if(alignment == Alignment_Center)
    {
        CenterNextTextItem(text);
    }
    ImGui::TextUnformatted(text);
    if(elide)
    {
        ImGui::PopClipRect();
        ImGui::SameLine();
        if(elide_left)
        {
            ImGui::SetCursorPosX(0.0f);
            elide_pos = ImGui::GetCursorScreenPos();
            ImGui::TextUnformatted("[...] ");
        }
        else
        {
            ImGui::SetCursorPosX(available_width - elide_size.x);
            elide_pos = ImGui::GetCursorScreenPos();
            ImGui::TextUnformatted(" [...]");
        }
    }
    ImGui::EndChild();
    if(elide && tooltip_width > 0.0f)
    {
        ImGui::SetCursorScreenPos(elide_pos);
        ImGui::InvisibleButton("elide_hover", elide_size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                            settings.GetDefaultStyle().WindowPadding);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,
                            settings.GetDefaultStyle().FrameRounding);
        if(ImGui::BeginItemTooltip())
        {
            ImGui::PushTextWrapPos(tooltip_width);
            ImGui::TextWrapped("%s", text);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        ImGui::PopStyleVar(2);
    }
    return elide;
}

std::string
ElideWithEllipsis(const std::string& text, float max_width, size_t max_chars)
{
    // Optional hard character cap first.
    const std::string capped =
        (max_chars < text.size()) ? text.substr(0, max_chars) : text;
    bool truncated = capped.size() < text.size();

    // Trim to fit max_width in one pass (CalcTextSizeA reports where it stopped).
    const char* begin      = capped.c_str();
    const char* end        = begin + capped.size();
    const float ellipsis_w = ImGui::CalcTextSize(TEXT_ELLIPSIS).x;
    const char* remaining  = begin;
    ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(),
                                    std::max(max_width - ellipsis_w, 0.0f), 0.0f, begin,
                                    end, &remaining);
    if(remaining < end)
    {
        truncated = true;
    }
    // Keep at least one whole codepoint so a multibyte character is never split.
    if(remaining == begin && end > begin)
    {
        remaining = begin + Utf8SequenceLength(begin, end);
    }

    std::string out(begin, remaining);
    if(truncated)
    {
        out += TEXT_ELLIPSIS;
    }
    return out;
}

void
CenterNextTextItem(const char* text)
{
    CenterNextItem(ImGui::CalcTextSize(text).x);
}

void
CenterNextItem(float width)
{
    float cx    = ImGui::GetCursorPosX();
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(cx + (avail - width) * 0.5f);
}

bool
XButton(const char* id, const char * tool_tip_label, SettingsManager* settings)
{
    bool clicked = false;

    if(!settings)
    {
        settings = &SettingsManager::GetInstance();
    }

    ImGui::PushStyleColor(ImGuiCol_Button, settings->GetColor(Colors::kTransparent));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          settings->GetColor(Colors::kTransparent));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          settings->GetColor(Colors::kTransparent));
    ImGui::PushStyleVarX(ImGuiStyleVar_FramePadding, 0);
    ImGui::PushFont(settings->GetFontManager().GetFont(FontType::kIcon), 0.0f);
    if(id && strlen(id) > 0)
    {
        ImGui::PushID(id);
    }

    clicked = ImGui::SmallButton(ICON_X_CIRCLED);

    if(id && strlen(id) > 0)
    {
        ImGui::PopID();
    }

    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    if(tool_tip_label && ImGui::IsItemHovered())
         SetTooltipStyled(tool_tip_label);
    return clicked;
}

void
SectionTitle(const char* text, bool large, SettingsManager* settings)
{
    if(!settings)
    {
        settings = &SettingsManager::GetInstance();
    }

    FontSize font_size = large ? FontSize::kLarge : FontSize::kMedLarge;
    ImGui::PushFont(settings->GetFontManager().GetFont(FontType::kDefault),
                    settings->GetFontManager().GetFontSize(font_size));
    ImGui::SeparatorText(text);
    ImGui::PopFont();
}


void
VerticalSeparator(SettingsManager* settings)
{
    if(!settings)
    {
        settings = &SettingsManager::GetInstance();
    }
    auto style = settings->GetDefaultStyle();
    ImGui::SameLine();
    ImGui::Dummy(ImVec2(style.ItemSpacing.x, 0));
    ImGui::SameLine();

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    float       height    = ImGui::GetFrameHeight();
    ImVec2      p         = ImGui::GetCursorScreenPos();
    draw_list->AddLine(ImVec2(p.x, p.y), ImVec2(p.x, p.y + height),
                       settings->GetColor(Colors::kMetaDataSeparator), 2.0f);
    ImGui::Dummy(ImVec2(style.ItemSpacing.x, 0));
    ImGui::SameLine();
}

float
TableRowHeight()
{
    return ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2.0f;
}

namespace
{
Colors
PanelCardBackground(PanelCardTone tone)
{
    Colors bg = Colors::kBgPanel;
    if(tone == PanelCardTone::kFrame)
    {
        bg = Colors::kBgFrame;
    }
    else if(tone == PanelCardTone::kMain)
    {
        bg = Colors::kBgMain;
    }
    return bg;
}
}  // namespace

bool
BeginPanelCard(const char* id, PanelCardTone tone, ImVec2 padding, bool bordered,
               SettingsManager* settings)
{
    if(!settings)
    {
        settings = &SettingsManager::GetInstance();
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg,
                          settings->GetColor(PanelCardBackground(tone)));
    ImGui::PushStyleColor(ImGuiCol_Border,
                          settings->GetColor(Colors::kPanelBorderSubtle));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, PANEL_CARD_ROUNDING);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, bordered ? 1.0f : 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);

    ImGuiChildFlags child_flags = ImGuiChildFlags_AutoResizeY;
    if(bordered)
    {
        child_flags |= ImGuiChildFlags_Borders;
    }
    return ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), child_flags,
                             ImGuiWindowFlags_NoScrollbar |
                                 ImGuiWindowFlags_NoScrollWithMouse);
}

void
EndPanelCard()
{
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void
PanelFieldLabel(const char* text, bool align_to_frame, SettingsManager* settings)
{
    if(!settings)
    {
        settings = &SettingsManager::GetInstance();
    }
    if(align_to_frame)
    {
        ImGui::AlignTextToFramePadding();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, settings->GetColor(Colors::kTextDim));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

void
PanelIcon(const char* glyph, Colors color, SettingsManager* settings, float font_size)
{
    if(!settings)
    {
        settings = &SettingsManager::GetInstance();
    }
    if(font_size <= 0.0f)
    {
        font_size = ImGui::GetFontSize();
    }
    ImGui::PushFont(settings->GetFontManager().GetFont(FontType::kIcon), font_size);
    ImGui::PushStyleColor(ImGuiCol_Text, settings->GetColor(color));
    ImGui::TextUnformatted(glyph);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

bool
AccentButton(const char* label, ImVec2 size, SettingsManager* settings)
{
    if(!settings)
    {
        settings = &SettingsManager::GetInstance();
    }
    return ColoredButton(label, settings->GetColor(Colors::kAccent),
                         settings->GetColor(Colors::kAccentHover),
                         settings->GetColor(Colors::kAccentActive),
                         settings->GetColor(Colors::kTextOnAccent), nullptr, size);
}

bool
ColoredButton(const char* label, ImU32 color, ImU32 hovered_color, ImU32 active_color,
              ImU32 text_color, const char* tooltip, ImVec2 size)
{
    ImGui::PushStyleColor(ImGuiCol_Button, color);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered_color);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active_color);
    ImGui::PushStyleColor(ImGuiCol_Text, text_color);
    bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    if(tooltip && strlen(tooltip) > 0 && BeginItemTooltipStyled())
    {
        ImGui::TextUnformatted(tooltip);
        EndTooltipStyled();
    }
    return clicked;
}

bool
RenderRemoteDownloadPopup(const char* popup_id, const char* file_name,
                          uint64_t downloaded, uint64_t total, bool finished, bool& show)
{
    if(!show)
    {
        return false;
    }

    bool              cancelled = false;
    SettingsManager&  settings  = SettingsManager::GetInstance();
    const ImGuiStyle& style     = settings.GetDefaultStyle();

    PopUpStyle popup_style;
    popup_style.PushPopupStyles();
    popup_style.PushTitlebarColors();
    popup_style.CenterPopup(ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(440.0f, 0.0f));

    if(ImGui::BeginPopupModal(
           popup_id, nullptr,
           ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
               ImGuiWindowFlags_NoScrollWithMouse))
    {
        BeginPanelCard("##remote_dl_header", PanelCardTone::kPanel, style.WindowPadding,
                       true, &settings);
        {
            PanelIcon(ICON_ARROW_DOWN, Colors::kAccent, &settings,
                      settings.GetFontManager().GetFontSize(FontSize::kMedium));
            ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
            ImGui::PushStyleColor(ImGuiCol_Text, settings.GetColor(Colors::kTextDim));
            ImGui::TextUnformatted("Fetching the trace over SSH.");
            ImGui::PopStyleColor();
        }
        EndPanelCard();

        BeginPanelCard("##remote_dl_body", PanelCardTone::kPanel, style.WindowPadding,
                       true, &settings);
        {
            ImGui::TextWrapped("%s", file_name ? file_name : "");
            ImGui::Spacing();
            if(total > 0)
            {
                const float       frac = std::min(1.0f, static_cast<float>(downloaded) /
                                                            static_cast<float>(total));
                const std::string label =
                    format_byte_size(downloaded) + " of " + format_byte_size(total) +
                    "  (" + std::to_string(static_cast<int>(frac * 100.0f)) + "%)";
                ImGui::ProgressBar(frac, ImVec2(-FLT_MIN, 0.0f), label.c_str());
            }
            else
            {
                PanelFieldLabel("Starting...", false, &settings);
            }
            CenterNextItem(ImGui::CalcTextSize("Cancel").x + 2.0f * style.FramePadding.x);
            if(ImGui::Button("Cancel"))
            {
                cancelled = true;
            }
        }
        EndPanelCard();

        if(finished)
        {
            ImGui::CloseCurrentPopup();
            show = false;
        }

        ImGui::EndPopup();
    }
    else
    {
        // Popup not actually open (e.g. dismissed); clear the flag so it can be
        // reopened on the next download.
        show = false;
    }
    return cancelled;
}

#ifdef ROCPROFVIS_ENABLE_INTERNAL_BANNER

void
DrawInternalBuildBanner(const char* text /*= "Internal Build"*/)
{
    if(!text || !*text) return;

    // Draw into the main viewport so the banner stays on the primary OS window
    // instead of following whichever viewport is currently active.
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImDrawList*    dl       = ImGui::GetForegroundDrawList(viewport);
    const ImVec2&  vp_pos   = viewport->Pos;
    const ImVec2&  vp_size  = viewport->Size;

    // Parameters. Scale with the font so the banner tracks ImGui's DPI font scaling.
    const float            ui_scale         = ImGui::GetFontSize() / BASE_DESIGN_FONT_SIZE;
    const float            ribbon_thickness = 20.0f * ui_scale;
    const float            min_base_length  = 150.0f * ui_scale;
    SettingsManager& settings    = SettingsManager::GetInstance();
    const ImU32      col_fill     = settings.GetColor(Colors::kBannerFill);
    const ImU32      col_border   = settings.GetColor(Colors::kBannerBorder);
    const ImU32      col_text     = settings.GetColor(Colors::kBannerText);

    // use precomputed cos/sin for 45 degrees to avoid trig calls
    static constexpr float c_45 = 0.70710678118f;
    static constexpr float s_45 = 0.70710678118f;

    // Measure text first
    ImVec2 ts = ImGui::CalcTextSize(text);

    // Required ribbon length so text fits
    const float desired_length = ts.x * 2.0f;
    const float ribbon_length =
        (desired_length > min_base_length) ? desired_length : min_base_length;

    const float half_len   = ribbon_length * 0.5f;
    const float half_thick = ribbon_thickness * 0.5f;

    // Center a rotated rectangle so it visually emerges from the top-right corner
    ImVec2 center =
        ImVec2(vp_pos.x + vp_size.x - half_len * 0.5f, vp_pos.y + half_len * 0.5f);

    // Axis‑aligned rect (local space before rotation)
    ImVec2 local[4] = { ImVec2(-half_len, -half_thick), ImVec2(half_len, -half_thick),
                        ImVec2(half_len, half_thick), ImVec2(-half_len, half_thick) };

    ImVec2 quad[4];
    for(int i = 0; i < 4; ++i)
    {
        const ImVec2& p = local[i];
        quad[i].x       = center.x + p.x * c_45 - p.y * s_45;
        quad[i].y       = center.y + p.x * s_45 + p.y * c_45;
    }

    dl->AddConvexPolyFilled(quad, 4, col_fill);
    dl->AddPolyline(quad, 4, col_border, 1.0f, ImDrawFlags_Closed);

    // Add text at unrotated local position (centered), then rotate vertices
    ImVec2 text_local_pos(-ts.x * 0.5f, -ts.y * 0.5f);
    int    v_start = dl->VtxBuffer.Size;
    dl->AddText(nullptr, ImGui::GetFontSize(),
                ImVec2(center.x + text_local_pos.x, center.y + text_local_pos.y),
                col_text, text);
    int v_end = dl->VtxBuffer.Size;

    for(int i = v_start; i < v_end; ++i)
    {
        ImDrawVert&   v = dl->VtxBuffer[i];
        const ImVec2  p = v.pos - center;
        v.pos.x         = center.x + p.x * c_45 - p.y * s_45;
        v.pos.y         = center.y + p.x * s_45 + p.y * c_45;
    }
}
#endif // ROCPROFVIS_ENABLE_INTERNAL_BANNER

inline constexpr float MENU_ICON_COLUMN_EM = 1.0f;
inline constexpr float MENU_ICON_GAP_EM    = 0.7f;

void
PushContextMenuStyles()
{
    SettingsManager& settings = SettingsManager::GetInstance();
    const auto&      style    = settings.GetDefaultStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.WindowPadding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, style.ItemSpacing);
    ImGui::PushStyleColor(ImGuiCol_Header,
                          settings.GetColor(Colors::kTabAccent));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                          settings.GetColor(Colors::kTabAccentHover));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive,
                          settings.GetColor(Colors::kAccent));
}

void
PopContextMenuStyles()
{
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);
}

static float
MenuIconColumnWidth()
{
    return ImGui::GetFontSize() * MENU_ICON_COLUMN_EM;
}

// Pads the label with leading spaces to leave room for the left-aligned icon.
static std::string
MenuLabelWithIconPadding(const char* label)
{
    const float offset  = MenuIconColumnWidth() + ImGui::GetFontSize() * MENU_ICON_GAP_EM;
    const float space_w = ImGui::CalcTextSize(" ").x;
    const int   pad     = space_w > 0.0f ? static_cast<int>(std::ceil(offset / space_w)) : 1;
    std::string padded(static_cast<size_t>(std::max(pad, 1)), ' ');
    padded += label;
    return padded;
}

// Pass the parent menu's draw list, captured before BeginMenu opens a submenu
// and retargets the current window's draw list.
static void
DrawMenuItemIcon(ImDrawList* draw_list, const char* icon, const ImVec2& row_start, bool enabled)
{
    if(!icon || icon[0] == '\0')
        return;

    ImFont*      icon_font = SettingsManager::GetInstance().GetFontManager().GetFont(FontType::kIcon);
    const float  font_size = ImGui::GetFontSize();
    const ImVec2 icon_size = icon_font->CalcTextSizeA(font_size, FLT_MAX, -1.0f, icon);
    const ImVec2 pos(row_start.x, row_start.y + (font_size - icon_size.y) * 0.5f);
    const ImU32  color = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);

    draw_list->AddText(icon_font, font_size, pos, color, icon);
}

bool
IconMenuItem(const char* icon, const char* label, bool enabled, bool selected)
{
    ImDrawList*  draw_list    = ImGui::GetWindowDrawList();
    const ImVec2 row_start    = ImGui::GetCursorScreenPos();
    std::string  padded_label = MenuLabelWithIconPadding(label);

    bool clicked = ImGui::MenuItem(padded_label.c_str(), nullptr, selected, enabled);
    DrawMenuItemIcon(draw_list, icon, row_start, enabled);

    if(clicked)
        ImGui::CloseCurrentPopup();
    return clicked;
}

bool
IconBeginMenu(const char* icon, const char* label)
{
    ImDrawList*  draw_list    = ImGui::GetWindowDrawList();
    const ImVec2 row_start    = ImGui::GetCursorScreenPos();
    std::string  padded_label = MenuLabelWithIconPadding(label);

    bool open = ImGui::BeginMenu(padded_label.c_str());
    DrawMenuItemIcon(draw_list, icon, row_start, true);

    return open;
}

static bool
color_ranges_fit(const TextColorRange* ranges, size_t count, size_t text_length)
{
    size_t previous_end = 0;
    bool   fit          = true;
    for(size_t i = 0; i < count && fit; ++i)
    {
        fit = ranges[i].begin >= previous_end && ranges[i].begin <= ranges[i].end &&
              ranges[i].end <= text_length;
        previous_end = ranges[i].end;
    }
    return fit;
}

static void
draw_colored_text(ImVec2 position, const char* text, size_t text_length,
                  const TextColorRange* ranges, size_t count)
{
    ImDrawList* draw_list  = ImGui::GetWindowDrawList();
    ImFont*     font       = ImGui::GetFont();
    const float font_size  = ImGui::GetFontSize();
    const ImU32 text_color = ImGui::GetColorU32(ImGuiCol_Text);
    const auto  draw_piece = [&](size_t begin, size_t end, ImU32 color) {
        if(begin < end)
        {
            draw_list->AddText(position, color, text + begin, text + end);
            // ImGui::CalcTextSize rounds up, which would push each piece further
            // from where the whole line would have drawn it.
            position.x +=
                font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, text + begin, text + end).x;
        }
    };

    size_t drawn = 0;
    for(size_t i = 0; i < count; ++i)
    {
        draw_piece(drawn, ranges[i].begin, text_color);
        draw_piece(ranges[i].begin, ranges[i].end, ImGui::GetColorU32(ranges[i].color));
        drawn = ranges[i].end;
    }
    draw_piece(drawn, text_length, text_color);
}

bool
CopyableTextUnformatted(const char* text, std::string_view unique_id,
                        std::string_view notification, bool one_click_copy,
                        bool                                           context_menu,
                        std::function<void(const char* value_to_copy)> menu_func,
                        const TextColorRange* color_ranges, size_t color_range_count)
{
    bool clicked = false;
    if(!unique_id.empty())
        ImGui::PushID(unique_id.data());

    // Keep interaction on an identified item, but render separately because button
    // labels treat "##" as the start of a hidden identifier.
    const ImVec2 text_position = ImGui::GetCursorScreenPos();
    const ImVec2 text_size     = ImGui::CalcTextSize(text);
    clicked = ImGui::InvisibleButton(
        text, ImVec2(std::max(text_size.x, 1.0f),
                     std::max(text_size.y, ImGui::GetTextLineHeight())));
    if(clicked)
    {
        if(one_click_copy)
        {
            ImGui::SetClipboardText(text);
            if(!notification.empty())
            {
                NotificationManager::GetInstance().Show(notification.data(),
                                                        NotificationLevel::Info);
            }
        }
    }

    if(context_menu)
    {
        PushContextMenuStyles();
        if(menu_func)
        {
            menu_func(text);
        }
        else if(ImGui::BeginPopupContextItem())
        {
            if(IconMenuItem(ICON_COPY, "Copy"))
            {
                ImGui::SetClipboardText(text);
                if(!notification.empty())
                {
                    NotificationManager::GetInstance().Show(notification.data(),
                                                            NotificationLevel::Info);
                }
            }
            ImGui::EndPopup();
        }
        PopContextMenuStyles();
    }

    const size_t text_length = color_range_count > 0 ? std::strlen(text) : 0;
    if(color_range_count > 0 &&
       color_ranges_fit(color_ranges, color_range_count, text_length))
    {
        // Retain TextUnformatted's layout, baseline, logging, and hover bounds.
        ImGui::SetCursorScreenPos(text_position);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
        draw_colored_text(ImGui::GetItemRectMin(), text, text_length, color_ranges,
                          color_range_count);
    }
    else
    {
        ImGui::SetCursorScreenPos(text_position);
        ImGui::TextUnformatted(text);
    }

    if(one_click_copy)
    {
        if(ImGui::IsItemHovered())
        {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
    }

    if(!unique_id.empty())
    {
        ImGui::PopID();
    }
    return clicked;
}

bool
CopyableElidedText(const std::string& text, std::string_view unique_id,
                   const std::string* tooltip_extra)
{
    const float       avail_width = ImGui::GetContentRegionAvail().x;
    const bool        is_elided   = ImGui::CalcTextSize(text.c_str()).x > avail_width;
    const std::string elided_text =
        is_elided ? ElideWithEllipsis(text, avail_width) : std::string();

    const bool clicked =
        CopyableTextUnformatted(is_elided ? elided_text.c_str() : text.c_str(), unique_id,
                                COPY_DATA_NOTIFICATION, false, false);

    const bool has_extra = tooltip_extra && !tooltip_extra->empty();
    if((is_elided || has_extra) && ImGui::IsItemHovered())
    {
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0),
                                            ImVec2(CELL_TOOLTIP_MAX_WIDTH, FLT_MAX));
        BeginTooltipStyled();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + CELL_TOOLTIP_MAX_WIDTH);
        if(is_elided)
        {
            ImGui::TextUnformatted(text.c_str());
        }
        if(has_extra)
        {
            ImGui::TextUnformatted(tooltip_extra->c_str());
        }
        ImGui::PopTextWrapPos();
        EndTooltipStyled();
    }
    return clicked;
}

void
PositionCell(int col)
{
    if(col > 0)
        ImGui::TableSetColumnIndex(col);
    else
        ImGui::SameLine();
}

bool
RenderRowHitbox(const char* hitbox_id, int row, int column_count,
                CellMenuTarget& target, bool& open)
{
    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0, 0, 0, 0));
    bool clicked = ImGui::Selectable(hitbox_id, false,
                                     ImGuiSelectableFlags_SpanAllColumns |
                                         ImGuiSelectableFlags_AllowOverlap,
                                     ImVec2(0.0f, 0.0f));
    bool hovered = clicked ||
                   ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem |
                                        ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    if(ImGui::IsItemClicked(ImGuiMouseButton_Right))
    {
        int hovered_col = ImGui::TableGetHoveredColumn();
        target.row      = row;
        target.column =
            (hovered_col >= 0 && hovered_col < column_count) ? hovered_col : 0;
        open = true;
    }
    ImGui::PopStyleColor(3);
    return hovered;
}

void
CaptureCellRightClick(int col, int row, CellMenuTarget& target, bool& open)
{
    if(ImGui::IsItemClicked(ImGuiMouseButton_Right))
    {
        target.row    = row;
        target.column = col;
        open          = true;
    }
}

bool
BeginCellContextMenu(const char* popup_id)
{
    PushContextMenuStyles();
    bool open = ImGui::BeginPopup(popup_id);
    if(!open)
        PopContextMenuStyles();
    return open;
}

void
EndCellContextMenu()
{
    ImGui::EndPopup();
    PopContextMenuStyles();
}

void
AddCopyRowCellMenuItems(const std::string* cells, int column_count, int column)
{
    if(IconMenuItem(ICON_COPY, "Copy Row Data"))
    {
        std::string row_text;
        for(int c = 0; c < column_count; c++)
        {
            if(c > 0) row_text += ',';
            row_text += cells[c];
        }
        ImGui::SetClipboardText(row_text.c_str());
        NotificationManager::GetInstance().Show(COPY_ROW_DATA_NOTIFICATION.data(),
                                                NotificationLevel::Info);
    }
    if(IconMenuItem(ICON_COPY, "Copy Cell Data"))
    {
        if(column >= 0 && column < column_count)
        {
            ImGui::SetClipboardText(cells[column].c_str());
            NotificationManager::GetInstance().Show(COPY_DATA_NOTIFICATION.data(),
                                                    NotificationLevel::Info);
        }
    }
}

void
RenderTechPreview()
{
    SettingsManager& settings = SettingsManager::GetInstance();

    constexpr const char* LABEL   = "Tech Preview";
    constexpr const char* TOOLTIP = "Tech Preview Feature.\n"
                                    "Functionality may change.";

    const ImGuiStyle& style     = ImGui::GetStyle();

    ImGui::BeginGroup();
    const ImU32 color = settings.GetColor(Colors::kTextDim);
    ImGui::AlignTextToFramePadding();
    PanelIcon(ICON_INFORMATION, Colors::kTextDim, &settings, style.FontSizeBase);
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(color), "%s", LABEL);
    ImGui::EndGroup();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
    {
        SetTooltipStyled("%s", TOOLTIP);
    }
}

namespace
{

constexpr float kToggleHeightScale  = 0.82f;  // of frame height
constexpr float kToggleWidthScale   = 1.75f;  // of toggle height
constexpr float kToggleAnimSpeed    = 10.0f;
constexpr float kToggleKnobInset    = 2.0f;   // knob padding inside the track

// Linear blend between two packed colors (t in [0,1]).
ImU32 LerpColor(ImU32 a, ImU32 b, float t)
{
    ImVec4 av = ImGui::ColorConvertU32ToFloat4(a);
    ImVec4 bv = ImGui::ColorConvertU32ToFloat4(b);
    ImVec4 cv(av.x + (bv.x - av.x) * t, av.y + (bv.y - av.y) * t,
              av.z + (bv.z - av.z) * t, av.w + (bv.w - av.w) * t);
    return ImGui::ColorConvertFloat4ToU32(cv);
}

}  // namespace

bool ToggleSwitch(const char* label, bool* value)
{
    SettingsManager& settings = SettingsManager::Get();

    const float frame_h = ImGui::GetFrameHeight();
    const float height  = frame_h * kToggleHeightScale;
    const float width   = height * kToggleWidthScale;
    const float radius  = height * 0.5f;

    ImGui::PushID(label);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##switch", ImVec2(width, frame_h));

    const bool disabled = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    const bool hovered  = ImGui::IsItemHovered();
    bool changed        = false;
    if (!disabled && ImGui::IsItemClicked())
    {
        *value  = !*value;
        changed = true;
    }

    // Animate the knob/fill between states.
    ImGuiID       id      = ImGui::GetItemID();
    ImGuiStorage* storage = ImGui::GetStateStorage();
    float         target  = *value ? 1.0f : 0.0f;
    float         t       = storage->GetFloat(id, target);
    float         step    = ImGui::GetIO().DeltaTime * kToggleAnimSpeed;
    if (t < target) { t = std::min(t + step, target); }
    else if (t > target) { t = std::max(t - step, target); }
    storage->SetFloat(id, t);

    const float y_off = (frame_h - height) * 0.5f;
    ImVec2      bar_min(p.x, p.y + y_off);
    ImVec2      bar_max(p.x + width, p.y + y_off + height);

    const ImU32 off_col = settings.GetColor(Colors::kBorderGray);
    const ImU32 on_col  = settings.GetColor(hovered ? Colors::kAccentHover : Colors::kAccent);
    const ImU32 bar_col = ImGui::GetColorU32(disabled ? off_col : LerpColor(off_col, on_col, t));
    const ImU32 knob_col = disabled ? ImGui::GetColorU32(ImGuiCol_TextDisabled)
                                    : ImGui::GetColorU32(settings.GetColor(Colors::kTextOnAccent));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(bar_min, bar_max, bar_col, radius);

    float  knob_x = bar_min.x + radius + t * (width - 2.0f * radius);
    ImVec2 knob_c(knob_x, bar_min.y + radius);
    dl->AddCircleFilled(knob_c, radius - kToggleKnobInset, knob_col);

    ImGui::PopID();

    if (label && label[0] && label[0] != '#')
    {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
    }

    return changed;
}

float ToggleSwitchWidth()
{
    return ImGui::GetFrameHeight() * kToggleHeightScale * kToggleWidthScale;
}

}   // namespace View
}   // namespace RocProfVis
