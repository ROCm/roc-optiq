// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_ai_client.h"

#include <cstdint>
#include <string>

namespace RocProfVis
{
namespace View
{

/**
 * @brief The request bodies and reply parsers of the APIs Ask Optiq speaks:
 * OpenAI Chat Completions, OpenAI Responses, Anthropic Messages, and Ollama.
 *
 * Nothing here opens a socket or reads view state. AssistantChatCall turns the
 * URL into an address and headers and moves the bytes; this decides what the
 * bytes are, and what the reply meant.
 *
 * Every API gets the fields it requires plus what the user configured, and
 * nothing "just in case": strict endpoints answer a field they do not know
 * with a 400 rather than ignoring it. When an endpoint refuses an optional
 * part anyway, AssistantAdvanceShape says which part to leave out next.
 */

// What the endpoint was found to be, which shapes the body.
struct assistant_wire_t
{
    // Never kAuto: the client resolves it before a body is built.
    AssistantApi api = AssistantApi::kOpenAiChat;
    // An Azure-style OpenAI endpoint. The deployment is in the path, so a Chat
    // Completions body names no model and caps output with max_tokens.
    bool azure = false;
};

// The optional parts a body leaves out or plays down, because the endpoint
// refused them earlier in this request or this session. Starts empty: a model
// that accepts the full request is never sent anything else.
struct assistant_request_shape_t
{
    // 0 sends the thinking setting as configured. Each later step sends a
    // plainer form of it, and past the last, nothing.
    uint32_t thinking_step = 0;
    // Chat Completions: reasoning_effort none, for a route that takes tools
    // only that way. Not the user's setting, so it is never dropped.
    bool without_reasoning = false;
    // OpenAI and Ollama send no cap; Anthropic, which requires one, sends a
    // smaller one.
    bool omit_token_limit = false;
    bool omit_tool_choice = false;
    // No tool list, and the tool transcript folded into plain messages.
    bool omit_tools = false;
    // Responses: no store=false or encrypted-reasoning include.
    bool omit_include = false;
    // Anthropic: no prompt-cache markers.
    bool omit_cache = false;
};

// The JSON body for this request, in this API and shape.
std::string
AssistantBuildRequestBody(const AssistantChatRequest&      request,
                          const assistant_wire_t&          wire,
                          const assistant_request_shape_t& shape);

// Whether that body carries the user's thinking setting.
bool
AssistantSendsThinking(const AssistantChatRequest& request, const assistant_wire_t& wire,
                       const assistant_request_shape_t& shape);

// Whether that body carries a tool list. Responses and Anthropic send one on
// the tools-off round too, with tool_choice none, when the history holds tool
// calls: both refuse tool calls in the history of a request that defines none.
bool
AssistantSendsTools(const AssistantChatRequest& request, const assistant_wire_t& wire,
                    const assistant_request_shape_t& shape);

// Turns a response body into a reply, tool calls, and provider state, or an
// error that leads with the HTTP status.
void
AssistantInterpretBody(AssistantApi api, int status, const std::string& body,
                       bool allow_tool_calls, AssistantChatResult& result);

/*
 * After a refusal, moves the shape one step plainer and returns true, or
 * returns false when nothing is left to try.
 *
 * The part the error names goes first: the thinking setting, the token cap,
 * Responses' include, Anthropic's cache markers, tool_choice, then the tools.
 * A refusal that names none of them takes the thinking setting, when one was
 * sent, since a user's setting must not be what stops an answer. The tools are
 * left out only when the error names them, a 5xx included, because a request
 * without them cannot read the trace.
 */
bool
AssistantAdvanceShape(const AssistantChatRequest& request, const assistant_wire_t& wire,
                      int status, const std::string& body,
                      assistant_request_shape_t& shape);

// Chat Completions: whether a 400 says the route refuses function tools beside
// the reasoning effort it fills in by default.
bool
AssistantRefusesToolsBesideReasoning(const std::string& body);

// What the user should hear about an answer that came back only once the shape
// moved from first to last. Empty when nothing they chose was dropped.
std::string
AssistantShapeNotice(const AssistantChatRequest& request, const assistant_wire_t& wire,
                     const assistant_request_shape_t& first,
                     const assistant_request_shape_t& last);

}  // namespace View
}  // namespace RocProfVis
