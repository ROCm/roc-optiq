// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// What roc-optiq-cli accepts as an answer key: the trace it names, the
// fingerprint that ties it to that trace, and the checks of every question.

#include "agenticprofiling/rocprofvis_ai_answer_key.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace RocProfVis::View;

namespace
{

constexpr const char* VALID_KEY = R"({
  "format": "ask-optiq-answer-key",
  "version": 1,
  "trace": {
    "file_name": "fixture.db",
    "fingerprint": { "start_ns": 0, "end_ns": 159126726724, "track_count": 42 }
  },
  "questions": [
    {
      "id": "busiest-kernel",
      "title": "Busiest kernel",
      "question": "Which kernel takes the most total GPU time?",
      "checks": [
        { "label": "name", "kind": "name", "name": "attn_fwd.kd" },
        { "label": "total time", "kind": "duration_ns", "value": 439092914 },
        { "label": "calls", "kind": "count", "value": 1909 },
        { "label": "share", "kind": "percent", "value": 21.2 }
      ]
    },
    { "id": "explain", "title": "Explain this view", "question": "" }
  ]
})";

// The valid key with one piece of text swapped for another.
std::string
KeyWith(const std::string& from, const std::string& to)
{
    std::string  text = VALID_KEY;
    const size_t at   = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
    return text;
}

std::string
ErrorFor(const std::string& text)
{
    AssistantAnswerKey key;
    std::string        error;
    CHECK_FALSE(ParseAssistantAnswerKey(text, key, error));
    return error;
}

}  // namespace

TEST_CASE("An answer key reads its trace, fingerprint and checks", "[answer_key]")
{
    AssistantAnswerKey key;
    std::string        error;
    REQUIRE(ParseAssistantAnswerKey(VALID_KEY, key, error));
    CHECK(error.empty());
    CHECK(key.trace_file_name == "fixture.db");
    CHECK(key.fingerprint.end_ns == 159126726724.0);
    CHECK(key.fingerprint.track_count == 42);
    REQUIRE(key.questions.size() == 2);

    const AssistantEvalQuestion& busiest = key.questions[0];
    CHECK(busiest.id == "busiest-kernel");
    REQUIRE(busiest.checks.size() == 4);
    CHECK(busiest.checks[0].kind == FactCheckKind::kName);
    CHECK(busiest.checks[0].name == "attn_fwd.kd");
    CHECK(busiest.checks[1].kind == FactCheckKind::kDuration);
    CHECK(busiest.checks[1].value == 439092914.0);
    CHECK(busiest.checks[2].kind == FactCheckKind::kCount);
    CHECK(busiest.checks[3].kind == FactCheckKind::kPercent);

    // Explain this view is graded for grounding alone.
    CHECK(key.questions[1].question.empty());
    CHECK(key.questions[1].checks.empty());
}

TEST_CASE("An answer key that cannot be tied to its trace is refused", "[answer_key]")
{
    CHECK(ErrorFor(KeyWith(R"("end_ns": 159126726724, "track_count": 42)",
                           R"("end_ns": 0, "track_count": 0)"))
              .find("fingerprint") != std::string::npos);
    CHECK(ErrorFor(KeyWith(R"("file_name": "fixture.db",)", ""))
              .find("does not name the trace") != std::string::npos);
}

TEST_CASE("An answer key with a check it cannot grade is refused", "[answer_key]")
{
    CHECK(ErrorFor(KeyWith(R"("kind": "count")", R"("kind": "calls")")).find("calls") !=
          std::string::npos);
    CHECK(ErrorFor(KeyWith(R"("value": 1909)", R"("value": "1909")"))
              .find("no numeric value") != std::string::npos);
    CHECK(ErrorFor(KeyWith(R"("name": "attn_fwd.kd")", R"("name": "")"))
              .find("names no kernel") != std::string::npos);
    // A question asked with nothing to check would pass whatever came back.
    CHECK(ErrorFor(KeyWith(R"("question": "")", R"("question": "Anything?")"))
              .find("nothing to check") != std::string::npos);
    CHECK(ErrorFor(KeyWith(R"("id": "explain")", R"("id": "busiest-kernel")"))
              .find("share the id") != std::string::npos);
}

TEST_CASE("Only this build's answer-key format is read", "[answer_key]")
{
    CHECK(ErrorFor(KeyWith(R"("version": 1)", R"("version": 2)")).find("version 2") !=
          std::string::npos);
    CHECK(ErrorFor(KeyWith(R"("format": "ask-optiq-answer-key")", R"("format": "other")"))
              .find("not an Ask Optiq answer key") != std::string::npos);
    CHECK(ErrorFor("{ not json").find("not valid JSON") != std::string::npos);
}
