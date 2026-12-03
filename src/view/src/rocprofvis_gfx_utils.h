// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "imgui.h"

namespace RocProfVis
{
namespace View
{
namespace GfxUtils
{

// Colour maths for drawing code. Dear ImGui already has ImLerp for ImVec2 and
// ImVec4, ImSaturate, and ImBezierCubicCalc in imgui_internal.h, so only what
// it lacks belongs here.

/**
 * @brief Blends two packed colours channel by channel, alpha included.
 *
 * @param a The colour at t = 0.
 * @param b The colour at t = 1.
 * @param t How far from a to b. Not clamped.
 * @return ImU32 The blended colour.
 */
ImU32
LerpColor(ImU32 a, ImU32 b, float t);

}  // namespace GfxUtils
}  // namespace View
}  // namespace RocProfVis
