// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

namespace RocProfVis
{
namespace Controller
{

struct AssistantToolSet;

/**
 * @brief The standing instructions the model is given before every round.
 *
 * This is product behaviour rather than incidental text: it is what decides
 * how the assistant reads a trace, what it goes looking for, how it talks to
 * the user, and what it refuses to guess at. It lives in its own file so it
 * can be read and revised as prose, without scrolling past the turn machinery.
 *
 * Assembled from a shared base plus the body for the kind of trace the session
 * is about. The base is everything that is about how to talk to a person rather
 * than about what a trace contains, so voice, honesty and the shape of an
 * answer stay identical across both and are edited in one place.
 *
 * Scripts and the tools that act on a window are named only when the front end
 * offers them. The tools that read the trace are always named: without them a
 * session has nothing to answer from, so every front end offers those.
 */
std::string AssistantSystemPrompt(const AssistantToolSet& tools);

}  // namespace Controller
}  // namespace RocProfVis
