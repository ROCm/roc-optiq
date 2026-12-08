// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_eval.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include "spdlog/spdlog.h"

#include "rocprofvis_ai_assistant.h"
#include "rocprofvis_ai_client.h"
#include "rocprofvis_ai_tools.h"
#include "rocprofvis_assistant_url.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_settings_manager.h"

namespace RocProfVis
{
namespace View
{

namespace
{

constexpr uint32_t MIN_PASSES = 1;
// Most passes one run may make: every pass is a full set of real requests.
constexpr uint32_t MAX_PASSES = 50;
// How long the summary may take before a run gives up. Sized for a trace of a
// few gigabytes, whose summary is a scan over every event.
constexpr double SUMMARY_TIMEOUT_SECONDS = 1800.0;
// How long one question may take. Longer than the panel's own HTTP and fetch
// deadlines, so a slow answer is the panel's to time out first.
constexpr double QUESTION_TIMEOUT_SECONDS = 900.0;
constexpr double PERCENT_SCALE            = 100.0;
constexpr size_t VERDICT_COUNT = static_cast<size_t>(AssistantEval::Verdict::kError) + 1;

constexpr const char* EXPLAIN_VIEW_TITLE = "Explain this view";

// Why a trace cannot be graded, or empty when it can.
std::string
TraceProblem(const AssistantToolContext& context)
{
    std::string problem;
    if(context.data_provider == nullptr)
    {
        problem = "The trace is not open.";
    }
    else if(context.is_compute)
    {
        problem = "Answer keys grade answers about system traces, and this is a "
                  "compute trace.";
    }
    else if(context.is_compare)
    {
        problem = "Ask Optiq reads one trace at a time, and this is a compare tab.";
    }
    else if(context.data_provider->GetState() != ProviderState::kReady)
    {
        problem = "The trace has not finished loading.";
    }
    return problem;
}

// Why Ask Optiq cannot be asked anything yet, or empty when it can.
std::string
EndpointProblem(const AssistantProvider* provider)
{
    if(provider == nullptr || provider->endpoint_url.empty())
    {
        return "Set the Ask Optiq URL and key in the app, under Edit > Preferences > "
               "Assistant.";
    }
    return AssistantBlankModelReason(provider->endpoint_url, provider->model, false);
}

std::string
FormatFixed(double value, const char* format)
{
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), format, value);
    return buffer;
}

std::string
DescribeFingerprint(const TraceFingerprint& fingerprint)
{
    return "a span from " + FormatFixed(fingerprint.start_ns, "%.0f") + " to " +
           FormatFixed(fingerprint.end_ns, "%.0f") + " ns over " +
           std::to_string(fingerprint.track_count) + " tracks";
}

// What a set of answers added up to.
struct RunTally
{
    size_t  answers                   = 0;
    size_t  checks                    = 0;
    size_t  checks_passed             = 0;
    size_t  by_verdict[VERDICT_COUNT] = {};
    double  seconds                   = 0.0;
    int64_t prompt_tokens             = 0;
    int64_t completion_tokens         = 0;
};

void
AddToTally(RunTally& tally, const AssistantEval::Result& result)
{
    ++tally.answers;
    ++tally.by_verdict[static_cast<size_t>(result.verdict)];
    tally.seconds += result.seconds;
    tally.prompt_tokens += result.prompt_tokens;
    tally.completion_tokens += result.completion_tokens;
    for(const AssistantEval::CheckResult& check : result.checks)
    {
        ++tally.checks;
        if(check.outcome.verdict == FactCheckVerdict::kPass)
        {
            ++tally.checks_passed;
        }
    }
}

RunTally
TallyResults(const std::vector<AssistantEval::Result>& results)
{
    RunTally tally;
    for(const AssistantEval::Result& result : results)
    {
        AddToTally(tally, result);
    }
    return tally;
}

RunTally
TallyQuestion(const std::vector<AssistantEval::Result>& results, size_t question_index)
{
    RunTally tally;
    for(const AssistantEval::Result& result : results)
    {
        if(result.question_index == question_index)
        {
            AddToTally(tally, result);
        }
    }
    return tally;
}

size_t
VerdictCount(const RunTally& tally, AssistantEval::Verdict verdict)
{
    return tally.by_verdict[static_cast<size_t>(verdict)];
}

double
PercentOf(size_t part, size_t whole)
{
    return whole == 0
               ? 0.0
               : PERCENT_SCALE * static_cast<double>(part) / static_cast<double>(whole);
}

std::string
JoinTexts(const std::vector<std::string>& items, const char* separator)
{
    std::string joined;
    for(size_t i = 0; i < items.size(); ++i)
    {
        if(i > 0)
        {
            joined += separator;
        }
        joined += items[i];
    }
    return joined;
}

std::vector<std::string>
NumberTexts(const std::vector<FactCheckNumber>& numbers)
{
    std::vector<std::string> texts;
    for(const FactCheckNumber& number : numbers)
    {
        texts.push_back(number.text);
    }
    return texts;
}

// A Markdown table cell: a pipe would end the cell and a line break the row.
std::string
MarkdownCell(const std::string& text)
{
    std::string cell;
    for(char c : text)
    {
        if(c == '|')
        {
            cell += "\\|";
        }
        else if(c == '\n' || c == '\r')
        {
            cell += ' ';
        }
        else
        {
            cell += c;
        }
    }
    return cell;
}

std::string
QuestionText(const AssistantEvalQuestion& question)
{
    return question.question.empty() ? std::string(EXPLAIN_VIEW_TITLE)
                                     : question.question;
}

}  // namespace

AssistantEval::AssistantEval()
: m_phase(Phase::kIdle)
, m_passes(MIN_PASSES)
, m_pass_index(0)
, m_question_index(0)
, m_summary_requested(false)
, m_phase_started(std::chrono::steady_clock::now())
{}

bool
AssistantEval::IsRunning() const
{
    return m_phase != Phase::kIdle;
}

const std::string&
AssistantEval::Failure() const
{
    return m_failure;
}

const std::string&
AssistantEval::Status() const
{
    return m_status;
}

const AssistantAnswerKey&
AssistantEval::Key() const
{
    return m_key;
}

const std::vector<AssistantEval::Result>&
AssistantEval::Results() const
{
    return m_results;
}

uint32_t
AssistantEval::Passes() const
{
    return m_passes;
}

double
AssistantEval::PhaseSeconds() const
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                         m_phase_started)
        .count();
}

const char*
AssistantEval::VerdictName(Verdict verdict)
{
    const char* name = "ERROR";
    switch(verdict)
    {
        case Verdict::kPass:
        {
            name = "PASS";
            break;
        }
        case Verdict::kUnverified:
        {
            name = "UNVERIFIED";
            break;
        }
        case Verdict::kFail:
        {
            name = "FAIL";
            break;
        }
        case Verdict::kError:
        {
            break;
        }
    }
    return name;
}

bool
AssistantEval::Start(const std::string& project_id, const AssistantAnswerKey& key,
                     uint32_t passes, std::string& error_out)
{
    if(IsRunning())
    {
        error_out = "A run is already going.";
        return false;
    }
    const AssistantToolContext context = MakeAssistantToolContext(project_id);
    const AssistantProvider*   provider =
        SettingsManager::GetInstance().GetActiveAssistantProvider();
    error_out = TraceProblem(context);
    if(error_out.empty())
    {
        // A key graded against any other trace would mark right answers wrong.
        const TraceFingerprint actual = AssistantTraceFingerprint(context);
        if(!actual.IsSet() || !key.fingerprint.Matches(actual))
        {
            error_out = "This is not the trace the answer key was made from. The key "
                        "records " +
                        DescribeFingerprint(key.fingerprint) + " for " +
                        key.trace_file_name + ", and Optiq reads " +
                        DescribeFingerprint(actual) + " in " + context.trace_name + ".";
        }
    }
    if(error_out.empty())
    {
        error_out = EndpointProblem(provider);
    }
    if(error_out.empty() && AssistantPanel::GetInstance()->IsAnswering())
    {
        error_out = "Ask Optiq is answering another question.";
    }
    if(!error_out.empty())
    {
        return false;
    }

    m_project_id = project_id;
    m_trace_name = context.trace_name;
    m_endpoint   = AssistantStorableUrl(provider->endpoint_url);
    m_model      = AssistantModelCaption(provider->endpoint_url, provider->model);
    m_key        = key;
    m_facts.clear();
    for(const AssistantEvalQuestion& question : m_key.questions)
    {
        m_facts.insert(m_facts.end(), question.checks.begin(), question.checks.end());
    }
    m_passes            = std::clamp(passes, MIN_PASSES, MAX_PASSES);
    m_pass_index        = 0;
    m_question_index    = 0;
    m_summary_requested = false;
    m_results.clear();
    m_failure.clear();
    m_phase         = Phase::kLoadingSummary;
    m_phase_started = std::chrono::steady_clock::now();
    m_status        = "Loading the trace summary";
    spdlog::info("Ask Optiq eval: started {} pass(es) of {} question(s) on {}", m_passes,
                 m_key.questions.size(), m_trace_name);
    return true;
}

void
AssistantEval::Stop()
{
    if(m_phase == Phase::kAnswering)
    {
        AssistantPanel::GetInstance()->StopScripted();
    }
    if(IsRunning())
    {
        EndRun("Stopped after " + std::to_string(m_results.size()) + " answer(s).");
    }
}

void
AssistantEval::EndRun(const std::string& failure)
{
    m_phase   = Phase::kIdle;
    m_failure = failure;
    m_status  = failure.empty() ? Summary() : failure;
    spdlog::info("Ask Optiq eval: {}", m_status);
}

void
AssistantEval::Update()
{
    if(!IsRunning())
    {
        return;
    }
    const AssistantToolContext context = MakeAssistantToolContext(m_project_id);
    if(context.data_provider == nullptr)
    {
        // Closing the tab already ended Ask Optiq's turn on it.
        EndRun("The trace closed, so the run stopped.");
        return;
    }
    switch(m_phase)
    {
        case Phase::kLoadingSummary:
        {
            UpdateSummaryWait(context);
            break;
        }
        case Phase::kAsking:
        {
            AskNext();
            break;
        }
        case Phase::kAnswering:
        {
            UpdateAnswerWait();
            break;
        }
        case Phase::kIdle:
        {
            break;
        }
    }
}

void
AssistantEval::UpdateSummaryWait(const AssistantToolContext& context)
{
    if(AssistantSummaryLoaded(context))
    {
        m_phase = Phase::kAsking;
        return;
    }
    DataProvider* provider = context.data_provider;
    if(provider->IsRequestPending(DataProvider::SUMMARY_REQUEST_ID))
    {
        if(PhaseSeconds() >= SUMMARY_TIMEOUT_SECONDS)
        {
            EndRun("The summary did not load in time, so nothing was asked.");
        }
        return;
    }
    // Finished, by this run's request, without anything in it.
    if(m_summary_requested)
    {
        EndRun("The summary holds no kernel, memory or thread activity, so the trace "
               "cannot be the one the key was made from.");
        return;
    }
    m_summary_requested = provider->FetchSummary();
    if(!m_summary_requested)
    {
        EndRun("The summary could not be requested for this trace.");
    }
}

void
AssistantEval::AskNext()
{
    AssistantPanel* panel = AssistantPanel::GetInstance();
    if(panel->IsAnswering())
    {
        return;
    }
    if(m_question_index >= m_key.questions.size())
    {
        m_question_index = 0;
        ++m_pass_index;
    }
    if(m_pass_index >= m_passes)
    {
        EndRun(std::string());
        return;
    }

    const AssistantEvalQuestion& question = m_key.questions[m_question_index];
    m_phase_started                       = std::chrono::steady_clock::now();
    std::string error;
    if(!panel->AskScripted(m_project_id, question.question, error))
    {
        RecordError(error);
        return;
    }
    m_phase  = Phase::kAnswering;
    m_status = "Pass " + std::to_string(m_pass_index + 1) + " of " +
               std::to_string(m_passes) + ", question " +
               std::to_string(m_question_index + 1) + " of " +
               std::to_string(m_key.questions.size()) + ": " + question.title;
}

void
AssistantEval::UpdateAnswerWait()
{
    AssistantPanel* panel = AssistantPanel::GetInstance();
    if(!panel->IsAnswering())
    {
        RecordAnswer();
        return;
    }
    if(PhaseSeconds() >= QUESTION_TIMEOUT_SECONDS)
    {
        panel->StopScripted();
        RecordError("No answer after " + FormatFixed(QUESTION_TIMEOUT_SECONDS, "%.0f") +
                    " seconds, so the question was stopped.");
    }
}

void
AssistantEval::RecordAnswer()
{
    const AssistantScriptedAnswer answer =
        AssistantPanel::GetInstance()->ScriptedAnswer(m_project_id);
    const AssistantEvalQuestion& question = m_key.questions[m_question_index];

    Result result;
    result.pass_index        = m_pass_index;
    result.question_index    = m_question_index;
    result.seconds           = PhaseSeconds();
    result.reply             = answer.reply;
    result.notices           = answer.notices;
    result.prompt_tokens     = answer.prompt_tokens;
    result.completion_tokens = answer.completion_tokens;
    for(const AssistantToolCall& call : answer.tool_calls)
    {
        result.tools.push_back(call.name);
    }

    if(answer.reply.empty())
    {
        result.verdict = Verdict::kError;
        result.error   = answer.notices.empty()
                             ? std::string("The turn ended without an answer.")
                             : answer.notices.back();
    }
    else
    {
        bool every_check_passed = true;
        for(const FactCheckExpectation& expectation : question.checks)
        {
            CheckResult check;
            check.expectation = expectation;
            check.outcome     = CheckFact(expectation, answer.reply);
            every_check_passed =
                every_check_passed && check.outcome.verdict == FactCheckVerdict::kPass;
            result.checks.push_back(check);
        }
        result.unverified = FindUngroundedNumbers(answer.reply, answer.evidence, m_facts);
        if(!every_check_passed)
        {
            result.verdict = Verdict::kFail;
        }
        else
        {
            result.verdict =
                result.unverified.empty() ? Verdict::kPass : Verdict::kUnverified;
        }
    }

    spdlog::info("Ask Optiq eval: pass {} {}: {} ({:.1f} s)", m_pass_index + 1,
                 question.title, VerdictName(result.verdict), result.seconds);
    m_results.push_back(result);
    ++m_question_index;
    m_phase = Phase::kAsking;
}

void
AssistantEval::RecordError(const std::string& error)
{
    Result result;
    result.pass_index     = m_pass_index;
    result.question_index = m_question_index;
    result.seconds        = PhaseSeconds();
    result.verdict        = Verdict::kError;
    result.error          = error;
    spdlog::warn("Ask Optiq eval: pass {} {}: {}", m_pass_index + 1,
                 m_key.questions[m_question_index].title, error);
    m_results.push_back(result);
    ++m_question_index;
    m_phase = Phase::kAsking;
}

bool
AssistantEval::Passed() const
{
    if(IsRunning() || !m_failure.empty() ||
       m_results.size() != m_key.questions.size() * static_cast<size_t>(m_passes))
    {
        return false;
    }
    bool passed = true;
    for(const Result& result : m_results)
    {
        passed = passed && (result.verdict == Verdict::kPass ||
                            result.verdict == Verdict::kUnverified);
    }
    return passed;
}

std::string
AssistantEval::Summary() const
{
    const RunTally tally = TallyResults(m_results);
    return std::to_string(tally.checks_passed) + " of " + std::to_string(tally.checks) +
           " checks passed (" +
           FormatFixed(PercentOf(tally.checks_passed, tally.checks), "%.1f") +
           "%) over " + std::to_string(tally.answers) +
           " answer(s): " + std::to_string(VerdictCount(tally, Verdict::kPass)) +
           " pass, " + std::to_string(VerdictCount(tally, Verdict::kUnverified)) +
           " unverified, " + std::to_string(VerdictCount(tally, Verdict::kFail)) +
           " fail, " + std::to_string(VerdictCount(tally, Verdict::kError)) + " error.";
}

std::string
AssistantEval::BuildReport() const
{
    const RunTally     tally = TallyResults(m_results);
    std::ostringstream out;
    out << "# Ask Optiq eval report\n\n";
    out << "- Trace: " << m_trace_name << " (answer key made from "
        << m_key.trace_file_name << ", " << DescribeFingerprint(m_key.fingerprint)
        << ")\n";
    out << "- Endpoint: " << m_endpoint << "\n";
    out << "- Model: " << (m_model.empty() ? std::string("(endpoint default)") : m_model)
        << "\n";
    out << "- Passes: " << m_passes << ", questions per pass: " << m_key.questions.size()
        << "\n";
    out << "- Result: " << Summary() << "\n";
    if(!m_failure.empty())
    {
        out << "- Stopped early: " << m_failure << "\n";
    }
    out << "- Time: " << FormatFixed(tally.seconds, "%.1f")
        << " s, tokens: " << tally.prompt_tokens << " prompt, " << tally.completion_tokens
        << " completion\n\n";

    out << "## By question\n\n";
    out << "| Question | Pass | Unverified | Fail | Error | Checks passed |\n";
    out << "|---|---|---|---|---|---|\n";
    for(size_t i = 0; i < m_key.questions.size(); ++i)
    {
        const RunTally per_question = TallyQuestion(m_results, i);
        out << "| " << MarkdownCell(m_key.questions[i].title) << " | "
            << VerdictCount(per_question, Verdict::kPass) << " | "
            << VerdictCount(per_question, Verdict::kUnverified) << " | "
            << VerdictCount(per_question, Verdict::kFail) << " | "
            << VerdictCount(per_question, Verdict::kError) << " | "
            << per_question.checks_passed << " of " << per_question.checks << " |\n";
    }

    out << "\n## Answers\n";
    for(const Result& result : m_results)
    {
        const AssistantEvalQuestion& question = m_key.questions[result.question_index];
        out << "\n### Pass " << (result.pass_index + 1) << ": " << question.title << " - "
            << VerdictName(result.verdict) << " (" << FormatFixed(result.seconds, "%.1f")
            << " s)\n\n";
        out << "**Question:** " << QuestionText(question) << "\n\n";
        if(!result.checks.empty())
        {
            out << "| Check | Expected | Found | Result | Note |\n";
            out << "|---|---|---|---|---|\n";
            for(const CheckResult& check : result.checks)
            {
                out << "| " << MarkdownCell(check.expectation.label) << " | "
                    << MarkdownCell(FormatFactCheckExpectation(check.expectation))
                    << " | " << MarkdownCell(check.outcome.found) << " | "
                    << FactCheckVerdictName(check.outcome.verdict) << " | "
                    << MarkdownCell(check.outcome.note) << " |\n";
            }
            out << "\n";
        }
        if(!result.unverified.empty())
        {
            out << "**Unverified figures:** "
                << JoinTexts(NumberTexts(result.unverified), ", ") << "\n\n";
        }
        if(!result.tools.empty())
        {
            out << "**Tools:** " << JoinTexts(result.tools, ", ") << "\n\n";
        }
        if(!result.error.empty())
        {
            out << "**Error:** " << result.error << "\n\n";
        }
        if(!result.reply.empty())
        {
            out << "**Answer:**\n\n";
            std::istringstream lines(result.reply);
            std::string        line;
            while(std::getline(lines, line))
            {
                out << "> " << line << "\n";
            }
        }
    }
    return out.str();
}

}  // namespace View
}  // namespace RocProfVis
