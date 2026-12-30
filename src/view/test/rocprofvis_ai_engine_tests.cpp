// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// The View's wrapper over the assistant engine: a turn seen the way the panel
// polls it, the model list, and what the header and the settings page say about
// an endpoint. The turn loop itself is tested with the controller.

#include "agenticprofiling/rocprofvis_ai_engine.h"

// Vendored single-header library; it does not compile clean at /W4.
#ifdef _MSC_VER
#    pragma warning(push)
#    pragma warning(disable : 4100 4127 4244 4267 4456 4458 4996)
#endif
#include "httplib.h"
#ifdef _MSC_VER
#    pragma warning(pop)
#endif

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

using namespace RocProfVis::View;

namespace
{

constexpr char JSON_TYPE[] = "application/json";

constexpr char TOOL_CALL_REPLY[] =
    R"({"choices":[{"message":{"role":"assistant","tool_calls":[)"
    R"({"id":"c1","type":"function","function":{"name":"list_tracks","arguments":"{}"}},)"
    R"({"id":"c2","type":"function","function":{"name":"offer_next_steps",)"
    R"("arguments":"{\"steps\":[\"Go deeper\"]}"}}]},"finish_reason":"tool_calls"}],)"
    R"("usage":{"prompt_tokens":7,"completion_tokens":3}})";
constexpr char ANSWER_REPLY[] =
    R"({"choices":[{"message":{"role":"assistant","content":"The answer."},)"
    R"("finish_reason":"stop"}]})";

// An endpoint on a free loopback port: one tool round, then answers.
class LocalEndpoint
{
public:
    LocalEndpoint()
    {
        m_server.Post("/v1/chat/completions",
                      [this](const httplib::Request&, httplib::Response& response) {
                          response.set_content(
                              m_posts++ == 0 ? TOOL_CALL_REPLY : ANSWER_REPLY, JSON_TYPE);
                      });
        m_server.Get(
            "/v1/models", [](const httplib::Request&, httplib::Response& response) {
                response.set_content(R"({"data":[{"id":"b"},{"id":"a"}]})", JSON_TYPE);
            });
        m_port   = m_server.bind_to_any_port("127.0.0.1");
        m_thread = std::thread([this]() { m_server.listen_after_bind(); });
        m_server.wait_until_ready();
    }

    ~LocalEndpoint()
    {
        m_server.stop();
        m_thread.join();
    }

    std::string Url() const
    {
        return "http://127.0.0.1:" + std::to_string(m_port) + "/v1";
    }

private:
    httplib::Server  m_server;
    std::thread      m_thread;
    std::atomic<int> m_posts{ 0 };
    int              m_port = 0;
};

// Calls step once a frame, as Update() would, until it returns true.
template <typename Step>
bool
PumpUntil(Step step)
{
    const std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
    bool done = step();
    while(!done && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        done = step();
    }
    return done;
}

}  // namespace

TEST_CASE("A turn is polled, its tool run, and its end reported once", "[assistant]")
{
    LocalEndpoint     endpoint;
    AssistantSession  session(false, { "list_tracks" });
    AssistantQuestion question;
    question.endpoint_url = endpoint.Url();
    question.model        = "model";
    question.text         = "What ran?";
    question.briefing     = "trace_name: t";
    CHECK(session.Poll() == AssistantTurnState::kNone);
    REQUIRE(session.Ask(question, ""));
    CHECK_FALSE(session.Ask(question, ""));

    AssistantHostCall call;
    REQUIRE(PumpUntil([&]() { return session.WaitingCall(call); }));
    CHECK(session.Poll() == AssistantTurnState::kRunning);
    CHECK(call.name == "list_tracks");
    CHECK(session.Status() == "Listing tracks...");
    session.Reply(call.id, "track_id=1", false, false);
    CHECK_FALSE(session.WaitingCall(call));

    AssistantTurnState state = AssistantTurnState::kRunning;
    REQUIRE(PumpUntil([&]() {
        state = session.Poll();
        return state != AssistantTurnState::kRunning;
    }));
    CHECK(state == AssistantTurnState::kAnswered);
    CHECK(session.Poll() == AssistantTurnState::kNone);
    CHECK(session.Answer().text == "The answer.");
    CHECK(session.Answer().next_steps == std::vector<std::string>{ "Go deeper" });
    CHECK(session.Usage().reported);
    CHECK(session.Usage().total_prompt_tokens == 7);
    CHECK(session.ContextLoad().messages > 0);
    CHECK(session.ContextLoad().overhead > 0);

    session.Clear();
    CHECK(session.ContextLoad().messages == 0);
    CHECK_FALSE(session.Usage().reported);
}

TEST_CASE("A stopped turn is not reported, and an unreachable endpoint fails",
          "[assistant]")
{
    LocalEndpoint     endpoint;
    AssistantSession  session(false, { "list_tracks" });
    AssistantQuestion question;
    question.endpoint_url = endpoint.Url();
    question.model        = "model";
    question.text         = "What ran?";
    REQUIRE(session.Ask(question, ""));
    AssistantHostCall call;
    REQUIRE(PumpUntil([&]() { return session.WaitingCall(call); }));
    session.Cancel();
    CHECK(session.Poll() == AssistantTurnState::kNone);
    CHECK_FALSE(session.WaitingCall(call));

    // Refused before anything is sent, so this does not depend on the network.
    question.endpoint_url = "http://127.attacker.invalid";
    REQUIRE(session.Ask(question, "a key that must not leave"));
    AssistantTurnState state = AssistantTurnState::kRunning;
    REQUIRE(PumpUntil([&]() {
        state = session.Poll();
        return state != AssistantTurnState::kRunning;
    }));
    CHECK(state == AssistantTurnState::kFailed);
    CHECK(session.Error().find("plain http") != std::string::npos);

    question.endpoint_url.clear();
    CHECK_FALSE(session.Ask(question, ""));
    CHECK(session.Poll() == AssistantTurnState::kNone);
}

TEST_CASE("The model list lands for the URL it was asked for", "[assistant][models]")
{
    LocalEndpoint         endpoint;
    AssistantModelCatalog catalog;
    const uint64_t        before = catalog.Revision();
    catalog.Request(endpoint.Url(), "");
    REQUIRE(
        PumpUntil([&]() { return !catalog.Poll() && catalog.Url() == endpoint.Url(); }));
    CHECK(catalog.Models() == std::vector<std::string>{ "a", "b" });
    CHECK(catalog.Revision() != before);

    // Names from the last endpoint are not offered while the next is looked up.
    catalog.Request("http://127.0.0.1:1/v1", "");
    CHECK(catalog.Models().empty());
}

TEST_CASE("Endpoint credential ownership is scheme, host and port", "[assistant][url]")
{
    CHECK(AssistantEndpointsShareOrigin(" HTTPS://Example.COM/v1 ",
                                        "https://example.com:443/azure?apiVersion=1"));
    CHECK_FALSE(
        AssistantEndpointsShareOrigin("https://example.com/v1", "http://example.com/v1"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("https://example.com/v1",
                                              "https://other.example/v1"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("https://example.com/v1",
                                              "https://example.com:8443/v1"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("not a URL", "not a URL"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("https://", "https://"));
    CHECK(AssistantUrlIsCleartext("http://example.com/v1"));
    CHECK_FALSE(AssistantUrlIsCleartext("http://127.0.0.1:8080/v1"));
}

TEST_CASE("The header names the model, or says how to set one", "[assistant][url]")
{
    CHECK(AssistantModelCaption("https://api.openai.com/v1", "  ").empty());
    CHECK(AssistantModelCaption("https://api.openai.com/v1", "  listed  ") == "listed");
    CHECK(AssistantModelCaption("https://host.example/openai/deployments/my-dep", "") ==
          "my-dep");
    CHECK(AssistantModelCaption("https://host.example/openai/deployments/my-dep",
                                "other") == "other");

    const std::string typed =
        AssistantBlankModelReason("https://api.openai.com/v1", " \t\n\v\f\r", false);
    CHECK(typed.find("No model") != std::string::npos);
    CHECK(typed.find("list") == std::string::npos);
    const std::string listed =
        AssistantBlankModelReason("https://api.openai.com/v1", "", true);
    CHECK(listed.find("No model") != std::string::npos);
    CHECK(listed.find("list") != std::string::npos);
    CHECK(AssistantBlankModelReason("https://api.openai.com/v1", "listed", true).empty());
    CHECK(AssistantBlankModelReason("https://host.example/openai/deployments/my-dep", "",
                                    true)
              .empty());
    CHECK(AssistantBlankModelReason("https://host.example/openai", "  ", false)
              .find("deployment") != std::string::npos);
    CHECK(AssistantBlankModelReason("https://host.example/azure", "", true)
              .find("deployment") != std::string::npos);
}

TEST_CASE("A key is blanked in text and wiped from its string", "[assistant][key]")
{
    std::string text = "my key is sk-test-0123456789";  // gitleaks:allow
    AssistantRedactKey("sk-test-0123456789", text);
    CHECK(text == "my key is [key]");
    std::string empty;
    AssistantRedactKey("sk-test-0123456789", empty);
    CHECK(empty.empty());

    std::string       secret = "a secret long enough to live on the heap";
    const char* const bytes  = secret.data();
    const size_t      size   = secret.size();
    AssistantWipeSecret(secret);
    CHECK(secret.empty());
    REQUIRE(secret.data() == bytes);
    size_t left = 0;
    for(size_t i = 0; i < size; ++i)
    {
        left += bytes[i] != '\0' ? 1 : 0;
    }
    CHECK(left == 0);
}
