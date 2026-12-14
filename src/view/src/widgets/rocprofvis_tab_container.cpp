// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_tab_container.h"
#include "rocprofvis_gui_helpers.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_event_manager.h"
#include "rocprofvis_core_string_utils.h"
#include <algorithm>
#include <utility>

namespace RocProfVis
{
namespace View
{

constexpr const char* TAB_CONTEXT_MENU_NAME = "##tab_ctx";
// ImGui ids a tab by its label. Iding it by m_id instead keeps the tab selected
// when SetTabLabel changes what it shows.
constexpr const char* TAB_ITEM_ID_SEPARATOR = "###";

TabContainer::TabContainer()
: m_active_tab_index(s_invalid_index)
, m_set_active_tab_index(s_invalid_index)
, m_allow_tool_tips(true)
, m_enable_send_close_event(false)
, m_enable_send_change_event(false)
, m_pending_to_remove(s_invalid_index)
, m_confirmation_dialog(std::make_unique<ConfirmationDialog>(
      SettingsManager::GetInstance().GetUserSettings().dont_ask_before_tab_closing))
{
    m_widget_name = GenUniqueName("TabContainer");
}

TabContainer::~TabContainer() { m_tabs.clear(); }

void
TabContainer::SetEventSourceName(const std::string& source_name)
{
    m_event_source_name = source_name;
}

const std::string&
TabContainer::GetEventSourceName() const
{
    return m_event_source_name;
}

void
TabContainer::EnableSendCloseEvent(bool enable)
{
    m_enable_send_close_event = enable;
}

void
TabContainer::EnableSendChangeEvent(bool enable)
{
    m_enable_send_change_event = enable;
}

void
TabContainer::SetTabContextMenuCallback(std::function<void(const TabItem&)> callback)
{
    m_tab_context_menu_callback = std::move(callback);
}

void
TabContainer::RenderTabContextMenu()
{
    if(!m_tab_context_menu_callback || m_context_menu_tab_id.empty())
    {
        return;
    }

    auto it = std::find_if(m_tabs.begin(), m_tabs.end(), [this](const TabItem& tab) {
        return tab.m_id == m_context_menu_tab_id;
    });
    if(it == m_tabs.end())
    {
        // The tab went away while its menu was open.
        m_context_menu_tab_id.clear();
        return;
    }

    // The menu would otherwise inherit the tightened spacing Render() pushes for
    // the tab strip.
    const ImGuiStyle& style = SettingsManager::GetInstance().GetDefaultStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.WindowPadding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, style.ItemSpacing);
    if(ImGui::BeginPopup(TAB_CONTEXT_MENU_NAME))
    {
        m_tab_context_menu_callback(*it);
        ImGui::EndPopup();
    }
    else
    {
        m_context_menu_tab_id.clear();
    }
    ImGui::PopStyleVar(2);
}

void
TabContainer::ShowCloseTabConfirm(int removing_tab_index)
{
    auto confirm = [this, removing_tab_index]() {
        m_pending_to_remove = s_invalid_index;
        RemoveTab(removing_tab_index);
    };
    auto cancel = [this]() { m_pending_to_remove = s_invalid_index; };

    m_confirmation_dialog->Show("Confirm Closing tab",
                                "Are you sure you want to close the tab: " +
                                m_tabs[removing_tab_index].m_label +
                                "? Any unsaved data will be lost.",
                                confirm, cancel);
}

void
TabContainer::SendEvent(RocEvents event, const std::string& tab_id)
{
    std::shared_ptr<TabEvent> e = std::make_shared<TabEvent>(
        static_cast<int>(event), tab_id,
        m_event_source_name.empty() ? m_widget_name : m_event_source_name);
    EventManager::GetInstance()->AddEvent(e);
}

void
TabContainer::Update()
{
    // Update logic for each tab
    for(auto& tab : m_tabs)
    {
        if(tab.m_enabled && tab.m_widget)
        {
            tab.m_widget->Update();
        }
    }
}

void
TabContainer::Render()
{
    SettingsManager& settings = SettingsManager::GetInstance();
    const ImGuiStyle& style = settings.GetDefaultStyle();

    // Keep active tabs visually connected to the content panel.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(style.WindowPadding.x + 2.0f, style.WindowPadding.y));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                        ImVec2(style.ItemSpacing.x * 0.6f, style.ItemSpacing.y * 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(style.FramePadding.x + 2.0f, style.FramePadding.y + 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_TabRounding, style.FrameRounding);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, settings.GetColor(Colors::kBgFrame));
    ImGui::BeginChild(m_widget_name.c_str(), ImVec2(0, 0), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollWithMouse);
    int new_selected_tab = m_active_tab_index;
    if(!m_tabs.empty())
    {
        auto is_enabled_index = [this](int index) {
            return index >= 0 && index < static_cast<int>(m_tabs.size()) &&
                   m_tabs[index].m_enabled;
        };
        if(!is_enabled_index(m_set_active_tab_index))
        {
            m_set_active_tab_index = s_invalid_index;
        }
        if(!is_enabled_index(m_active_tab_index))
        {
            if(!is_enabled_index(m_set_active_tab_index))
            {
                const auto first_enabled =
                    std::find_if(m_tabs.begin(), m_tabs.end(),
                                 [](const TabItem& tab) { return tab.m_enabled; });
                m_set_active_tab_index =
                    first_enabled == m_tabs.end()
                        ? s_invalid_index
                        : static_cast<int>(std::distance(m_tabs.begin(), first_enabled));
            }
            new_selected_tab = m_set_active_tab_index;
        }

        int         index_to_remove   = s_invalid_index;
        std::string right_clicked_tab;
        // Distinguish unselected tabs from the surrounding panel.
        ImGui::PushStyleColor(ImGuiCol_Tab, settings.GetColor(Colors::kButton));
        ImGui::PushStyleColor(ImGuiCol_TabHovered,
                              settings.GetColor(Colors::kButtonHovered));
        ImGui::PushStyleColor(ImGuiCol_TabActive,
                              settings.GetColor(Colors::kBgPanel));
        ImGui::PushStyleColor(ImGuiCol_TabUnfocused,
                              settings.GetColor(Colors::kButton));
        ImGui::PushStyleColor(ImGuiCol_TabUnfocusedActive,
                              settings.GetColor(Colors::kBgPanel));
        if(ImGui::BeginTabBar("Tabs", ImGuiTabBarFlags_NoTabListScrollingButtons |
                                          ImGuiTabBarFlags_FittingPolicyResizeDown))
        {
            for(size_t i = 0; i < m_tabs.size(); ++i)
            {
                const TabItem&     tab = m_tabs[i];
                ImGuiTabItemFlags flags =
                    (i == m_set_active_tab_index || i == m_pending_to_remove)
                        ? ImGuiTabItemFlags_SetSelected
                        : 0;

                // Prevent truncated tab names from showing tooltips.
                if(!m_allow_tool_tips ||
                   (!tab.m_enabled && !tab.m_disabled_tooltip.empty()))
                    flags |= ImGuiTabItemFlags_NoTooltip;

                bool  is_open = true;
                bool* p_open  = &is_open;

                // Close button
                if(!tab.m_can_close)
                {
                    p_open = nullptr;
                }
                ImGui::PushStyleColor(ImGuiCol_Text,
                                      ImGui::ColorConvertU32ToFloat4(
                                          settings.GetColor(Colors::kTextMain)));

                bool tab_visible = false;
                ImGui::PushID(tab.m_id.c_str());
                ImGui::BeginDisabled(!tab.m_enabled);
                const std::string item_label =
                    tab.m_label + TAB_ITEM_ID_SEPARATOR + tab.m_id;
                const bool        tab_selected =
                    ImGui::BeginTabItem(item_label.c_str(), p_open, flags);
                ImGui::EndDisabled();

                const bool tab_header_hovered = ImGui::IsItemHovered(
                    ImGuiHoveredFlags_AllowWhenDisabled);
                if(!tab.m_enabled && tab_header_hovered &&
                   !tab.m_disabled_tooltip.empty())
                {
                    SetTooltipStyled("%s", tab.m_disabled_tooltip.c_str());
                }

                ImGui::PopStyleColor();

                // The tab header is the last item here, but the popup is only opened
                // once the bar is done so that its id does not depend on the per-tab
                // id pushed above.
                if(m_tab_context_menu_callback &&
                   ImGui::IsItemClicked(ImGuiMouseButton_Right))
                {
                    right_clicked_tab = tab.m_id;
                }

                if(tab_selected)
                {
                    tab_visible = true;
                    // Show tooltip for the active tab if header is hovered
                    if(tab.m_enabled && m_allow_tool_tips && tab_header_hovered)
                    {
                        SetTooltipStyled("%s", tab.m_id.c_str());
                    }

                    if(tab.m_enabled)
                    {
                        new_selected_tab = static_cast<int>(i);
                        if(tab.m_widget)
                        {
                            ImGui::SetCursorPosY(ImGui::GetCursorPosY() -
                                                 ImGui::GetStyle().ItemSpacing.y);
                            tab.m_widget->Render();
                        }
                    }
                    ImGui::EndTabItem();
                }
                ImGui::PopID();

                // Show tooltip for inactive tabs if header is hovered
                if(!tab_visible && tab.m_enabled && tab_header_hovered)
                {
                    if(m_allow_tool_tips)
                    {
                        SetTooltipStyled("%s", tab.m_id.c_str());
                    }
                }

                if(p_open && !is_open)
                {
                    if(SettingsManager::GetInstance().GetUserSettings().dont_ask_before_tab_closing)
                    {
                        index_to_remove = static_cast<int>(i);
                    }
                    else
                    {
                        m_pending_to_remove = static_cast<int>(i);
                    }
                }
            }
            ImGui::EndTabBar();
        }
        ImGui::PopStyleColor(5);

        if(!right_clicked_tab.empty())
        {
            m_context_menu_tab_id = right_clicked_tab;
            ImGui::OpenPopup(TAB_CONTEXT_MENU_NAME);
        }
        RenderTabContextMenu();

        // Check if the active tab has changed
        if(m_active_tab_index != new_selected_tab)
        {
            m_active_tab_index = new_selected_tab;
            if(new_selected_tab >= 0 && new_selected_tab < static_cast<int>(m_tabs.size()) && m_enable_send_change_event)
            {
                SendEvent(RocEvents::kTabSelected, m_tabs[new_selected_tab].m_id);
            }
        }

        // Clear the set active tab index
        m_set_active_tab_index = s_invalid_index;

        // must be called after active tab changes check as this may remove a tab
        m_confirmation_dialog->Render();

        // Remove the tab if it was closed
        if(index_to_remove != s_invalid_index)
        {
            RemoveTab(index_to_remove);
        }

        // Show confirm dialog if user option set
        if(m_pending_to_remove != s_invalid_index)
        {
            ShowCloseTabConfirm(m_pending_to_remove);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(4);
}

void
TabContainer::AddTab(const TabItem& tab)
{
    m_tabs.push_back(tab);
}

void
TabContainer::AddTab(TabItem&& tab)
{
    m_tabs.push_back(std::move(tab));
}

void
TabContainer::RemoveTab(const std::string& id)
{
    auto it = std::find_if(m_tabs.begin(), m_tabs.end(),
                           [&id](const TabItem& tab) { return tab.m_id == id; });
    if(it != m_tabs.end())
    {
        int index = static_cast<int>(std::distance(m_tabs.begin(), it));

        if(m_enable_send_close_event)
        {
            // notify the event manager of the tab removal
            SendEvent(RocEvents::kTabClosed, it->m_id);
        }

        m_tabs.erase(it);

        if(m_active_tab_index == index)
        {
            // If the active tab was closed, reset to invalid index
            // (Render loop will handle selecting a new active tab)
            m_active_tab_index = s_invalid_index;
        }
        else if(m_active_tab_index > index)
        {
            // Adjust active tab index
            m_active_tab_index--;
        }
    }
}

void
TabContainer::RemoveTab(int index)
{
    if(index >= 0 && index < static_cast<int>(m_tabs.size()))
    {
        if(m_enable_send_close_event)
        {
            // notify the event manager of the tab removal
            SendEvent(RocEvents::kTabClosed, m_tabs[index].m_id);
        }

        m_tabs.erase(m_tabs.begin() + index);
        if(m_active_tab_index == index)
        {
            // If the active tab was closed, reset to invalid index
            // (Render loop will handle selecting a new active tab)
            m_active_tab_index = s_invalid_index;
        }
        else if(m_active_tab_index > index)
        {
            // Adjust active tab index
            m_active_tab_index--;
        }
    }
}

// Set the active tab by index
void
TabContainer::SetActiveTab(int index)
{
    if(index >= 0 && index < static_cast<int>(m_tabs.size()) &&
       m_tabs[index].m_enabled)
    {
        m_set_active_tab_index = index;
    }
}

// Set the active tab by ID
void
TabContainer::SetActiveTab(const std::string& id)
{
    auto it = std::find_if(m_tabs.begin(), m_tabs.end(),
                           [&id](const TabItem& tab) { return tab.m_id == id; });
    if(it != m_tabs.end() && it->m_enabled)
    {
        m_set_active_tab_index = static_cast<int>(std::distance(m_tabs.begin(), it));
    }
}

void
TabContainer::SetTabLabel(const std::string& label, const std::string& id)
{
    auto it = std::find_if(m_tabs.begin(), m_tabs.end(),
                           [&id](const TabItem& tab) { return tab.m_id == id; });
    if(it != m_tabs.end())
    {
        it->m_label = label;
    }
}

void
TabContainer::SetTabEnabled(const std::string& id, bool enabled,
                            const std::string& disabled_tooltip)
{
    auto it = std::find_if(m_tabs.begin(), m_tabs.end(),
                           [&id](const TabItem& tab) { return tab.m_id == id; });
    if(it != m_tabs.end())
    {
        it->m_enabled          = enabled;
        it->m_disabled_tooltip = disabled_tooltip;
    }
}

const TabItem*
TabContainer::GetActiveTab() const
{
    if(m_active_tab_index >= 0 && m_active_tab_index < static_cast<int>(m_tabs.size()))
    {
        return &m_tabs[m_active_tab_index];
    }
    return nullptr;
}

void
TabContainer::SetAllowToolTips(bool allow_tool_tips)
{
    m_allow_tool_tips = allow_tool_tips;
}

bool
TabContainer::GetAllowToolTips() const
{
    return m_allow_tool_tips;
}

// Gets a read only list of tabs.
const std::vector<const TabItem*>
TabContainer::GetTabs()
{
    std::vector<const TabItem*> tabs;
    for(TabItem& tab : m_tabs)
    {
        const TabItem* t = &tab;
        tabs.push_back(t);
    }
    return tabs;
}

const TabItem*
TabContainer::FindTabByLabel(const std::string& label) const
{
    if(label.empty())
    {
        return nullptr;
    }

    const std::string needle = Core::String::to_lower_copy(label);
    const TabItem*    exact  = nullptr;
    for(const TabItem& tab : m_tabs)
    {
        if(Core::String::to_lower_copy(tab.m_label) == needle)
        {
            if(exact != nullptr)
            {
                // Two files may have the same basename. Picking the first one
                // would make a natural-language tab switch non-deterministic.
                return nullptr;
            }
            exact = &tab;
        }
    }
    if(exact != nullptr)
    {
        return exact;
    }

    if(needle.size() < MIN_SUBSTRING_LABEL_MATCH)
    {
        return nullptr;
    }

    const TabItem* single_match = nullptr;
    for(const TabItem& tab : m_tabs)
    {
        if(Core::String::to_lower_copy(tab.m_label).find(needle) == std::string::npos)
        {
            continue;
        }
        if(single_match != nullptr)
        {
            return nullptr;
        }
        single_match = &tab;
    }
    return single_match;
}

}  // namespace View
}  // namespace RocProfVis
