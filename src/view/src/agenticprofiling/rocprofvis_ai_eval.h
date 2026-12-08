// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_ai_answer_key.h"
#include "rocprofvis_ai_fact_check.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

struct AssistantToolContext;

/**
 * @brief Asks Ask Optiq every question of an answer key about the trace the
 * key was made from, and grades each figure of every reply against the key.
 *
 * Each question goes through AssistantPanel::AskScripted as a fresh
 * conversation, so a run gets the prompt, tools, endpoint, and model a user
 * would. The expected figures are the key's alone. The open trace has to
 * match the key's fingerprint before anything is asked, and its summary is
 * loaded first so that every question starts from the same briefing. An
 * answer that quotes figures neither the key nor anything the model read can
 * vouch for is marked unverified (rocprofvis_ai_fact_check.h).
 *
 * A run repeats the key for as many passes as asked, because a model can
 * answer the same question right once and wrong the next. Not a widget:
 * roc-optiq-cli drives it with one Update a frame.
 */
class AssistantEval
{
public:
    enum class Verdict : uint8_t
    {
        kPass,
        // Every check passed, but the answer quotes figures nothing vouches for.
        kUnverified,
        kFail,
        // No answer came back: an endpoint error, a timeout, or a stop.
        kError
    };

    struct CheckResult
    {
        FactCheckExpectation expectation;
        FactCheckOutcome     outcome;
    };

    // How one asked question came out.
    struct Result
    {
        size_t                       pass_index     = 0;
        size_t                       question_index = 0;
        Verdict                      verdict        = Verdict::kError;
        std::vector<CheckResult>     checks;
        std::vector<FactCheckNumber> unverified;
        std::string                  reply;
        std::string                  error;
        std::vector<std::string>     notices;
        std::vector<std::string>     tools;
        double                       seconds           = 0.0;
        int32_t                      prompt_tokens     = 0;
        int32_t                      completion_tokens = 0;
    };

    AssistantEval();

    // Starts a run on an open, loaded trace. False, with the reason, when the
    // trace is not the one the key was made from, Ask Optiq is not set up, or a
    // run is already going.
    bool Start(const std::string& project_id, const AssistantAnswerKey& key,
               uint32_t passes, std::string& error_out);
    // Moves a run on by one step. Call once a frame, after the Ask Optiq panel's
    // own Update, so a turn that ended this frame is read this frame.
    void Update();
    void Stop();
    bool IsRunning() const;

    // Why the run ended before every question was asked. Empty when it did not.
    const std::string& Failure() const;
    // What the run is doing now.
    const std::string&         Status() const;
    const AssistantAnswerKey&  Key() const;
    const std::vector<Result>& Results() const;
    uint32_t                   Passes() const;
    // Every question was asked and every check passed.
    bool Passed() const;
    // Checks passed, and answers by verdict, on one line.
    std::string Summary() const;
    // The run as Markdown: the endpoint, a tally per question, then each answer
    // with its checks.
    std::string BuildReport() const;

    static const char* VerdictName(Verdict verdict);

private:
    enum class Phase : uint8_t
    {
        kIdle,
        // Waiting for the summary the briefing is built from.
        kLoadingSummary,
        // Ready to send the next question once Ask Optiq is free.
        kAsking,
        kAnswering
    };

    void   UpdateSummaryWait(const AssistantToolContext& context);
    void   AskNext();
    void   UpdateAnswerWait();
    void   RecordAnswer();
    void   RecordError(const std::string& error);
    void   EndRun(const std::string& failure);
    double PhaseSeconds() const;

    Phase       m_phase;
    std::string m_status;
    std::string m_failure;
    // The trace a run reads, pinned when it starts, and its tab label.
    std::string m_project_id;
    std::string m_trace_name;
    // The endpoint and model a run asked, for its report.
    std::string        m_endpoint;
    std::string        m_model;
    AssistantAnswerKey m_key;
    // Every check of every question. One answer may quote another question's
    // fact, and that figure is vouched for too.
    std::vector<FactCheckExpectation> m_facts;
    uint32_t                          m_passes;
    size_t                            m_pass_index;
    size_t                            m_question_index;
    // Set once the run asked for the summary itself, so a request that ends
    // without one is not simply asked again.
    bool                                  m_summary_requested;
    std::vector<Result>                   m_results;
    std::chrono::steady_clock::time_point m_phase_started;
};

}  // namespace View
}  // namespace RocProfVis
