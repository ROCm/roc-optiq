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
#include <string>
#include <thread>
#include <vector>

namespace RocProfVis
{
namespace View
{
// Send() attaches the tool schema, which lives with the tools. A request here
// that offers tools sends an empty one, which the test endpoints never read.
jt::Json
BuildAssistantToolsJson(bool)
{
    return jt::Json();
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
ListFrom(const std::string& url, const std::string& token = std::string())
{
    AssistantModelCatalog catalog;
    catalog.Request(url, token);
    REQUIRE(WaitForList(catalog, url));
    return catalog.Models();
}

// What one finished lookup learned about the URL and key.
AssistantEndpointCheck
CheckOf(const std::string& url, const std::string& token = std::string())
{
    AssistantModelCatalog catalog;
    catalog.Request(url, token);
    REQUIRE(WaitForList(catalog, url));
    return catalog.CheckFor(url);
}

void
ServeStatus(httplib::Server& server, const std::string& path, int status)
{
    server.Get(path, [status](const httplib::Request&, httplib::Response& response) {
        response.status = status;
    });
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

TEST_CASE("The model lookup says whether the URL and key work",
          "[assistant][models][check]")
{
    const std::string key = "good-key-0123";  // gitleaks:allow
    LocalServer       server;
    server.Http().Get("/keyed/models", [key](const httplib::Request& request,
                                             httplib::Response&      response) {
        if(request.get_header_value("Authorization") != "Bearer " + key)
        {
            response.status = 401;
            return;
        }
        response.set_content(R"({"data":[{"id":"one"},{"id":"two"}]})", JSON_TYPE);
    });
    ServeList(server.Http(), "/single/models", R"({"data":[{"id":"only"}]})");
    ServeList(server.Http(), "/empty/models", R"({"data":[]})");
    ServeStatus(server.Http(), "/forbidden/models", 403);
    ServeStatus(server.Http(), "/missing/models", 404);
    ServeStatus(server.Http(), "/throttled/models", 429);
    ServeStatus(server.Http(), "/down/models", 503);
    server.Http().Get("/moved/models",
                      [](const httplib::Request&, httplib::Response& response) {
                          response.set_redirect("/single/models");
                      });
    server.Http().Get("/page/models",
                      [](const httplib::Request&, httplib::Response& response) {
                          response.set_content("<html></html>", "text/html");
                      });
    server.Start();

    AssistantEndpointCheck check = CheckOf(server.Url("/keyed"), key);
    CHECK(check.state == AssistantEndpointState::kConnected);
    CHECK(check.message == "Connected. The endpoint lists 2 models.");

    check = CheckOf(server.Url("/keyed"), "wrong-key-4567");
    CHECK(check.state == AssistantEndpointState::kKeyRefused);
    CHECK(check.message.find("refused the key (HTTP 401)") != std::string::npos);

    check = CheckOf(server.Url("/keyed"));
    CHECK(check.state == AssistantEndpointState::kKeyRefused);
    CHECK(check.message.find("asks for an API key (HTTP 401)") != std::string::npos);

    check = CheckOf(server.Url("/forbidden"), key);
    CHECK(check.state == AssistantEndpointState::kKeyRefused);
    CHECK(check.message.find("HTTP 403") != std::string::npos);

    // A server that lists for anyone may still want a key for chat.
    check = CheckOf(server.Url("/single"));
    CHECK(check.state == AssistantEndpointState::kConnected);
    CHECK(check.message == "Connected without a key. The endpoint lists 1 model.");

    check = CheckOf(server.Url("/empty"), key);
    CHECK(check.state == AssistantEndpointState::kConnected);
    CHECK(check.message.find("lists no models") != std::string::npos);

    // An answer that is not a list leaves the key unchecked rather than failed:
    // chat may still be served there. Each says where it looked.
    check = CheckOf(server.Url("/missing"), key);
    CHECK(check.state == AssistantEndpointState::kUnverified);
    CHECK(check.message.find(server.Url("/missing/models") + " (HTTP 404)") !=
          std::string::npos);
    CHECK(check.message.find("key was not checked") != std::string::npos);

    check = CheckOf(server.Url("/throttled"), key);
    CHECK(check.state == AssistantEndpointState::kUnverified);
    CHECK(check.message.find("HTTP 429") != std::string::npos);
    CHECK(check.message.find("key was not checked") != std::string::npos);

    check = CheckOf(server.Url("/down"), key);
    CHECK(check.state == AssistantEndpointState::kUnverified);
    CHECK(check.message.find("HTTP 503 at " + server.Url("/down/models")) !=
          std::string::npos);

    check = CheckOf(server.Url("/page"), key);
    CHECK(check.state == AssistantEndpointState::kUnverified);
    CHECK(check.message.find("not with a model list") != std::string::npos);

    // Chat refuses a redirect for the key's sake, so the check fails on one.
    check = CheckOf(server.Url("/moved"), key);
    CHECK(check.state == AssistantEndpointState::kFailed);
    CHECK(check.message.find("redirect") != std::string::npos);

    // A key pasted into the path is not repeated on screen.
    check = CheckOf(server.Url("/" + key + "/v1"), key);
    CHECK(check.state == AssistantEndpointState::kUnverified);
    CHECK(check.message.find(key) == std::string::npos);
    CHECK(check.message.find("[key]") != std::string::npos);
}

TEST_CASE("A URL the client refuses, or a host that does not answer, fails the check",
          "[assistant][models][check]")
{
    // Chat will not send a key in clear text to this host, so neither does the
    // check, and it says why instead of passing without the key.
    AssistantEndpointCheck check =
        CheckOf("http://127.attacker.invalid/v1", "must-not-leave");
    CHECK(check.state == AssistantEndpointState::kFailed);
    CHECK(check.message.find("plain http") != std::string::npos);

    check = CheckOf("ftp://example.com/v1");
    CHECK(check.state == AssistantEndpointState::kFailed);
    CHECK(check.message.find("not a valid http(s) address") != std::string::npos);

    check = CheckOf("https://user:secret@example.com/v1");
    CHECK(check.state == AssistantEndpointState::kFailed);
    CHECK(check.message.find("must not contain credentials") != std::string::npos);
    CHECK(check.message.find("secret") == std::string::npos);

    LocalServer gone;
    gone.Start();
    const std::string origin = gone.Url();
    gone.Stop();
    check = CheckOf(origin + "/v1");
    CHECK(check.state == AssistantEndpointState::kFailed);
    CHECK(check.message.find("No answer from " + origin + ": ") != std::string::npos);
}

TEST_CASE("A check belongs to the URL it asked, and says so while it runs",
          "[assistant][models][check]")
{
    LocalServer server;
    server.Http().Get("/v1/models",
                      [](const httplib::Request&, httplib::Response& response) {
                          std::this_thread::sleep_for(std::chrono::milliseconds(200));
                          response.set_content(R"({"data":[{"id":"m"}]})", JSON_TYPE);
                      });
    server.Start();

    AssistantModelCatalog catalog;
    const std::string     url   = server.Url("/v1");
    const std::string     other = server.Url("/v2");
    CHECK(catalog.CheckFor(url).state == AssistantEndpointState::kNotChecked);
    CHECK(catalog.CheckFor(url).message.empty());

    catalog.Request(url, "");
    CHECK(catalog.CheckFor(url).state == AssistantEndpointState::kChecking);
    CHECK_FALSE(catalog.CheckFor(url).message.empty());
    CHECK(catalog.CheckFor(other).state == AssistantEndpointState::kNotChecked);

    REQUIRE(WaitForList(catalog, url));
    CHECK(catalog.CheckFor(url).state == AssistantEndpointState::kConnected);
    CHECK(catalog.CheckFor(other).state == AssistantEndpointState::kNotChecked);

    // Asking again forgets the answer until the new one lands.
    catalog.Request(url, "");
    CHECK(catalog.CheckFor(url).state == AssistantEndpointState::kChecking);
    REQUIRE(WaitForList(catalog, url));
    CHECK(catalog.CheckFor(url).state == AssistantEndpointState::kConnected);
}

TEST_CASE("Redacting a key in place against itself does not read freed memory",
          "[assistant][key]")
{
    std::string same = "  sk-self-0123456789  ";  // gitleaks:allow
    AssistantRedactKey(same, same);
    CHECK(same == "  [key]  ");
}
