// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

/**
 * @brief Turns the follow-up request's reply into the labels of the buttons
 * under an answer, kept free of the panel so it can be tested on its own.
 *
 * One follow-up per line, without the numbering, bullets, quotes or bold the
 * model was asked to leave out. Blank lines, code fences, headings, rules, and
 * lines too long to be a follow-up are skipped. A label is also what a click
 * sends as the user's next message, so it is made safe to show as an ImGui
 * label: a control character becomes a space, and a "##", which would hide the
 * rest of the label, is cut to one "#".
 *
 * @param reply The follow-up request's reply.
 * @param max_steps The most labels to return.
 */
std::vector<std::string>
ParseAssistantNextSteps(const std::string& reply, size_t max_steps);

}  // namespace View
}  // namespace RocProfVis
