// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_hotkey_manager.h"

namespace RocProfVis
{
namespace View
{

// clang-format off
static const HotkeyActionInfo kActionTable[kHotkeyActionCount] = {
    {"Pan Left",          "Timeline",  "pan_left",           {ImGuiKey_A,         ImGuiKey_LeftArrow},  ActionType::kPress, true,  false},
    {"Pan Right",         "Timeline",  "pan_right",          {ImGuiKey_D,         ImGuiKey_RightArrow}, ActionType::kPress, true,  false},
    {"Zoom In",           "Timeline",  "zoom_in",            {ImGuiKey_W,         ImGuiKey_None},       ActionType::kPress, true,  false},
    {"Zoom Out",          "Timeline",  "zoom_out",           {ImGuiKey_S,         ImGuiKey_None},       ActionType::kPress, true,  false},
    {"Scroll Up",         "Timeline",  "scroll_up",          {ImGuiKey_UpArrow,   ImGuiKey_None},       ActionType::kPress, true,  false},
    {"Scroll Down",       "Timeline",  "scroll_down",        {ImGuiKey_DownArrow, ImGuiKey_None},       ActionType::kPress, true,  false},
    {"Clear Selection",   "Timeline",  "clear_selection",    {ImGuiKey_Escape,    ImGuiKey_None},       ActionType::kPress, true,  false},
    // The keys of these two predate their current names; renaming the key would drop saved bindings.
    {"Make Time Range Selection", "Timeline", "toggle_mark",  {ImGuiKey_R,         ImGuiKey_M},          ActionType::kPress, false, false},
    {"Focus Selection",   "Timeline",  "zoom_to_selection",  {ImGuiKey_F,         ImGuiKey_Z},          ActionType::kPress, false, false},
    {"Select All",        "Timeline",  "select_all",         {ImGuiKey_A | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Next Event on Track",     "Timeline", "next_event",     {ImGuiKey_Period,    ImGuiKey_None},       ActionType::kPress, true,  false},
    {"Previous Event on Track", "Timeline", "previous_event", {ImGuiKey_Comma,     ImGuiKey_None},       ActionType::kPress, true,  false},

    {"Toggle Details Panel", "View",   "toggle_details_panel", {ImGuiKey_Q,        ImGuiKey_None},       ActionType::kPress, false, false},
    {"Show Keyboard and Mouse Controls", "View", "show_help", {ImGuiKey_Slash | ImGuiMod_Shift, ImGuiKey_F1}, ActionType::kPress, false, false},

    {"Save Bookmark 0",  "Bookmarks", "bookmark_save_0",    {ImGuiKey_0 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Save Bookmark 1",  "Bookmarks", "bookmark_save_1",    {ImGuiKey_1 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Save Bookmark 2",  "Bookmarks", "bookmark_save_2",    {ImGuiKey_2 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Save Bookmark 3",  "Bookmarks", "bookmark_save_3",    {ImGuiKey_3 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Save Bookmark 4",  "Bookmarks", "bookmark_save_4",    {ImGuiKey_4 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Save Bookmark 5",  "Bookmarks", "bookmark_save_5",    {ImGuiKey_5 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Save Bookmark 6",  "Bookmarks", "bookmark_save_6",    {ImGuiKey_6 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Save Bookmark 7",  "Bookmarks", "bookmark_save_7",    {ImGuiKey_7 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Save Bookmark 8",  "Bookmarks", "bookmark_save_8",    {ImGuiKey_8 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Save Bookmark 9",  "Bookmarks", "bookmark_save_9",    {ImGuiKey_9 | ImGuiMod_Ctrl, ImGuiKey_None}, ActionType::kPress, false, false},

    {"Restore Bookmark 0", "Bookmarks", "bookmark_restore_0", {ImGuiKey_0, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Restore Bookmark 1", "Bookmarks", "bookmark_restore_1", {ImGuiKey_1, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Restore Bookmark 2", "Bookmarks", "bookmark_restore_2", {ImGuiKey_2, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Restore Bookmark 3", "Bookmarks", "bookmark_restore_3", {ImGuiKey_3, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Restore Bookmark 4", "Bookmarks", "bookmark_restore_4", {ImGuiKey_4, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Restore Bookmark 5", "Bookmarks", "bookmark_restore_5", {ImGuiKey_5, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Restore Bookmark 6", "Bookmarks", "bookmark_restore_6", {ImGuiKey_6, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Restore Bookmark 7", "Bookmarks", "bookmark_restore_7", {ImGuiKey_7, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Restore Bookmark 8", "Bookmarks", "bookmark_restore_8", {ImGuiKey_8, ImGuiKey_None}, ActionType::kPress, false, false},
    {"Restore Bookmark 9", "Bookmarks", "bookmark_restore_9", {ImGuiKey_9, ImGuiKey_None}, ActionType::kPress, false, false},

    {"Multi-Select",   "Modifiers", "multi_select",  {ImGuiMod_Ctrl,  ImGuiKey_None}, ActionType::kHold, true, true},
    {"Drag to Pan",    "Modifiers", "drag_pan",      {ImGuiMod_Shift, ImGuiKey_None}, ActionType::kHold, true, true},
    {"Speed Boost",    "Modifiers", "speed_boost",   {ImGuiMod_Shift, ImGuiKey_None}, ActionType::kHold, true, true},
};
// clang-format on

HotkeyManager* HotkeyManager::s_instance = nullptr;

HotkeyManager&
HotkeyManager::GetInstance()
{
    if(!s_instance)
    {
        s_instance = new HotkeyManager();
    }
    return *s_instance;
}

void
HotkeyManager::DestroyInstance()
{
    delete s_instance;
    s_instance = nullptr;
}

HotkeyManager::HotkeyManager()
: m_last_processed_frame(-1)
{
    ResetAllBindings();
    m_triggered.fill(false);
    m_held.fill(false);
}

HotkeyManager::~HotkeyManager() = default;

const HotkeyActionInfo&
HotkeyManager::GetActionInfo(HotkeyActionId action)
{
    return kActionTable[static_cast<size_t>(action)];
}

HotkeyActionId
HotkeyManager::BookmarkSaveAction(int index)
{
    return static_cast<HotkeyActionId>(
        static_cast<int>(HotkeyActionId::kBookmarkSave0) + index);
}

HotkeyActionId
HotkeyManager::BookmarkRestoreAction(int index)
{
    return static_cast<HotkeyActionId>(
        static_cast<int>(HotkeyActionId::kBookmarkRestore0) + index);
}

bool
HotkeyManager::IsRebindableKey(ImGuiKey key)
{
    // Esc cancels rebind; F11 is reserved for fullscreen toggle.
    if(key == ImGuiKey_None || key == ImGuiKey_Escape || key == ImGuiKey_F11)
        return false;

    if(key == ImGuiKey_LeftCtrl  || key == ImGuiKey_RightCtrl ||
       key == ImGuiKey_LeftShift || key == ImGuiKey_RightShift ||
       key == ImGuiKey_LeftAlt   || key == ImGuiKey_RightAlt  ||
       key == ImGuiKey_LeftSuper || key == ImGuiKey_RightSuper)
        return false;

    if(key >= ImGuiKey_GamepadStart && key <= ImGuiKey_GamepadRStickDown)
        return false;

    if(key >= ImGuiKey_MouseLeft && key <= ImGuiKey_MouseWheelY)
        return false;

    if(key >= ImGuiKey_ReservedForModCtrl && key <= ImGuiKey_ReservedForModSuper)
        return false;

    return true;
}

bool
HotkeyManager::IsKeyChordPressed(ImGuiKeyChord chord, bool repeat) const
{
    if(chord == ImGuiKey_None)
        return false;

    ImGuiKey       key       = static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_);
    ImGuiKeyChord  mod_flags = chord & ImGuiMod_Mask_;
    const ImGuiIO& io        = ImGui::GetIO();

    if(key != ImGuiKey_None)
    {
        if(!ImGui::IsKeyPressed(key, repeat))
            return false;
    }

    if((mod_flags & ImGuiMod_Ctrl) && !io.KeyCtrl)   return false;
    if((mod_flags & ImGuiMod_Shift) && !io.KeyShift) return false;
    if((mod_flags & ImGuiMod_Alt) && !io.KeyAlt)     return false;

    // Ctrl is reserved as a click-modifier (Multi-Select); never let a
    // bare-key chord fire while Ctrl is held.
    if(key != ImGuiKey_None && io.KeyCtrl && !(mod_flags & ImGuiMod_Ctrl))
        return false;

    // An extra Shift/Alt may only combine with a keyboard action when it is
    // part of a hold binding whose full chord is held (e.g. Speed Boost); any
    // other extra modifier blocks the chord, the same as Ctrl. Even then,
    // suppress when another action explicitly owns the more-specific variant.
    if(key != ImGuiKey_None)
    {
        ImGuiKeyChord extra_mods = 0;
        if(io.KeyShift && !(mod_flags & ImGuiMod_Shift)) extra_mods |= ImGuiMod_Shift;
        if(io.KeyAlt   && !(mod_flags & ImGuiMod_Alt))   extra_mods |= ImGuiMod_Alt;

        if(extra_mods != 0)
        {
            ImGuiKeyChord hold_mods = 0;
            for(size_t i = 0; i < kHotkeyActionCount; ++i)
            {
                if(kActionTable[i].type != ActionType::kHold)
                    continue;
                ImGuiKeyChord candidates[2] = {m_bindings[i].primary,
                                               m_bindings[i].alternate};
                for(ImGuiKeyChord cand : candidates)
                {
                    if(cand == ImGuiKey_None)
                        continue;
                    ImGuiKeyChord cand_mods = cand & ImGuiMod_Mask_;
                    ImGuiKey cand_key = static_cast<ImGuiKey>(cand & ~ImGuiMod_Mask_);
                    if((io.KeyMods & cand_mods) != cand_mods)
                        continue;
                    if(cand_key != ImGuiKey_None && !ImGui::IsKeyDown(cand_key))
                        continue;
                    hold_mods |= cand_mods;
                }
            }
            if((extra_mods & ~hold_mods) != 0)
                return false;

            for(size_t i = 0; i < kHotkeyActionCount; ++i)
            {
                ImGuiKeyChord candidates[2] = {m_bindings[i].primary,
                                               m_bindings[i].alternate};
                for(ImGuiKeyChord cand : candidates)
                {
                    if(cand == ImGuiKey_None)
                        continue;
                    if((cand & ~ImGuiMod_Mask_) != key)
                        continue;
                    ImGuiKeyChord added_mods = (cand & ImGuiMod_Mask_) & ~mod_flags;
                    if(added_mods == 0)
                        continue;
                    if((added_mods & extra_mods) == added_mods)
                        return false;
                }
            }
        }
    }

    return true;
}

bool
HotkeyManager::IsKeyChordHeld(ImGuiKeyChord chord) const
{
    if(chord == ImGuiKey_None)
        return false;

    ImGuiKey       key       = static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_);
    ImGuiKeyChord  mod_flags = chord & ImGuiMod_Mask_;
    const ImGuiIO& io        = ImGui::GetIO();

    bool held = false;

    if(key != ImGuiKey_None)
    {
        held = ImGui::IsKeyDown(key);
    }

    if(key == ImGuiKey_None)
    {
        held = true;
        if(mod_flags & ImGuiMod_Ctrl)  held = held && io.KeyCtrl;
        if(mod_flags & ImGuiMod_Shift) held = held && io.KeyShift;
        if(mod_flags & ImGuiMod_Alt)   held = held && io.KeyAlt;
    }
    else
    {
        if(mod_flags & ImGuiMod_Ctrl)  held = held || io.KeyCtrl;
        if(mod_flags & ImGuiMod_Shift) held = held || io.KeyShift;
        if(mod_flags & ImGuiMod_Alt)   held = held || io.KeyAlt;
    }

    return held;
}

void
HotkeyManager::ProcessInput()
{
    int frame = ImGui::GetFrameCount();
    if(frame == m_last_processed_frame)
        return;
    m_last_processed_frame = frame;

    m_triggered.fill(false);
    m_held.fill(false);

    const ImGuiIO& io = ImGui::GetIO();
    bool text_active = io.WantTextInput || ImGui::IsAnyItemActive();
    bool popup_open  = ImGui::IsPopupOpen(
        "", ImGuiPopupFlags_AnyPopup | ImGuiHoveredFlags_NoPopupHierarchy);

    for(size_t i = 0; i < kHotkeyActionCount; ++i)
    {
        const auto& info    = kActionTable[i];
        const auto& binding = m_bindings[i];

        if((popup_open || text_active) && !info.active_during_text_input)
            continue;

        if(info.type == ActionType::kPress)
        {
            if(IsKeyChordPressed(binding.primary, info.allow_repeat) ||
               IsKeyChordPressed(binding.alternate, info.allow_repeat))
            {
                m_triggered[i] = true;
            }
        }
        else if(info.type == ActionType::kHold)
        {
            if(IsKeyChordHeld(binding.primary) ||
               IsKeyChordHeld(binding.alternate))
            {
                m_held[i] = true;
            }
        }
    }
}

bool
HotkeyManager::WasActionTriggered(HotkeyActionId action) const
{
    return m_triggered[static_cast<size_t>(action)];
}

bool
HotkeyManager::IsActionHeld(HotkeyActionId action) const
{
    return m_held[static_cast<size_t>(action)];
}

void
HotkeyManager::SetBinding(HotkeyActionId action, HotkeyBinding binding)
{
    m_bindings[static_cast<size_t>(action)] = binding;
}

void
HotkeyManager::ResetBinding(HotkeyActionId action)
{
    m_bindings[static_cast<size_t>(action)] =
        kActionTable[static_cast<size_t>(action)].default_binding;
}

void
HotkeyManager::ResetAllBindings()
{
    for(size_t i = 0; i < kHotkeyActionCount; ++i)
        m_bindings[i] = kActionTable[i].default_binding;
}

HotkeyBinding
HotkeyManager::GetBinding(HotkeyActionId action) const
{
    return m_bindings[static_cast<size_t>(action)];
}

std::string
HotkeyManager::GetShortcutLabel(HotkeyActionId action) const
{
    const ImGuiKeyChord chord = m_bindings[static_cast<size_t>(action)].primary;
    return chord == ImGuiKey_None ? std::string() : KeyChordToString(chord);
}

HotkeyActionId
HotkeyManager::FindConflictingAction(ImGuiKeyChord  chord,
                                     HotkeyActionId except_action) const
{
    if(chord == ImGuiKey_None)
        return HotkeyActionId::kCount;

    const ActionType new_type =
        kActionTable[static_cast<size_t>(except_action)].type;

    for(size_t i = 0; i < kHotkeyActionCount; ++i)
    {
        if(static_cast<HotkeyActionId>(i) == except_action)
            continue;

        const auto& info    = kActionTable[i];
        const auto& binding = m_bindings[i];

        if(new_type == ActionType::kHold && info.type == ActionType::kHold)
            continue;

        if(binding.primary == chord || binding.alternate == chord)
            return static_cast<HotkeyActionId>(i);
    }

    return HotkeyActionId::kCount;
}

std::string
HotkeyManager::KeyChordToString(ImGuiKeyChord chord)
{
    if(chord == ImGuiKey_None)
        return "None";

    std::string result;
    if(chord & ImGuiMod_Ctrl)  result += "Ctrl+";
    if(chord & ImGuiMod_Shift) result += "Shift+";
    if(chord & ImGuiMod_Alt)   result += "Alt+";

    ImGuiKey key = static_cast<ImGuiKey>(chord & ~ImGuiMod_Mask_);
    if(key != ImGuiKey_None)
    {
        const char* name = ImGui::GetKeyName(key);
        result += name ? name : "???";
    }
    else if(!result.empty())
    {
        result.pop_back();
    }

    return result.empty() ? "None" : result;
}

ImGuiKeyChord
HotkeyManager::StringToKeyChord(const std::string& str)
{
    if(str.empty() || str == "None")
        return ImGuiKey_None;

    // Modifiers may appear in any order, plus at most one named key. Any other
    // token makes the whole string invalid.
    ImGuiKeyChord mods  = 0;
    ImGuiKey      key   = ImGuiKey_None;
    bool          valid = true;
    size_t        start = 0;
    while(valid)
    {
        size_t      end   = str.find('+', start);
        std::string token = str.substr(start, end == std::string::npos
                                                  ? std::string::npos
                                                  : end - start);
        if(token == "Ctrl")
        {
            mods |= ImGuiMod_Ctrl;
        }
        else if(token == "Shift")
        {
            mods |= ImGuiMod_Shift;
        }
        else if(token == "Alt")
        {
            mods |= ImGuiMod_Alt;
        }
        else if(token.empty() || key != ImGuiKey_None)
        {
            valid = false;
        }
        else
        {
            for(int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_ReservedForModCtrl; ++k)
            {
                ImGuiKey candidate = static_cast<ImGuiKey>(k);
                if(token == ImGui::GetKeyName(candidate))
                {
                    key = candidate;
                    break;
                }
            }
            valid = (key != ImGuiKey_None);
        }
        if(end == std::string::npos)
            break;
        start = end + 1;
    }

    return valid ? (mods | key) : ImGuiKey_None;
}

}  // namespace View
}  // namespace RocProfVis
