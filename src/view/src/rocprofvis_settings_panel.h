// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_hotkey_manager.h"
#include "rocprofvis_settings_manager.h"

#include <array>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

class SettingsPanel
{
public:
    // The pages of the dialog, in the order its list shows them.
    enum Category : int
    {
        Display,
        Tracks,
        Units,
#ifdef ROCPROFVIS_ENABLE_AGENTIC_PROFILING
        Assistant,
#endif
        Hotkeys,
        Other,
    };

    SettingsPanel(SettingsManager& settings);
    ~SettingsPanel();

    void Show();
    // Opens the dialog on the given page.
    void ShowAtCategory(Category category);
    void Render();

private:
    void RenderDisplayOptions();
    void RenderTrackOptions();
    void RenderUnitOptions();
    void RenderOtherSettings();
    void RenderHotkeySettings();

    void ResetDisplayOptions();
    void ResetTrackOptions();
    void ResetUnitOptions();
    void ResetHotkeySettings();
    void ResetOtherSettings();
    // The Assistant page. Defined in
    // agenticprofiling/rocprofvis_ai_settings.cpp.
#ifdef ROCPROFVIS_ENABLE_AGENTIC_PROFILING
    void RenderAssistantSettings();
    void ResetAssistantOptions();
    // Writes the pending key edits to the credential store, or drops them.
    void ApplyAssistantTokenEdits();
    void DiscardAssistantTokenEdits();
    // Name of the saved endpoint, used to key its stored API key.
    std::string ActiveAssistantProviderName() const;
    // True when OK will treat the edited URL as another host and remove the key.
    bool AssistantOriginChanged() const;
    // Looks up the models of the endpoint as this page has it, with the key OK
    // would save. `saved_settings` is true only before editing or after
    // OK/Cancel, when the stored key is known to belong to this URL.
    void RequestAssistantModels(bool saved_settings = false);
#endif
    void StealChord(HotkeyActionId from, ImGuiKeyChord chord);

    bool ResetButton();

    bool             m_should_open;
    bool             m_settings_changed;
    bool             m_settings_confirmed;
    Category         m_category;
    SettingsManager& m_settings;
    FontManager&     m_fonts;
    UserSettings&    m_usersettings;

    const UserSettings& m_usersettings_default;
    UserSettings        m_usersettings_initial;
    UserSettings        m_usersettings_previous;

    // Pending font size index, applied to user settings on OK.
    int m_pending_font_size_index;

    HotkeyActionId m_rebinding_action  = HotkeyActionId::kCount;
    bool           m_rebinding_primary = true;
    bool           m_hotkeys_changed   = false;

    // Bindings in effect when the panel opened, restored on Cancel.
    std::array<HotkeyBinding, kHotkeyActionCount> m_hotkeys_initial;

#ifdef ROCPROFVIS_ENABLE_AGENTIC_PROFILING
    // Key edits are held here and applied on OK, like every other page. The
    // draft is the replacement key, and the orphan list names endpoints whose
    // configuration Reset threw away - their saved keys have to go with them,
    // or they linger in the credential store with nothing pointing at them.
    std::string              m_assistant_token_draft;
    std::vector<std::string> m_assistant_orphaned_providers;
    bool                     m_assistant_show_token  = false;
    bool                     m_assistant_clear_token = false;
    // Credential-store answers, asked once per dialog open rather than per
    // frame because asking is a blocking OS call; -1 = not asked yet.
    int  m_assistant_token_stored    = -1;
    bool m_assistant_store_available = false;
    // URL when the field took focus. Leaving it on a different path clears the
    // model, so a name from the previous endpoint is not sent to the next one.
    std::string m_assistant_url_at_focus;
#endif
};

}  // namespace View
}  // namespace RocProfVis
