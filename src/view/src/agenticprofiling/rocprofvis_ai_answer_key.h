// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_ai_fact_check.h"
#include "rocprofvis_ai_trace_links.h"

#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

// One question of an answer key and what its answer has to hold.
struct AssistantEvalQuestion
{
    std::string id;
    std::string title;
    // Empty asks Explain this view, which is checked for grounding only.
    std::string                       question;
    std::vector<FactCheckExpectation> checks;
};

/*
 * The questions an Ask Optiq eval asks about one trace, and the answers that
 * trace holds.
 *
 * A key is made once from the trace's raw tables
 * (src/app/test/ask_optiq/make_answer_key.py) and checked in, so its answers
 * do not move when Optiq's reading of the trace does: a defect in Optiq's own
 * summary fails a run instead of redefining the truth. The fingerprint is
 * Optiq's view of the trace when the key was made, and an eval refuses any
 * trace that does not match it.
 */
struct AssistantAnswerKey
{
    std::string                        trace_file_name;
    TraceFingerprint                   fingerprint;
    std::vector<AssistantEvalQuestion> questions;
};

// Reads a key from its JSON text. False, with what is wrong, for anything that
// is not a key this build understands.
bool
ParseAssistantAnswerKey(const std::string& text, AssistantAnswerKey& key_out,
                        std::string& error_out);

bool
LoadAssistantAnswerKey(const std::string& path, AssistantAnswerKey& key_out,
                       std::string& error_out);

}  // namespace View
}  // namespace RocProfVis
