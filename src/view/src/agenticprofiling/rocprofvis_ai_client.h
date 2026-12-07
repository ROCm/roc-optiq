// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace httplib
{
class Client;
}  // namespace httplib

namespace RocProfVis
{
namespace View
{

struct assistant_model_catalog_request_t;

// The request format an endpoint speaks. kAuto picks one from the URL each time
// a request is sent; every other value is the user's choice and is kept.
enum class AssistantApi : uint32_t
{
    kAuto,
    // POST /chat/completions: OpenAI, Azure OpenAI and its gateways, xAI,
    // llama.cpp, LM Studio, vLLM, OpenRouter, and Ollama's /v1.
    kOpenAiChat,
    // POST /responses: OpenAI's own API, the one its reasoning models call
    // tools through.
    kOpenAiResponses,
    // POST /v1/messages: Anthropic's Claude API.
    kAnthropic,
    // POST /api/chat: Ollama's native API, the one that can set the context
    // window.
    kOllama,
};

// How much a model reasons before it answers. kDefault sends nothing, so each
// model keeps its own default. The others go out in the form the endpoint's
// API takes, and are dropped for a model that refuses them.
enum class AssistantThinking : uint32_t
{
    kDefault,
    kOff,
    kLow,
    kMedium,
    kHigh,
};

// The context window asked of an Ollama server when the endpoint sets none.
// Ollama's own default is smaller than the prompt and tool list together, and
// it drops what does not fit without saying so.
constexpr int32_t ASSISTANT_DEFAULT_OLLAMA_CONTEXT_WINDOW = 32768;

// The names saved in the settings file, and back. An unknown name reads as
// kAuto or kDefault.
const char*       AssistantApiId(AssistantApi api);
AssistantApi      AssistantApiFromId(const std::string& id);
const char*       AssistantThinkingId(AssistantThinking thinking);
AssistantThinking AssistantThinkingFromId(const std::string& id);

// The API a request to this URL goes out in: api itself, unless it is kAuto.
// Then api.anthropic.com is Anthropic, api.openai.com is Responses, an Ollama
// server - port 11434 on this machine, or a path under /api - is Ollama, and
// anything else is Chat Completions, which is what most servers speak.
AssistantApi AssistantResolveApi(AssistantApi api, const std::string& url);

// One function call the model asked for. Arguments arrive as a JSON string.
struct AssistantToolCall
{
    std::string id;
    std::string name;
    std::string arguments;
};

// One entry of the conversation, kept in a form every API can be sent.
struct AssistantMessage
{
    std::string                    role;
    std::string                    content;
    std::string                    name;          // tool replies only
    std::string                    tool_call_id;  // tool replies only
    std::vector<AssistantToolCall> tool_calls;    // assistant messages only
    // Assistant messages only: the reply as the endpoint returned it, for an
    // API that must get it back verbatim - Claude's signed thinking blocks,
    // OpenAI's encrypted reasoning items. Sent only to the API that made it.
    AssistantApi provider_api = AssistantApi::kAuto;
    std::string  provider_state;
};

// One request to the chat endpoint.
struct AssistantChatRequest
{
    std::string                   endpoint_url;
    std::string                   model;
    std::string                   api_token;
    std::vector<AssistantMessage> messages;
    AssistantApi                  api      = AssistantApi::kAuto;
    AssistantThinking             thinking = AssistantThinking::kDefault;
    // Ollama only, in tokens. Zero asks for
    // ASSISTANT_DEFAULT_OLLAMA_CONTEXT_WINDOW.
    int32_t context_window = 0;
    // False on the round that writes the answer, which goes out without the
    // tool schema.
    bool enable_tools = true;
    // Which of the two disjoint tool sets to send. Carried here so the client
    // chooses a schema without knowing anything about traces.
    bool compute_tools = false;
};

// What came back, or why nothing did. A call that was cancelled says neither,
// with ok false and no error: whoever cancelled it discards the result unread.
struct AssistantChatResult
{
    bool                           ok = false;
    std::string                    reply;
    std::string                    error;
    std::string                    finish_reason;
    std::vector<AssistantToolCall> tool_calls;
    // The reply as the endpoint returned it, to keep on the assistant message.
    AssistantApi provider_api = AssistantApi::kAuto;
    std::string  provider_state;
    // What the model reasoned before answering, when the endpoint returned it.
    // For the log only: it is not the answer.
    std::string thinking;
    // Something the user chose that the endpoint refused and the request went
    // without, such as the thinking level. Empty when nothing was dropped.
    std::string notice;
    // Set when the body carried a usage object. Endpoints that omit it leave
    // this false, and the panel shows only its own estimate of the context.
    bool has_usage         = false;
    int  prompt_tokens     = 0;
    int  completion_tokens = 0;
    bool has_cached_tokens = false;
    int  cached_tokens     = 0;
};

// Lower-cased "scheme://host[:port]" of an endpoint URL, or empty when it has
// no scheme separator. What a stored key is bound to.
std::string AssistantUrlOrigin(const std::string& url);

// True when the URL is plain http to a host that is not loopback, i.e. the
// conversation would cross the network unencrypted.
bool AssistantUrlIsCleartext(const std::string& url);

// True when a chat request needs a model name. A stock OpenAI URL puts the
// name in the body. An Azure base whose path does not already contain
// /deployments/<id> or /engines/<id> copies the name into the path. A path
// that already names a deployment does not read the name.
bool AssistantUrlNeedsModel(const std::string& url);

// The deployment id an Azure path already names, the segment after the first
// /deployments/ or /engines/, or empty when the path does not name one.
std::string AssistantNamedDeployment(const std::string& url);

// The header pill's label: the model name, trimmed, or the deployment id the
// URL already names when the name is blank. Empty when neither is set.
std::string AssistantModelCaption(const std::string& url, const std::string& model);

// Why a blank model name cannot start a turn, or empty when it can.
// models_listed is true when that endpoint's names are in the header's model
// editor, so the OpenAI sentence says to pick one from the list. An Azure base
// that still needs a deployment id keeps the deployment sentence instead.
std::string AssistantBlankModelReason(const std::string& url, const std::string& model,
                                      bool models_listed);

// Overwrites the whole buffer of a copy of the key before it is emptied or
// freed, so the bytes do not sit in released memory.
void AssistantWipeSecret(std::string& text);

// Blanks every copy of the key in text, in the trimmed form it is sent in.
// A key too short to tell from ordinary words is left alone.
void AssistantRedactKey(const std::string& api_token, std::string& text);

/**
 * @brief One POST to a chat endpoint, in whichever API it speaks, which the
 * caller can abandon.
 *
 * The request's api picks the format: OpenAI Chat Completions, OpenAI
 * Responses, Anthropic Messages, or Ollama; kAuto picks one from the URL. A
 * stock OpenAI base gets /chat/completions or /responses appended and sends the
 * key as Authorization: Bearer. An Azure-style base - Azure OpenAI itself, or
 * an API-management gateway in front of it - additionally takes the deployment
 * from the model name into the path when the path does not already name one,
 * and sends the key as Ocp-Apim-Subscription-Key. Anthropic gets /v1/messages
 * and the key as x-api-key; Ollama gets /api/chat. TLS is in-process through
 * cpp-httplib so the GUI never shells out to curl.
 *
 * Send() blocks on a worker thread until the endpoint answers, which is minutes
 * if the server is wedged. Cancel() closes the socket out from under it, so the
 * panel can walk away from a request - on quit, or when the user clears the
 * conversation - instead of waiting out the read timeout.
 *
 * A throttle (429), a gateway failure (502, 503, 504) or a request whose write
 * failed straight away is tried once more after a short wait, which Cancel()
 * also cuts short. A peer that resets the connection while the request is
 * still being written fails the request rather than raising SIGPIPE.
 *
 * A route that refuses function tools beside the reasoning effort it applies by
 * default is asked once more with reasoning_effort set to none. Once that
 * works, the route and model send it from the first try for the rest of the
 * session.
 *
 * Any other refusal of an optional part - the thinking setting, the token cap,
 * tool_choice, and the tools when the error names them - is sent again without
 * it, one part at a time (AssistantAdvanceShape). The shape that answered is
 * kept for the route and model, apart from dropped tools, which are offered
 * again next round. The result's notice says what the user chose and did not
 * get.
 */
class AssistantChatCall
{
public:
    // Posts the conversation and blocks until the endpoint answers.
    AssistantChatResult Send(const AssistantChatRequest& request);

    // Aborts the request in flight, if any. Safe to call from another thread.
    // Can block until a connect in progress gives up - DNS, the TCP connect and
    // the TLS handshake - so do not call it from a thread that must not stall.
    void Cancel();

private:
    // Publishes the live socket for Cancel(), or refuses if already cancelled.
    bool Adopt(httplib::Client* client);

    // Withdraws the socket before it goes out of scope.
    void Release();

    // True once Cancel() has been called.
    bool Cancelled() const;

    mutable std::mutex m_mutex;
    httplib::Client*   m_client    = nullptr;
    bool               m_cancelled = false;
};

/**
 * @brief The models an endpoint lists, looked up on a worker thread so the UI
 * never waits on the network.
 *
 * An OpenAI-compatible server lists its models beside the chat route, at
 * {base}/models. An Azure-style URL usually points at a gateway in front of
 * the deployments, and a gateway lists the names they take at the host's
 * /v1/models. Anthropic lists them at /v1/models and Ollama at /api/tags. The
 * key goes only where the chat request would send it, in the same header, and
 * redirects are refused for the same reason. A host that lists nothing leaves
 * the list empty; nothing about chat depends on it.
 */
class AssistantModelCatalog
{
public:
    AssistantModelCatalog() = default;
    ~AssistantModelCatalog();
    AssistantModelCatalog(const AssistantModelCatalog&)            = delete;
    AssistantModelCatalog& operator=(const AssistantModelCatalog&) = delete;

    // Looks the endpoint up in the API it speaks. A lookup already running for
    // the same URL, key, and API is left to finish; one for anything else is
    // abandoned.
    void Request(const std::string& endpoint_url, const std::string& api_token,
                 AssistantApi api = AssistantApi::kAuto);

    // Collects a finished lookup. Returns true while one is still running, so
    // the caller can keep frames coming until the list lands.
    bool Poll();

    // The names the last finished lookup found, sorted, and the URL it asked.
    // A list belongs to that URL and should not be offered for another.
    const std::vector<std::string>& Models() const;
    const std::string&              Url() const;

    // Changes whenever Models() or Url() does, so a caller can keep what it
    // derives from the list until then.
    uint64_t Revision() const;

private:
    std::shared_ptr<assistant_model_catalog_request_t> m_request;
    std::future<std::vector<std::string>>              m_lookup;
    std::string                                        m_lookup_url;
    size_t                                             m_lookup_key_hash = 0;
    AssistantApi                                       m_lookup_api = AssistantApi::kAuto;
    // Replaced lookups, kept until their workers return so no destructor
    // blocks the frame that replaced them.
    std::vector<std::future<std::vector<std::string>>> m_abandoned;
    // Socket shutdown runs away from the UI thread; cpp-httplib may hold its
    // socket mutex while DNS or connect is in progress.
    std::vector<std::future<void>> m_stops;

    std::vector<std::string> m_models;
    std::string              m_url;
    uint64_t                 m_revision = 0;
};

// True when two endpoint URLs send credentials to the same scheme, host, and
// port. Paths and query strings do not change credential ownership.
bool
AssistantEndpointsShareOrigin(const std::string& first, const std::string& second);

}  // namespace View
}  // namespace RocProfVis
