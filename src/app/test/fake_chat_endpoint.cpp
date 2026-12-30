// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "fake_chat_endpoint.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// Vendored single-header library; it does not compile clean at /W4.
#ifdef _MSC_VER
#    pragma warning(push)
#    pragma warning(disable : 4100 4127 4244 4267 4456 4458 4996)
#endif
#include "httplib.h"
#ifdef _MSC_VER
#    pragma warning(pop)
#endif

#include "json.h"

namespace RocProfVis
{
namespace View
{

namespace
{

constexpr const char* JSON_CONTENT_TYPE = "application/json";
constexpr const char* LOOPBACK_HOST     = "127.0.0.1";
// Reported with every answer, so the panel has token counts to keep.
constexpr int USAGE_PROMPT_TOKENS     = 100;
constexpr int USAGE_COMPLETION_TOKENS = 20;

}  // namespace

struct FakeChatEndpoint::Impl
{
    httplib::Server         server;
    std::thread             thread;
    int                     port = -1;
    mutable std::mutex      mutex;
    std::condition_variable released;
    bool                    held = false;
    std::string             reply;
    // Name and arguments.
    std::deque<std::pair<std::string, std::string>> tool_calls;
    std::vector<std::string>                        requests;
};

FakeChatEndpoint::FakeChatEndpoint()
: m_impl(std::make_unique<Impl>())
{
    Impl* impl = m_impl.get();
    impl->server.Post("/v1/chat/completions", [impl](const httplib::Request& request,
                                                     httplib::Response&      response) {
        jt::Json body;
        body["object"]                        = "chat.completion";
        body["choices"][0]["index"]           = 0;
        body["choices"][0]["message"]["role"] = "assistant";
        body["usage"]["prompt_tokens"]        = USAGE_PROMPT_TOKENS;
        body["usage"]["completion_tokens"]    = USAGE_COMPLETION_TOKENS;
        {
            std::unique_lock<std::mutex> lock(impl->mutex);
            impl->requests.push_back(request.body);
            impl->released.wait(lock, [impl]() { return !impl->held; });
            if(impl->tool_calls.empty())
            {
                body["choices"][0]["message"]["content"] = impl->reply;
                body["choices"][0]["finish_reason"]      = "stop";
            }
            else
            {
                jt::Json& call = body["choices"][0]["message"]["tool_calls"][0];
                call["id"]     = "call_" + std::to_string(impl->requests.size());
                call["type"]   = "function";
                call["function"]["name"]            = impl->tool_calls.front().first;
                call["function"]["arguments"]       = impl->tool_calls.front().second;
                body["choices"][0]["finish_reason"] = "tool_calls";
                impl->tool_calls.pop_front();
            }
        }
        response.set_content(body.toString(), JSON_CONTENT_TYPE);
    });
    impl->server.Get(
        "/v1/models", [](const httplib::Request&, httplib::Response& response) {
            response.set_content(R"({"data":[{"id":"fake-model"}]})", JSON_CONTENT_TYPE);
        });
    impl->port = impl->server.bind_to_any_port(LOOPBACK_HOST);
    if(impl->port > 0)
    {
        impl->thread = std::thread([impl]() { impl->server.listen_after_bind(); });
        impl->server.wait_until_ready();
    }
}

FakeChatEndpoint::~FakeChatEndpoint()
{
    Hold(false);
    if(m_impl->thread.joinable())
    {
        m_impl->server.stop();
        m_impl->thread.join();
    }
}

bool
FakeChatEndpoint::IsRunning() const
{
    return m_impl->thread.joinable();
}

std::string
FakeChatEndpoint::Url() const
{
    return std::string("http://") + LOOPBACK_HOST + ":" + std::to_string(m_impl->port);
}

void
FakeChatEndpoint::SetReply(const std::string& reply)
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->reply = reply;
}

void
FakeChatEndpoint::QueueToolCall(const std::string& name, const std::string& arguments)
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->tool_calls.emplace_back(name, arguments);
}

void
FakeChatEndpoint::Hold(bool held)
{
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        m_impl->held = held;
    }
    m_impl->released.notify_all();
}

int
FakeChatEndpoint::RequestCount() const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return static_cast<int>(m_impl->requests.size());
}

std::string
FakeChatEndpoint::RequestBody(int index) const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    const size_t                at = static_cast<size_t>(index);
    return index >= 0 && at < m_impl->requests.size() ? m_impl->requests[at]
                                                      : std::string();
}

}  // namespace View
}  // namespace RocProfVis
