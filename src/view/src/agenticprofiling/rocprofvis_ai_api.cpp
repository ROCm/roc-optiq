// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_api.h"

#include "json.h"
#include "rocprofvis_ai_tool_schema.h"
#include "rocprofvis_core_string_utils.h"
#include "spdlog/spdlog.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace RocProfVis
{
namespace View
{

namespace
{

constexpr int ASSISTANT_HTTP_BAD_REQUEST   = 400;
constexpr int ASSISTANT_HTTP_NOT_FOUND     = 404;
constexpr int ASSISTANT_HTTP_UNPROCESSABLE = 422;
constexpr int ASSISTANT_FIRST_ERROR_STATUS = 400;
constexpr int ASSISTANT_FIRST_SERVER_ERROR = 500;

// max_completion_tokens and max_output_tokens also cover reasoning tokens,
// which are billed but never returned, so they have to pay for the thinking as
// well as the prose. Too low and a reasoning model spends the whole allowance
// thinking and answers with nothing. High thinking gets twice as much.
constexpr int ASSISTANT_MAX_COMPLETION_TOKENS       = 16384;
constexpr int ASSISTANT_HIGH_THINKING_OUTPUT_TOKENS = 32768;

// Azure's max_tokens counts visible output only, and deployments cap it far
// lower than the budget above, so asking for that much is a 400.
constexpr int ASSISTANT_MAX_OUTPUT_TOKENS = 4096;

// Anthropic requires max_tokens. The fallback is one every Claude model takes.
// A thinking budget is added on top of the answer's allowance, since the cap
// has to exceed it; 1024 is the smallest budget Anthropic accepts.
constexpr int ASSISTANT_ANTHROPIC_MAX_TOKENS          = 8192;
constexpr int ASSISTANT_ANTHROPIC_FALLBACK_MAX_TOKENS = 4096;
constexpr int ASSISTANT_ANTHROPIC_BUDGET_LOW          = 2048;
constexpr int ASSISTANT_ANTHROPIC_BUDGET_MEDIUM       = 8192;
constexpr int ASSISTANT_ANTHROPIC_BUDGET_HIGH         = 16384;

// Ollama's num_predict. Unbounded, a local model that never emits its stop
// token runs until the context fills, then shifts it and carries on.
constexpr int ASSISTANT_OLLAMA_PREDICT      = 8192;
constexpr int ASSISTANT_OLLAMA_HIGH_PREDICT = 16384;

// How many tools one reply may ask for. Generous next to what an investigation
// actually needs, and a ceiling on how much work a single malformed or hostile
// response can start. The inline "harmony" path below has its own, smaller cap.
constexpr size_t ASSISTANT_MAX_TOOL_CALLS_PER_ROUND = 16;
constexpr size_t ASSISTANT_MAX_HARMONY_CALLS        = 4;

// Only the start of an error body is searched for the part it refuses: the
// wording sits there, and a page of anything else is not it.
constexpr size_t ASSISTANT_ERROR_SCAN_BYTES = 4096;

constexpr char ASSISTANT_REASONING_EFFORT_FIELD[] = "reasoning_effort";
constexpr char ASSISTANT_REASONING_EFFORT_NONE[]  = "none";

constexpr char ASSISTANT_FINISH_STOP[]       = "stop";
constexpr char ASSISTANT_FINISH_LENGTH[]     = "length";
constexpr char ASSISTANT_FINISH_TOOL_CALLS[] = "tool_calls";

constexpr char ASSISTANT_THINKING_NOTICE[] =
    "The model did not accept the thinking setting, so it answered without it.";
constexpr char ASSISTANT_TOOLS_NOTICE[] =
    "This model would not take Optiq's tools, so it answered without reading "
    "the trace.";

std::string
JsonString(jt::Json& node, const char* key)
{
    if(!node.contains(key) || !node[key].isString())
    {
        return std::string();
    }
    return node[key].getString();
}

// Reads a non-negative token count. Usage numbers arrive as ints from a stock
// endpoint and as doubles from others, and a count a 32-bit int cannot hold is
// rejected rather than wrapped.
bool
JsonCount(jt::Json& node, const char* key, int& out)
{
    if(!node.contains(key))
    {
        return false;
    }
    jt::Json& value = node[key];
    double    raw   = 0.0;
    if(value.isLong())
    {
        raw = static_cast<double>(value.getLong());
    }
    else if(value.isDouble())
    {
        raw = value.getDouble();
    }
    else
    {
        return false;
    }
    if(!std::isfinite(raw) || raw < 0.0 || raw > static_cast<double>(INT32_MAX))
    {
        return false;
    }
    out = static_cast<int>(raw);
    return true;
}

// Fills in the usage counts from a usage object, under the names this API uses.
// A body with none leaves has_usage false, which is what a local server that
// does not count tokens looks like.
void
ReadUsageCounts(jt::Json& usage, const char* prompt_key, const char* completion_key,
                AssistantChatResult& result)
{
    const bool has_prompt = JsonCount(usage, prompt_key, result.prompt_tokens);
    const bool has_completion =
        JsonCount(usage, completion_key, result.completion_tokens);
    result.has_usage = has_prompt || has_completion;
}

void
ReadChatUsage(jt::Json& root, AssistantChatResult& result)
{
    if(!root.contains("usage") || !root["usage"].isObject())
    {
        return;
    }
    jt::Json& usage = root["usage"];
    ReadUsageCounts(usage, "prompt_tokens", "completion_tokens", result);
    if(result.has_usage && usage.contains("prompt_tokens_details") &&
       usage["prompt_tokens_details"].isObject())
    {
        result.has_cached_tokens = JsonCount(usage["prompt_tokens_details"],
                                             "cached_tokens", result.cached_tokens);
    }
}

void
ReadResponsesUsage(jt::Json& root, AssistantChatResult& result)
{
    if(!root.contains("usage") || !root["usage"].isObject())
    {
        return;
    }
    jt::Json& usage = root["usage"];
    ReadUsageCounts(usage, "input_tokens", "output_tokens", result);
    if(result.has_usage && usage.contains("input_tokens_details") &&
       usage["input_tokens_details"].isObject())
    {
        result.has_cached_tokens = JsonCount(usage["input_tokens_details"],
                                             "cached_tokens", result.cached_tokens);
    }
}

// Anthropic's input_tokens leaves out what was read from or written to the
// prompt cache, so those are added back to give the prompt's whole size.
void
ReadAnthropicUsage(jt::Json& root, AssistantChatResult& result)
{
    if(!root.contains("usage") || !root["usage"].isObject())
    {
        return;
    }
    jt::Json& usage = root["usage"];
    ReadUsageCounts(usage, "input_tokens", "output_tokens", result);
    if(!result.has_usage)
    {
        return;
    }
    int cache_read           = 0;
    int cache_written        = 0;
    result.has_cached_tokens = JsonCount(usage, "cache_read_input_tokens", cache_read);
    JsonCount(usage, "cache_creation_input_tokens", cache_written);
    const int64_t prompt =
        static_cast<int64_t>(result.prompt_tokens) + cache_read + cache_written;
    result.prompt_tokens = static_cast<int>(std::min<int64_t>(prompt, INT32_MAX));
    result.cached_tokens = cache_read;
}

void
ReadOllamaUsage(jt::Json& root, AssistantChatResult& result)
{
    ReadUsageCounts(root, "prompt_eval_count", "eval_count", result);
}

// "content" is either a plain string or a list of {"text": "..."} parts.
std::string
JoinContent(jt::Json& content)
{
    if(content.isString())
    {
        return content.getString();
    }
    if(!content.isArray())
    {
        return std::string();
    }

    std::string joined;
    for(jt::Json& part : content.getArray())
    {
        if(part.isString())
        {
            joined += part.getString();
        }
        else if(part.isObject())
        {
            joined += JsonString(part, "text");
        }
    }
    return joined;
}

// Takes reasoning a model wrote inline out of its answer. Models served through
// a chat template often reply "<think>...</think>answer", and some templates
// open the tag in the prompt, so the reply starts mid-thought and only closes
// it. An unclosed tag means the reply stopped while still thinking.
std::string
StripThinkTags(const std::string& text, std::string& thinking_out)
{
    static const char* const TAGS[][2] = { { "<think>", "</think>" },
                                           { "<thinking>", "</thinking>" } };
    std::string              answer    = text;
    bool                     stripped  = false;
    for(const char* const* tag : TAGS)
    {
        const std::string open_tag  = tag[0];
        const std::string close_tag = tag[1];
        const size_t      open      = answer.find(open_tag);
        const size_t      close     = answer.find(close_tag);
        if(close != std::string::npos && (open == std::string::npos || close < open))
        {
            thinking_out += answer.substr(0, close);
            answer.erase(0, close + close_tag.size());
            stripped = true;
        }
        size_t at = answer.find(open_tag);
        while(at != std::string::npos)
        {
            const size_t end = answer.find(close_tag, at + open_tag.size());
            if(end == std::string::npos)
            {
                thinking_out += answer.substr(at + open_tag.size());
                answer.resize(at);
                stripped = true;
                break;
            }
            thinking_out +=
                answer.substr(at + open_tag.size(), end - at - open_tag.size());
            answer.erase(at, end + close_tag.size() - at);
            stripped = true;
            at       = answer.find(open_tag, at);
        }
    }
    if(!stripped)
    {
        return text;
    }
    const size_t first = answer.find_first_not_of(" \t\r\n");
    return first == std::string::npos ? std::string() : answer.substr(first);
}

// Reads the balanced {...} starting at or after "from", skipping braces that sit
// inside string literals.
bool
ExtractJsonObject(const std::string& text, size_t from, std::string& object_out,
                  size_t& end_out)
{
    const size_t open = text.find('{', from);
    if(open == std::string::npos)
    {
        return false;
    }

    int  depth     = 0;
    bool in_string = false;
    bool escaped   = false;
    for(size_t i = open; i < text.size(); ++i)
    {
        const char c = text[i];
        if(in_string)
        {
            if(escaped)
            {
                escaped = false;
            }
            else if(c == '\\')
            {
                escaped = true;
            }
            else if(c == '"')
            {
                in_string = false;
            }
            continue;
        }

        if(c == '"')
        {
            in_string = true;
        }
        else if(c == '{')
        {
            ++depth;
        }
        else if(c == '}')
        {
            --depth;
            if(depth == 0)
            {
                object_out = text.substr(open, i - open + 1);
                end_out    = i + 1;
                return true;
            }
        }
    }
    return false;
}

// Some models answer in the "harmony" format, which names tools inline instead
// of filling in tool_calls, e.g. "to=functions.get_summary {...}". A single
// reply can name several, so walk the whole string.
void
ParseHarmonyToolCalls(const std::string& content, std::vector<AssistantToolCall>& calls)
{
    const std::string marker           = "to=";
    const std::string functions_prefix = "functions.";

    size_t search = 0;
    while(calls.size() < ASSISTANT_MAX_HARMONY_CALLS)
    {
        const size_t marker_pos = content.find(marker, search);
        if(marker_pos == std::string::npos)
        {
            return;
        }

        // "to=" inside a longer word, flag or URL query ("--to=json", "goto=x",
        // "?to=abc") is the model's prose, not a call.
        const char before = (marker_pos > 0) ? content[marker_pos - 1] : ' ';
        if(std::isalnum(static_cast<unsigned char>(before)) != 0 || before == '_' ||
           before == '-' || before == '?' || before == '&')
        {
            search = marker_pos + marker.size();
            continue;
        }

        size_t start = marker_pos + marker.size();
        if(content.compare(start, functions_prefix.size(), functions_prefix) == 0)
        {
            start += functions_prefix.size();
        }

        size_t end = start;
        while(end < content.size() &&
              (std::isalnum(static_cast<unsigned char>(content[end])) != 0 ||
               content[end] == '_'))
        {
            ++end;
        }
        if(end == start)
        {
            search = marker_pos + marker.size();
            continue;
        }

        AssistantToolCall call;
        call.name      = content.substr(start, end - start);
        call.id        = "harmony_" + std::to_string(calls.size() + 1);
        call.arguments = "{}";

        // Only take an argument object that appears before the next tool name;
        // anything later belongs to that call, not this one.
        const size_t next_marker = content.find(marker, end);
        const size_t brace       = content.find('{', end);
        std::string  object;
        size_t       object_end = end;
        if(brace != std::string::npos &&
           (next_marker == std::string::npos || brace < next_marker) &&
           ExtractJsonObject(content, end, object, object_end))
        {
            call.arguments = object;
            search         = object_end;
        }
        else
        {
            search = end;
        }
        calls.push_back(call);
    }
}

// True once a round has as many tool calls as the panel will run. An endpoint
// returning hundreds would turn one reply into a long run of queries against
// the trace; the model can ask again next round.
bool
ToolCallsFull(const std::vector<AssistantToolCall>& calls)
{
    return calls.size() >= ASSISTANT_MAX_TOOL_CALLS_PER_ROUND;
}

void
WarnDroppedToolCalls(size_t dropped)
{
    if(dropped > 0)
    {
        spdlog::warn("Assistant reply carried {} more tool calls than a round runs; "
                     "using the first {}",
                     dropped, ASSISTANT_MAX_TOOL_CALLS_PER_ROUND);
    }
}

// The arguments as the JSON string the panel's tools parse, whether the endpoint
// sent a string or an object. A null stands for "no arguments".
std::string
ArgumentsText(jt::Json& arguments)
{
    if(arguments.isNull())
    {
        return "{}";
    }
    return arguments.isString() ? arguments.getString() : arguments.toString();
}

// Reads the standard tool_calls array off a Chat Completions or Ollama message.
// Ollama sends no ids, so one is made up for each call.
void
ParseToolCalls(jt::Json& message, const char* id_prefix,
               std::vector<AssistantToolCall>& calls)
{
    if(!message.contains("tool_calls") || !message["tool_calls"].isArray())
    {
        return;
    }

    std::vector<jt::Json>& nodes = message["tool_calls"].getArray();
    calls.reserve(std::min(nodes.size(), ASSISTANT_MAX_TOOL_CALLS_PER_ROUND));
    for(size_t i = 0; i < nodes.size(); ++i)
    {
        if(ToolCallsFull(calls))
        {
            WarnDroppedToolCalls(nodes.size() - i);
            break;
        }
        jt::Json& node = nodes[i];
        if(!node.isObject() || !node.contains("function") || !node["function"].isObject())
        {
            continue;
        }

        jt::Json&         function = node["function"];
        AssistantToolCall call;
        call.name = JsonString(function, "name");
        if(call.name.empty())
        {
            continue;
        }
        call.id = JsonString(node, "id");
        if(call.id.empty())
        {
            call.id = id_prefix + std::to_string(i + 1);
        }
        call.arguments = function.contains("arguments")
                             ? ArgumentsText(function["arguments"])
                             : std::string("{}");
        calls.push_back(call);
    }
}

// Pulls the provider's error message out of a response body, if it is one.
// Uncut: the client bounds it once the key has been blanked.
std::string
ErrorText(jt::Json& root)
{
    // Some gateways send "error": null beside a perfectly good reply.
    if(root.contains("error") && !root["error"].isNull())
    {
        jt::Json& error = root["error"];
        if(error.isString())
        {
            return error.getString();
        }
        const std::string message = JsonString(error, "message");
        return message.empty() ? "The endpoint returned an error." : message;
    }
    // A rejected key can come back as a bare {"message": "..."}. A successful
    // body from any of these APIs has no string "message" at its top level.
    if(!root.contains("choices"))
    {
        return JsonString(root, "message");
    }
    return std::string();
}

// A reply with neither an answer nor a tool call is an error, and says why.
void
RequireAnswer(AssistantChatResult& result)
{
    if(!result.reply.empty() || !result.tool_calls.empty())
    {
        return;
    }
    if(result.finish_reason != ASSISTANT_FINISH_LENGTH)
    {
        result.error = "The model returned an empty answer.";
    }
    else if(!result.thinking.empty())
    {
        result.error = "The model spent its whole output allowance thinking. Try "
                       "again, or lower the thinking level.";
    }
    else
    {
        result.error = "The model hit the token limit before it finished. Try again.";
    }
}

// Turns a Chat Completions body into a reply, tool calls, or an error.
// allow_tool_calls is false on the answer round, where tools were not offered:
// any "to=" in the prose there is the model's own text, not a call.
void
ParseChatCompletion(jt::Json& root, bool allow_tool_calls, AssistantChatResult& result)
{
    result.error = ErrorText(root);
    if(!result.error.empty())
    {
        return;
    }
    // Read before the choices checks. A length-limit body still carries usage,
    // and that count is worth keeping even when the reply itself is unusable.
    ReadChatUsage(root, result);

    if(!root.contains("choices") || !root["choices"].isArray() ||
       root["choices"].getArray().empty())
    {
        result.error = "The endpoint returned no choices. Check that the URL is an "
                       "OpenAI-compatible chat endpoint.";
        return;
    }

    jt::Json& choice     = root["choices"].getArray()[0];
    result.finish_reason = JsonString(choice, "finish_reason");

    if(!choice.contains("message") || !choice["message"].isObject())
    {
        result.reply = JsonString(choice, "text");
    }
    else
    {
        jt::Json& message = choice["message"];
        if(allow_tool_calls)
        {
            ParseToolCalls(message, "call_", result.tool_calls);
        }
        if(message.contains("content"))
        {
            result.reply =
                StripThinkTags(JoinContent(message["content"]), result.thinking);
        }
        // llama.cpp, vLLM, LM Studio and DeepSeek put reasoning beside the
        // answer under one of these names.
        std::string reasoning = JsonString(message, "reasoning_content");
        if(reasoning.empty())
        {
            reasoning = JsonString(message, "reasoning");
        }
        result.thinking += reasoning;

        if(allow_tool_calls && result.tool_calls.empty())
        {
            ParseHarmonyToolCalls(result.reply, result.tool_calls);
            if(!result.tool_calls.empty())
            {
                // What is left is the model's own commentary on the call it is
                // about to make, not an answer.
                result.reply.clear();
            }
        }
        // Some servers put a finished answer under "reasoning" with no
        // content. One cut off by the limit is still mid-thought, not an answer.
        if(result.reply.empty() && result.tool_calls.empty() &&
           result.finish_reason != ASSISTANT_FINISH_LENGTH)
        {
            result.reply = JsonString(message, "reasoning");
        }
    }
    RequireAnswer(result);
}

// Turns a Responses body into a reply and tool calls. The whole output list is
// kept as provider state: a reasoning model's next request must carry its
// reasoning items back beside the calls they led to.
void
ParseResponses(jt::Json& root, bool allow_tool_calls, AssistantChatResult& result)
{
    result.error = ErrorText(root);
    if(!result.error.empty())
    {
        return;
    }
    ReadResponsesUsage(root, result);
    if(!root.contains("output") || !root["output"].isArray())
    {
        result.error = "The endpoint returned no output. Check that the URL is an "
                       "OpenAI Responses endpoint.";
        return;
    }

    std::vector<jt::Json>& items   = root["output"].getArray();
    size_t                 dropped = 0;
    for(jt::Json& item : items)
    {
        if(!item.isObject())
        {
            continue;
        }
        const std::string type = JsonString(item, "type");
        if(type == "message" && item.contains("content") && item["content"].isArray())
        {
            for(jt::Json& part : item["content"].getArray())
            {
                if(part.isObject() && JsonString(part, "type") == "output_text")
                {
                    result.reply += JsonString(part, "text");
                }
            }
        }
        else if(type == "function_call" && allow_tool_calls)
        {
            if(ToolCallsFull(result.tool_calls))
            {
                ++dropped;
                continue;
            }
            AssistantToolCall call;
            call.name = JsonString(item, "name");
            call.id   = JsonString(item, "call_id");
            if(call.id.empty())
            {
                call.id = JsonString(item, "id");
            }
            call.arguments = item.contains("arguments") ? ArgumentsText(item["arguments"])
                                                        : std::string("{}");
            if(!call.name.empty() && !call.id.empty())
            {
                result.tool_calls.push_back(call);
            }
        }
        else if(type == "reasoning" && item.contains("summary") &&
                item["summary"].isArray())
        {
            for(jt::Json& part : item["summary"].getArray())
            {
                if(part.isObject())
                {
                    result.thinking += JsonString(part, "text");
                }
            }
        }
    }
    WarnDroppedToolCalls(dropped);

    result.provider_api   = AssistantApi::kOpenAiResponses;
    result.provider_state = root["output"].toString();
    const bool incomplete = JsonString(root, "status") == "incomplete";
    if(incomplete && root.contains("incomplete_details") &&
       root["incomplete_details"].isObject() &&
       JsonString(root["incomplete_details"], "reason") == "max_output_tokens")
    {
        result.finish_reason = ASSISTANT_FINISH_LENGTH;
    }
    else
    {
        result.finish_reason = result.tool_calls.empty() ? ASSISTANT_FINISH_STOP
                                                         : ASSISTANT_FINISH_TOOL_CALLS;
    }
    RequireAnswer(result);
}

// Turns an Anthropic Messages body into a reply and tool calls. The content
// blocks are kept as provider state: with thinking on, the turn that called a
// tool must go back with its signed thinking blocks unchanged.
void
ParseAnthropic(jt::Json& root, bool allow_tool_calls, AssistantChatResult& result)
{
    result.error = ErrorText(root);
    if(!result.error.empty())
    {
        return;
    }
    ReadAnthropicUsage(root, result);
    if(!root.contains("content") || !root["content"].isArray())
    {
        result.error = "The endpoint returned no content. Check that the URL is an "
                       "Anthropic Messages endpoint.";
        return;
    }

    std::vector<jt::Json>& blocks  = root["content"].getArray();
    size_t                 dropped = 0;
    for(jt::Json& block : blocks)
    {
        if(!block.isObject())
        {
            continue;
        }
        const std::string type = JsonString(block, "type");
        if(type == "text")
        {
            result.reply += JsonString(block, "text");
        }
        else if(type == "thinking")
        {
            result.thinking += JsonString(block, "thinking");
        }
        else if(type == "tool_use" && allow_tool_calls)
        {
            if(ToolCallsFull(result.tool_calls))
            {
                ++dropped;
                continue;
            }
            AssistantToolCall call;
            call.id        = JsonString(block, "id");
            call.name      = JsonString(block, "name");
            call.arguments = block.contains("input") ? ArgumentsText(block["input"])
                                                     : std::string("{}");
            if(!call.name.empty() && !call.id.empty())
            {
                result.tool_calls.push_back(call);
            }
        }
    }
    WarnDroppedToolCalls(dropped);

    result.provider_api           = AssistantApi::kAnthropic;
    result.provider_state         = root["content"].toString();
    const std::string stop_reason = JsonString(root, "stop_reason");
    if(stop_reason == "max_tokens")
    {
        result.finish_reason = ASSISTANT_FINISH_LENGTH;
    }
    else
    {
        result.finish_reason = result.tool_calls.empty() ? ASSISTANT_FINISH_STOP
                                                         : ASSISTANT_FINISH_TOOL_CALLS;
    }
    if(stop_reason == "refusal" && result.reply.empty() && result.tool_calls.empty())
    {
        result.error = "The model declined to answer.";
        return;
    }
    RequireAnswer(result);
}

// Turns an Ollama /api/chat body into a reply and tool calls.
void
ParseOllama(jt::Json& root, bool allow_tool_calls, AssistantChatResult& result)
{
    result.error = ErrorText(root);
    if(!result.error.empty())
    {
        return;
    }
    ReadOllamaUsage(root, result);
    if(!root.contains("message") || !root["message"].isObject())
    {
        result.error = "The endpoint returned no message. Check that the URL is an "
                       "Ollama server.";
        return;
    }

    jt::Json& message = root["message"];
    if(allow_tool_calls)
    {
        ParseToolCalls(message, "ollama_call_", result.tool_calls);
    }
    if(message.contains("content"))
    {
        result.reply = StripThinkTags(JoinContent(message["content"]), result.thinking);
    }
    result.thinking += JsonString(message, "thinking");
    if(JsonString(root, "done_reason") == ASSISTANT_FINISH_LENGTH)
    {
        result.finish_reason = ASSISTANT_FINISH_LENGTH;
    }
    else
    {
        result.finish_reason = result.tool_calls.empty() ? ASSISTANT_FINISH_STOP
                                                         : ASSISTANT_FINISH_TOOL_CALLS;
    }
    RequireAnswer(result);
}

// Describes a response that arrived but was not usable JSON.
std::string
ResponseError(int status, const std::string& body)
{
    if(status >= ASSISTANT_FIRST_ERROR_STATUS)
    {
        return "The endpoint returned HTTP " + std::to_string(status) + ".";
    }
    if(body.empty())
    {
        return "The endpoint returned an empty response.";
    }
    return "The endpoint did not return JSON. Check the URL.";
}

// A copy of text with the key blanked. Nothing the model reads may carry it,
// whether a script printed it, a trace recorded it, or the user typed it.
std::string
WithoutKey(const std::string& api_token, std::string text)
{
    AssistantRedactKey(api_token, text);
    return text;
}

// A tool call's arguments as a JSON object, for the APIs that take an object
// rather than a string. Arguments that are not an object go as an empty one.
jt::Json
ArgumentsObject(const std::string& api_token, const std::string& arguments)
{
    std::pair<jt::Json::Status, jt::Json> parsed =
        jt::Json::parse(WithoutKey(api_token, arguments));
    if(parsed.first == jt::Json::success && parsed.second.isObject())
    {
        return parsed.second;
    }
    jt::Json empty;
    empty.setObject();
    return empty;
}

bool
HistoryHasToolCalls(const std::vector<AssistantMessage>& messages)
{
    return std::any_of(messages.begin(), messages.end(),
                       [](const AssistantMessage& message) {
                           return !message.tool_calls.empty() || message.role == "tool";
                       });
}

// A tool transcript as plain chat, for an endpoint that would not take tools.
// The tool role and tool calls are what such a model rejects, so each call's
// prose stays an assistant message and each result becomes a user message.
// Consecutive messages of one role are joined: some endpoints refuse two user
// turns in a row, which is what a batch of tool results would otherwise be.
std::vector<AssistantMessage>
MessagesWithoutToolProtocol(const std::vector<AssistantMessage>& messages)
{
    std::vector<AssistantMessage> plain;
    for(const AssistantMessage& message : messages)
    {
        AssistantMessage next;
        if(message.role == "tool")
        {
            next.role    = "user";
            next.content = message.name.empty()
                               ? message.content
                               : "Result of " + message.name + ":\n" + message.content;
        }
        else
        {
            next.role    = message.role;
            next.content = message.content;
        }
        if(next.role == "assistant" && next.content.empty())
        {
            continue;
        }
        if(!plain.empty() && plain.back().role == next.role)
        {
            if(!plain.back().content.empty() && !next.content.empty())
            {
                plain.back().content += "\n";
            }
            plain.back().content += next.content;
            continue;
        }
        plain.push_back(std::move(next));
    }
    return plain;
}

// The messages a body is built from: the conversation, or the same folded into
// plain chat when the endpoint would not take tools.
const std::vector<AssistantMessage>&
BodyMessages(const AssistantChatRequest& request, const assistant_request_shape_t& shape,
             std::vector<AssistantMessage>& folded_out)
{
    if(!shape.omit_tools || !HistoryHasToolCalls(request.messages))
    {
        return request.messages;
    }
    folded_out = MessagesWithoutToolProtocol(request.messages);
    return folded_out;
}

// The system prompt: Responses and Anthropic take it beside the conversation,
// not in it.
std::string
SystemText(const std::vector<AssistantMessage>& messages, const std::string& api_token)
{
    std::string text;
    for(const AssistantMessage& message : messages)
    {
        if(message.role != "system" || message.content.empty())
        {
            continue;
        }
        if(!text.empty())
        {
            text += "\n\n";
        }
        text += WithoutKey(api_token, message.content);
    }
    return text;
}

// One tool as a plain function: the parts each API's tool list is built from.
struct tool_function_t
{
    std::string name;
    std::string description;
    jt::Json    parameters;
};

// The tool schema, which is built in the Chat Completions shape, taken apart
// into its functions.
std::vector<tool_function_t>
ToolFunctions(bool compute_tools)
{
    std::vector<tool_function_t> functions;
    jt::Json                     tools = BuildAssistantToolsJson(compute_tools);
    if(!tools.isArray())
    {
        return functions;
    }
    for(jt::Json& tool : tools.getArray())
    {
        if(!tool.isObject() || !tool.contains("function") || !tool["function"].isObject())
        {
            continue;
        }
        jt::Json&       function = tool["function"];
        tool_function_t entry;
        entry.name = JsonString(function, "name");
        if(entry.name.empty())
        {
            continue;
        }
        entry.description = JsonString(function, "description");
        if(function.contains("parameters") && function["parameters"].isObject())
        {
            entry.parameters = function["parameters"];
        }
        else
        {
            entry.parameters["type"] = "object";
            entry.parameters["properties"].setObject();
        }
        functions.push_back(std::move(entry));
    }
    return functions;
}

const char*
EffortName(AssistantThinking thinking)
{
    switch(thinking)
    {
        case AssistantThinking::kOff: return ASSISTANT_REASONING_EFFORT_NONE;
        case AssistantThinking::kLow: return "low";
        case AssistantThinking::kMedium: return "medium";
        case AssistantThinking::kHigh: return "high";
        default: return "";
    }
}

int
AnthropicBudget(AssistantThinking thinking)
{
    switch(thinking)
    {
        case AssistantThinking::kHigh: return ASSISTANT_ANTHROPIC_BUDGET_HIGH;
        case AssistantThinking::kMedium: return ASSISTANT_ANTHROPIC_BUDGET_MEDIUM;
        default: return ASSISTANT_ANTHROPIC_BUDGET_LOW;
    }
}

int
OutputAllowance(AssistantThinking thinking)
{
    return thinking == AssistantThinking::kHigh ? ASSISTANT_HIGH_THINKING_OUTPUT_TOKENS
                                                : ASSISTANT_MAX_COMPLETION_TOKENS;
}

/*
 * The thinking field's value at this step, or false when this step sends none.
 *
 * OpenAI takes an effort name. Anthropic takes a token budget, and thinks only
 * when given one, so Off sends nothing. Ollama takes a level name only for the
 * models that have levels and true for the rest, so a level falls back to true
 * before it is dropped. Every API's last step is nothing at all.
 */
bool
ThinkingValue(AssistantApi api, AssistantThinking thinking, uint32_t step,
              jt::Json& value_out)
{
    if(thinking == AssistantThinking::kDefault)
    {
        return false;
    }
    switch(api)
    {
        case AssistantApi::kOpenAiChat:
        case AssistantApi::kOpenAiResponses:
            if(step > 0)
            {
                return false;
            }
            value_out = EffortName(thinking);
            return true;
        case AssistantApi::kAnthropic:
            if(step > 0 || thinking == AssistantThinking::kOff)
            {
                return false;
            }
            value_out                  = jt::Json();
            value_out["type"]          = "enabled";
            value_out["budget_tokens"] = AnthropicBudget(thinking);
            return true;
        case AssistantApi::kOllama:
            if(thinking == AssistantThinking::kOff)
            {
                if(step > 0)
                {
                    return false;
                }
                value_out = false;
                return true;
            }
            if(step == 0)
            {
                value_out = EffortName(thinking);
                return true;
            }
            if(step == 1)
            {
                value_out = true;
                return true;
            }
            return false;
        default: return false;
    }
}

// --- OpenAI Chat Completions ------------------------------------------------

// One conversation message the way Chat Completions takes it. An assistant
// turn that only called tools has no prose: the spec's form for that is null,
// which strict servers insist on, where an empty string is only tolerated.
jt::Json
ChatMessageJson(const AssistantMessage& message, const std::string& api_token)
{
    jt::Json json;
    json["role"] = message.role;
    if(message.role == "assistant" && !message.tool_calls.empty() &&
       message.content.empty())
    {
        json["content"] = nullptr;
    }
    else
    {
        json["content"] = WithoutKey(api_token, message.content);
    }

    if(message.role == "tool")
    {
        json["tool_call_id"] = message.tool_call_id;
        if(!message.name.empty())
        {
            json["name"] = message.name;
        }
        return json;
    }

    for(size_t i = 0; i < message.tool_calls.size(); ++i)
    {
        const AssistantToolCall& call             = message.tool_calls[i];
        json["tool_calls"][i]["id"]               = call.id;
        json["tool_calls"][i]["type"]             = "function";
        json["tool_calls"][i]["function"]["name"] = call.name;
        json["tool_calls"][i]["function"]["arguments"] =
            call.arguments.empty() ? std::string("{}")
                                   : WithoutKey(api_token, call.arguments);
    }
    return json;
}

// temperature is deliberately absent - reasoning models reject a non-default
// one. reasoning_effort goes only when the user set a thinking level, or as
// none for a route that takes tools only that way.
std::string
BuildChatBody(const AssistantChatRequest& request, const assistant_wire_t& wire,
              const assistant_request_shape_t& shape)
{
    jt::Json body;
    // Azure names the deployment in the path, and a model beside it is ignored
    // at best and a 400 at worst, so let the path win rather than making the
    // user empty the field to match the endpoint.
    if(!wire.azure)
    {
        // A pasted model can end in a newline, which would be sent as a
        // different model name.
        body["model"] = Core::String::trim_copy(request.model);
    }
    if(!shape.omit_token_limit)
    {
        // Azure's API version predates max_completion_tokens and rejects it.
        if(wire.azure)
        {
            body["max_tokens"] = ASSISTANT_MAX_OUTPUT_TOKENS;
        }
        else
        {
            body["max_completion_tokens"] = OutputAllowance(request.thinking);
        }
    }

    std::vector<AssistantMessage>        folded;
    const std::vector<AssistantMessage>& messages = BodyMessages(request, shape, folded);
    for(size_t i = 0; i < messages.size(); ++i)
    {
        body["messages"][i] = ChatMessageJson(messages[i], request.api_token);
    }
    const bool sends_tools = AssistantSendsTools(request, wire, shape);
    if(sends_tools)
    {
        body["tools"] = BuildAssistantToolsJson(request.compute_tools);
        if(!shape.omit_tool_choice)
        {
            body["tool_choice"] = "auto";
        }
    }
    jt::Json effort;
    if(shape.without_reasoning && sends_tools)
    {
        body[ASSISTANT_REASONING_EFFORT_FIELD] = ASSISTANT_REASONING_EFFORT_NONE;
    }
    else if(ThinkingValue(wire.api, request.thinking, shape.thinking_step, effort))
    {
        body[ASSISTANT_REASONING_EFFORT_FIELD] = effort;
    }
    return body.toString();
}

// --- OpenAI Responses -------------------------------------------------------

void
PushItem(jt::Json& items, jt::Json item)
{
    items.getArray().push_back(std::move(item));
}

/*
 * An assistant turn as Responses input items.
 *
 * A turn that came from Responses goes back as the items it was returned as,
 * reasoning included, which is what lets a reasoning model carry on from the
 * calls it made. Reasoning without its encrypted content cannot be sent back
 * when nothing is stored, and a call whose id refers to reasoning that is not
 * there is refused, so such a turn goes back without its reasoning and without
 * item ids. A turn from another API goes back as its prose and calls.
 */
void
AppendResponsesAssistant(jt::Json& input, const AssistantMessage& message,
                         const std::string& api_token)
{
    if(message.provider_api == AssistantApi::kOpenAiResponses &&
       !message.provider_state.empty())
    {
        std::pair<jt::Json::Status, jt::Json> parsed =
            jt::Json::parse(message.provider_state);
        if(parsed.first == jt::Json::success && parsed.second.isArray())
        {
            std::vector<jt::Json>& items       = parsed.second.getArray();
            const auto             sealed_away = [](jt::Json& item) {
                return JsonString(item, "type") == "reasoning" &&
                       !(item.contains("encrypted_content") &&
                         item["encrypted_content"].isString());
            };
            bool lost_reasoning = false;
            for(jt::Json& item : items)
            {
                lost_reasoning |= item.isObject() && sealed_away(item);
            }
            for(jt::Json& item : items)
            {
                if(!item.isObject() || sealed_away(item))
                {
                    continue;
                }
                if(lost_reasoning)
                {
                    item.getObject().erase("id");
                }
                PushItem(input, item);
            }
            return;
        }
    }

    if(!message.content.empty())
    {
        jt::Json item;
        item["role"]    = "assistant";
        item["content"] = WithoutKey(api_token, message.content);
        PushItem(input, std::move(item));
    }
    for(const AssistantToolCall& call : message.tool_calls)
    {
        jt::Json item;
        item["type"]      = "function_call";
        item["call_id"]   = call.id;
        item["name"]      = call.name;
        item["arguments"] = call.arguments.empty()
                                ? std::string("{}")
                                : WithoutKey(api_token, call.arguments);
        PushItem(input, std::move(item));
    }
}

std::string
BuildResponsesBody(const AssistantChatRequest& request, const assistant_wire_t& wire,
                   const assistant_request_shape_t& shape)
{
    jt::Json body;
    body["model"] = Core::String::trim_copy(request.model);

    std::vector<AssistantMessage>        folded;
    const std::vector<AssistantMessage>& messages = BodyMessages(request, shape, folded);
    const std::string instructions = SystemText(messages, request.api_token);
    if(!instructions.empty())
    {
        body["instructions"] = instructions;
    }
    jt::Json input;
    input.setArray();
    for(const AssistantMessage& message : messages)
    {
        if(message.role == "user")
        {
            jt::Json item;
            item["role"]    = "user";
            item["content"] = WithoutKey(request.api_token, message.content);
            PushItem(input, std::move(item));
        }
        else if(message.role == "assistant")
        {
            AppendResponsesAssistant(input, message, request.api_token);
        }
        else if(message.role == "tool")
        {
            jt::Json item;
            item["type"]    = "function_call_output";
            item["call_id"] = message.tool_call_id;
            item["output"]  = WithoutKey(request.api_token, message.content);
            PushItem(input, std::move(item));
        }
    }
    body["input"] = input;

    if(AssistantSendsTools(request, wire, shape))
    {
        const std::vector<tool_function_t> functions =
            ToolFunctions(request.compute_tools);
        // Responses holds a function to strict schema rules unless told not
        // to, and these schemas have optional parameters.
        for(size_t i = 0; i < functions.size(); ++i)
        {
            jt::Json& tool     = body["tools"][i];
            tool["type"]       = "function";
            tool["name"]       = functions[i].name;
            tool["parameters"] = functions[i].parameters;
            tool["strict"]     = false;
            if(!functions[i].description.empty())
            {
                tool["description"] = functions[i].description;
            }
        }
        if(!functions.empty())
        {
            if(!request.enable_tools)
            {
                body["tool_choice"] = "none";
            }
            else if(!shape.omit_tool_choice)
            {
                body["tool_choice"] = "auto";
            }
        }
    }
    if(!shape.omit_token_limit)
    {
        body["max_output_tokens"] = OutputAllowance(request.thinking);
    }
    jt::Json effort;
    if(ThinkingValue(wire.api, request.thinking, shape.thinking_step, effort))
    {
        body["reasoning"]["effort"] = effort;
    }
    // Nothing is kept on OpenAI's side, so the trace data in the conversation
    // is not stored, and the reasoning comes back encrypted for the next round.
    if(!shape.omit_include)
    {
        body["store"]      = false;
        body["include"][0] = "reasoning.encrypted_content";
    }
    return body.toString();
}

// --- Anthropic Messages -----------------------------------------------------

jt::Json
TextBlock(const std::string& text)
{
    jt::Json block;
    block["type"] = "text";
    block["text"] = text;
    return block;
}

// One turn's content blocks. A turn that came from Anthropic goes back as the
// blocks it was returned as, signed thinking included; anything else is built
// from its prose and calls. Anthropic refuses an empty text block.
jt::Json
AnthropicBlocks(const AssistantMessage& message, const std::string& api_token)
{
    jt::Json blocks;
    blocks.setArray();
    if(message.role == "tool")
    {
        jt::Json result;
        result["type"]        = "tool_result";
        result["tool_use_id"] = message.tool_call_id;
        result["content"]     = WithoutKey(api_token, message.content);
        PushItem(blocks, std::move(result));
        return blocks;
    }
    if(message.role == "assistant" && message.provider_api == AssistantApi::kAnthropic &&
       !message.provider_state.empty())
    {
        std::pair<jt::Json::Status, jt::Json> parsed =
            jt::Json::parse(message.provider_state);
        if(parsed.first == jt::Json::success && parsed.second.isArray() &&
           !parsed.second.getArray().empty())
        {
            return parsed.second;
        }
    }
    if(!message.content.empty())
    {
        PushItem(blocks, TextBlock(WithoutKey(api_token, message.content)));
    }
    if(message.role == "assistant")
    {
        for(const AssistantToolCall& call : message.tool_calls)
        {
            jt::Json use;
            use["type"]  = "tool_use";
            use["id"]    = call.id;
            use["name"]  = call.name;
            use["input"] = ArgumentsObject(api_token, call.arguments);
            PushItem(blocks, std::move(use));
        }
    }
    return blocks;
}

std::string
BuildAnthropicBody(const AssistantChatRequest& request, const assistant_wire_t& wire,
                   const assistant_request_shape_t& shape)
{
    jt::Json body;
    body["model"] = Core::String::trim_copy(request.model);
    jt::Json   thinking;
    const bool thinks =
        ThinkingValue(wire.api, request.thinking, shape.thinking_step, thinking);
    int max_tokens = shape.omit_token_limit ? ASSISTANT_ANTHROPIC_FALLBACK_MAX_TOKENS
                                            : ASSISTANT_ANTHROPIC_MAX_TOKENS;
    if(thinks)
    {
        max_tokens += AnthropicBudget(request.thinking);
        body["thinking"] = thinking;
    }
    body["max_tokens"] = max_tokens;

    std::vector<AssistantMessage>        folded;
    const std::vector<AssistantMessage>& messages = BodyMessages(request, shape, folded);
    // The system prompt and tool list are the same every round, so marking
    // them lets Anthropic read them from its cache instead of again.
    const std::string system = SystemText(messages, request.api_token);
    if(!system.empty() && shape.omit_cache)
    {
        body["system"] = system;
    }
    else if(!system.empty())
    {
        jt::Json block                 = TextBlock(system);
        block["cache_control"]["type"] = "ephemeral";
        body["system"][0]              = block;
    }

    // Tool results ride in a user turn, and the turns must alternate, so
    // neighbouring turns of one role are joined, results ahead of any text.
    // The conversation must also open with the user.
    std::vector<std::pair<std::string, jt::Json>> turns;
    for(const AssistantMessage& message : messages)
    {
        if(message.role == "system")
        {
            continue;
        }
        const std::string role   = message.role == "assistant" ? "assistant" : "user";
        jt::Json          blocks = AnthropicBlocks(message, request.api_token);
        if(blocks.getArray().empty() || (turns.empty() && role == "assistant"))
        {
            continue;
        }
        if(!turns.empty() && turns.back().first == role)
        {
            std::vector<jt::Json>& joined = turns.back().second.getArray();
            for(jt::Json& block : blocks.getArray())
            {
                joined.push_back(std::move(block));
            }
            continue;
        }
        turns.emplace_back(role, std::move(blocks));
    }
    for(size_t i = 0; i < turns.size(); ++i)
    {
        body["messages"][i]["role"]    = turns[i].first;
        body["messages"][i]["content"] = turns[i].second;
    }

    if(AssistantSendsTools(request, wire, shape))
    {
        const std::vector<tool_function_t> functions =
            ToolFunctions(request.compute_tools);
        for(size_t i = 0; i < functions.size(); ++i)
        {
            jt::Json& tool       = body["tools"][i];
            tool["name"]         = functions[i].name;
            tool["input_schema"] = functions[i].parameters;
            if(!functions[i].description.empty())
            {
                tool["description"] = functions[i].description;
            }
            if(!shape.omit_cache && i + 1 == functions.size())
            {
                tool["cache_control"]["type"] = "ephemeral";
            }
        }
        // The write-up round still needs the tool list beside a history of
        // tool calls; none keeps the model from calling one.
        if(!functions.empty() && !request.enable_tools)
        {
            body["tool_choice"]["type"] = "none";
        }
    }
    return body.toString();
}

// --- Ollama -----------------------------------------------------------------

std::string
BuildOllamaBody(const AssistantChatRequest& request, const assistant_wire_t& wire,
                const assistant_request_shape_t& shape)
{
    jt::Json body;
    body["model"]  = Core::String::trim_copy(request.model);
    body["stream"] = false;

    std::vector<AssistantMessage>        folded;
    const std::vector<AssistantMessage>& messages = BodyMessages(request, shape, folded);
    for(size_t i = 0; i < messages.size(); ++i)
    {
        const AssistantMessage& message = messages[i];
        jt::Json&               json    = body["messages"][i];
        json["role"]                    = message.role;
        json["content"]                 = WithoutKey(request.api_token, message.content);
        if(message.role == "tool" && !message.name.empty())
        {
            json["tool_name"] = message.name;
        }
        for(size_t c = 0; c < message.tool_calls.size(); ++c)
        {
            const AssistantToolCall& call             = message.tool_calls[c];
            json["tool_calls"][c]["function"]["name"] = call.name;
            json["tool_calls"][c]["function"]["arguments"] =
                ArgumentsObject(request.api_token, call.arguments);
        }
    }
    if(AssistantSendsTools(request, wire, shape))
    {
        body["tools"] = BuildAssistantToolsJson(request.compute_tools);
    }
    jt::Json think;
    if(ThinkingValue(wire.api, request.thinking, shape.thinking_step, think))
    {
        body["think"] = think;
    }
    body["options"]["num_ctx"] = request.context_window > 0
                                     ? request.context_window
                                     : ASSISTANT_DEFAULT_OLLAMA_CONTEXT_WINDOW;
    if(!shape.omit_token_limit)
    {
        body["options"]["num_predict"] = request.thinking == AssistantThinking::kHigh
                                             ? ASSISTANT_OLLAMA_HIGH_PREDICT
                                             : ASSISTANT_OLLAMA_PREDICT;
    }
    return body.toString();
}

// --- Refusals ---------------------------------------------------------------

// The start of an error body, lower-cased, which is where a refusal names what
// it will not accept.
std::string
ErrorHead(const std::string& body)
{
    return Core::String::to_lower_copy(body.substr(0, ASSISTANT_ERROR_SCAN_BYTES));
}

bool
HeadHas(const std::string& head, const char* needle)
{
    return head.find(needle) != std::string::npos;
}

// Every API spells its thinking field differently, and xAI writes it in camel
// case, so the shared stems are searched for.
bool
NamesThinking(const std::string& head)
{
    return HeadHas(head, "reasoning") || HeadHas(head, "think") ||
           HeadHas(head, "effort") || HeadHas(head, "budget_tokens");
}

// The token cap's field name in this API's body.
const char*
TokenLimitField(const assistant_wire_t& wire)
{
    switch(wire.api)
    {
        case AssistantApi::kOpenAiResponses: return "max_output_tokens";
        case AssistantApi::kAnthropic: return "max_tokens";
        case AssistantApi::kOllama: return "num_predict";
        default: return wire.azure ? "max_tokens" : "max_completion_tokens";
    }
}

// Whether the body sends tool_choice, which Ollama never does.
bool
SendsToolChoice(const AssistantChatRequest& request, const assistant_wire_t& wire,
                const assistant_request_shape_t& shape)
{
    if(!AssistantSendsTools(request, wire, shape))
    {
        return false;
    }
    switch(wire.api)
    {
        case AssistantApi::kOpenAiChat: return !shape.omit_tool_choice;
        case AssistantApi::kOpenAiResponses:
            return !request.enable_tools || !shape.omit_tool_choice;
        case AssistantApi::kAnthropic: return !request.enable_tools;
        default: return false;
    }
}

}  // namespace

const char*
AssistantApiId(AssistantApi api)
{
    switch(api)
    {
        case AssistantApi::kOpenAiChat: return "openai_chat";
        case AssistantApi::kOpenAiResponses: return "openai_responses";
        case AssistantApi::kAnthropic: return "anthropic";
        case AssistantApi::kOllama: return "ollama";
        default: return "auto";
    }
}

AssistantApi
AssistantApiFromId(const std::string& id)
{
    for(AssistantApi api : { AssistantApi::kOpenAiChat, AssistantApi::kOpenAiResponses,
                             AssistantApi::kAnthropic, AssistantApi::kOllama })
    {
        if(id == AssistantApiId(api))
        {
            return api;
        }
    }
    return AssistantApi::kAuto;
}

const char*
AssistantThinkingId(AssistantThinking thinking)
{
    switch(thinking)
    {
        case AssistantThinking::kOff: return "off";
        case AssistantThinking::kLow: return "low";
        case AssistantThinking::kMedium: return "medium";
        case AssistantThinking::kHigh: return "high";
        default: return "default";
    }
}

AssistantThinking
AssistantThinkingFromId(const std::string& id)
{
    for(AssistantThinking thinking :
        { AssistantThinking::kOff, AssistantThinking::kLow, AssistantThinking::kMedium,
          AssistantThinking::kHigh })
    {
        if(id == AssistantThinkingId(thinking))
        {
            return thinking;
        }
    }
    return AssistantThinking::kDefault;
}

std::string
AssistantBuildRequestBody(const AssistantChatRequest&      request,
                          const assistant_wire_t&          wire,
                          const assistant_request_shape_t& shape)
{
    switch(wire.api)
    {
        case AssistantApi::kOpenAiResponses:
            return BuildResponsesBody(request, wire, shape);
        case AssistantApi::kAnthropic: return BuildAnthropicBody(request, wire, shape);
        case AssistantApi::kOllama: return BuildOllamaBody(request, wire, shape);
        default: return BuildChatBody(request, wire, shape);
    }
}

bool
AssistantSendsThinking(const AssistantChatRequest& request, const assistant_wire_t& wire,
                       const assistant_request_shape_t& shape)
{
    jt::Json unused;
    return ThinkingValue(wire.api, request.thinking, shape.thinking_step, unused);
}

bool
AssistantSendsTools(const AssistantChatRequest& request, const assistant_wire_t& wire,
                    const assistant_request_shape_t& shape)
{
    if(shape.omit_tools)
    {
        return false;
    }
    if(request.enable_tools)
    {
        return true;
    }
    const bool history_needs_tools = wire.api == AssistantApi::kOpenAiResponses ||
                                     wire.api == AssistantApi::kAnthropic;
    return history_needs_tools && HistoryHasToolCalls(request.messages);
}

void
AssistantInterpretBody(AssistantApi api, int status, const std::string& body,
                       bool allow_tool_calls, AssistantChatResult& result)
{
    std::pair<jt::Json::Status, jt::Json> parsed = jt::Json::parse(body);
    if(parsed.first != jt::Json::success)
    {
        result.error = ResponseError(status, body);
        spdlog::warn("Assistant response was not JSON (HTTP {}, {} bytes)", status,
                     body.size());
        return;
    }

    jt::Json& root = parsed.second;
    switch(api)
    {
        case AssistantApi::kOpenAiResponses:
            ParseResponses(root, allow_tool_calls, result);
            break;
        case AssistantApi::kAnthropic:
            ParseAnthropic(root, allow_tool_calls, result);
            break;
        case AssistantApi::kOllama: ParseOllama(root, allow_tool_calls, result); break;
        default: ParseChatCompletion(root, allow_tool_calls, result); break;
    }
    // Lead with the status so a throttle, a bad key and a wrong URL do not
    // read alike, then the provider's own words if it sent any.
    if(!result.error.empty() && status >= ASSISTANT_FIRST_ERROR_STATUS)
    {
        const std::string detail = ErrorText(root);
        result.error = "The endpoint returned HTTP " + std::to_string(status) +
                       (detail.empty() ? std::string(".") : ": " + detail);
    }
}

bool
AssistantAdvanceShape(const AssistantChatRequest& request, const assistant_wire_t& wire,
                      int status, const std::string& body,
                      assistant_request_shape_t& shape)
{
    const bool refusal = status == ASSISTANT_HTTP_BAD_REQUEST ||
                         status == ASSISTANT_HTTP_NOT_FOUND ||
                         status == ASSISTANT_HTTP_UNPROCESSABLE;
    if(!refusal && status < ASSISTANT_FIRST_SERVER_ERROR)
    {
        return false;
    }
    const std::string head          = ErrorHead(body);
    const bool        thinking_sent = AssistantSendsThinking(request, wire, shape);
    const bool        tools_sent    = AssistantSendsTools(request, wire, shape);

    if(refusal)
    {
        if(thinking_sent && NamesThinking(head))
        {
            ++shape.thinking_step;
            return true;
        }
        if(!shape.omit_token_limit && HeadHas(head, TokenLimitField(wire)))
        {
            // Anthropic's cap grows with the thinking budget, so the budget is
            // what pushed it past the model's limit.
            if(wire.api == AssistantApi::kAnthropic && thinking_sent)
            {
                ++shape.thinking_step;
            }
            else
            {
                shape.omit_token_limit = true;
            }
            return true;
        }
        if(wire.api == AssistantApi::kOpenAiResponses && !shape.omit_include &&
           (HeadHas(head, "include") || HeadHas(head, "encrypted") ||
            HeadHas(head, "store")))
        {
            shape.omit_include = true;
            return true;
        }
        if(wire.api == AssistantApi::kAnthropic && !shape.omit_cache &&
           HeadHas(head, "cache_control"))
        {
            shape.omit_cache = true;
            return true;
        }
        if(SendsToolChoice(request, wire, shape) && HeadHas(head, "tool_choice"))
        {
            // On the write-up round tool_choice is what keeps the model from
            // calling the tools that ride along for the history, so it cannot
            // go alone: the history is folded instead.
            if(request.enable_tools)
            {
                shape.omit_tool_choice = true;
            }
            else
            {
                shape.omit_tools = true;
            }
            return true;
        }
    }
    if(tools_sent && (HeadHas(head, "tool") || HeadHas(head, "function call")))
    {
        shape.omit_tools = true;
        return true;
    }
    if(refusal && status != ASSISTANT_HTTP_NOT_FOUND && thinking_sent)
    {
        ++shape.thinking_step;
        return true;
    }
    return false;
}

bool
AssistantRefusesToolsBesideReasoning(const std::string& body)
{
    const std::string head = ErrorHead(body);
    return HeadHas(head, ASSISTANT_REASONING_EFFORT_FIELD) && HeadHas(head, "tool") &&
           HeadHas(head, "supported");
}

std::string
AssistantShapeNotice(const AssistantChatRequest& request, const assistant_wire_t& wire,
                     const assistant_request_shape_t& first,
                     const assistant_request_shape_t& last)
{
    std::string notice;
    if(AssistantSendsThinking(request, wire, first) &&
       !AssistantSendsThinking(request, wire, last))
    {
        notice = ASSISTANT_THINKING_NOTICE;
    }
    if(request.enable_tools && AssistantSendsTools(request, wire, first) &&
       last.omit_tools)
    {
        if(!notice.empty())
        {
            notice += " ";
        }
        notice += ASSISTANT_TOOLS_NOTICE;
    }
    return notice;
}

}  // namespace View
}  // namespace RocProfVis
