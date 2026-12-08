// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <string>

/*
 * Ask Optiq from the command line, for roc-optiq-cli.
 *
 * The CLI runs the whole view headless on Dear ImGui's null backend, so every
 * job goes through the same Ask Optiq panel, tools, and endpoint the app uses.
 * Start a job once rocprofvis_view_init has run, then call
 * rocprofvis_view_cli_update after every rocprofvis_view_render until it
 * returns false.
 */
typedef struct rocprofvis_view_cli_options_t
{
    std::string trace_path;
    // Exactly one job: one question, Explain this view, one tool, an answer-key
    // eval, or the trace's fingerprint.
    std::string question;
    bool        explain = false;
    std::string tool;
    // The tool's arguments as one JSON object. Empty sends none.
    std::string tool_arguments;
    std::string answer_key_path;
    // How many times an eval asks every question of its key.
    uint32_t passes = 1;
    // Where an eval writes its Markdown report. Empty writes none.
    std::string report_path;
    bool        fingerprint = false;
    // Asked instead of the saved model, for this run only.
    std::string model;
} rocprofvis_view_cli_options_t;

// Opens the trace and starts the job. False when the options cannot run; the
// reason is in the messages.
bool
rocprofvis_view_cli_start(const rocprofvis_view_cli_options_t& options);

// Moves the job on. False once it has finished.
bool
rocprofvis_view_cli_update();

// What the job produced since the last call: results, for stdout, and progress
// and errors, for stderr.
std::string
rocprofvis_view_cli_take_output();

std::string
rocprofvis_view_cli_take_messages();

// 0 when the job did what was asked, 1 when an eval graded an answer wrong, and
// 2 when the job could not run.
int
rocprofvis_view_cli_exit_code();
