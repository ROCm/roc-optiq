// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// The assistant's endpoint client against a real HTTP server on loopback:
// where the model list is asked for, how the key travels, what is refused,
// and the /v1 a self-hosted URL with no path gets for chat.

#include "agenticprofiling/rocprofvis_ai_client.h"
#include "agenticprofiling/rocprofvis_ai_tool_schema.h"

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
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace RocProfVis
{
namespace View
{
// Send() attaches the tool schema, which lives with the tools. A request here
// that offers tools sends this one tool, in the Chat Completions shape the real
// schema is built in, so each API's own tool list has something to carry.
jt::Json
BuildAssistantToolsJson(bool)
{
    jt::Json tools;
    jt::Json& function                                   = tools[0]["function"];
    tools[0]["type"]                                     = "function";
    function["name"]                                     = "trace_overview";
    function["description"]                              = "Where the activity is.";
    function["parameters"]["type"]                       = "object";
    function["parameters"]["properties"]["bins"]["type"] = "integer";
    return tools;
}
}  // namespace View
}  // namespace RocProfVis

using namespace RocProfVis::View;

namespace
{

constexpr char JSON_TYPE[] = "application/json";

// An HTTP server on a free loopback port. Routes go on before Start().
class LocalServer
{
public:
    ~LocalServer() { Stop(); }

    httplib::Server& Http() { return m_server; }

    void Start()
    {
        m_port   = m_server.bind_to_any_port("127.0.0.1");
        m_thread = std::thread([this]() { m_server.listen_after_bind(); });
        m_server.wait_until_ready();
    }

    void Stop()
    {
        if(m_thread.joinable())
        {
            m_server.stop();
            m_thread.join();
        }
    }

    std::string Url(const std::string& path = std::string()) const
    {
        return "http://127.0.0.1:" + std::to_string(m_port) + path;
    }

private:
    httplib::Server m_server;
    std::thread     m_thread;
    int             m_port = 0;
};

// Polls the lookup the way frames do until it has answered for this URL.
bool
WaitForList(AssistantModelCatalog& catalog, const std::string& url)
{
    const std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while(std::chrono::steady_clock::now() < deadline)
    {
        if(!catalog.Poll() && catalog.Url() == url)
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

std::vector<std::string>
ListFrom(const std::string& url, const std::string& token = std::string(),
         AssistantApi api = AssistantApi::kAuto)
{
    AssistantModelCatalog catalog;
    catalog.Request(url, token, api);
    REQUIRE(WaitForList(catalog, url));
    return catalog.Models();
}

void
ServeList(httplib::Server& server, const std::string& path, const std::string& body)
{
    server.Get(path, [body](const httplib::Request&, httplib::Response& response) {
        response.set_content(body, JSON_TYPE);
    });
}

AssistantChatRequest
ChatRequest(const std::string& url, const std::string& model)
{
    AssistantChatRequest request;
    request.endpoint_url = url;
    request.model        = model;
    request.enable_tools = false;
    AssistantMessage message;
    message.role    = "user";
    message.content = "hi";
    request.messages.push_back(message);
    return request;
}

std::string
Completion(const std::string& reply)
{
    return R"({"choices":[{"message":{"role":"assistant","content":")" + reply +
           R"("},"finish_reason":"stop"}]})";
}

}  // namespace

TEST_CASE("Assistant endpoint credential ownership is scheme host and port",
          "[assistant][models]")
{
    CHECK(AssistantEndpointsShareOrigin(" HTTPS://Example.COM/v1 ",
                                        "https://example.com/azure?apiVersion=1"));
    CHECK_FALSE(
        AssistantEndpointsShareOrigin("https://example.com/v1", "http://example.com/v1"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("https://example.com/v1",
                                              "https://other.example/v1"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("https://example.com/v1",
                                              "https://example.com:8443/v1"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("not a URL", "not a URL"));
}

TEST_CASE("A hostname beginning with 127 is not trusted as loopback",
          "[assistant][models]")
{
    AssistantChatRequest request = ChatRequest("http://127.attacker.invalid", "model");
    request.api_token            = "must-not-leave";

    AssistantChatCall         call;
    const AssistantChatResult result = call.Send(request);
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("plain http") != std::string::npos);
}

TEST_CASE("A reply too large to read is not asked for twice", "[assistant][chat]")
{
    // Past the reply cap httplib stops reading and reports a read error. The
    // endpoint has run the request by then, so posting it again would run it twice.
    static constexpr size_t OVERSIZED_REPLY_BYTES = 9 * 1024 * 1024;
    LocalServer             server;
    std::atomic<int>        posts{ 0 };
    server.Http().Post("/v1/chat/completions",
                       [&posts](const httplib::Request&, httplib::Response& response) {
                           ++posts;
                           response.set_content(std::string(OVERSIZED_REPLY_BYTES, 'x'),
                                                JSON_TYPE);
                       });
    server.Start();

    AssistantChatCall         call;
    const AssistantChatResult result = call.Send(ChatRequest(server.Url("/v1"), "model"));
    CHECK_FALSE(result.ok);
    CHECK(posts == 1);
}

// The 400 a reasoning model's chat route gives for tools beside the effort it
// fills in, in the gateway's words. Nothing in it is a model name.
constexpr char TOOLS_BESIDE_REASONING_REFUSAL[] =
    R"({"error":{"message":"Function tools with reasoning_effort are not )"
    R"(supported for this model in /v1/chat/completions. To use function )"
    R"(tools, use /v1/responses or set reasoning_effort to 'none'."}})";

TEST_CASE("Tools refused beside a reasoning effort are asked for again, once per route",
          "[assistant][chat]")
{
    LocalServer      server;
    std::atomic<int> refused{ 0 };
    std::atomic<int> without_effort{ 0 };
    std::atomic<int> effort_none{ 0 };
    server.Http().Post("/v1/chat/completions", [&](const httplib::Request& request,
                                                   httplib::Response&      response) {
        const bool tools  = request.body.find("tool_choice") != std::string::npos;
        const bool effort = request.body.find("reasoning_effort") != std::string::npos;
        if(tools && !effort)
        {
            ++refused;
            response.status = 400;
            response.set_content(TOOLS_BESIDE_REASONING_REFUSAL, JSON_TYPE);
            return;
        }
        if(effort && request.body.find("\"none\"") != std::string::npos)
        {
            ++effort_none;
        }
        else if(!effort)
        {
            ++without_effort;
        }
        response.set_content(Completion("answered"), JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest tool_round = ChatRequest(server.Url("/v1"), "gpt-6-luna");
    tool_round.enable_tools         = true;
    AssistantChatCall         first_call;
    const AssistantChatResult first = first_call.Send(tool_round);
    CHECK(first.ok);
    CHECK(first.reply == "answered");
    CHECK(refused == 1);
    CHECK(effort_none == 1);

    // The next tool round of the session goes out with none from the start.
    AssistantChatCall second_call;
    CHECK(second_call.Send(tool_round).ok);
    CHECK(refused == 1);
    CHECK(effort_none == 2);

    // The write-up has no tools, so the model keeps its own effort there.
    AssistantChatRequest write_up = tool_round;
    write_up.enable_tools         = false;
    AssistantChatCall write_up_call;
    CHECK(write_up_call.Send(write_up).ok);
    CHECK(without_effort == 1);

    // Another model behind the same URL is asked as usual first.
    AssistantChatRequest other_model = tool_round;
    other_model.model                = "gpt-5.6-luna";
    AssistantChatCall other_call;
    CHECK(other_call.Send(other_model).ok);
    CHECK(refused == 2);
}

TEST_CASE("An ordinary 400 for a tool round is not asked for again", "[assistant][chat]")
{
    LocalServer      server;
    std::atomic<int> posts{ 0 };
    server.Http().Post("/v1/chat/completions",
                       [&posts](const httplib::Request&, httplib::Response& response) {
                           ++posts;
                           response.status = 400;
                           response.set_content(
                               R"({"error":{"message":"The model does not exist."}})",
                               JSON_TYPE);
                       });
    server.Start();

    AssistantChatRequest tool_round = ChatRequest(server.Url("/v1"), "missing");
    tool_round.enable_tools         = true;
    AssistantChatCall         call;
    const AssistantChatResult result = call.Send(tool_round);
    CHECK_FALSE(result.ok);
    CHECK(posts == 1);
}

TEST_CASE("A route that refuses none as well is not remembered", "[assistant][chat]")
{
    LocalServer      server;
    std::atomic<int> refused{ 0 };
    std::atomic<int> none_refused{ 0 };
    server.Http().Post("/v1/chat/completions", [&](const httplib::Request& request,
                                                   httplib::Response&      response) {
        response.status = 400;
        if(request.body.find("reasoning_effort") == std::string::npos)
        {
            ++refused;
            response.set_content(TOOLS_BESIDE_REASONING_REFUSAL, JSON_TYPE);
            return;
        }
        ++none_refused;
        response.set_content(
            R"({"error":{"message":"Unsupported value: 'none' for reasoning_effort."}})",
            JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest tool_round = ChatRequest(server.Url("/v1"), "model");
    tool_round.enable_tools         = true;
    AssistantChatCall first_call;
    CHECK_FALSE(first_call.Send(tool_round).ok);
    AssistantChatCall second_call;
    CHECK_FALSE(second_call.Send(tool_round).ok);
    // Each request asked without the field first, and then once with none.
    CHECK(refused == 2);
    CHECK(none_refused == 2);
}

TEST_CASE("A long provider error is cut on a character boundary", "[assistant][chat]")
{
    // The error reads "The endpoint returned HTTP 400: " and then the message,
    // and is cut at 500 bytes, which here falls inside the two-byte "é".
    const std::string prefix  = "The endpoint returned HTTP 400: ";
    const std::string message = std::string(499 - prefix.size(), 'x') + "\xC3\xA9" +
                                std::string(100, 'y');
    LocalServer       server;
    server.Http().Post("/v1/chat/completions",
                       [message](const httplib::Request&, httplib::Response& response) {
                           const std::string body =
                               R"({"error":{"message":")" + message + R"("}})";
                           response.status = 400;
                           response.set_content(body, JSON_TYPE);
                       });
    server.Start();

    AssistantChatCall         call;
    const AssistantChatResult result = call.Send(ChatRequest(server.Url("/v1"), "model"));
    CHECK_FALSE(result.ok);
    CHECK(result.error == prefix + std::string(499 - prefix.size(), 'x') + "...");
}

TEST_CASE("The key is blanked in the form it is sent in, when it is long enough",
          "[assistant][key]")
{
    // Trimmed the way the auth header trims it, and every copy goes.
    std::string text = "rejected sk-test-0123456789; sk-test-0123456789 is revoked";
    AssistantRedactKey(" sk-test-0123456789\n", text);
    CHECK(text == "rejected [key]; [key] is revoked");

    // A key this short could be an ordinary word, so it is left alone.
    std::string words = "a short reply";
    AssistantRedactKey("short", words);
    CHECK(words == "a short reply");

    std::string blank = "nothing to blank";
    AssistantRedactKey(" \n", blank);
    CHECK(blank == "nothing to blank");
}

TEST_CASE("The key stays out of the request body and out of what comes back",
          "[assistant][key]")
{
    const std::string key = "sk-test-0123456789";  // gitleaks:allow
    LocalServer       server;
    std::atomic<bool> key_in_body{ false };
    server.Http().Post("/echo/chat/completions",
                       [key, &key_in_body](const httplib::Request& request,
                                           httplib::Response&      response) {
                           key_in_body = request.body.find(key) != std::string::npos;
                           response.set_content(Completion("your key is " + key),
                                                JSON_TYPE);
                       });
    server.Http().Post("/refuse/chat/completions",
                       [key](const httplib::Request&, httplib::Response& response) {
                           const std::string body =
                               R"({"error":{"message":"invalid key )" + key + R"("}})";
                           response.status = 401;
                           response.set_content(body, JSON_TYPE);
                       });
    server.Start();

    AssistantChatRequest echo = ChatRequest(server.Url("/echo"), "model");
    echo.api_token            = key;
    echo.messages.front().content = "my key is " + key;
    AssistantChatCall         echo_call;
    const AssistantChatResult echoed = echo_call.Send(echo);
    CHECK(echoed.ok);
    CHECK_FALSE(key_in_body);
    CHECK(echoed.reply == "your key is [key]");

    AssistantChatRequest refuse = ChatRequest(server.Url("/refuse"), "model");
    refuse.api_token            = key;
    AssistantChatCall         refuse_call;
    const AssistantChatResult refused = refuse_call.Send(refuse);
    CHECK_FALSE(refused.ok);
    CHECK(refused.error == "The endpoint returned HTTP 401: invalid key [key]");
}

TEST_CASE("Only plain http to a host off this machine is cleartext", "[assistant][url]")
{
    CHECK(AssistantUrlIsCleartext("http://example.com/v1"));
    CHECK(AssistantUrlIsCleartext(" HTTP://Example.com:8080/v1 "));
    // Neither a name that starts with 127 nor a short form of an address is
    // taken as loopback.
    CHECK(AssistantUrlIsCleartext("http://127.attacker.example/v1"));
    CHECK(AssistantUrlIsCleartext("http://127.1/v1"));
    CHECK_FALSE(AssistantUrlIsCleartext("https://example.com/v1"));
    CHECK_FALSE(AssistantUrlIsCleartext("http://localhost:11434"));
    CHECK_FALSE(AssistantUrlIsCleartext("http://127.0.0.1:8080/v1"));
    CHECK_FALSE(AssistantUrlIsCleartext("http://[::1]:8080/v1"));
}

TEST_CASE("An inline harmony call is a tool call, and to= in prose is not",
          "[assistant][chat]")
{
    const std::string call_text = R"(<|channel|>commentary to=functions.list_tracks )"
                                  R"(<|constrain|>json<|message|>{\"limit\":5})";
    const std::string prose =
        "Pass --to=json, set goto=x, or open https://h.example/?to=a&to=b.";
    LocalServer server;
    server.Http().Post("/call/chat/completions",
                       [call_text](const httplib::Request&, httplib::Response& response) {
                           response.set_content(Completion(call_text), JSON_TYPE);
                       });
    server.Http().Post("/prose/chat/completions",
                       [prose](const httplib::Request&, httplib::Response& response) {
                           response.set_content(Completion(prose), JSON_TYPE);
                       });
    server.Start();

    AssistantChatRequest call_request = ChatRequest(server.Url("/call"), "model");
    call_request.enable_tools         = true;
    AssistantChatCall         call;
    const AssistantChatResult called = call.Send(call_request);
    REQUIRE(called.ok);
    REQUIRE(called.tool_calls.size() == 1);
    CHECK(called.tool_calls[0].name == "list_tracks");
    CHECK(called.tool_calls[0].arguments == R"({"limit":5})");
    CHECK(called.reply.empty());

    AssistantChatRequest prose_request = ChatRequest(server.Url("/prose"), "model");
    prose_request.enable_tools         = true;
    AssistantChatCall         prose_call;
    const AssistantChatResult answered = prose_call.Send(prose_request);
    CHECK(answered.ok);
    CHECK(answered.tool_calls.empty());
    CHECK(answered.reply == prose);
}

TEST_CASE("The model list is the data ids, sorted, without repeats or unusable names",
          "[assistant][models]")
{
    LocalServer server;
    ServeList(server.Http(), "/v1/models",
              R"({"object":"list","data":[{"id":"zeta"},{"id":"Alpha"},{"id":"beta"},)"
              R"({"id":"hash##model"},{"id":"zeta"},{"id":"bad\u0007name"},{"id":7},)"
              R"({"object":"model"},"bare"]})");
    server.Start();

    CHECK(ListFrom(server.Url("/v1")) ==
          std::vector<std::string>{ "Alpha", "beta", "hash##model", "zeta" });
}

TEST_CASE("A plain-http URL with no path is listed and chatted with under /v1",
          "[assistant][models]")
{
    LocalServer server;
    ServeList(server.Http(), "/v1/models", R"({"data":[{"id":"llama3.2:latest"}]})");
    server.Http().Post("/v1/chat/completions",
                       [](const httplib::Request&, httplib::Response& response) {
                           response.set_content(Completion("from v1"), JSON_TYPE);
                       });
    server.Http().Post("/chat/completions",
                       [](const httplib::Request&, httplib::Response& response) {
                           response.set_content(Completion("from root"), JSON_TYPE);
                       });
    server.Start();

    CHECK(ListFrom(server.Url()) == std::vector<std::string>{ "llama3.2:latest" });
    CHECK(ListFrom(server.Url("/")) == std::vector<std::string>{ "llama3.2:latest" });

    AssistantChatCall         bare;
    const AssistantChatResult v1 =
        bare.Send(ChatRequest(server.Url(), "llama3.2:latest"));
    CHECK(v1.ok);
    CHECK(v1.reply == "from v1");

    // Naming the route keeps it, for a server that really does serve the root.
    AssistantChatCall         named;
    const AssistantChatResult root =
        named.Send(ChatRequest(server.Url("/chat/completions"), "llama3.2:latest"));
    CHECK(root.ok);
    CHECK(root.reply == "from root");
}

TEST_CASE("An Azure-style URL lists the gateway's /v1 models with the subscription key",
          "[assistant][models]")
{
    LocalServer server;
    server.Http().Get(
        "/v1/models", [](const httplib::Request& request, httplib::Response& response) {
            const bool keyed =
                request.get_header_value("Ocp-Apim-Subscription-Key") == "secret" &&
                !request.has_header("Authorization");
            if(!keyed)
            {
                response.status = 401;
                return;
            }
            response.set_content(R"({"data":[{"id":"listed-model"}]})", JSON_TYPE);
        });
    server.Start();

    // A pasted key brings whitespace along, which no header may carry.
    CHECK(ListFrom(server.Url("/azure"), " secret\n") ==
          std::vector<std::string>{ "listed-model" });
    CHECK(ListFrom(server.Url("/azure")).empty());
}

TEST_CASE("An OpenAI-style URL lists beside its chat route with a bearer key",
          "[assistant][models]")
{
    LocalServer server;
    server.Http().Get("/api/v1/models", [](const httplib::Request& request,
                                           httplib::Response&      response) {
        if(request.get_header_value("Authorization") != "Bearer secret")
        {
            response.status = 401;
            return;
        }
        response.set_content(R"({"data":[{"id":"openai/gpt-4o"}]})", JSON_TYPE);
    });
    server.Start();

    CHECK(ListFrom(server.Url("/api/v1"), "secret") ==
          std::vector<std::string>{ "openai/gpt-4o" });
    CHECK(ListFrom(server.Url("/api/v1/chat/completions"), "secret") ==
          std::vector<std::string>{ "openai/gpt-4o" });
}

TEST_CASE("A listed name that quotes the key is not offered", "[assistant][models]")
{
    LocalServer server;
    ServeList(server.Http(), "/v1/models",
              R"({"data":[{"id":"gpt-4o"},{"id":"echo-sk-test-0123456789"}]})");
    server.Start();

    CHECK(ListFrom(server.Url("/v1"), "sk-test-0123456789") ==
          std::vector<std::string>{ "gpt-4o" });
}

TEST_CASE("An upper-case scheme is listed like a lower-case one", "[assistant][models]")
{
    LocalServer server;
    ServeList(server.Http(), "/v1/models", R"({"data":[{"id":"gpt-4o"}]})");
    server.Start();

    // cpp-httplib takes only a lower-case scheme, and gives no client for another.
    const std::string url = "HTTP" + server.Url("/v1").substr(std::string("http").size());
    CHECK(ListFrom(url) == std::vector<std::string>{ "gpt-4o" });
}

TEST_CASE(
    "No list comes from an error, a redirect, a body that is not one, or a huge one",
    "[assistant][models]")
{
    const std::string list = R"({"data":[{"id":"listed"}]})";
    std::atomic<int>  redirected_hits(0);
    LocalServer       server;
    server.Http().Get("/missing/models",
                      [](const httplib::Request&, httplib::Response& response) {
                          response.status = 404;
                      });
    // Followed, this would land on a real list and hand it the key.
    server.Http().Get("/moved/models",
                      [](const httplib::Request&, httplib::Response& response) {
                          response.set_redirect("/v1/models");
                      });
    server.Http().Get(
        "/v1/models",
        [&redirected_hits, list](const httplib::Request&, httplib::Response& response) {
            ++redirected_hits;
            response.set_content(list, JSON_TYPE);
        });
    server.Http().Get("/text/models",
                      [](const httplib::Request&, httplib::Response& response) {
                          response.set_content("not json", "text/plain");
                      });
    ServeList(server.Http(), "/object/models", R"({"data":{"id":"listed"}})");
    ServeList(server.Http(), "/huge/models", std::string(9 * 1024 * 1024, ' ') + list);
    server.Start();

    for(const char* path : { "/missing", "/moved", "/text", "/object", "/huge" })
    {
        INFO(path);
        CHECK(ListFrom(server.Url(path)).empty());
    }
    CHECK(redirected_hits == 0);
}

TEST_CASE("A host that is not listening gives an empty list without a long wait",
          "[assistant][models]")
{
    LocalServer gone;
    gone.Start();
    const std::string url = gone.Url("/v1");
    gone.Stop();

    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    CHECK(ListFrom(url).empty());
    // A refused connect is quick, though Windows retries it for a second or two.
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
}

TEST_CASE("Dropping a lookup mid-response does not wait for the server to finish",
          "[assistant][models]")
{
    // Declared first, so it outlives the server threads that write it.
    std::atomic<bool> streaming(false);
    LocalServer       server;
    server.Http().Get("/slow/models", [&streaming](const httplib::Request&,
                                                   httplib::Response& response) {
        response.set_chunked_content_provider(
            JSON_TYPE, [&streaming](size_t, httplib::DataSink& sink) {
                streaming = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                return sink.write(" ", 1);
            });
    });
    server.Start();

    std::chrono::steady_clock::time_point dropped;
    {
        AssistantModelCatalog catalog;
        catalog.Request(server.Url("/slow"), "");
        const std::chrono::steady_clock::time_point deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while(!streaming && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE(streaming);
        dropped = std::chrono::steady_clock::now();
    }
    CHECK(std::chrono::steady_clock::now() - dropped < std::chrono::seconds(1));
}

TEST_CASE("Asking again while a lookup runs sends nothing new unless the key changed",
          "[assistant][models]")
{
    std::atomic<int> hits(0);
    LocalServer      server;
    server.Http().Get("/v1/models",
                      [&hits](const httplib::Request&, httplib::Response& response) {
                          ++hits;
                          std::this_thread::sleep_for(std::chrono::milliseconds(100));
                          response.set_content(R"({"data":[{"id":"m"}]})", JSON_TYPE);
                      });
    server.Start();

    AssistantModelCatalog catalog;
    const std::string     url = server.Url("/v1");
    catalog.Request(url, "key");
    catalog.Request(url, "key");
    REQUIRE(WaitForList(catalog, url));
    CHECK(hits == 1);

    catalog.Request(url, "other key");
    CHECK(catalog.Models().empty());
    CHECK(catalog.Url().empty());
    REQUIRE(WaitForList(catalog, url));
    CHECK(hits == 2);
    CHECK(catalog.Models() == std::vector<std::string>{ "m" });
}

TEST_CASE("Default ports and fragments keep the same origin while malformed URLs have none",
          "[assistant][url]")
{
    CHECK(AssistantEndpointsShareOrigin("https://example.com:443/v1",
                                        "https://example.com/v1#frag"));
    CHECK(AssistantEndpointsShareOrigin("http://example.com:80/v1",
                                        "http://example.com/v2"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("https://", "https://"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("https://:443/v1", "https://:443/v1"));
    CHECK_FALSE(AssistantEndpointsShareOrigin("ftp://example.com/v1",
                                              "ftp://example.com/v1"));
    CHECK(AssistantUrlOrigin("http://").empty());
    CHECK(AssistantUrlOrigin("http://[::1].attacker.example/v1").empty());
    CHECK_FALSE(AssistantUrlIsCleartext("http://"));
}

TEST_CASE("An Azure /openai base URL routes deployments and subscription keys as Azure",
          "[assistant][chat][models]")
{
    LocalServer server;
    server.Http().Get(
        "/v1/models", [](const httplib::Request& request, httplib::Response& response) {
            if(request.get_header_value("Ocp-Apim-Subscription-Key") != "secret")
            {
                response.status = 401;
                return;
            }
            response.set_content(R"({"data":[{"id":"my-deploy"}]})", JSON_TYPE);
        });
    server.Http().Post("/openai/deployments/my-deploy/chat/completions",
                       [](const httplib::Request& request, httplib::Response& response) {
                           if(request.get_header_value("Ocp-Apim-Subscription-Key") !=
                                  "secret" ||
                              !request.has_param("apiVersion"))
                           {
                               response.status = 401;
                               return;
                           }
                           response.set_content(Completion("azure ok"), JSON_TYPE);
                       });
    server.Start();

    CHECK(ListFrom(server.Url("/openai"), "secret") ==
          std::vector<std::string>{ "my-deploy" });

    AssistantChatRequest request = ChatRequest(server.Url("/openai/"), "my-deploy");
    request.api_token            = "secret";
    AssistantChatCall         call;
    const AssistantChatResult result = call.Send(request);
    CHECK(result.ok);
    CHECK(result.reply == "azure ok");
}

TEST_CASE("An OpenAI-compatible API on a longer path ending in /openai is not Azure",
          "[assistant][chat][models]")
{
    LocalServer server;
    server.Http().Get("/v1beta/openai/models", [](const httplib::Request& request,
                                                  httplib::Response&      response) {
        if(request.get_header_value("Authorization") != "Bearer secret")
        {
            response.status = 401;
            return;
        }
        response.set_content(R"({"data":[{"id":"gemini-flash"}]})", JSON_TYPE);
    });
    server.Http().Post("/v1beta/openai/chat/completions",
                       [](const httplib::Request& request, httplib::Response& response) {
                           if(request.get_header_value("Authorization") !=
                                  "Bearer secret" ||
                              request.body.find("gemini-flash") == std::string::npos)
                           {
                               response.status = 401;
                               return;
                           }
                           response.set_content(Completion("compatible ok"), JSON_TYPE);
                       });
    server.Start();

    CHECK(ListFrom(server.Url("/v1beta/openai/"), "secret") ==
          std::vector<std::string>{ "gemini-flash" });

    for(const char* path : { "/v1beta/openai/", "/v1beta/openai/chat/completions" })
    {
        AssistantChatRequest request = ChatRequest(server.Url(path), "gemini-flash");
        request.api_token            = "secret";
        AssistantChatCall         call;
        const AssistantChatResult result = call.Send(request);
        CHECK(result.ok);
        CHECK(result.reply == "compatible ok");
    }
}

TEST_CASE("A blank model is required only when the URL does not already name one",
          "[assistant][url]")
{
    CHECK(AssistantUrlNeedsModel("https://api.openai.com/v1"));
    CHECK(AssistantUrlNeedsModel("http://127.0.0.1:11434"));
    CHECK(AssistantUrlNeedsModel("https://host.example/v1beta/openai"));
    CHECK(AssistantUrlNeedsModel("https://host.example/openai"));
    CHECK(AssistantUrlNeedsModel("https://host.example/azure"));
    CHECK(AssistantUrlNeedsModel("https://host.example/azure/engines"));
    CHECK(AssistantUrlNeedsModel("https://host.example/openai/deployments"));
    CHECK(AssistantUrlNeedsModel("https://host.example/v1?x=/deployments/my-dep"));
    CHECK_FALSE(
        AssistantUrlNeedsModel("https://host.example/openai/deployments/my-dep"));
    CHECK_FALSE(AssistantUrlNeedsModel(
        "https://host.example/openai/deployments/my-dep/chat/completions"));
    CHECK_FALSE(AssistantUrlNeedsModel(
        "https://host.example/azure/engines/my-dep?api-version=2024-09-01-preview"));
    CHECK_FALSE(
        AssistantUrlNeedsModel("  https://host.example/azure/engines/my-dep/  "));
    // An Azure-flavoured URL that is not a bare base and does not name a
    // deployment never reads the model name, so a blank one is allowed.
    CHECK_FALSE(AssistantUrlNeedsModel("https://host.example/service/azure/health"));
    CHECK(
        AssistantModelCaption("https://host.example/service/azure/health", "").empty());

    CHECK(AssistantNamedDeployment("https://host.example/openai/deployments/my-dep") ==
          "my-dep");
    CHECK(AssistantNamedDeployment(
              "https://host.example/azure/engines/my-dep/chat/completions") == "my-dep");
    CHECK(AssistantNamedDeployment(
              "https://host.example/openai/deployments/my-dep#section") == "my-dep");
    CHECK(AssistantNamedDeployment("https://api.openai.com/v1").empty());
    CHECK(AssistantNamedDeployment("https://host.example/openai").empty());

    CHECK(AssistantModelCaption("https://api.openai.com/v1", "  ").empty());
    CHECK(AssistantModelCaption("https://api.openai.com/v1", "  listed  ") == "listed");
    CHECK(AssistantModelCaption("https://host.example/openai/deployments/my-dep", "") ==
          "my-dep");
    CHECK(AssistantModelCaption("https://host.example/openai/deployments/my-dep",
                                "other") == "other");

    const std::string openai_blank =
        AssistantBlankModelReason("https://api.openai.com/v1", " \t\n\v\f\r", false);
    CHECK(openai_blank.find("No model") != std::string::npos);
    CHECK(openai_blank.find("list") == std::string::npos);
    const std::string openai_listed =
        AssistantBlankModelReason("https://api.openai.com/v1", "", true);
    CHECK(openai_listed.find("No model") != std::string::npos);
    CHECK(openai_listed.find("list") != std::string::npos);
    CHECK(AssistantBlankModelReason("https://api.openai.com/v1", "listed", true).empty());
    CHECK(AssistantBlankModelReason("https://host.example/openai/deployments/my-dep", "",
                                    true)
              .empty());
    CHECK(AssistantBlankModelReason("https://host.example/openai", "  ", false)
              .find("deployment") != std::string::npos);
    CHECK(AssistantBlankModelReason("https://host.example/azure", "", true)
              .find("deployment") != std::string::npos);
}

TEST_CASE("A blank model is refused on an OpenAI URL and accepted when Azure names "
          "the deployment",
          "[assistant][chat]")
{
    LocalServer       server;
    std::atomic<int>  openai_posts{ 0 };
    std::atomic<int>  azure_posts{ 0 };
    std::atomic<int>  bare_posts{ 0 };
    std::atomic<bool> azure_named_model{ false };

    server.Http().Post(
        "/v1/chat/completions",
        [&openai_posts](const httplib::Request&, httplib::Response& response) {
            ++openai_posts;
            response.set_content(Completion("openai"), JSON_TYPE);
        });
    server.Http().Post(
        "/openai/deployments/my-dep/chat/completions",
        [&azure_posts, &azure_named_model](const httplib::Request& request,
                                           httplib::Response&      response) {
            ++azure_posts;
            azure_named_model = request.body.find("\"model\"") != std::string::npos;
            response.set_content(Completion("named"), JSON_TYPE);
        });
    server.Http().Post(
        "/openai/chat/completions",
        [&bare_posts](const httplib::Request&, httplib::Response& response) {
            ++bare_posts;
            response.set_content(Completion("bare"), JSON_TYPE);
        });
    server.Start();

    AssistantChatCall         openai_call;
    const AssistantChatResult openai =
        openai_call.Send(ChatRequest(server.Url("/v1"), " \t\n\v\f\r"));
    CHECK_FALSE(openai.ok);
    CHECK(openai.error.find("No model") != std::string::npos);
    CHECK(openai_posts == 0);

    AssistantChatCall         named_call;
    const AssistantChatResult named =
        named_call.Send(ChatRequest(server.Url("/openai/deployments/my-dep"), ""));
    CHECK(named.ok);
    CHECK(named.reply == "named");
    CHECK_FALSE(azure_named_model);
    CHECK(azure_posts == 1);

    AssistantChatCall         whitespace_call;
    const AssistantChatResult whitespace = whitespace_call.Send(
        ChatRequest(server.Url("/openai/deployments/my-dep"), " \t"));
    CHECK(whitespace.ok);
    CHECK(azure_posts == 2);
    CHECK_FALSE(azure_named_model);

    AssistantChatCall         bare_call;
    const AssistantChatResult bare =
        bare_call.Send(ChatRequest(server.Url("/openai"), ""));
    CHECK_FALSE(bare.ok);
    CHECK(bare.error.find("deployment") != std::string::npos);
    CHECK(bare_posts == 0);
}

TEST_CASE("Redacting a key in place against itself does not read freed memory",
          "[assistant][key]")
{
    std::string same = "  sk-self-0123456789  ";  // gitleaks:allow
    AssistantRedactKey(same, same);
    CHECK(same == "  [key]  ");
}

namespace
{

// A request body as JSON, so a test checks its shape rather than its text.
jt::Json
ParsedBody(const std::string& body)
{
    std::pair<jt::Json::Status, jt::Json> parsed = jt::Json::parse(body);
    REQUIRE(parsed.first == jt::Json::success);
    return parsed.second;
}

std::string
Text(jt::Json& node)
{
    return node.isString() ? node.getString() : std::string();
}

int64_t
Number(jt::Json& node)
{
    return node.isLong() ? node.getLong() : -1;
}

// One request a test endpoint saw: its body and the headers the APIs differ on.
struct seen_request_t
{
    std::string body;
    std::string api_key;
    std::string version;
    std::string authorization;
};

// What a test endpoint saw, under a lock: the handler runs on the server's
// thread and the checks on the test's.
struct seen_requests_t
{
    std::mutex                  mutex;
    std::vector<seen_request_t> requests;

    void Add(const httplib::Request& request)
    {
        seen_request_t seen;
        seen.body          = request.body;
        seen.api_key       = request.get_header_value("x-api-key");
        seen.version       = request.get_header_value("anthropic-version");
        seen.authorization = request.get_header_value("Authorization");
        std::lock_guard<std::mutex> lock(mutex);
        requests.push_back(seen);
    }

    std::vector<seen_request_t> All()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return requests;
    }
};

// A tool round the way the panel sends one: the system prompt, then the
// question, with tools offered.
AssistantChatRequest
ToolRound(const std::string& url, const std::string& model, AssistantApi api)
{
    AssistantChatRequest request = ChatRequest(url, model);
    request.api                  = api;
    request.enable_tools         = true;
    AssistantMessage system;
    system.role    = "system";
    system.content = "You are Optiq.";
    request.messages.insert(request.messages.begin(), system);
    return request;
}

// What the panel adds after a tool round: the reply as it came back, then each
// call's result.
void
AppendToolRound(AssistantChatRequest& request, const AssistantChatResult& result,
                const std::string& output)
{
    AssistantMessage assistant;
    assistant.role           = "assistant";
    assistant.content        = result.reply;
    assistant.tool_calls     = result.tool_calls;
    assistant.provider_api   = result.provider_api;
    assistant.provider_state = result.provider_state;
    request.messages.push_back(assistant);
    for(const AssistantToolCall& call : result.tool_calls)
    {
        AssistantMessage tool;
        tool.role         = "tool";
        tool.name         = call.name;
        tool.tool_call_id = call.id;
        tool.content      = output;
        request.messages.push_back(tool);
    }
}

}  // namespace

TEST_CASE("Auto picks the API from the host and path, and a choice is kept",
          "[assistant][url]")
{
    CHECK(AssistantResolveApi(AssistantApi::kAuto, "https://api.anthropic.com") ==
          AssistantApi::kAnthropic);
    CHECK(AssistantResolveApi(AssistantApi::kAuto, "https://api.openai.com/v1") ==
          AssistantApi::kOpenAiResponses);
    CHECK(AssistantResolveApi(AssistantApi::kAuto, "http://localhost:11434") ==
          AssistantApi::kOllama);
    CHECK(AssistantResolveApi(AssistantApi::kAuto, "http://127.0.0.1:11434/api/chat") ==
          AssistantApi::kOllama);
    CHECK(AssistantResolveApi(AssistantApi::kAuto, "http://localhost:11434/v1") ==
          AssistantApi::kOpenAiChat);
    // OpenRouter and other gateways mount an OpenAI-compatible API at /api/v1.
    CHECK(AssistantResolveApi(AssistantApi::kAuto, "https://openrouter.ai/api/v1") ==
          AssistantApi::kOpenAiChat);
    CHECK(AssistantResolveApi(AssistantApi::kAuto, "https://llm-api.example/azure") ==
          AssistantApi::kOpenAiChat);
    CHECK(AssistantResolveApi(AssistantApi::kAuto, "https://api.x.ai/v1") ==
          AssistantApi::kOpenAiChat);
    CHECK(AssistantResolveApi(AssistantApi::kAnthropic, "https://api.openai.com/v1") ==
          AssistantApi::kAnthropic);

    CHECK(AssistantApiFromId(AssistantApiId(AssistantApi::kOllama)) ==
          AssistantApi::kOllama);
    CHECK(AssistantApiFromId("not an api") == AssistantApi::kAuto);
    CHECK(AssistantThinkingFromId(AssistantThinkingId(AssistantThinking::kHigh)) ==
          AssistantThinking::kHigh);
    CHECK(AssistantThinkingFromId("") == AssistantThinking::kDefault);
}

TEST_CASE("Anthropic gets its own body and headers, and its thinking goes back with "
          "the call",
          "[assistant][chat][anthropic]")
{
    constexpr char  KEY[] = "test-key-anthropic";
    LocalServer     server;
    seen_requests_t seen;
    server.Http().Post("/v1/messages", [&seen](const httplib::Request& request,
                                               httplib::Response&      response) {
        seen.Add(request);
        if(request.body.find("tool_result") == std::string::npos)
        {
            response.set_content(
                R"({"type":"message","role":"assistant","content":[)"
                R"({"type":"thinking","thinking":"Look first.","signature":"sig-1"},)"
                R"({"type":"tool_use","id":"toolu_1","name":"trace_overview",)"
                R"("input":{"bins":8}}],"stop_reason":"tool_use","usage":)"
                R"({"input_tokens":10,"output_tokens":5,"cache_read_input_tokens":90}})",
                JSON_TYPE);
            return;
        }
        response.set_content(R"({"type":"message","role":"assistant","content":)"
                             R"([{"type":"text","text":"done"}],"stop_reason":"end_turn"})",
                             JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest request =
        ToolRound(server.Url(), "claude-test", AssistantApi::kAnthropic);
    request.api_token = KEY;
    request.thinking  = AssistantThinking::kMedium;
    AssistantChatCall         first_call;
    const AssistantChatResult first = first_call.Send(request);
    REQUIRE(first.ok);
    REQUIRE(first.tool_calls.size() == 1);
    CHECK(first.tool_calls[0].id == "toolu_1");
    CHECK(first.tool_calls[0].name == "trace_overview");
    CHECK(first.tool_calls[0].arguments == R"({"bins":8})");
    CHECK(first.thinking == "Look first.");
    CHECK(first.provider_api == AssistantApi::kAnthropic);
    // Anthropic counts cache reads apart from input_tokens.
    CHECK(first.prompt_tokens == 100);
    CHECK(first.cached_tokens == 90);

    AppendToolRound(request, first, "total_events: 3");
    AssistantChatCall         second_call;
    const AssistantChatResult second = second_call.Send(request);
    CHECK(second.ok);
    CHECK(second.reply == "done");

    const std::vector<seen_request_t> requests = seen.All();
    REQUIRE(requests.size() == 2);
    CHECK(requests[0].api_key == KEY);
    CHECK(requests[0].version == "2023-06-01");
    CHECK(requests[0].authorization.empty());

    jt::Json body = ParsedBody(requests[0].body);
    CHECK(Text(body["model"]) == "claude-test");
    CHECK(Text(body["system"][0]["text"]) == "You are Optiq.");
    CHECK(Number(body["thinking"]["budget_tokens"]) == 8192);
    CHECK(Number(body["max_tokens"]) > Number(body["thinking"]["budget_tokens"]));
    CHECK(Text(body["tools"][0]["name"]) == "trace_overview");
    CHECK(Text(body["tools"][0]["input_schema"]["type"]) == "object");
    CHECK(Text(body["messages"][0]["role"]) == "user");

    // The signed thinking goes back first and unchanged, and the result rides
    // in the next user turn.
    jt::Json  follow_up = ParsedBody(requests[1].body);
    jt::Json& turns     = follow_up["messages"];
    REQUIRE(turns.isArray());
    REQUIRE(turns.getArray().size() == 3);
    CHECK(Text(turns[1]["role"]) == "assistant");
    CHECK(Text(turns[1]["content"][0]["type"]) == "thinking");
    CHECK(Text(turns[1]["content"][0]["signature"]) == "sig-1");
    CHECK(Text(turns[1]["content"][1]["type"]) == "tool_use");
    CHECK(Text(turns[2]["role"]) == "user");
    CHECK(Text(turns[2]["content"][0]["type"]) == "tool_result");
    CHECK(Text(turns[2]["content"][0]["tool_use_id"]) == "toolu_1");
}

TEST_CASE("Anthropic's write-up round keeps the tools for the history and turns "
          "them off",
          "[assistant][chat][anthropic]")
{
    LocalServer     server;
    seen_requests_t seen;
    server.Http().Post("/v1/messages", [&seen](const httplib::Request& request,
                                               httplib::Response&      response) {
        seen.Add(request);
        response.set_content(R"({"content":[{"type":"text","text":"written"}],)"
                             R"("stop_reason":"end_turn"})",
                             JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest request =
        ToolRound(server.Url(), "claude-test", AssistantApi::kAnthropic);
    AssistantChatResult earlier;
    earlier.tool_calls.push_back({ "toolu_9", "trace_overview", "{}" });
    AppendToolRound(request, earlier, "total_events: 3");
    request.enable_tools = false;

    AssistantChatCall         call;
    const AssistantChatResult result = call.Send(request);
    CHECK(result.ok);
    CHECK(result.reply == "written");
    const std::vector<seen_request_t> requests = seen.All();
    REQUIRE(requests.size() == 1);
    jt::Json body = ParsedBody(requests[0].body);
    CHECK(Text(body["tools"][0]["name"]) == "trace_overview");
    CHECK(Text(body["tool_choice"]["type"]) == "none");
}

TEST_CASE("A thinking level the model refuses is dropped, kept off, and reported",
          "[assistant][chat][anthropic]")
{
    LocalServer      server;
    std::atomic<int> with_thinking{ 0 };
    std::atomic<int> without_thinking{ 0 };
    server.Http().Post("/v1/messages", [&](const httplib::Request& request,
                                           httplib::Response&      response) {
        if(request.body.find("\"thinking\"") != std::string::npos)
        {
            ++with_thinking;
            response.status = 400;
            response.set_content(
                R"({"type":"error","error":{"type":"invalid_request_error","message":)"
                R"("thinking: Extended thinking is not supported for this model."}})",
                JSON_TYPE);
            return;
        }
        ++without_thinking;
        response.set_content(R"({"content":[{"type":"text","text":"plain"}],)"
                             R"("stop_reason":"end_turn"})",
                             JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest request = ChatRequest(server.Url(), "claude-old");
    request.api                  = AssistantApi::kAnthropic;
    request.thinking             = AssistantThinking::kHigh;
    AssistantChatCall         first_call;
    const AssistantChatResult first = first_call.Send(request);
    CHECK(first.ok);
    CHECK(first.reply == "plain");
    CHECK(first.notice.find("thinking") != std::string::npos);
    CHECK(with_thinking == 1);
    CHECK(without_thinking == 1);

    // Remembered for this route and model: the next round goes without it.
    AssistantChatCall         second_call;
    const AssistantChatResult second = second_call.Send(request);
    CHECK(second.ok);
    CHECK(second.notice.empty());
    CHECK(with_thinking == 1);
    CHECK(without_thinking == 2);
}

TEST_CASE("OpenAI Responses gets instructions and flat tools, and its reasoning goes "
          "back beside the outputs",
          "[assistant][chat][responses]")
{
    LocalServer     server;
    seen_requests_t seen;
    server.Http().Post("/v1/responses", [&seen](const httplib::Request& request,
                                                httplib::Response&      response) {
        seen.Add(request);
        if(request.body.find("function_call_output") == std::string::npos)
        {
            response.set_content(
                R"({"status":"completed","error":null,"output":[)"
                R"({"type":"reasoning","id":"rs_1","summary":[],)"
                R"("encrypted_content":"sealed"},)"
                R"({"type":"function_call","id":"fc_1","call_id":"call_1",)"
                R"("name":"trace_overview","arguments":"{\"bins\":4}"}],)"
                R"("usage":{"input_tokens":20,"output_tokens":3,)"
                R"("input_tokens_details":{"cached_tokens":5}}})",
                JSON_TYPE);
            return;
        }
        response.set_content(
            R"({"status":"completed","output":[{"type":"message","role":"assistant",)"
            R"("content":[{"type":"output_text","text":"answer"}]}]})",
            JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest request =
        ToolRound(server.Url("/v1"), "gpt-test", AssistantApi::kOpenAiResponses);
    request.api_token = "test-key-responses";
    request.thinking  = AssistantThinking::kLow;
    AssistantChatCall         first_call;
    const AssistantChatResult first = first_call.Send(request);
    REQUIRE(first.ok);
    REQUIRE(first.tool_calls.size() == 1);
    CHECK(first.tool_calls[0].id == "call_1");
    CHECK(first.tool_calls[0].arguments == R"({"bins":4})");
    CHECK(first.cached_tokens == 5);

    AppendToolRound(request, first, "total_events: 3");
    AssistantChatCall         second_call;
    const AssistantChatResult second = second_call.Send(request);
    CHECK(second.ok);
    CHECK(second.reply == "answer");

    const std::vector<seen_request_t> requests = seen.All();
    REQUIRE(requests.size() == 2);
    CHECK(requests[0].authorization == "Bearer test-key-responses");
    jt::Json body = ParsedBody(requests[0].body);
    CHECK(Text(body["model"]) == "gpt-test");
    CHECK(Text(body["instructions"]) == "You are Optiq.");
    CHECK(Text(body["input"][0]["role"]) == "user");
    CHECK(Text(body["tools"][0]["name"]) == "trace_overview");
    REQUIRE(body["tools"][0]["strict"].isBool());
    CHECK_FALSE(body["tools"][0]["strict"].getBool());
    CHECK(Text(body["reasoning"]["effort"]) == "low");
    CHECK(Text(body["include"][0]) == "reasoning.encrypted_content");
    REQUIRE(body["store"].isBool());
    CHECK_FALSE(body["store"].getBool());

    jt::Json  follow_up = ParsedBody(requests[1].body);
    jt::Json& input     = follow_up["input"];
    REQUIRE(input.isArray());
    REQUIRE(input.getArray().size() == 4);
    CHECK(Text(input[1]["type"]) == "reasoning");
    CHECK(Text(input[1]["encrypted_content"]) == "sealed");
    CHECK(Text(input[2]["type"]) == "function_call");
    CHECK(Text(input[2]["call_id"]) == "call_1");
    CHECK(Text(input[3]["type"]) == "function_call_output");
    CHECK(Text(input[3]["call_id"]) == "call_1");
    CHECK(Text(input[3]["output"]) == "total_events: 3");
}

TEST_CASE("Ollama gets its native chat with a context window, and its calls get ids",
          "[assistant][chat][ollama]")
{
    LocalServer     server;
    seen_requests_t seen;
    server.Http().Post("/api/chat", [&seen](const httplib::Request& request,
                                            httplib::Response&      response) {
        seen.Add(request);
        if(request.body.find("\"role\":\"tool\"") == std::string::npos)
        {
            response.set_content(
                R"({"message":{"role":"assistant","content":"","thinking":"Plan.",)"
                R"("tool_calls":[{"function":{"name":"trace_overview",)"
                R"("arguments":{"bins":2}}}]},"done":true,"done_reason":"stop",)"
                R"("prompt_eval_count":30,"eval_count":4})",
                JSON_TYPE);
            return;
        }
        response.set_content(R"({"message":{"role":"assistant","content":)"
                             R"("<think>scratch</think>\n\nFinal answer"},)"
                             R"("done":true,"done_reason":"stop"})",
                             JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest request =
        ToolRound(server.Url(), "qwen3:8b", AssistantApi::kOllama);
    request.thinking       = AssistantThinking::kLow;
    request.context_window = 65536;
    AssistantChatCall         first_call;
    const AssistantChatResult first = first_call.Send(request);
    REQUIRE(first.ok);
    REQUIRE(first.tool_calls.size() == 1);
    CHECK(first.tool_calls[0].id.find("ollama_call_") == 0);
    CHECK(first.tool_calls[0].arguments == R"({"bins":2})");
    CHECK(first.thinking == "Plan.");
    CHECK(first.prompt_tokens == 30);

    AppendToolRound(request, first, "total_events: 3");
    AssistantChatCall         second_call;
    const AssistantChatResult second = second_call.Send(request);
    CHECK(second.ok);
    CHECK(second.reply == "Final answer");
    CHECK(second.thinking == "scratch");

    const std::vector<seen_request_t> requests = seen.All();
    REQUIRE(requests.size() == 2);
    jt::Json body = ParsedBody(requests[0].body);
    REQUIRE(body["stream"].isBool());
    CHECK_FALSE(body["stream"].getBool());
    CHECK(Number(body["options"]["num_ctx"]) == 65536);
    CHECK(Text(body["think"]) == "low");
    CHECK(Text(body["messages"][0]["role"]) == "system");

    jt::Json  follow_up = ParsedBody(requests[1].body);
    jt::Json& messages  = follow_up["messages"];
    REQUIRE(messages.isArray());
    REQUIRE(messages.getArray().size() == 4);
    CHECK(Number(messages[2]["tool_calls"][0]["function"]["arguments"]["bins"]) == 2);
    CHECK(Text(messages[3]["role"]) == "tool");
    CHECK(Text(messages[3]["tool_name"]) == "trace_overview");
}

TEST_CASE("An Ollama model without thinking levels is asked with true, then without",
          "[assistant][chat][ollama]")
{
    LocalServer     server;
    seen_requests_t seen;
    server.Http().Post("/api/chat", [&seen](const httplib::Request& request,
                                            httplib::Response&      response) {
        seen.Add(request);
        if(request.body.find("\"think\":\"high\"") != std::string::npos)
        {
            response.status = 400;
            response.set_content(
                R"({"error":"think value \"high\" is not supported for this model"})",
                JSON_TYPE);
            return;
        }
        if(request.body.find("\"think\":true") != std::string::npos)
        {
            response.status = 400;
            response.set_content(R"({"error":"\"llama3\" does not support thinking"})",
                                 JSON_TYPE);
            return;
        }
        response.set_content(
            R"({"message":{"role":"assistant","content":"plain"},"done":true})",
            JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest request = ChatRequest(server.Url(), "llama3");
    request.api                  = AssistantApi::kOllama;
    request.thinking             = AssistantThinking::kHigh;
    AssistantChatCall         call;
    const AssistantChatResult result = call.Send(request);
    CHECK(result.ok);
    CHECK(result.reply == "plain");
    CHECK(result.notice.find("thinking") != std::string::npos);
    CHECK(seen.All().size() == 3);
}

TEST_CASE("Chat Completions drops a refused reasoning effort, and inline thinking is "
          "not the answer",
          "[assistant][chat]")
{
    LocalServer      server;
    std::atomic<int> refused{ 0 };
    server.Http().Post("/v1/chat/completions", [&](const httplib::Request& request,
                                                   httplib::Response&      response) {
        if(request.body.find("reasoning_effort") != std::string::npos)
        {
            ++refused;
            response.status = 400;
            response.set_content(R"({"error":{"message":"Unsupported parameter: )"
                                 R"('reasoning_effort' is not supported with this )"
                                 R"(model."}})",
                                 JSON_TYPE);
            return;
        }
        response.set_content(Completion("<think>let me see</think>The GPU idles."),
                             JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest request = ChatRequest(server.Url("/v1"), "local-model");
    request.api                  = AssistantApi::kOpenAiChat;
    request.thinking             = AssistantThinking::kMedium;
    AssistantChatCall         call;
    const AssistantChatResult result = call.Send(request);
    CHECK(result.ok);
    CHECK(result.reply == "The GPU idles.");
    CHECK(result.thinking == "let me see");
    CHECK(result.notice.find("thinking") != std::string::npos);
    CHECK(refused == 1);
}

TEST_CASE("A server whose error names the tools is asked again without them, with "
          "the history folded",
          "[assistant][chat]")
{
    LocalServer     server;
    seen_requests_t seen;
    server.Http().Post("/v1/chat/completions", [&seen](const httplib::Request& request,
                                                       httplib::Response&      response) {
        seen.Add(request);
        if(request.body.find("\"tools\"") != std::string::npos)
        {
            // What llama.cpp's server says when started without --jinja.
            response.status = 500;
            response.set_content(R"({"error":{"code":500,"message":"tools param )"
                                 R"(requires --jinja flag","type":"server_error"}})",
                                 JSON_TYPE);
            return;
        }
        response.set_content(Completion("plain"), JSON_TYPE);
    });
    server.Start();

    AssistantChatRequest request =
        ToolRound(server.Url("/v1"), "llama", AssistantApi::kOpenAiChat);
    AssistantChatResult earlier;
    earlier.tool_calls.push_back({ "call_1", "trace_overview", "{}" });
    AppendToolRound(request, earlier, "total_events: 3");

    AssistantChatCall         call;
    const AssistantChatResult result = call.Send(request);
    CHECK(result.ok);
    CHECK(result.reply == "plain");
    CHECK(result.notice.find("tools") != std::string::npos);

    const std::vector<seen_request_t> requests = seen.All();
    REQUIRE(requests.size() == 2);
    // A turn that only called tools has no prose, which the spec writes as null.
    CHECK(requests[0].body.find("\"content\":null") != std::string::npos);
    CHECK(requests[1].body.find("\"role\":\"tool\"") == std::string::npos);
    CHECK(requests[1].body.find("total_events: 3") != std::string::npos);
}

TEST_CASE("Anthropic and Ollama list their models at their own routes",
          "[assistant][models]")
{
    LocalServer       server;
    std::atomic<bool> anthropic_headers{ false };
    server.Http().Get("/v1/models", [&anthropic_headers](const httplib::Request& request,
                                                         httplib::Response&      response) {
        anthropic_headers =
            request.get_header_value("x-api-key") == "test-key-anthropic" &&
            request.get_header_value("anthropic-version") == "2023-06-01";
        response.set_content(R"({"data":[{"id":"claude-b"},{"id":"claude-a"}]})",
                             JSON_TYPE);
    });
    ServeList(server.Http(), "/api/tags",
              R"({"models":[{"name":"qwen3:8b"},{"name":"llama3.2:latest"}]})");
    server.Start();

    CHECK(ListFrom(server.Url(), "test-key-anthropic", AssistantApi::kAnthropic) ==
          std::vector<std::string>{ "claude-a", "claude-b" });
    CHECK(anthropic_headers);
    CHECK(ListFrom(server.Url(), "", AssistantApi::kOllama) ==
          std::vector<std::string>{ "llama3.2:latest", "qwen3:8b" });
}
