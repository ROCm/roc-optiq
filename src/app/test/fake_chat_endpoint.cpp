// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "fake_chat_endpoint.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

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
    httplib::Server    server;
    std::thread        thread;
    int                port = -1;
    mutable std::mutex mutex;
    std::string        reply;
    std::atomic<int>   requests{ 0 };
};

FakeChatEndpoint::FakeChatEndpoint()
: m_impl(std::make_unique<Impl>())
{
    Impl* impl = m_impl.get();
    impl->server.Post("/v1/chat/completions",
                      [impl](const httplib::Request&, httplib::Response& response) {
                          ++impl->requests;
                          std::string reply;
                          {
                              std::lock_guard<std::mutex> lock(impl->mutex);
                              reply = impl->reply;
                          }
                          jt::Json body;
                          body["object"]                           = "chat.completion";
                          body["choices"][0]["index"]              = 0;
                          body["choices"][0]["message"]["role"]    = "assistant";
                          body["choices"][0]["message"]["content"] = reply;
                          body["choices"][0]["finish_reason"]      = "stop";
                          body["usage"]["prompt_tokens"]           = USAGE_PROMPT_TOKENS;
                          body["usage"]["completion_tokens"] = USAGE_COMPLETION_TOKENS;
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

int
FakeChatEndpoint::RequestCount() const
{
    return m_impl->requests.load();
}

}  // namespace View
}  // namespace RocProfVis
