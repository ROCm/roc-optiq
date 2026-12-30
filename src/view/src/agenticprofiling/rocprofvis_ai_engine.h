// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_assistant.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

/*
 * The View's side of rocprofvis_controller_assistant.h, and the only View code
 * that calls it. The engine behind it talks to the model: it owns the
 * conversation, the prompt, the turn loop and the HTTP client. What is left to
 * the View is a window - the transcript, the settings, and the tools that read
 * or show the trace through it.
 *
 * Nothing here knows about Dear ImGui, the settings, or a trace.
 */

struct AssistantQuestion
{
    std::string endpoint_url;
    std::string model;
    // Empty only with explain_view.
    std::string text;
    // Starts the conversation over, and asks for an overview when text is empty.
    bool explain_view = false;
    // Always the current ones: the engine decides when the model needs them.
    std::string briefing;
    std::string linked_traces;
};

// A tool call the engine is waiting for the View to run.
struct AssistantHostCall
{
    uint64_t    id = 0;
    std::string name;
    std::string arguments;
};

struct AssistantAnswer
{
    std::string              text;
    bool                     cut_off = false;
    std::vector<std::string> next_steps;
};

// Token counts the endpoint reported for a conversation.
struct AssistantUsage
{
    bool     reported                = false;
    uint64_t last_prompt_tokens      = 0;
    uint64_t last_completion_tokens  = 0;
    bool     last_cached_reported    = false;
    uint64_t last_cached_tokens      = 0;
    uint64_t total_prompt_tokens     = 0;
    uint64_t total_completion_tokens = 0;
    uint64_t total_requests          = 0;
};

// A conversation's size in characters, and what every request carries besides it.
struct AssistantContextLoad
{
    uint64_t messages      = 0;
    uint64_t history       = 0;
    uint64_t history_limit = 0;
    uint64_t overhead      = 0;
};

enum class AssistantTurnState : uint8_t
{
    kNone,
    kRunning,
    kAnswered,
    kFailed
};

/**
 * @brief One trace's conversation in the engine, with at most one turn running.
 */
class AssistantSession
{
public:
    // host_tools are the tools the View runs for this kind of trace. The model
    // is told about no others.
    AssistantSession(bool is_compute, const std::vector<std::string>& host_tools);
    // Ends a running turn. Does not wait for its connection to close.
    ~AssistantSession();
    AssistantSession(const AssistantSession&)            = delete;
    AssistantSession& operator=(const AssistantSession&) = delete;

    bool IsCompute() const;

    // Starts a turn. False when one is running, or the question cannot be asked.
    bool Ask(const AssistantQuestion& question, const std::string& api_key);
    // Where the turn is. kAnswered and kFailed are reported once, and kNone after.
    AssistantTurnState Poll();
    // Ends the turn and keeps the conversation. The turn is then not reported.
    void Cancel();
    // Ends the turn and forgets the conversation.
    void Clear();

    // What the running turn is doing. Empty between turns.
    std::string Status() const;
    // False when the engine is not waiting for a tool.
    bool WaitingCall(AssistantHostCall& call_out) const;
    // settled: the tool did exactly what was asked, with nothing to react to.
    // skip_rest: the round's other calls no longer apply and are not to be run.
    void Reply(uint64_t call_id, const std::string& content, bool settled,
               bool skip_rest);

    AssistantAnswer      Answer() const;
    std::string          Error() const;
    AssistantUsage       Usage() const;
    AssistantContextLoad ContextLoad() const;

private:
    void     FreeFuture();
    uint64_t Number(rocprofvis_property_t property) const;

    rocprofvis_assistant_session_t* m_session;
    rocprofvis_controller_future_t* m_future;
    bool                            m_is_compute;
};

/**
 * @brief The models an endpoint lists, looked up in the background.
 */
class AssistantModelCatalog
{
public:
    AssistantModelCatalog();
    ~AssistantModelCatalog();
    AssistantModelCatalog(const AssistantModelCatalog&)            = delete;
    AssistantModelCatalog& operator=(const AssistantModelCatalog&) = delete;

    // A lookup already running for the same URL and key is left to finish; one
    // for anything else is dropped.
    void Request(const std::string& endpoint_url, const std::string& api_key);
    // Collects a finished lookup. Returns true while one is still running, so
    // the caller can keep frames coming until the list lands.
    bool Poll();

    // The names the last finished lookup found, sorted, and the URL it asked.
    // A list belongs to that URL and should not be offered for another.
    const std::vector<std::string>& Models() const;
    const std::string&              Url() const;
    // Changes whenever Models() or Url() does.
    uint64_t Revision() const;

private:
    void Refresh();

    rocprofvis_assistant_model_list_t* m_list;
    std::vector<std::string>           m_models;
    std::string                        m_url;
    uint64_t                           m_revision;
};

// Waits for the connections of turns that were ended, once every session is gone.
void
AssistantShutdown();

// Lower-cased "scheme://host[:port]" of an endpoint URL, or empty when it is not
// an http or https address. What a stored key is bound to.
std::string
AssistantUrlOrigin(const std::string& url);

// True when two endpoint URLs send credentials to the same scheme, host, and
// port. Paths and query strings do not change credential ownership.
bool
AssistantEndpointsShareOrigin(const std::string& first, const std::string& second);

// True when the URL is plain http to a host that is not loopback, i.e. the
// conversation would cross the network unencrypted.
bool
AssistantUrlIsCleartext(const std::string& url);

// The header pill's label: the model name, trimmed, or the deployment id the
// URL already names when the name is blank. Empty when neither is set.
std::string
AssistantModelCaption(const std::string& url, const std::string& model);

// Why a blank model name cannot start a turn, or empty when it can.
// models_listed is true when that endpoint's names are in the header's model
// editor, so the OpenAI sentence says to pick one from the list. An Azure base
// that still needs a deployment id keeps the deployment sentence instead.
std::string
AssistantBlankModelReason(const std::string& url, const std::string& model,
                          bool models_listed);

// Overwrites the whole buffer of a copy of the key before it is emptied or
// freed, so the bytes do not sit in released memory.
void
AssistantWipeSecret(std::string& text);

// Blanks every copy of the key in text. A key too short to tell from ordinary
// words is left alone.
void
AssistantRedactKey(const std::string& api_key, std::string& text);

}  // namespace View
}  // namespace RocProfVis
