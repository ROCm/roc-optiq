// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_answer_key.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "json.h"

#include "rocprofvis_json_utils.h"

namespace RocProfVis
{
namespace View
{

namespace
{

constexpr const char* ANSWER_KEY_FORMAT  = "ask-optiq-answer-key";
constexpr int32_t     ANSWER_KEY_VERSION = 1;
constexpr int32_t     NO_VERSION         = 0;

struct KindSpelling
{
    const char*   text;
    FactCheckKind kind;
};

const KindSpelling KIND_SPELLINGS[] = {
    { "duration_ns", FactCheckKind::kDuration },
    { "count", FactCheckKind::kCount },
    { "percent", FactCheckKind::kPercent },
    { "name", FactCheckKind::kName },
};

bool
KindFromText(const std::string& text, FactCheckKind& kind_out)
{
    bool known = false;
    for(const KindSpelling& spelling : KIND_SPELLINGS)
    {
        if(text == spelling.text)
        {
            kind_out = spelling.kind;
            known    = true;
            break;
        }
    }
    return known;
}

bool
ReadCheck(jt::Json& json, const std::string& where, FactCheckExpectation& check_out,
          std::string& error_out)
{
    if(!json.isObject())
    {
        error_out = where + " is not an object.";
        return false;
    }
    check_out.label        = JsonUtils::GetString(json, "label", "");
    const std::string kind = JsonUtils::GetString(json, "kind", "");
    if(check_out.label.empty())
    {
        error_out = where + " has no label.";
    }
    else if(!KindFromText(kind, check_out.kind))
    {
        error_out = where + " has kind \"" + kind +
                    "\", which is none of duration_ns, count, percent, or name.";
    }
    else if(check_out.kind == FactCheckKind::kName)
    {
        check_out.name = JsonUtils::GetString(json, "name", "");
        if(check_out.name.empty())
        {
            error_out = where + " names no kernel.";
        }
    }
    else if(!json.contains("value") || !json["value"].isNumber())
    {
        error_out = where + " has no numeric value.";
    }
    else
    {
        check_out.value = JsonUtils::GetDouble(json, "value", 0.0);
        if(!std::isfinite(check_out.value))
        {
            error_out = where + " has a value that is not a finite number.";
        }
    }
    return error_out.empty();
}

bool
ReadQuestion(jt::Json& json, size_t index, AssistantEvalQuestion& question_out,
             std::string& error_out)
{
    const std::string where = "Question " + std::to_string(index + 1);
    if(!json.isObject())
    {
        error_out = where + " is not an object.";
        return false;
    }
    question_out.id       = JsonUtils::GetString(json, "id", "");
    question_out.title    = JsonUtils::GetString(json, "title", "");
    question_out.question = JsonUtils::GetString(json, "question", "");
    if(question_out.id.empty() || question_out.title.empty())
    {
        error_out = where + " needs an id and a title.";
        return false;
    }
    if(json.contains("checks") && json["checks"].isArray())
    {
        std::vector<jt::Json>& checks = json["checks"].getArray();
        for(size_t i = 0; i < checks.size(); ++i)
        {
            FactCheckExpectation check;
            if(!ReadCheck(checks[i],
                          where + " (" + question_out.id + "), check " +
                              std::to_string(i + 1),
                          check, error_out))
            {
                return false;
            }
            question_out.checks.push_back(check);
        }
    }
    // Explain this view is checked for grounding alone. Anything else asked
    // with nothing to check against would pass whatever came back.
    if(!question_out.question.empty() && question_out.checks.empty())
    {
        error_out = where + " (" + question_out.id + ") has nothing to check.";
        return false;
    }
    return true;
}

bool
ReadKey(jt::Json& json, AssistantAnswerKey& key_out, std::string& error_out)
{
    if(!json.isObject() || JsonUtils::GetString(json, "format", "") != ANSWER_KEY_FORMAT)
    {
        error_out = "This is not an Ask Optiq answer key.";
        return false;
    }
    const int32_t version = JsonUtils::GetInt(json, "version", NO_VERSION);
    if(version != ANSWER_KEY_VERSION)
    {
        error_out = "This answer key is version " + std::to_string(version) +
                    ", and this build reads version " +
                    std::to_string(ANSWER_KEY_VERSION) + ".";
        return false;
    }

    AssistantAnswerKey key;
    jt::Json&          trace = json["trace"];
    if(trace.isObject())
    {
        key.trace_file_name   = JsonUtils::GetString(trace, "file_name", "");
        jt::Json& fingerprint = trace["fingerprint"];
        if(fingerprint.isObject())
        {
            key.fingerprint.start_ns = JsonUtils::GetDouble(fingerprint, "start_ns", 0.0);
            key.fingerprint.end_ns   = JsonUtils::GetDouble(fingerprint, "end_ns", 0.0);
            key.fingerprint.track_count = static_cast<uint64_t>(
                JsonUtils::GetDouble(fingerprint, "track_count", 0.0));
        }
    }
    if(key.trace_file_name.empty())
    {
        error_out = "The answer key does not name the trace it was made from.";
        return false;
    }
    // Without a fingerprint any trace would pass as this one, and every answer
    // would be graded against figures from somewhere else.
    if(!key.fingerprint.IsSet())
    {
        error_out = "The answer key records no fingerprint for " + key.trace_file_name +
                    ", so a run could not tell that trace from any other.";
        return false;
    }

    if(!json.contains("questions") || !json["questions"].isArray() ||
       json["questions"].getArray().empty())
    {
        error_out = "The answer key asks no questions.";
        return false;
    }
    std::set<std::string>  ids;
    std::vector<jt::Json>& questions = json["questions"].getArray();
    for(size_t i = 0; i < questions.size(); ++i)
    {
        AssistantEvalQuestion question;
        if(!ReadQuestion(questions[i], i, question, error_out))
        {
            return false;
        }
        if(!ids.insert(question.id).second)
        {
            error_out = "Two questions share the id \"" + question.id + "\".";
            return false;
        }
        key.questions.push_back(std::move(question));
    }
    key_out = std::move(key);
    return true;
}

}  // namespace

bool
ParseAssistantAnswerKey(const std::string& text, AssistantAnswerKey& key_out,
                        std::string& error_out)
{
    std::pair<jt::Json::Status, jt::Json> parsed = jt::Json::parse(text);
    if(parsed.first != jt::Json::success)
    {
        error_out = std::string("The answer key is not valid JSON: ") +
                    jt::Json::StatusToString(parsed.first) + ".";
        return false;
    }
    return ReadKey(parsed.second, key_out, error_out);
}

bool
LoadAssistantAnswerKey(const std::string& path, AssistantAnswerKey& key_out,
                       std::string& error_out)
{
    std::ifstream file(path, std::ios::binary);
    if(!file.is_open())
    {
        error_out = "Could not read the answer key " + path + ".";
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    return ParseAssistantAnswerKey(text, key_out, error_out);
}

}  // namespace View
}  // namespace RocProfVis
