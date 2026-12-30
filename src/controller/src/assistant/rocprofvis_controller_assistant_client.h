// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "json.h"

#include <condition_variable>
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
namespace Controller
{

struct assistant_model_catalog_request_t;

// One function call the model asked for. Arguments arrive as a JSON string.
struct AssistantToolCall
{
    std::string id;
    std::string name;
    std::string arguments;
};

// One entry of the conversation, in the shape the chat API expects.
struct AssistantMessage
{
    std::string                    role;
    std::string                    content;
    std::string                    name;          // tool replies only
    std::string                    tool_call_id;  // tool replies only
    std::vector<AssistantToolCall> tool_calls;    // assistant messages only
};

// One request to the chat endpoint.
struct AssistantChatRequest
{
    std::string                   endpoint_url;
    std::string                   model;
    std::string                   api_token;
    std::vector<AssistantMessage> messages;
    // False on the round that writes the answer, which goes out without the
    // tool schema.
    bool enable_tools = true;
    // The schema that goes with enable_tools. Carried here so the client sends
    // tools without knowing anything about traces or who runs them.
    jt::Json tools;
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
    // Set when the body carried a usage object. Endpoints that omit it leave
    // this false, and a front end can show only the estimate of the context.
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

// What an endpoint does with the model name, which the shape of its URL settles.
enum class AssistantModelUse : uint8_t
{
    // Goes in the request body, as a stock OpenAI endpoint takes it. Required.
    kModelName,
    // Becomes the deployment in an Azure path that does not contain
    // /deployments/<id> or /engines/<id> yet. Required.
    kDeploymentId,
    // Not read, because the path already names a deployment.
    kNotRead
};

AssistantModelUse
AssistantUrlModelUse(const std::string& url);

// The deployment id an Azure path already names, the segment after the first
// /deployments/ or /engines/, or empty when the path does not name one.
std::string AssistantNamedDeployment(const std::string& url);

// Overwrites the whole buffer of a copy of the key before it is emptied or
// freed, so the bytes do not sit in released memory.
void AssistantWipeSecret(std::string& text);

// Blanks every copy of the key in text, in the trimmed form it is sent in.
// A key too short to tell from ordinary words is left alone.
void AssistantRedactKey(const std::string& api_token, std::string& text);

/**
 * @brief One POST to an OpenAI chat-completions endpoint, which the caller can
 * abandon.
 *
 * The endpoint shape is inferred from the URL. A stock OpenAI base just gets
 * /chat/completions appended, names the model in the body, and sends the key as
 * Authorization: Bearer. An Azure-style base - Azure OpenAI itself, or an
 * API-management gateway in front of it - additionally takes the deployment
 * from the model name into the path when the path does not already name one,
 * and sends the key as Ocp-Apim-Subscription-Key. TLS is in-process through
 * cpp-httplib so the GUI never shells out to curl.
 *
 * Send() blocks on a worker thread until the endpoint answers, which is minutes
 * if the server is wedged. Cancel() closes the socket out from under it, so a
 * turn can walk away from a request - on quit, or when the user stops it -
 * instead of waiting out the read timeout.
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
 */
class AssistantChatCall
{
public:
    // Posts the conversation and blocks until the endpoint answers.
    AssistantChatResult Send(const AssistantChatRequest& request);

    // Aborts the request in flight, if any, and returns once it has let go of its
    // connection. Safe to call from another thread. Can block until a connect in
    // progress gives up - DNS, the TCP connect and the TLS handshake - so do not
    // call it from a thread that must not stall.
    void Cancel();

private:
    // Publishes the live socket for Cancel(), or refuses if already cancelled.
    bool Adopt(httplib::Client* client);

    // Withdraws the socket before it goes out of scope.
    void Release();

    // True once Cancel() has been called.
    bool Cancelled() const;

    mutable std::mutex      m_mutex;
    std::condition_variable m_released;
    httplib::Client*        m_client    = nullptr;
    bool                    m_cancelled = false;
};

/**
 * @brief The models an endpoint lists, looked up on a worker thread so the UI
 * never waits on the network.
 *
 * An OpenAI-compatible server lists its models beside the chat route, at
 * {base}/models. An Azure-style URL usually points at a gateway in front of
 * the deployments, and a gateway lists the names they take at the host's
 * /v1/models. The key goes only where the chat request would send it, in the
 * same header, and redirects are refused for the same reason. A host that
 * lists nothing leaves the list empty; nothing about chat depends on it.
 */
class AssistantModelCatalog
{
public:
    AssistantModelCatalog() = default;
    ~AssistantModelCatalog();
    AssistantModelCatalog(const AssistantModelCatalog&)            = delete;
    AssistantModelCatalog& operator=(const AssistantModelCatalog&) = delete;

    // Looks the endpoint up. A lookup already running for the same URL and key
    // is left to finish; one for anything else is abandoned.
    void Request(const std::string& endpoint_url, const std::string& api_token);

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

}  // namespace Controller
}  // namespace RocProfVis
