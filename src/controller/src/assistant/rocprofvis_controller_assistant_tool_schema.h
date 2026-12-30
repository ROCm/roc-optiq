// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "json.h"

#include <string>
#include <vector>

namespace RocProfVis
{
namespace Controller
{

/**
 * @brief The description of the tool set that goes to the model, kept apart
 * from the code that runs it.
 *
 * Nothing here touches a trace: it builds JSON out of string literals. These
 * descriptions are the only instructions the model gets about what each tool
 * is for, so they are part of the product's behaviour rather than incidental
 * text.
 *
 * A tool runs in one of two places. The engine runs the ones it can answer by
 * itself. A host tool is run by the front end that owns the session, because it
 * needs something only that front end has - a timeline to move, a person to
 * approve a script. A session is described the host tools its front end offered
 * and no others, so a session with no window is never shown a tool that would
 * need one.
 */

// Records the follow-ups to offer with the answer. The engine runs it.
constexpr const char* ASSISTANT_NEXT_STEPS_TOOL = "offer_next_steps";

// What the model may call in one session.
struct AssistantToolSet
{
    // Which kind of trace the session is about. The two kinds have disjoint
    // tools: naming a system tool to a compute session would have the model
    // reach for tracks and events that a compute trace does not have.
    bool is_compute = false;
    // The tools the front end runs. Only ones described here for this kind of
    // trace; see KnownAssistantHostTools.
    std::vector<std::string> host_tools;

    // Whether the front end runs this tool.
    bool OffersHostTool(const std::string& name) const;
};

// The offered names this kind of trace has a description for, in the order
// given. One without a description could never be called, so it is dropped with
// a warning in the log.
std::vector<std::string>
KnownAssistantHostTools(bool is_compute, const std::vector<std::string>& offered);

// The tool schema sent with every round that may call one.
jt::Json
BuildAssistantToolsJson(const AssistantToolSet& tools);

// What a front end can show while a named tool runs. Not split by trace kind -
// no name means two different things - so one lookup covers both.
std::string
AssistantToolStatusLabel(const std::string& tool_name);

// Every tool name this session has, for telling the model when it invents one
// or reaches for the other kind's.
std::string
AssistantToolNameList(const AssistantToolSet& tools);

}  // namespace Controller
}  // namespace RocProfVis
