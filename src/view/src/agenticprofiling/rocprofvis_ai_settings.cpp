// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// Assistant settings: the Settings-dialog page, and the credential-store access
// behind its API-key field. These are SettingsPanel and SettingsManager members
// because the page edits the same UserSettings copy and OK/Cancel state as every
// other page, but the bodies live here so the assistant owns its own settings
// and the shared files carry none of it.
//
// Reading and writing the endpoint list stays in rocprofvis_settings_manager.cpp
// with every other Serialize/Deserialize pair: it runs unguarded, so a build
// with the assistant off still round-trips a saved configuration instead of
// erasing it.
#include "imgui.h"

#include "icons/rocprovfis_icon_defines.h"
#include "remote/rocprofvis_secret_store.h"
#include "rocprofvis_ai_assistant.h"
#include "rocprofvis_ai_client.h"
#include "rocprofvis_core_string_utils.h"
#include "rocprofvis_font_manager.h"
#include "rocprofvis_settings_manager.h"
#include "rocprofvis_settings_panel.h"
#include "widgets/rocprofvis_gui_helpers.h"
#include "widgets/rocprofvis_notification_manager.h"

#include "spdlog/spdlog.h"

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace RocProfVis
{
namespace View
{

namespace
{
// What trimming takes off either end of a pasted key: the characters
// std::isspace matches in the C locale, as the client trims it.
constexpr char ASSISTANT_KEY_BLANKS[] = " \t\n\v\f\r";

// True when a key field holds more than blanks. Asked in place, so the key is
// not copied.
bool
HasKeyText(const std::string& text)
{
    return text.find_first_not_of(ASSISTANT_KEY_BLANKS) != std::string::npos;
}

// Credential-store entry for one endpoint. Every endpoint gets its own entry,
// and since the URL under a name can change, the value also records the origin
// the key was saved for (SplitStoredToken).
std::string
AssistantTokenKey(const std::string& provider_name)
{
    if(provider_name.empty())
    {
        return ASSISTANT_TOKEN_SECRET_KEY;
    }
    return std::string(ASSISTANT_TOKEN_SECRET_KEY) + "/" + provider_name;
}

// Separates the origin from the key in a stored value; neither field can hold
// a line break.
constexpr char ASSISTANT_TOKEN_ORIGIN_SEPARATOR = '\n';

// A provider people commonly point Ask Optiq at, and the URL and API that
// reach it.
struct assistant_preset_t
{
    const char*  label;
    const char*  url;
    AssistantApi api;
};

const assistant_preset_t ASSISTANT_PRESETS[] = {
    { "OpenAI", "https://api.openai.com/v1", AssistantApi::kOpenAiResponses },
    { "Anthropic (Claude)", "https://api.anthropic.com", AssistantApi::kAnthropic },
    { "xAI (Grok)", "https://api.x.ai/v1", AssistantApi::kOpenAiChat },
    { "Ollama on this machine", "http://localhost:11434", AssistantApi::kOllama },
    { "llama.cpp server on this machine", "http://localhost:8080/v1",
      AssistantApi::kOpenAiChat },
    { "LM Studio on this machine", "http://localhost:1234/v1",
      AssistantApi::kOpenAiChat },
};

const AssistantApi ASSISTANT_API_CHOICES[] = {
    AssistantApi::kAuto, AssistantApi::kOpenAiChat, AssistantApi::kOpenAiResponses,
    AssistantApi::kAnthropic, AssistantApi::kOllama
};

const AssistantThinking ASSISTANT_THINKING_CHOICES[] = {
    AssistantThinking::kDefault, AssistantThinking::kOff, AssistantThinking::kLow,
    AssistantThinking::kMedium, AssistantThinking::kHigh
};

// The range the Ollama context window field takes, and its step. Past the top
// no local model reaches.
constexpr int ASSISTANT_MIN_CONTEXT_WINDOW  = 2048;
constexpr int ASSISTANT_MAX_CONTEXT_WINDOW  = 1048576;
constexpr int ASSISTANT_CONTEXT_WINDOW_STEP = 4096;
constexpr int ASSISTANT_CONTEXT_WINDOW_FAST = 4 * ASSISTANT_CONTEXT_WINDOW_STEP;

const char*
ApiLabel(AssistantApi api)
{
    switch(api)
    {
        case AssistantApi::kOpenAiChat: return "OpenAI Chat Completions";
        case AssistantApi::kOpenAiResponses: return "OpenAI Responses";
        case AssistantApi::kAnthropic: return "Anthropic Messages";
        case AssistantApi::kOllama: return "Ollama";
        default: return "Auto";
    }
}

const char*
ThinkingLabel(AssistantThinking thinking)
{
    switch(thinking)
    {
        case AssistantThinking::kOff: return "Off";
        case AssistantThinking::kLow: return "Low";
        case AssistantThinking::kMedium: return "Medium";
        case AssistantThinking::kHigh: return "High";
        default: return "Model default";
    }
}

// Drops the session copy of an endpoint's key, if there is one.
void
ForgetSessionToken(std::map<std::string, std::string>& session_tokens,
                   const std::string&                  provider_name)
{
    const std::map<std::string, std::string>::iterator session =
        session_tokens.find(provider_name);
    if(session != session_tokens.end())
    {
        AssistantWipeSecret(session->second);
        session_tokens.erase(session);
    }
}

// Scheme, host, and path, without a query, fragment, or trailing slash.
// Editing api-version is not a different endpoint, so the model stays.
std::string
AssistantModelScope(const std::string& url)
{
    std::string  scope = Core::String::trim_copy(url);
    const size_t cut   = scope.find_first_of("?#");
    if(cut != std::string::npos)
    {
        scope.resize(cut);
    }
    while(!scope.empty() && scope.back() == '/')
    {
        scope.pop_back();
    }
    return scope;
}

// The origin the named endpoint points at now. Empty when there is no such
// endpoint or its URL has no scheme.
std::string
AssistantProviderOrigin(const AssistantSettings& assistant,
                        const std::string&       provider_name)
{
    for(const AssistantProvider& provider : assistant.providers)
    {
        if(provider.name == provider_name)
        {
            return AssistantUrlOrigin(provider.endpoint_url);
        }
    }
    return std::string();
}

// What is kept for a key: the origin it was saved for, a line break, the key.
std::string
JoinStoredToken(const std::string& origin, const std::string& token)
{
    return origin + ASSISTANT_TOKEN_ORIGIN_SEPARATOR + token;
}

// A value written before origins were recorded has no line break: it is all
// key, and its origin comes back empty. Surrounding whitespace is skipped,
// because such a key may have been pasted with a trailing newline, which would
// otherwise read as the separator with the key on the origin's side of it.
void
SplitStoredToken(const std::string& stored, std::string& origin_out,
                 std::string& token_out)
{
    origin_out.clear();
    token_out.clear();
    const char* const blank = " \t\r\n";
    const size_t      first = stored.find_first_not_of(blank);
    if(first == std::string::npos)
    {
        return;
    }
    const size_t last      = stored.find_last_not_of(blank);
    const size_t separator = stored.find(ASSISTANT_TOKEN_ORIGIN_SEPARATOR, first);
    const bool   has_origin = separator != std::string::npos && separator < last;
    if(has_origin)
    {
        origin_out = stored.substr(first, separator - first);
    }
    const size_t token_start = has_origin ? separator + 1 : first;
    token_out                = stored.substr(token_start, last + 1 - token_start);
}
}  // namespace

// Moves a key written before endpoints were named onto the first endpoint, once
// at load, then deletes the unnamed entry. Reading it as a live fallback
// instead would let any endpoint without a key of its own inherit this one -
// which is how a key for one provider ends up posted to another's host.
void
SettingsManager::MigrateLegacyAssistantToken()
{
    if(!SecretStore::IsAvailable() || m_usersettings.assistant.providers.empty())
    {
        return;
    }

    std::string legacy_token;
    if(!SecretStore::Get(ASSISTANT_TOKEN_SECRET_KEY, legacy_token) ||
       legacy_token.empty())
    {
        return;
    }

    // The single endpoint that existed before the list did is the first one.
    const std::string key =
        AssistantTokenKey(m_usersettings.assistant.providers.front().name);
    if(key != ASSISTANT_TOKEN_SECRET_KEY)
    {
        std::string existing_token;
        const bool  already_migrated =
            SecretStore::Get(key, existing_token) && !existing_token.empty();
        AssistantWipeSecret(existing_token);
        if(already_migrated || SecretStore::Set(key, legacy_token))
        {
            SecretStore::Erase(ASSISTANT_TOKEN_SECRET_KEY);
        }
        else
        {
            // Leave the old entry alone rather than destroying the only copy.
            spdlog::warn("Could not migrate the saved assistant key; leaving it in "
                         "place");
        }
    }
    // Like every other copy of the key, wiped once its job is done.
    AssistantWipeSecret(legacy_token);
}

bool
SettingsManager::HasAssistantToken(const std::string& provider_name) const
{
    std::string unused;
    const bool  has_token = GetAssistantToken(provider_name, unused);
    AssistantWipeSecret(unused);
    return has_token;
}

/*
 * Reads this endpoint's key from this session's memory, then from the
 * credential store. A session copy exists only when the store could not take
 * the key, so it is the newer one. Never falls through to another endpoint's
 * key: an endpoint with nothing saved has no key.
 *
 * The key is returned only while the endpoint's URL still has the origin saved
 * with it, so an edited URL cannot carry the key to a new host. A key with no
 * origin - saved by an older build, or while the URL had no scheme - is given
 * the current origin here, once, and is not used while the store refuses that.
 */
bool
SettingsManager::GetAssistantToken(const std::string& provider_name,
                                   std::string&       out_token) const
{
    out_token.clear();

    const std::string origin =
        AssistantProviderOrigin(m_usersettings.assistant, provider_name);
    if(origin.find(ASSISTANT_TOKEN_ORIGIN_SEPARATOR) != std::string::npos)
    {
        // A hand-edited URL: this origin could not be split from the key again.
        return false;
    }

    const std::string key = AssistantTokenKey(provider_name);
    std::string       stored;
    const std::map<std::string, std::string>::iterator session =
        m_assistant_token_session.find(provider_name);
    const bool in_session =
        session != m_assistant_token_session.end() && !session->second.empty();
    if(in_session)
    {
        stored = session->second;
    }
    else if(!SecretStore::IsAvailable() || !SecretStore::Get(key, stored) ||
            stored.empty())
    {
        return false;
    }

    std::string saved_origin;
    SplitStoredToken(stored, saved_origin, out_token);
    AssistantWipeSecret(stored);
    if(saved_origin.empty() && !origin.empty() && !out_token.empty())
    {
        stored = JoinStoredToken(origin, out_token);
        if(in_session)
        {
            AssistantWipeSecret(session->second);
            session->second = stored;
        }
        else if(!SecretStore::Set(key, stored))
        {
            // Still unbound, the key would follow whatever URL is set at the next
            // read, an edited one included. Not used until the binding is kept.
            spdlog::warn("Could not record which host the saved assistant key "
                         "belongs to, so it is not used");
            AssistantWipeSecret(stored);
            AssistantWipeSecret(out_token);
            return false;
        }
        AssistantWipeSecret(stored);
        saved_origin = origin;
    }

    if(saved_origin == origin && !out_token.empty())
    {
        return true;
    }
    AssistantWipeSecret(out_token);
    return false;
}

// Saves the key with the origin of the endpoint's URL, or clears it when the
// token is empty. Returns false when the credential store refused it; the key
// is then kept for this session only.
bool
SettingsManager::SetAssistantToken(const std::string& provider_name,
                                   const std::string& token)
{
    // A key of nothing but whitespace is no key, and stored it would read back
    // as an entry with no separator.
    if(!HasKeyText(token))
    {
        return ClearAssistantToken(provider_name);
    }

    std::string stored = JoinStoredToken(
        AssistantProviderOrigin(m_usersettings.assistant, provider_name), token);
    // When the vault takes the key it owns it: a second copy in process memory
    // would only widen the window where the key can be read back out.
    ForgetSessionToken(m_assistant_token_session, provider_name);
    const bool store_available = SecretStore::IsAvailable();
    const bool saved =
        !store_available || SecretStore::Set(AssistantTokenKey(provider_name), stored);
    if(!store_available)
    {
        spdlog::warn("No credential store is available; keeping the assistant key "
                     "for this session only");
    }
    if(!saved)
    {
        spdlog::warn("Could not save the assistant key to the credential store; "
                     "keeping it for this session only");
    }
    if(!store_available || !saved)
    {
        m_assistant_token_session[provider_name] = stored;
    }
    AssistantWipeSecret(stored);
    return saved;
}

// Forgets this endpoint's key. Other endpoints keep theirs.
bool
SettingsManager::ClearAssistantToken(const std::string& provider_name)
{
    ForgetSessionToken(m_assistant_token_session, provider_name);
    if(!SecretStore::IsAvailable() ||
       SecretStore::Erase(AssistantTokenKey(provider_name)))
    {
        return true;
    }
    spdlog::warn("Could not remove the assistant key from the credential store");
    return false;
}

void
SettingsPanel::RenderAssistantSettings()
{
    ImGuiStyle& style = ImGui::GetStyle();

    AssistantSettings& assistant = m_assistant_draft;
    if(assistant.providers.empty())
    {
        assistant.providers.push_back(MakeDefaultAssistantProvider());
        assistant.active = 0;
    }
    if(assistant.active >= assistant.providers.size())
    {
        assistant.active = 0;
    }
    AssistantProvider& provider = assistant.providers[assistant.active];
    ApplyAssistantEndpointDefaults(provider);

    ImGui::TextUnformatted("Assistant");
    ImGui::Separator();
    ImGui::TextWrapped(
        "Chat endpoint: OpenAI, Anthropic, xAI, Ollama, llama.cpp, LM Studio, or "
        "any OpenAI-compatible server or gateway. The key entered below is "
        "stored in the OS credential store, never in the settings file. The "
        "model is picked in the Ask Optiq header.");

    float label_width = 0.0f;
    for(const char* label : { "URL", "Preset", "API", "Thinking", "Context" })
    {
        label_width = std::max(label_width, ImGui::CalcTextSize(label).x);
    }
    label_width += 2.0f * style.ItemSpacing.x;

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Preset");
    ImGui::SameLine(label_width);
    ImGui::SetNextItemWidth(-1.0f);
    PushComboStyles();
    if(ImGui::BeginCombo("##assistant_preset", "Fill in a provider's URL..."))
    {
        for(const assistant_preset_t& preset : ASSISTANT_PRESETS)
        {
            if(ImGui::Selectable(preset.label))
            {
                provider.endpoint_url = preset.url;
                provider.api          = AssistantApiId(preset.api);
            }
        }
        ImGui::EndCombo();
    }
    PopComboStyles();
    if(ImGui::IsItemHovered())
    {
        SetTooltipStyled(
            "Sets the URL and API for a common provider. The model is still "
            "picked in the Ask Optiq header, and a key saved for another host is "
            "removed when you press OK.");
    }

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("URL");
    ImGui::SameLine(label_width);
    ImGui::SetNextItemWidth(-1.0f);
    InputTextStringWithHint("##assistant_url", "https://<host>/<path>",
                            provider.endpoint_url);
    if(ImGui::IsItemHovered())
    {
        SetTooltipStyled(
            "Base URL, e.g. https://api.openai.com/v1. The API's route is "
            "appended: /chat/completions, /responses, /v1/messages for "
            "Anthropic, or /api/chat for Ollama. A plain-http URL with no path, "
            "such as a local llama.cpp server, uses /v1. The model is set from "
            "the Ask Optiq header. That name is the deployment id when the path "
            "is /openai or ends in /azure, /azure/engines, or "
            "/openai/deployments. A path that already contains /engines/ or "
            "/deployments/ keeps that one.");
    }
    // Shown under the field for as long as they apply, not in the tooltip.
    ImGui::PushStyleColor(ImGuiCol_Text, m_settings.GetColor(Colors::kTextWarning));
    if(AssistantUrlIsCleartext(provider.endpoint_url))
    {
        ImGui::TextWrapped(
            "Unencrypted connection: questions and trace data sent to this "
            "endpoint can be read or altered on the network.");
    }
    const std::string trimmed_url = Core::String::trim_copy(provider.endpoint_url);
    if(AssistantStorableUrl(trimmed_url) != trimmed_url)
    {
        ImGui::TextWrapped(
            "The settings file is plain text, so credentials, a fragment, and "
            "every query parameter except api-version are removed from this "
            "URL when you press OK. Put the key in the Key field instead.");
    }
    ImGui::PopStyleColor();

    // Auto is shown with what it picks for this URL, so the choice is visible
    // before a question is sent.
    const AssistantApi chosen_api = AssistantApiFromId(provider.api);
    const AssistantApi auto_api =
        AssistantResolveApi(AssistantApi::kAuto, provider.endpoint_url);
    const AssistantApi resolved_api =
        chosen_api == AssistantApi::kAuto ? auto_api : chosen_api;
    const std::string auto_label =
        std::string(ApiLabel(AssistantApi::kAuto)) + " (" + ApiLabel(auto_api) + ")";
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("API");
    ImGui::SameLine(label_width);
    ImGui::SetNextItemWidth(-1.0f);
    PushComboStyles();
    if(ImGui::BeginCombo("##assistant_api", chosen_api == AssistantApi::kAuto
                                                ? auto_label.c_str()
                                                : ApiLabel(chosen_api)))
    {
        for(AssistantApi api : ASSISTANT_API_CHOICES)
        {
            const char* label =
                api == AssistantApi::kAuto ? auto_label.c_str() : ApiLabel(api);
            if(ImGui::Selectable(label, api == chosen_api))
            {
                provider.api = AssistantApiId(api);
            }
        }
        ImGui::EndCombo();
    }
    PopComboStyles();
    if(ImGui::IsItemHovered())
    {
        SetTooltipStyled(
            "The request format this endpoint speaks. Auto picks Anthropic "
            "Messages for api.anthropic.com, OpenAI Responses for api.openai.com, "
            "Ollama for port 11434, and OpenAI Chat Completions for anything "
            "else, which is what xAI, llama.cpp, LM Studio, vLLM, Azure, and most "
            "gateways speak.");
    }

    const AssistantThinking chosen_thinking = AssistantThinkingFromId(provider.thinking);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Thinking");
    ImGui::SameLine(label_width);
    ImGui::SetNextItemWidth(-1.0f);
    PushComboStyles();
    if(ImGui::BeginCombo("##assistant_thinking", ThinkingLabel(chosen_thinking)))
    {
        for(AssistantThinking thinking : ASSISTANT_THINKING_CHOICES)
        {
            if(ImGui::Selectable(ThinkingLabel(thinking), thinking == chosen_thinking))
            {
                provider.thinking = AssistantThinkingId(thinking);
            }
        }
        ImGui::EndCombo();
    }
    PopComboStyles();
    if(ImGui::IsItemHovered())
    {
        SetTooltipStyled(
            "How much the model reasons before it answers. Model default sends "
            "nothing. A model that does not take a thinking setting is asked "
            "again without it, and the chat says so.");
    }

    if(resolved_api == AssistantApi::kOllama)
    {
        int context = provider.context_window > 0
                          ? provider.context_window
                          : ASSISTANT_DEFAULT_OLLAMA_CONTEXT_WINDOW;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Context");
        ImGui::SameLine(label_width);
        ImGui::SetNextItemWidth(-1.0f);
        if(ImGui::InputInt("##assistant_context", &context, ASSISTANT_CONTEXT_WINDOW_STEP,
                           ASSISTANT_CONTEXT_WINDOW_FAST))
        {
            context = std::clamp(context, ASSISTANT_MIN_CONTEXT_WINDOW,
                                 ASSISTANT_MAX_CONTEXT_WINDOW);
            provider.context_window =
                context == ASSISTANT_DEFAULT_OLLAMA_CONTEXT_WINDOW ? 0 : context;
        }
        if(ImGui::IsItemHovered())
        {
            SetTooltipStyled(
                "Ollama's context window, in tokens. Ollama drops whatever does not "
                "fit without saying so, so a window too small for the prompt and "
                "tool list leaves the model answering without them. A larger one "
                "takes more GPU memory.");
        }
    }

    ImGui::Dummy(ImVec2(0.0f, style.ItemSpacing.y));
    ImGui::TextUnformatted("API key");
    ImGui::Separator();

    if(m_assistant_token_stored < 0)
    {
        m_assistant_token_stored    = m_settings.HasAssistantToken(provider.name) ? 1 : 0;
        m_assistant_store_available = SecretStore::IsAvailable();
    }
    // A key saved for the origin the dialog opened with is refused once the URL
    // names another, so OK removes it and the page says so instead of offering
    // to keep it.
    const bool token_present = m_assistant_token_stored == 1 && !m_assistant_clear_token;
    const bool token_stale   = token_present && AssistantOriginChanged();
    const bool token_stored  = token_present && !token_stale;
    const bool draft_empty  = !HasKeyText(m_assistant_token_draft);
    if(token_stale && draft_empty)
    {
        ImGui::TextWrapped(
            "The stored key belongs to the previous host and is removed when you "
            "press OK. Enter the key for this endpoint.");
    }
    else if(token_stored && draft_empty)
    {
        ImGui::TextUnformatted("A key is stored. Leave the field blank to keep it.");
    }
    else if(m_assistant_store_available)
    {
        ImGui::TextWrapped(
            "The key typed here is saved to the OS credential store when you "
            "press OK, never to the settings file.");
    }
    else
    {
        ImGui::TextWrapped(
            "No OS credential store is available. The key is kept in memory "
            "for this session only.");
    }

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Key");
    ImGui::SameLine();
    const float eye_w = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(-(eye_w + style.ItemInnerSpacing.x));
    ImGuiInputTextFlags token_flags =
        m_assistant_show_token ? 0 : ImGuiInputTextFlags_Password;
    if(InputTextStringWithHint("##assistant_token",
                               token_stored ? "Stored — type to replace" : "API key",
                               m_assistant_token_draft, token_flags))
    {
        m_assistant_clear_token = false;
    }
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImFont* icon_font = m_fonts.GetFont(FontType::kIcon);
    ImGui::PushID("assistant_token_reveal");
    if(IconButton(m_assistant_show_token ? ICON_EYE_SLASH : ICON_EYE, icon_font,
                  ImVec2(eye_w, eye_w), m_assistant_show_token ? "Hide" : "Show"))
    {
        m_assistant_show_token = !m_assistant_show_token;
    }
    ImGui::PopID();

    if(ImGui::Button("Clear stored key"))
    {
        AssistantWipeSecret(m_assistant_token_draft);
        m_assistant_clear_token = true;
    }
}

// Called from OK, so nothing typed on this page reaches the credential store
// until the user accepts the dialog.
void
SettingsPanel::ApplyAssistantEdits()
{
    // Endpoints dropped by Reset go first: their keys have nothing pointing at
    // them once the configuration is gone.
    bool erase_failed = false;
    for(const std::string& orphan : m_assistant_orphaned_providers)
    {
        erase_failed |= !m_settings.ClearAssistantToken(orphan);
    }

    // The dialog closes on OK, so a notification is the only way the user
    // learns that the store refused a change or that a key was dropped.
    const auto warn = [](const char* message) {
        NotificationManager::GetInstance().Show(message, NotificationLevel::Warning);
    };
    m_usersettings.assistant    = std::move(m_assistant_draft);
    AssistantProvider* provider = nullptr;
    if(m_usersettings.assistant.active < m_usersettings.assistant.providers.size())
    {
        provider = &m_usersettings.assistant.providers[m_usersettings.assistant.active];
        ApplyAssistantEndpointDefaults(*provider);
        // Kept as it can be saved, so this session sends what the next one
        // loads. A key's origin holds neither userinfo nor query: unchanged.
        const std::string trimmed  = Core::String::trim_copy(provider->endpoint_url);
        const std::string storable = AssistantStorableUrl(provider->endpoint_url);
        provider->endpoint_url     = storable;
        if(storable != trimmed)
        {
            warn("Credentials and query parameters other than api-version were "
                 "removed from the assistant URL, because the settings file is "
                 "plain text. Put the key in the Key field.");
        }
    }
    const AssistantProvider* saved_provider = nullptr;
    if(provider != nullptr)
    {
        for(const AssistantProvider& saved : m_usersettings_initial.assistant.providers)
        {
            if(saved.name == provider->name)
            {
                saved_provider = &saved;
                break;
            }
        }
    }
    const bool url_changed = provider != nullptr &&
                             (saved_provider == nullptr ||
                              provider->endpoint_url != saved_provider->endpoint_url);
    const bool origin_changed = url_changed && saved_provider != nullptr &&
                                !AssistantEndpointsShareOrigin(
                                    provider->endpoint_url, saved_provider->endpoint_url);
    if(url_changed && saved_provider != nullptr &&
       AssistantModelScope(provider->endpoint_url) !=
           AssistantModelScope(saved_provider->endpoint_url))
    {
        provider->model.clear();
    }

    const bool has_draft = HasKeyText(m_assistant_token_draft);
    // Another API lists its models at another route, in another shape.
    const bool api_changed = provider != nullptr && saved_provider != nullptr &&
                             provider->api != saved_provider->api;
    const bool refresh_models =
        provider != nullptr &&
        (url_changed || api_changed || has_draft || m_assistant_clear_token ||
         !m_assistant_orphaned_providers.empty());

    // A provider name is its credential-store key. When its origin changes,
    // remove the old origin's key before accepting the new URL. If removal
    // fails, keep the old endpoint rather than risk posting that key elsewhere.
    if(origin_changed && !m_settings.ClearAssistantToken(provider->name))
    {
        *provider = *saved_provider;
        const std::string message =
            "Could not detach the saved assistant key, so the URL was not changed.";
        spdlog::warn(message);
        NotificationManager::GetInstance().Show(message, NotificationLevel::Error);
    }
    else if(provider != nullptr && m_assistant_clear_token)
    {
        // A host change has already cleared it above.
        if(!origin_changed)
        {
            erase_failed |= !m_settings.ClearAssistantToken(provider->name);
        }
    }
    else if(provider != nullptr && has_draft)
    {
        if(!m_settings.SetAssistantToken(provider->name, m_assistant_token_draft))
        {
            warn("Could not save the API key to the credential store. It will be "
                 "kept for this session only.");
        }
        else if(!m_assistant_store_available)
        {
            warn("No system credential store is set up, so the API key is kept for "
                 "this session only.");
        }
    }
    else if(origin_changed && m_assistant_token_stored == 1)
    {
        warn("The assistant URL now points at a different host, so the stored API "
             "key was removed. Enter the key for the new endpoint.");
    }
    if(erase_failed)
    {
        warn("Could not remove the API key from the credential store. It may "
             "still be stored on this machine.");
    }
    if(refresh_models)
    {
        AssistantPanel::GetInstance()->RefreshModelCatalog();
    }
}

// True when OK will treat the edited URL as another host and remove the stored
// key: the same test ApplyAssistantEdits makes, on the URL OK will keep.
bool
SettingsPanel::AssistantOriginChanged() const
{
    const AssistantSettings& assistant = m_assistant_draft;
    if(assistant.active >= assistant.providers.size())
    {
        return false;
    }
    const AssistantProvider& provider = assistant.providers[assistant.active];
    for(const AssistantProvider& saved : m_usersettings_initial.assistant.providers)
    {
        if(saved.name == provider.name)
        {
            const std::string url = AssistantStorableUrl(provider.endpoint_url);
            return url != saved.endpoint_url &&
                   !AssistantEndpointsShareOrigin(url, saved.endpoint_url);
        }
    }
    return false;
}

void
SettingsPanel::DiscardAssistantEdits()
{
    AssistantWipeSecret(m_assistant_token_draft);
    m_assistant_draft = AssistantSettings();
    m_assistant_orphaned_providers.clear();
    m_assistant_clear_token  = false;
    m_assistant_token_stored = -1;
}

// Endpoints that disappear here are remembered so OK can delete their keys too,
// rather than leaving entries in the credential store nothing refers to.
void
SettingsPanel::ResetAssistantOptions()
{
    const AssistantProvider default_provider = MakeDefaultAssistantProvider();
    for(const AssistantProvider& provider : m_assistant_draft.providers)
    {
        if(provider.name != default_provider.name)
        {
            m_assistant_orphaned_providers.push_back(provider.name);
        }
    }

    m_assistant_draft.providers.clear();
    m_assistant_draft.providers.push_back(default_provider);
    m_assistant_draft.active = 0;
    AssistantWipeSecret(m_assistant_token_draft);
    // The default endpoint has nothing configured now, so its key should go too.
    m_assistant_clear_token = true;
    // The endpoint being edited may have another name now: ask the store again.
    m_assistant_token_stored = -1;
}

}  // namespace View
}  // namespace RocProfVis
