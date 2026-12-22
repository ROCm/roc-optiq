// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once
#include "imgui.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace RocProfVis
{
namespace View
{

class SettingsManager;
enum class Colors;

constexpr float PI = 3.14159265358979323846f;  // Define PI constant

void
RenderLoadingIndicatorDots(float dot_radius, int num_dots, float spacing,
                           ImU32 color, float speed);
ImVec2
MeasureLoadingIndicatorDots(float dot_radius, int num_dots, float spacing);

enum LoadingIndicatorCentering
{
    kCenterNone,
    kCenterHorizontal,
    kCenterVertical,
    kCenterBoth,
};

/**
 * @brief Render a loading indicator with animated dots.
 *
 * @param color The color of the dots (including alpha for transparency).
 * @param window_id Optional ID for an overlay child window to render the indicator in.
 * If null, the indicator will be rendered in the current window. The overlay window will
 * be sized to fill the parent window.
 * @param centering How to center the indicator within the window (horizontal, vertical,
 * both, or none).
 * @param dot_radius The radius of each dot in the indicator.
 * @param num_dots The number of dots in the indicator.
 * @param dot_spacing The spacing between each dot.
 * @param anim_speed The speed of the dot animation.
 */
void
RenderLoadingIndicator(ImU32 color, const char* window_id = nullptr,
                       LoadingIndicatorCentering centering = kCenterBoth,
                       float dot_radius = 5.0f, int num_dots = 3,
                       float dot_spacing = 5.0f, float anim_speed = 5.0f);

ImU32
ApplyAlpha(ImU32 color, float alpha);

ImVec4
ThemeColor(SettingsManager& settings, Colors color, float alpha = 1.0f);

ImVec2
GetResponsiveWindowSize(ImVec2 desired_size, ImVec2 min_size = ImVec2(0.0f, 0.0f),
                        float viewport_margin = 32.0f);

// Push combo frame fill so dropdowns stand out from text inputs. Pair with
// PopComboStyles.
void
PushComboStyles();

void
PopComboStyles();

bool
IconButton(const char* icon, ImFont* icon_font, ImVec2 size = ImVec2(0, 0),
           const char* tooltip = nullptr, bool frameless = true,
           ImVec2 frame_padding = ImVec2(0, 0), ImU32 bg_color = IM_COL32(0, 0, 0, 0),
           ImU32 bg_color_hover  = IM_COL32(0, 0, 0, 0),
           ImU32 bg_color_active = IM_COL32(0, 0, 0, 0), const char* id = nullptr,
           float font_size = 0.0f);

bool
IsMouseReleasedWithDragCheck(ImGuiMouseButton button, float drag_threshold = 5.0f);

std::pair<bool, bool>
InputTextWithClear(const char* id, const char* hint, std::string& str,
                   ImFont* icon_font, ImU32 bg_color, const ImGuiStyle& style,
                   float width = 0);

// std::string-backed ImGui text inputs using ImGuiInputTextFlags_CallbackResize,
// so callers do not need to manage fixed-size char buffers.
bool
InputTextString(const char* id, std::string& str, ImGuiInputTextFlags flags = 0);

bool
InputTextStringWithHint(const char* id, const char* hint, std::string& str,
                        ImGuiInputTextFlags flags = 0);

bool
InputTextMultilineString(const char* id, std::string& str, const ImVec2& size,
                         ImGuiInputTextFlags flags = 0);

void
SetTooltipStyled(const char* fmt, ...);

void
BeginTooltipStyled();

bool
BeginItemTooltipStyled();

void
EndTooltipStyled();

enum Alignment
{
    Alignment_Left,
    Alignment_Center,
    Alignment_Right,
};

// Ellipsis appended to shortened text, so every caller renders the same marker.
inline constexpr const char* TEXT_ELLIPSIS = "...";

// Elide visually without string manipulation.
bool
ElidedText(const char* text, float available_width, float tooltip_width = 0.0f,
           Alignment alignment                = Alignment_Left,
           bool imgui_AlignTextToFramePadding = false, bool elide_left = false);

// Trims text to fit max_width (current font), appending TEXT_ELLIPSIS when
// shortened. max_chars optionally caps the character count.
std::string
ElideWithEllipsis(const std::string& text, float max_width,
                  size_t max_chars = std::string::npos);

void
CenterNextTextItem(const char* text);

void
CenterNextItem(float width);

bool
XButton(const char* id = nullptr, const char* tool_tip_label = nullptr,
        SettingsManager* settings = nullptr);

void
SectionTitle(const char* text, bool large = true, SettingsManager* settings = nullptr);

void
VerticalSeparator(SettingsManager* settings = nullptr);

// -----------------------------------------------------------------------------
// Design-language "panel card" vocabulary
//
// The remote and profiler dialogs share a stacked-card look: rounded, subtly
// bordered panels grouped over tiered backgrounds, with dim field labels,
// accent-colored primary buttons, and icon-font glyphs tinted from the theme.
// These helpers are the single source of truth for that vocabulary so every
// dialog stays consistent - prefer them over hand-rolled BeginChild /
// PushStyleColor sequences.
// -----------------------------------------------------------------------------

// Shared corner radius for every stacked design-language panel.
inline constexpr float PANEL_CARD_ROUNDING = 10.0f;

// Which background tier a panel card paints. Header/footer bands use kFrame,
// inner grouping cards use kPanel, and the body backdrop uses kMain.
enum class PanelCardTone
{
    kFrame,
    kPanel,
    kMain,
};

// Begins a rounded, padded, optionally-bordered child that groups related
// controls - the building block of the remote/profiler dialog design language.
// Pass a stable id. Always pair with EndPanelCard.
// Returns false when the card is clipped, so a caller may skip content that is
// expensive to build. EndPanelCard is still required either way.
bool
BeginPanelCard(const char* id, PanelCardTone tone = PanelCardTone::kPanel,
               ImVec2 padding = ImVec2(14.0f, 8.0f), bool bordered = true,
               SettingsManager* settings = nullptr);

void
EndPanelCard();

// Dim form-field label (Colors::kTextDim), optionally aligned to the frame
// padding so it lines up with inputs in table rows.
void
PanelFieldLabel(const char* text, bool align_to_frame = true,
                SettingsManager* settings = nullptr);

// Renders an icon-font glyph tinted with a theme color; advances the cursor
// like TextUnformatted.
void
PanelIcon(const char* glyph, Colors color, SettingsManager* settings = nullptr,
          float font_size = 0.0f);

// Accent-colored primary action button (accent fill + on-accent text). Returns
// true when clicked.
bool
AccentButton(const char* label, ImVec2 size = ImVec2(0.0f, 0.0f),
             SettingsManager* settings = nullptr);

// Colored button. Returns true when clicked.
bool
ColoredButton(const char* label, ImU32 color, ImU32 hovered_color, ImU32 active_color,
              ImU32 text_color, const char* tooltip = nullptr,
              ImVec2 size = ImVec2(0.0f, 0.0f));

// Remote download progress modal, shared by the SSH file dialog and the
// profiler launcher. The caller opens the popup (ImGui::OpenPopup) and owns
// show, which is cleared once finished. A total of 0 renders "Starting...".
bool
RenderRemoteDownloadPopup(const char* popup_id, const char* file_name,
                          uint64_t downloaded, uint64_t total, bool finished,
                          bool& show);

float
TableRowHeight();

// Toast text shown after copying a single cell / a whole row to the clipboard.
inline constexpr std::string_view COPY_DATA_NOTIFICATION     = "Cell data was copied";
inline constexpr std::string_view COPY_ROW_DATA_NOTIFICATION = "Row data copied to clipboard";

// A coloured byte range within single-line copyable text.
struct TextColorRange
{
    size_t begin = 0;
    size_t end   = 0;
    ImU32  color = 0;
};

// Similar to ImGui::TextUnformatted(), but allows copying the text to the clipboard
// via left-click or a context menu.
// If multiple instances with the same text can appear within the same frame,
// the caller must provide a unique, stable identifier to avoid ID collisions.
// For items created in loops, the loop index or iterator is typically sufficient.
// A custom menu callback runs while the identified interaction item is current;
// it remains responsible for beginning and ending its context popup.
// color_ranges must be ascending and not overlap; text between them keeps the
// normal text color. Ranges that do not fit the text are all ignored.
bool
CopyableTextUnformatted(
    const char* text, std::string_view unique_id = "", std::string_view notification = "",
    bool one_click_copy = false, bool context_menu = false,
    std::function<void(const char* value_to_copy)> menu_func = nullptr,
    const TextColorRange* color_ranges = nullptr, size_t color_range_count = 0);

// Widest a tooltip holding a whole cell value grows before it wraps.
inline constexpr float CELL_TOOLTIP_MAX_WIDTH = 600.0f;

// A table cell's CopyableTextUnformatted, cut with TEXT_ELLIPSIS to the width left
// on the line. Hovering shows the whole text, and tooltip_extra when it is given,
// in one tooltip. Returns true when the text is clicked.
bool
CopyableElidedText(const std::string& text, std::string_view unique_id,
                   const std::string* tooltip_extra = nullptr);

// Renders a selectable menu item with an icon (from the icon font) followed by a text label.
// Returns true when clicked. Intended for use inside BeginPopup/BeginPopupContextItem blocks.
// Pass selected = true to show a trailing check mark (e.g. radio-style option groups).
bool
IconMenuItem(const char* icon, const char* label, bool enabled = true,
             bool selected = false);

// Opens a submenu entry with a leading icon (from the icon font) before the label.
// Returns true when the submenu is open; call ImGui::EndMenu() only when it returns true.
bool
IconBeginMenu(const char* icon, const char* label);

// Applies the standard padding and row colors around an arbitrary context popup.
void
PushContextMenuStyles();

void
PopContextMenuStyles();

// Identifies the row/column of the cell whose right-click opened a table's copy
// context menu. Reusable by any table that wants the shared full-row right-click
// hit-box plus copy menu (see RenderRowHitbox / AddCopyRowCellMenuItems).
struct CellMenuTarget
{
    int row    = -1;
    int column = -1;
};

// Positions the cursor for a cell: column 0 shares the row with the hit-box via
// SameLine(), later columns move to their own column.
void
PositionCell(int col);

// Renders the transparent, full-row selectable that acts as the right-click
// hit-box for the empty areas of a table row. Cells drawn on top capture
// right-clicks that land directly on their text (see CaptureCellRightClick).
// On a right-click, records the row and hovered column into target and raises
// open. Returns whether the row is hovered (for double-click / highlight use).
bool
RenderRowHitbox(const char* hitbox_id, int row, int column_count,
                CellMenuTarget& target, bool& open);

// Records a right-click that landed on the cell content just submitted (the
// copyable text interaction target steals hover from the row hit-box over its area).
// Call immediately after rendering a cell's content.
void
CaptureCellRightClick(int col, int row, CellMenuTarget& target, bool& open);

// Opens the shared cell context-menu popup with consistent styling. When true is
// returned, the caller fills in menu items and must call EndCellContextMenu().
bool
BeginCellContextMenu(const char* popup_id);

void
EndCellContextMenu();

// Adds the shared "Copy Row Data" / "Copy Cell Data" items for the given row,
// copying to the clipboard and raising the copy notification.
void
AddCopyRowCellMenuItems(const std::string* cells, int column_count, int column);

// iOS-style animated on/off switch. Returns true on the frame it is toggled.
// Draws the label (and keeps it clickable) to the right of the switch.
bool ToggleSwitch(const char* label, bool* value);

// Advance width of a ToggleSwitch, for laying out controls beside it.
float ToggleSwitchWidth();

// Render the technical preview indicator
void
RenderTechPreview();

#ifdef ROCPROFVIS_ENABLE_INTERNAL_BANNER
void
DrawInternalBuildBanner(const char* text = "Internal Build");
#endif

}  // namespace View
}  // namespace RocProfVis
