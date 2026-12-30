// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_assistant_tool_schema.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace Controller
{

struct assistant_session_state_t;

enum class AssistantTurnEnd : uint8_t
{
    kAnswered,
    kFailed,
    kCancelled
};

// One question, and what the turn that answers it goes out with. All of it is
// pinned for the turn, so every round of one answer goes to the same host and
// model whatever the front end's settings do meanwhile.
struct AssistantQuestion
{
    std::string endpoint_url;
    std::string model;
    // Wiped as soon as the turn ends.
    std::string api_key;
    // Empty only with explain_view.
    std::string text;
    // Starts the conversation over, and asks for an overview when text is empty.
    bool explain_view = false;
    // What the trace holds, for a model that has read none of it yet. Sent with
    // the first message, and again when trimming the history drops that one.
    std::string briefing;
    // The traces linked to this one. Sent with the briefing, then on change.
    std::string linked_traces;
};

// A tool call waiting for the front end to run it.
struct AssistantHostCall
{
    // Zero when none is waiting. Never reused within a session.
    uint64_t    id = 0;
    std::string name;
    // One JSON object.
    std::string arguments;
};

struct AssistantHostReply
{
    std::string content;
    // The tool did exactly what was asked, and nothing in content calls for
    // another one. A round of only these and an offer of next steps is the last
    // before the answer.
    bool settled = false;
    // The round's remaining calls were planned for a state this one changed, so
    // they are answered without being run.
    bool skip_rest = false;
};

// Token counts the endpoint reported for this conversation, over all its turns.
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

// What a request carries, in characters.
struct AssistantContextLoad
{
    size_t messages      = 0;
    size_t history       = 0;
    size_t history_limit = 0;
    // The standing prompt, plus the tool schema on a round that sends one.
    size_t overhead = 0;
};

/**
 * @brief One conversation with the model about one trace, and the loop that
 * answers a question in it.
 *
 * A turn sends the conversation, runs the tools the reply asks for, and repeats
 * until the model stops asking. It then spends one more round with tools off,
 * whose prose is the answer. The turn runs on a thread of its own, because it
 * waits on the network for minutes and on its front end for as long as a person
 * takes to answer.
 *
 * It knows nothing about any trace. The front end describes the trace in each
 * question and runs the tools that read or show it, by polling HostCall() and
 * answering with SubmitHostReply().
 *
 * Every method can be called from any thread, and none waits for a turn.
 */
class AssistantSession
{
public:
    // Called once per started turn, with the session locked: it must not call
    // back into the session. What the turn left is readable from then on.
    typedef std::function<void(AssistantTurnEnd)> EndCallback;

    explicit AssistantSession(const AssistantToolSet& tools);
    ~AssistantSession();

    AssistantSession(const AssistantSession&)            = delete;
    AssistantSession& operator=(const AssistantSession&) = delete;

    // Starts a turn. False, with on_end never called, when one is running.
    bool Ask(const AssistantQuestion& question, const EndCallback& on_end);
    // Ends the running turn, if any, and keeps the conversation usable. on_end
    // has been called by the time this returns; the turn's thread is left to let
    // go of its connection in its own time.
    void Cancel();
    // Cancels, then forgets the conversation and its token counts.
    void Clear();
    // False when call_id is not the call that is waiting.
    bool SubmitHostReply(uint64_t call_id, const AssistantHostReply& reply);

    bool Running() const;
    // What the turn is doing, for a line under the transcript. Empty between turns.
    std::string       Status() const;
    AssistantHostCall HostCall() const;

    // What the last turn left. The answer and its next steps, or why there is no
    // answer. Cleared when the next turn starts.
    std::string              Answer() const;
    std::vector<std::string> NextSteps() const;
    std::string              Error() const;
    // The answer stops short, at the model's output limit.
    bool AnswerCutOff() const;

    AssistantUsage       Usage() const;
    AssistantContextLoad ContextLoad() const;

    // Cancels every turn still running and waits for all their threads, for a
    // process on its way out.
    static void Shutdown();

private:
    std::shared_ptr<assistant_session_state_t> m_state;
};

}  // namespace Controller
}  // namespace RocProfVis
