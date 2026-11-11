// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT
#pragma once

struct ImGuiTestEngine;

void RegisterAppTests(ImGuiTestEngine* e);
int RunWorkloadSourceSamplingTest();

void
RegisterIsaSamplingTests(ImGuiTestEngine* engine);
