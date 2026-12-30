// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// Ask Optiq with no View: whole turns through the C ABI, against an endpoint on
// loopback that answers from a script. The tests play the front end, running the
// host tools themselves. What the model is told is checked at the end, from the
// engine's own prompt and schema.

#include "rocprofvis_controller_assistant.h"

#include "rocprofvis_controller_assistant_prompts.h"
#include "rocprofvis_controller_assistant_tool_schema.h"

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

#include "json.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <regex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

typedef std::chrono::steady_clock steady_clock_t;

constexpr std::chrono::seconds      TEST_DEADLINE(20);
constexpr std::chrono::milliseconds TEST_POLL(2);

struct scripted_call_t
{
    std::string name;
    std::string arguments;
};

std::string
Prose(const std::string& text, const std::string& finish_reason = "stop")
{
    jt::Json body;
    body["choices"][0]["message"]["role"]    = "assistant";
    body["choices"][0]["message"]["content"] = text;
    body["choices"][0]["finish_reason"]      = finish_reason;
    body["usage"]["prompt_tokens"]           = 100;
    body["usage"]["completion_tokens"]       = 10;
    return body.toString();
}

std::string
Calls(const std::vector<scripted_call_t>& calls)
{
    jt::Json body;
    body["choices"][0]["message"]["role"] = "assistant";
    for(size_t i = 0; i < calls.size(); ++i)
    {
        jt::Json& call                = body["choices"][0]["message"]["tool_calls"][i];
        call["id"]                    = "call_" + std::to_string(i + 1);
        call["type"]                  = "function";
        call["function"]["name"]      = calls[i].name;
        call["function"]["arguments"] = calls[i].arguments;
    }
    body["choices"][0]["finish_reason"] = "tool_calls";
    return body.toString();
}

// A chat endpoint that gives its replies in order, then "done" for ever, and
// keeps every request it was sent.
class ScriptedEndpoint
{
public:
    explicit ScriptedEndpoint(std::vector<std::string> replies)
    : m_replies(std::move(replies))
    {
        m_server.Post("/v1/chat/completions", [this](const httplib::Request& request,
                                                     httplib::Response&      response) {
            std::unique_lock<std::mutex> lock(m_mutex);
            const size_t                 index = m_requests.size();
            m_requests.push_back(request.body);
            m_keys.push_back(request.get_header_value("Authorization"));
            if(index == m_held_request)
            {
                m_holding = true;
                m_changed.notify_all();
                m_changed.wait(lock, [this]() { return m_released; });
            }
            response.status = m_status;
            response.set_content(index < m_replies.size() ? m_replies[index]
                                                          : Prose("done"),
                                 "application/json");
        });
        m_port   = m_server.bind_to_any_port("127.0.0.1");
        m_thread = std::thread([this]() { m_server.listen_after_bind(); });
        m_server.wait_until_ready();
    }

    ~ScriptedEndpoint()
    {
        Release();
        m_server.stop();
        m_thread.join();
    }

    std::string Url() const
    {
        return "http://127.0.0.1:" + std::to_string(m_port) + "/v1";
    }

    void SetStatus(int status)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status = status;
    }

    // Answers request number index only once released.
    void Hold(size_t index)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_held_request = index;
    }
    bool WaitUntilHolding()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        return m_changed.wait_for(lock, TEST_DEADLINE, [this]() { return m_holding; });
    }
    void Release()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_released = true;
        }
        m_changed.notify_all();
    }

    size_t Requests()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_requests.size();
    }
    std::string Body(size_t index)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return index < m_requests.size() ? m_requests[index] : std::string();
    }
    std::string Key(size_t index)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return index < m_keys.size() ? m_keys[index] : std::string();
    }
    // The messages of one request, after the system prompt.
    std::vector<jt::Json> Messages(size_t index)
    {
        std::pair<jt::Json::Status, jt::Json> parsed = jt::Json::parse(Body(index));
        REQUIRE(parsed.first == jt::Json::success);
        std::vector<jt::Json> messages = parsed.second["messages"].getArray();
        REQUIRE(!messages.empty());
        CHECK(messages.front()["role"].getString() == "system");
        messages.erase(messages.begin());
        return messages;
    }

private:
    std::vector<std::string> m_replies;
    httplib::Server          m_server;
    std::thread              m_thread;
    int                      m_port = 0;

    std::mutex               m_mutex;
    std::condition_variable  m_changed;
    std::vector<std::string> m_requests;
    std::vector<std::string> m_keys;
    int                      m_status       = 200;
    size_t                   m_held_request = SIZE_MAX;
    bool                     m_holding      = false;
    bool                     m_released     = false;
};

struct host_call_t
{
    uint64_t    id = 0;
    std::string name;
    std::string arguments;
};

// A front end: one session, and the future of its latest question.
class FrontEnd
{
public:
    explicit FrontEnd(const std::vector<std::string>& host_tools,
                      uint64_t                        kind = kRPVAssistantTraceKindSystem)
    {
        rocprofvis_controller_arguments_t* options =
            rocprofvis_controller_arguments_alloc();
        rocprofvis_controller_set_uint64(options, kRPVAssistantOptionTraceKind, 0, kind);
        rocprofvis_controller_set_uint64(options, kRPVAssistantOptionNumHostTools, 0,
                                         host_tools.size());
        for(size_t i = 0; i < host_tools.size(); ++i)
        {
            rocprofvis_controller_set_string(options, kRPVAssistantOptionHostToolIndexed,
                                             i, host_tools[i].c_str());
        }
        m_session = rocprofvis_assistant_session_alloc(options);
        rocprofvis_controller_arguments_free(options);
        REQUIRE(m_session != nullptr);
    }

    ~FrontEnd() { Free(); }

    // Frees the session as closing its trace would.
    void Free()
    {
        rocprofvis_assistant_session_free(m_session);
        m_session = nullptr;
        FreeFuture();
    }

    rocprofvis_assistant_session_t* Session() { return m_session; }

    rocprofvis_result_t Ask(ScriptedEndpoint& endpoint, const std::string& text,
                            const std::string& briefing = "BRIEFING",
                            const std::string& links    = std::string(),
                            bool explain_view = false, const char* key = nullptr)
    {
        FreeFuture();
        m_future = rocprofvis_controller_future_alloc();
        rocprofvis_controller_arguments_t* question =
            rocprofvis_controller_arguments_alloc();
        rocprofvis_controller_set_string(question, kRPVAssistantQuestionEndpointUrl, 0,
                                         endpoint.Url().c_str());
        rocprofvis_controller_set_string(question, kRPVAssistantQuestionModel, 0,
                                         "model");
        rocprofvis_controller_set_string(question, kRPVAssistantQuestionText, 0,
                                         text.c_str());
        rocprofvis_controller_set_uint64(question, kRPVAssistantQuestionExplainView, 0,
                                         explain_view ? 1 : 0);
        rocprofvis_controller_set_string(question, kRPVAssistantQuestionBriefing, 0,
                                         briefing.c_str());
        rocprofvis_controller_set_string(question, kRPVAssistantQuestionLinkedTraces, 0,
                                         links.c_str());
        const rocprofvis_result_t result =
            rocprofvis_assistant_ask_async(m_session, question, key, m_future);
        rocprofvis_controller_arguments_free(question);
        return result;
    }

    // The next tool the model wants run, or one with no id if the turn ended first.
    host_call_t WaitForCall()
    {
        host_call_t                      call;
        const steady_clock_t::time_point deadline = steady_clock_t::now() + TEST_DEADLINE;
        while(call.id == 0 && !Done() && steady_clock_t::now() < deadline)
        {
            call.id = Number(kRPVAssistantSessionHostCallId);
            if(call.id == 0)
            {
                std::this_thread::sleep_for(TEST_POLL);
            }
        }
        if(call.id != 0)
        {
            call.name      = Text(kRPVAssistantSessionHostCallName);
            call.arguments = Text(kRPVAssistantSessionHostCallArguments);
        }
        return call;
    }

    rocprofvis_result_t Reply(uint64_t id, const std::string& content,
                              bool settled = false, bool skip_rest = false)
    {
        rocprofvis_controller_arguments_t* reply =
            rocprofvis_controller_arguments_alloc();
        rocprofvis_controller_set_uint64(reply, kRPVAssistantHostReplyCallId, 0, id);
        rocprofvis_controller_set_string(reply, kRPVAssistantHostReplyContent, 0,
                                         content.c_str());
        rocprofvis_controller_set_uint64(reply, kRPVAssistantHostReplySettled, 0,
                                         settled ? 1 : 0);
        rocprofvis_controller_set_uint64(reply, kRPVAssistantHostReplySkipRest, 0,
                                         skip_rest ? 1 : 0);
        const rocprofvis_result_t result =
            rocprofvis_assistant_submit_host_reply(m_session, reply);
        rocprofvis_controller_arguments_free(reply);
        return result;
    }

    bool Done()
    {
        return rocprofvis_controller_future_wait(m_future, 0.0f) ==
               kRocProfVisResultSuccess;
    }

    // Waits the turn out and says how it ended.
    rocprofvis_result_t Finish()
    {
        const float seconds = static_cast<float>(TEST_DEADLINE.count());
        REQUIRE(rocprofvis_controller_future_wait(m_future, seconds) ==
                kRocProfVisResultSuccess);
        uint64_t result = kRocProfVisResultUnknownError;
        REQUIRE(rocprofvis_controller_get_uint64(m_future, kRPVControllerFutureResult, 0,
                                                 &result) == kRocProfVisResultSuccess);
        return static_cast<rocprofvis_result_t>(result);
    }

    uint64_t Number(rocprofvis_property_t property)
    {
        uint64_t value = 0;
        CHECK(rocprofvis_controller_get_uint64(m_session, property, 0, &value) ==
              kRocProfVisResultSuccess);
        return value;
    }

    std::string Text(rocprofvis_property_t property, uint64_t index = 0)
    {
        uint32_t length = 0;
        CHECK(rocprofvis_controller_get_string(m_session, property, index, nullptr,
                                               &length) == kRocProfVisResultSuccess);
        std::string text(length, '\0');
        if(length > 0)
        {
            CHECK(rocprofvis_controller_get_string(m_session, property, index, &text[0],
                                                   &length) == kRocProfVisResultSuccess);
        }
        return text;
    }

private:
    void FreeFuture()
    {
        if(m_future != nullptr)
        {
            rocprofvis_controller_future_free(m_future);
            m_future = nullptr;
        }
    }

    rocprofvis_assistant_session_t* m_session = nullptr;
    rocprofvis_controller_future_t* m_future  = nullptr;
};

bool
Contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

// Whether a word stands on its own in text, so "goto" is not found in "gotos".
bool
Names(const std::string& text, const std::string& word)
{
    return std::regex_search(text, std::regex("\\b" + word + "\\b"));
}

const std::vector<std::string> SYSTEM_READS = { "trace_overview",
                                                "get_summary",
                                                "top_events",
                                                "event_instances",
                                                "list_tracks",
                                                "search_events",
                                                "track_events",
                                                "track_samples",
                                                "event_details",
                                                "compare_traces",
                                                "track_statistics",
                                                "get_summary_event_metrics",
                                                "get_summary_counter_stats" };
const std::vector<std::string> UI_TOOLS     = { "goto",        "show_panel", "switch_tab",
                                                "flow_arrows", "annotate",   "bookmark",
                                                "measure",     "reset_view" };

std::vector<std::string>
Joined(std::vector<std::string> first, const std::vector<std::string>& second)
{
    first.insert(first.end(), second.begin(), second.end());
    return first;
}

}  // namespace

TEST_CASE("A turn runs its tools, then writes the answer with tools off", "[assistant]")
{
    ScriptedEndpoint endpoint({ Calls({ { "list_tracks", R"({"trace":"x"})" } }),
                                Prose("a draft nobody sees"), Prose("The answer.") });
    FrontEnd         front_end({ "list_tracks" });
    REQUIRE(front_end.Ask(endpoint, "What ran?") == kRocProfVisResultSuccess);

    const host_call_t call = front_end.WaitForCall();
    REQUIRE(call.id != 0);
    CHECK(call.name == "list_tracks");
    CHECK(call.arguments == R"({"trace":"x"})");
    CHECK(front_end.Text(kRPVAssistantSessionStatus) == "Listing tracks...");
    CHECK(front_end.Reply(call.id, "track_id=1") == kRocProfVisResultSuccess);

    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);
    CHECK(front_end.Text(kRPVAssistantSessionAnswer) == "The answer.");
    CHECK(front_end.Text(kRPVAssistantSessionErrorMessage).empty());
    CHECK(front_end.Text(kRPVAssistantSessionStatus).empty());
    CHECK(front_end.Number(kRPVAssistantSessionHostCallId) == 0);
    REQUIRE(endpoint.Requests() == 3);

    std::vector<jt::Json> first = endpoint.Messages(0);
    REQUIRE(first.size() == 1);
    CHECK(first[0]["content"].getString() ==
          "Briefing for the current Optiq view:\nBRIEFING\nUser question:\nWhat ran?\n");

    // The tool reply answers the call it belongs to.
    std::vector<jt::Json> second = endpoint.Messages(1);
    REQUIRE(second.size() == 3);
    CHECK(second[1]["tool_calls"][0]["id"].getString() == "call_1");
    CHECK(second[2]["role"].getString() == "tool");
    CHECK(second[2]["tool_call_id"].getString() == "call_1");
    CHECK(second[2]["content"].getString() == "track_id=1");

    // The draft is thrown away, and the last round offers no tools.
    CHECK(Contains(endpoint.Body(1), "\"tools\""));
    CHECK_FALSE(Contains(endpoint.Body(2), "\"tools\""));
    CHECK_FALSE(Contains(endpoint.Body(2), "a draft nobody sees"));
    CHECK(Contains(endpoint.Messages(2).back()["content"].getString(),
                   "Do not call any more tools."));

    // Later turns carry the answer, and neither the request for it nor a second
    // copy of the briefing.
    REQUIRE(front_end.Ask(endpoint, "And then?") == kRocProfVisResultSuccess);
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);
    std::vector<jt::Json> next = endpoint.Messages(3);
    REQUIRE(next.size() == 5);
    CHECK(next[3]["content"].getString() == "The answer.");
    CHECK(next[4]["content"].getString() == "User question:\nAnd then?\n");
}

TEST_CASE("An offer beside settled actions goes straight to the answer", "[assistant]")
{
    ScriptedEndpoint endpoint(
        { Calls({ { "goto", R"({"start_ns":1,"end_ns":2})" },
                  { "offer_next_steps",
                    R"({"steps":["Look ## closer"," ","Compare runs"]})" } }),
          Prose("The answer.") });
    FrontEnd front_end({ "goto" });
    REQUIRE(front_end.Ask(endpoint, "Show me") == kRocProfVisResultSuccess);
    const host_call_t call = front_end.WaitForCall();
    REQUIRE(call.name == "goto");
    front_end.Reply(call.id, "Moved.", true);
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);

    // No draft round, and the answer is asked for with the offer in mind.
    REQUIRE(endpoint.Requests() == 2);
    const std::string request = endpoint.Messages(1).back()["content"].getString();
    CHECK(Contains(request, "Do not call any more tools."));
    CHECK(Contains(request, "\n- Look # closer\n- Compare runs"));

    REQUIRE(front_end.Number(kRPVAssistantSessionNumNextSteps) == 2);
    CHECK(front_end.Text(kRPVAssistantSessionNextStepIndexed, 0) == "Look # closer");
    CHECK(front_end.Text(kRPVAssistantSessionNextStepIndexed, 1) == "Compare runs");
    uint32_t length = 0;
    CHECK(rocprofvis_controller_get_string(
              front_end.Session(), kRPVAssistantSessionNextStepIndexed, 2, nullptr,
              &length) == kRocProfVisResultOutOfRange);
}

TEST_CASE("Rows to read keep the round after an offer", "[assistant]")
{
    ScriptedEndpoint endpoint(
        { Calls({ { "list_tracks", "{}" },
                  { "offer_next_steps", R"({"steps":["Go deeper"]})" } }),
          Prose("draft"), Prose("The answer.") });
    FrontEnd front_end({ "list_tracks" });
    REQUIRE(front_end.Ask(endpoint, "What ran?") == kRocProfVisResultSuccess);
    front_end.Reply(front_end.WaitForCall().id, "track_id=1");
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);
    CHECK(endpoint.Requests() == 3);
    CHECK(front_end.Number(kRPVAssistantSessionNumNextSteps) == 1);
}

TEST_CASE("A tool that moves the user ends the round behind it", "[assistant]")
{
    ScriptedEndpoint endpoint(
        { Calls({ { "switch_tab", R"({"name":"other"})" }, { "list_tracks", "{}" } }) });
    FrontEnd front_end({ "switch_tab", "list_tracks" });
    REQUIRE(front_end.Ask(endpoint, "Switch") == kRocProfVisResultSuccess);
    front_end.Reply(front_end.WaitForCall().id, "Switched.", true, true);
    CHECK(front_end.WaitForCall().id == 0);
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);

    std::vector<jt::Json> messages = endpoint.Messages(1);
    REQUIRE(messages.size() == 4);
    CHECK(messages[2]["content"].getString() == "Switched.");
    CHECK(messages[3]["tool_call_id"].getString() == "call_2");
    CHECK(Contains(messages[3]["content"].getString(), "Not run because switch_tab"));
}

TEST_CASE("A tool the session does not have is answered without the front end",
          "[assistant]")
{
    ScriptedEndpoint endpoint(
        { Calls({ { "goto", "{}" }, { "compute_overview", "{}" } }) });
    FrontEnd front_end({ "list_tracks" });
    REQUIRE(front_end.Ask(endpoint, "Hm") == kRocProfVisResultSuccess);
    CHECK(front_end.WaitForCall().id == 0);
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);
    std::vector<jt::Json> messages = endpoint.Messages(1);
    REQUIRE(messages.size() == 4);
    CHECK(messages[2]["content"].getString() ==
          "Unknown tool \"goto\". Available tools: list_tracks, offer_next_steps.");
    CHECK(Contains(messages[3]["content"].getString(),
                   "Unknown tool \"compute_overview\""));
}

TEST_CASE("The briefing goes out once, and links only when they change", "[assistant]")
{
    ScriptedEndpoint endpoint({});
    FrontEnd         front_end({});
    REQUIRE(front_end.Ask(endpoint, "one", "B1", "linked_traces: a") ==
            kRocProfVisResultSuccess);
    front_end.Finish();
    REQUIRE(front_end.Ask(endpoint, "two", "B2", "linked_traces: a") ==
            kRocProfVisResultSuccess);
    front_end.Finish();
    REQUIRE(front_end.Ask(endpoint, "three", "B3") == kRocProfVisResultSuccess);
    front_end.Finish();

    std::vector<jt::Json> messages = endpoint.Messages(2);
    REQUIRE(messages.size() == 5);
    CHECK(messages[0]["content"].getString() ==
          "Briefing for the current Optiq view:\nB1\nlinked_traces: a\n"
          "User question:\none\n");
    CHECK(messages[2]["content"].getString() == "User question:\ntwo\n");
    CHECK(messages[4]["content"].getString() ==
          "linked_traces: none. The links listed earlier were removed.\n"
          "User question:\nthree\n");

    // An overview starts over, so the model is briefed again.
    REQUIRE(front_end.Ask(endpoint, "", "B4", "", true) == kRocProfVisResultSuccess);
    front_end.Finish();
    messages = endpoint.Messages(3);
    REQUIRE(messages.size() == 1);
    CHECK(Contains(messages[0]["content"].getString(), "B4\nExplain this view. Call "
                                                       "trace_overview and get_summary"));

    // So does clearing, which also forgets the token counts.
    CHECK(front_end.Number(kRPVAssistantSessionTotalRequests) == 4);
    CHECK(front_end.Number(kRPVAssistantSessionTotalPromptTokens) == 400);
    CHECK(rocprofvis_assistant_clear(front_end.Session()) == kRocProfVisResultSuccess);
    CHECK(front_end.Number(kRPVAssistantSessionNumMessages) == 0);
    CHECK(front_end.Number(kRPVAssistantSessionUsageReported) == 0);
    REQUIRE(front_end.Ask(endpoint, "five", "B5") == kRocProfVisResultSuccess);
    front_end.Finish();
    CHECK(endpoint.Messages(4).size() == 1);
}

TEST_CASE("Stopping a turn that waits for its front end leaves a usable history",
          "[assistant]")
{
    ScriptedEndpoint endpoint({ Calls({ { "list_tracks", "{}" }, { "goto", "{}" } }) });
    FrontEnd         front_end({ "list_tracks", "goto" });
    REQUIRE(front_end.Ask(endpoint, "What ran?") == kRocProfVisResultSuccess);
    const host_call_t call = front_end.WaitForCall();
    REQUIRE(call.id != 0);

    CHECK(rocprofvis_assistant_cancel(front_end.Session()) == kRocProfVisResultSuccess);
    CHECK(front_end.Done());
    CHECK(front_end.Finish() == kRocProfVisResultCancelled);
    // The tool finished late: its rows belong to a turn that is over.
    CHECK(front_end.Reply(call.id, "late") == kRocProfVisResultNotLoaded);

    // Every call has a reply, or the endpoint would refuse the next question.
    REQUIRE(front_end.Ask(endpoint, "Again") == kRocProfVisResultSuccess);
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);
    std::vector<jt::Json> messages = endpoint.Messages(1);
    REQUIRE(messages.size() == 6);
    CHECK(Contains(messages[2]["content"].getString(), "the user stopped this turn"));
    CHECK(Contains(messages[3]["content"].getString(), "the user stopped this turn"));
    CHECK(messages[4]["role"].getString() == "assistant");
    CHECK(messages[5]["content"].getString() == "User question:\nAgain\n");
}

TEST_CASE("Stopping a turn that waits for the endpoint does not wait with it",
          "[assistant]")
{
    ScriptedEndpoint endpoint({ Prose("too late"), Prose("The answer.") });
    endpoint.Hold(0);
    FrontEnd front_end({});
    REQUIRE(front_end.Ask(endpoint, "Slow") == kRocProfVisResultSuccess);
    REQUIRE(endpoint.WaitUntilHolding());

    const steady_clock_t::time_point start = steady_clock_t::now();
    CHECK(rocprofvis_assistant_cancel(front_end.Session()) == kRocProfVisResultSuccess);
    CHECK(front_end.Done());
    CHECK(steady_clock_t::now() - start < std::chrono::milliseconds(500));
    CHECK(front_end.Finish() == kRocProfVisResultCancelled);
    CHECK(front_end.Text(kRPVAssistantSessionAnswer).empty());

    // The next question does not wait for the first connection either, and the
    // reply to that one is not taken for this one's.
    REQUIRE(front_end.Ask(endpoint, "Quick") == kRocProfVisResultSuccess);
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);
    CHECK(front_end.Text(kRPVAssistantSessionAnswer) == "The answer.");
}

TEST_CASE("Freeing a session ends its turn without waiting", "[assistant]")
{
    ScriptedEndpoint endpoint({ Calls({ { "list_tracks", "{}" } }) });
    {
        FrontEnd front_end({ "list_tracks" });
        REQUIRE(front_end.Ask(endpoint, "What ran?") == kRocProfVisResultSuccess);
        REQUIRE(front_end.WaitForCall().id != 0);
        const steady_clock_t::time_point start = steady_clock_t::now();
        front_end.Free();
        CHECK(steady_clock_t::now() - start < std::chrono::milliseconds(500));
    }
    ScriptedEndpoint slow({});
    slow.Hold(0);
    FrontEnd front_end({});
    REQUIRE(front_end.Ask(slow, "Slow") == kRocProfVisResultSuccess);
    REQUIRE(slow.WaitUntilHolding());
    const steady_clock_t::time_point start = steady_clock_t::now();
    front_end.Free();
    CHECK(steady_clock_t::now() - start < std::chrono::milliseconds(500));
}

TEST_CASE("One turn at a time in a session, and any number across sessions",
          "[assistant]")
{
    ScriptedEndpoint endpoint({ Calls({ { "list_tracks", "{}" } }) });
    ScriptedEndpoint other_endpoint({ Prose("The other answer.") });
    FrontEnd         front_end({ "list_tracks" });
    REQUIRE(front_end.Ask(endpoint, "First") == kRocProfVisResultSuccess);
    const host_call_t call = front_end.WaitForCall();
    REQUIRE(call.id != 0);

    // Refused, and the future is left as it was.
    rocprofvis_controller_future_t*    future   = rocprofvis_controller_future_alloc();
    rocprofvis_controller_arguments_t* question = rocprofvis_controller_arguments_alloc();
    rocprofvis_controller_set_string(question, kRPVAssistantQuestionEndpointUrl, 0,
                                     endpoint.Url().c_str());
    rocprofvis_controller_set_string(question, kRPVAssistantQuestionText, 0, "Second");
    CHECK(rocprofvis_assistant_ask_async(front_end.Session(), question, nullptr,
                                         future) == kRocProfVisResultPending);
    CHECK(rocprofvis_controller_future_wait(future, 0.0f) ==
          kRocProfVisResultUnknownError);
    rocprofvis_controller_arguments_free(question);
    rocprofvis_controller_future_free(future);

    FrontEnd other({});
    REQUIRE(other.Ask(other_endpoint, "Meanwhile") == kRocProfVisResultSuccess);
    CHECK(other.Finish() == kRocProfVisResultSuccess);
    CHECK(other.Text(kRPVAssistantSessionAnswer) == "The other answer.");

    CHECK_FALSE(front_end.Done());
    front_end.Reply(call.id, "track_id=1");
    CHECK(front_end.Finish() == kRocProfVisResultSuccess);
}

TEST_CASE("An endpoint error fails the turn and leaves the session usable", "[assistant]")
{
    ScriptedEndpoint endpoint({ R"({"error":{"message":"The model does not exist."}})",
                                Prose("Better.", "length") });
    endpoint.SetStatus(400);
    FrontEnd front_end({});
    REQUIRE(front_end.Ask(endpoint, "Hello") == kRocProfVisResultSuccess);
    CHECK(front_end.Finish() == kRocProfVisResultUnknownError);
    CHECK(front_end.Text(kRPVAssistantSessionErrorMessage) ==
          "The endpoint returned HTTP 400: The model does not exist.");
    CHECK(front_end.Text(kRPVAssistantSessionAnswer).empty());

    endpoint.SetStatus(200);
    REQUIRE(front_end.Ask(endpoint, "Hello again") == kRocProfVisResultSuccess);
    CHECK(front_end.Finish() == kRocProfVisResultSuccess);
    CHECK(front_end.Text(kRPVAssistantSessionErrorMessage).empty());
    CHECK(front_end.Text(kRPVAssistantSessionAnswer) == "Better.");
    CHECK(front_end.Number(kRPVAssistantSessionAnswerCutOff) == 1);
}

TEST_CASE("The key goes in the header and nowhere else", "[assistant]")
{
    const std::string key = "sk-test-0123456789";  // gitleaks:allow
    ScriptedEndpoint  endpoint({ Calls({ { "run_analysis_script", "{}" } }) });
    FrontEnd          front_end({ "run_analysis_script" });
    REQUIRE(front_end.Ask(endpoint, "My key is " + key, "BRIEFING", "", false,
                          key.c_str()) == kRocProfVisResultSuccess);
    front_end.Reply(front_end.WaitForCall().id, "printed " + key);
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);
    REQUIRE(endpoint.Requests() == 3);
    for(size_t i = 0; i < endpoint.Requests(); ++i)
    {
        CHECK(endpoint.Key(i) == "Bearer " + key);
        CHECK_FALSE(Contains(endpoint.Body(i), key));
    }
    CHECK(Contains(endpoint.Body(1), "printed [key]"));
}

TEST_CASE("A model that never stops asking for tools is made to answer", "[assistant]")
{
    constexpr size_t         MAX_TOOL_ROUNDS = 20;
    std::vector<std::string> replies(MAX_TOOL_ROUNDS + 1,
                                     Calls({ { "list_tracks", "{}" } }));
    // Still asking on the round that offers no tools.
    replies.push_back(Prose("The answer."));
    ScriptedEndpoint endpoint(replies);
    FrontEnd         front_end({ "list_tracks" });
    REQUIRE(front_end.Ask(endpoint, "Dig") == kRocProfVisResultSuccess);
    size_t      runs = 0;
    host_call_t call = front_end.WaitForCall();
    while(call.id != 0)
    {
        ++runs;
        front_end.Reply(call.id, "track_id=1");
        call = front_end.WaitForCall();
    }
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);
    CHECK(runs == MAX_TOOL_ROUNDS);
    CHECK(endpoint.Requests() == MAX_TOOL_ROUNDS + 2);
    CHECK_FALSE(Contains(endpoint.Body(MAX_TOOL_ROUNDS + 1), "\"tools\""));
}

TEST_CASE("A long conversation drops its oldest exchanges and is briefed again",
          "[assistant]")
{
    // Each turn adds a question and an answer, so the 31st goes out past sixty.
    constexpr size_t MAX_MESSAGES = 60;
    constexpr size_t TURNS        = MAX_MESSAGES / 2 + 1;
    ScriptedEndpoint endpoint({});
    FrontEnd         front_end({});
    for(size_t i = 0; i < TURNS; ++i)
    {
        REQUIRE(front_end.Ask(endpoint, "question " + std::to_string(i),
                              "briefing " + std::to_string(i),
                              "links") == kRocProfVisResultSuccess);
        REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);
    }
    std::vector<jt::Json> messages = endpoint.Messages(TURNS - 1);
    CHECK(messages.size() <= MAX_MESSAGES);
    CHECK(messages.front()["role"].getString() == "user");
    const std::string first = messages.front()["content"].getString();
    CHECK(Contains(first, "Refreshed context for the retained conversation:\nbriefing " +
                              std::to_string(TURNS - 1) + "\nlinks"));
    CHECK(Contains(first, "question 1\n"));
    CHECK(Contains(messages.back()["content"].getString(),
                   "question " + std::to_string(TURNS - 1)));
}

TEST_CASE("Old tool results are shortened once the conversation is too large",
          "[assistant]")
{
    // Twelve results of 20,000 characters, against a limit of 120,000. The
    // newest eight are what the answer is written from, so they stay whole.
    constexpr size_t         RESULTS      = 12;
    constexpr size_t         RECENT       = 8;
    constexpr size_t         RESULT_CHARS = 20000;
    std::vector<std::string> replies(RESULTS, Calls({ { "list_tracks", "{}" } }));
    ScriptedEndpoint         endpoint(replies);
    FrontEnd                 front_end({ "list_tracks" });
    REQUIRE(front_end.Ask(endpoint, "Dig") == kRocProfVisResultSuccess);
    for(size_t i = 0; i < RESULTS; ++i)
    {
        front_end.Reply(front_end.WaitForCall().id, std::string(RESULT_CHARS, 'x'));
    }
    REQUIRE(front_end.Finish() == kRocProfVisResultSuccess);

    size_t whole     = 0;
    size_t shortened = 0;
    for(jt::Json& message : endpoint.Messages(RESULTS))
    {
        if(message["role"].getString() == "tool")
        {
            const std::string& content = message["content"].getString();
            whole += content.size() == RESULT_CHARS ? 1 : 0;
            shortened += Contains(content, "earlier result omitted") ? 1 : 0;
        }
    }
    CHECK(whole == RECENT);
    CHECK(shortened == RESULTS - RECENT);
    CHECK(front_end.Number(kRPVAssistantSessionHistoryLimitCharacters) == 120000);
}

TEST_CASE("Bad arguments are refused", "[assistant]")
{
    rocprofvis_controller_arguments_t* args   = rocprofvis_controller_arguments_alloc();
    rocprofvis_controller_future_t*    future = rocprofvis_controller_future_alloc();
    rocprofvis_assistant_session_t* session = rocprofvis_assistant_session_alloc(nullptr);
    REQUIRE(session != nullptr);
    rocprofvis_controller_object_type_t type = kRPVControllerObjectTypeFuture;
    CHECK(rocprofvis_controller_get_object_type(session, &type) ==
          kRocProfVisResultSuccess);
    CHECK(type == kRPVControllerObjectTypeAssistantSession);

    // No endpoint, then no question.
    CHECK(rocprofvis_assistant_ask_async(session, args, nullptr, future) ==
          kRocProfVisResultInvalidArgument);
    rocprofvis_controller_set_string(args, kRPVAssistantQuestionEndpointUrl, 0,
                                     "http://x");
    CHECK(rocprofvis_assistant_ask_async(session, args, nullptr, future) ==
          kRocProfVisResultInvalidArgument);
    // A handle of another kind, and none at all.
    rocprofvis_controller_set_string(args, kRPVAssistantQuestionText, 0, "Hello");
    CHECK(rocprofvis_assistant_ask_async(future, args, nullptr, future) ==
          kRocProfVisResultInvalidArgument);
    CHECK(rocprofvis_assistant_ask_async(session, future, nullptr, future) ==
          kRocProfVisResultInvalidArgument);
    CHECK(rocprofvis_assistant_ask_async(session, args, nullptr, args) ==
          kRocProfVisResultInvalidArgument);
    CHECK(rocprofvis_assistant_cancel(args) == kRocProfVisResultInvalidArgument);
    CHECK(rocprofvis_assistant_ask_async(nullptr, args, nullptr, future) ==
          kRocProfVisResultInvalidArgument);
    CHECK(rocprofvis_assistant_session_alloc(future) == nullptr);
    CHECK(rocprofvis_assistant_submit_host_reply(session, args) ==
          kRocProfVisResultNotLoaded);
    uint64_t value = 0;
    CHECK(rocprofvis_controller_get_uint64(session, kRPVAssistantSessionStatus, 0,
                                           &value) == kRocProfVisResultInvalidType);
    // Nothing to cancel is not an error.
    CHECK(rocprofvis_assistant_cancel(session) == kRocProfVisResultSuccess);

    rocprofvis_assistant_session_free(session);
    rocprofvis_controller_future_free(future);
    rocprofvis_controller_arguments_free(args);
}

TEST_CASE("The endpoint helpers answer through the C ABI", "[assistant][url]")
{
    char     buffer[64] = {};
    uint32_t length     = 0;
    CHECK(rocprofvis_assistant_url_get_origin("HTTPS://Example.com:443/v1", nullptr,
                                              &length) == kRocProfVisResultSuccess);
    CHECK(length == std::string("https://example.com").size());
    CHECK(rocprofvis_assistant_url_get_origin("HTTPS://Example.com:443/v1", buffer,
                                              &length) == kRocProfVisResultSuccess);
    CHECK(std::string(buffer, length) == "https://example.com");

    rocprofvis_assistant_model_use_t model_use = kRPVAssistantModelUseNone;
    CHECK(rocprofvis_assistant_url_get_model_use("https://host.example/openai",
                                                 &model_use) == kRocProfVisResultSuccess);
    CHECK(model_use == kRPVAssistantModelUseDeployment);

    uint64_t cleartext = 0;
    CHECK(rocprofvis_assistant_url_is_cleartext("http://example.com", &cleartext) ==
          kRocProfVisResultSuccess);
    CHECK(cleartext == 1);

    length = sizeof(buffer);
    CHECK(rocprofvis_assistant_redact_key("sk-test-0123456789", "a sk-test-0123456789 b",
                                          buffer, &length) == kRocProfVisResultSuccess);
    CHECK(std::string(buffer, length) == "a [key] b");
}

TEST_CASE("Shutting down waits for a turn that was cancelled", "[assistant]")
{
    ScriptedEndpoint endpoint({});
    endpoint.Hold(0);
    FrontEnd front_end({});
    REQUIRE(front_end.Ask(endpoint, "Slow") == kRocProfVisResultSuccess);
    REQUIRE(endpoint.WaitUntilHolding());
    // Cancels the turn itself, since nobody else has, and does not wait for the
    // endpoint, which is still holding the request.
    const steady_clock_t::time_point start = steady_clock_t::now();
    rocprofvis_assistant_shutdown();
    CHECK(steady_clock_t::now() - start < std::chrono::seconds(2));
    CHECK(front_end.Done());
    CHECK(front_end.Finish() == kRocProfVisResultCancelled);
}

TEST_CASE("A session is told only about the tools its front end offers",
          "[assistant][prompt]")
{
    using namespace RocProfVis::Controller;

    AssistantToolSet headless;
    headless.host_tools = SYSTEM_READS;
    AssistantToolSet desktop;
    desktop.host_tools =
        Joined(Joined(SYSTEM_READS, UI_TOOLS), { "run_analysis_script" });

    const std::string headless_prompt = AssistantSystemPrompt(headless);
    const std::string headless_tools  = BuildAssistantToolsJson(headless).toString();
    const std::string desktop_prompt  = AssistantSystemPrompt(desktop);
    const std::string desktop_tools   = BuildAssistantToolsJson(desktop).toString();
    for(const std::string& name : Joined(UI_TOOLS, { "run_analysis_script" }))
    {
        INFO(name);
        CHECK_FALSE(Names(headless_prompt, name));
        CHECK_FALSE(Names(headless_tools, name));
        CHECK(Names(desktop_prompt, name));
        CHECK(Names(desktop_tools, name));
    }
    for(const std::string& name : SYSTEM_READS)
    {
        INFO(name);
        CHECK(Names(headless_prompt, name));
        CHECK(Contains(headless_tools, "\"name\":\"" + name + "\""));
    }

    // With no front-end tools at all, only the engine's own is described.
    const AssistantToolSet none;
    CHECK(BuildAssistantToolsJson(none).getArray().size() == 1);
    CHECK(AssistantToolNameList(none) == "offer_next_steps");
}

TEST_CASE("A compute session has its own prompt and tools", "[assistant][prompt]")
{
    using namespace RocProfVis::Controller;

    AssistantToolSet compute;
    compute.is_compute = true;
    compute.host_tools = { "compute_overview", "kernel_triage" };
    CHECK(Contains(AssistantSystemPrompt(compute), "THIS IS A COMPUTE WORKLOAD"));
    CHECK_FALSE(Names(AssistantSystemPrompt(compute), "switch_tab"));
    CHECK(AssistantToolNameList(compute) ==
          "compute_overview, kernel_triage, offer_next_steps");
    compute.host_tools.push_back("switch_tab");
    CHECK(Names(AssistantSystemPrompt(compute), "switch_tab"));

    // A tool of the other kind has no description here, so it is not kept.
    CHECK(KnownAssistantHostTools(true, { "goto", "switch_tab", "nonsense" }) ==
          std::vector<std::string>{ "switch_tab" });
    CHECK(KnownAssistantHostTools(false, { "goto", "kernel_triage" }) ==
          std::vector<std::string>{ "goto" });
}
