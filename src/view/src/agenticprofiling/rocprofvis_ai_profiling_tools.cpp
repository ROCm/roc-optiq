// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// Setting up and running remote profiles, which act on the profiler launcher
// rather than on a trace. No secret passes through here: the user types any
// password into the launcher's connection form, which keeps it in the system
// credential store, and a run starts only once the user confirms its command.
// The tools that wait on the user or on a connection park a kProfilerAction
// fetch.
#include "rocprofvis_ai_tools_internal.h"

#if defined(ROCPROFVIS_ENABLE_PROFILER) && defined(ROCPROFVIS_ENABLE_REMOTE)
#    include <algorithm>
#    include <cstdint>
#    include <string>
#    include <vector>

#    include "json.h"

#    include "profiler/rocprofvis_profiler_launcher_dialog.h"
#    include "rocprofvis_ai_actions.h"
#    include "rocprofvis_core_string_utils.h"
#    include "rocprofvis_json_utils.h"
#endif

namespace RocProfVis
{
namespace View
{

#if defined(ROCPROFVIS_ENABLE_PROFILER) && defined(ROCPROFVIS_ENABLE_REMOTE)
namespace
{

// The connection form and the run confirmation wait on a person, and so can
// the password and local network prompts while connecting.
constexpr uint32_t ASSISTANT_USER_ACTION_TIMEOUT_SECONDS = 300;
// A run is waited on until it ends and its trace has downloaded. A longer one
// carries on after the answer.
constexpr uint32_t ASSISTANT_RUN_TIMEOUT_SECONDS = 1800;

// The launcher, with the turn marked as a profiling one. Null, with refused
// set, while the app cannot show it.
ProfilerLauncherDialog*
ProfilingLauncher(const AssistantToolContext& context, AssistantToolStartResult& refused)
{
    if(context.turn_limits != nullptr)
    {
        context.turn_limits->profiling = true;
    }
    ProfilerLauncherDialog* launcher = OptiqActions::ProfilerLauncher();
    if(launcher == nullptr)
    {
        refused = DoneResult("The profiler launcher is not available right now.",
                             "Launcher unavailable");
    }
    return launcher;
}

// Reads exactly the named fields, as trimmed single lines of text. A field it
// does not know is refused rather than ignored, so a password the model was
// handed cannot travel along in one. Returns why it refused, or empty.
std::string
ReadFields(const jt::Json& args, const std::vector<std::string>& names,
           std::vector<std::string>& values_out)
{
    jt::Json& object = const_cast<jt::Json&>(args);
    for(std::pair<const std::string, jt::Json>& field : object.getObject())
    {
        if(std::find(names.begin(), names.end(), field.first) == names.end())
        {
            return "Unknown field \"" + field.first +
                   "\". Never send a password, passphrase or key: add_ssh_connection "
                   "asks for those in a secure form.";
        }
    }
    values_out.clear();
    for(const std::string& name : names)
    {
        std::string value;
        if(object.contains(name) && object[name].isLong())
        {
            value = std::to_string(object[name].getLong());
        }
        else
        {
            value = Core::String::trim_copy(JsonUtils::GetString(args, name, ""));
        }
        if(std::any_of(value.begin(), value.end(),
                       [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; }))
        {
            return "\"" + name + "\" must be one line of text.";
        }
        values_out.push_back(value);
    }
    return std::string();
}

// Reads the fields prepare_remote_profile and run_remote_profile share, and for
// a run its analyze flag, which is read apart since it is not text. Returns why
// it refused, or empty.
std::string
ReadProfileRequest(const jt::Json& args, bool for_run,
                   ProfilerLauncherDialog::AssistantProfileRequest& request)
{
    std::vector<std::string> names = { "profile",          "profiler",        "executable",
                                       "arguments",        "output_directory", "connection_name",
                                       "tools_directory",  "save_as",         "kernel" };
    if(for_run)
    {
        names.push_back("analyze");
    }
    std::vector<std::string> fields;
    const std::string        error = ReadFields(args, names, fields);
    if(error.empty())
    {
        request.profile          = fields[0];
        request.profiler         = fields[1];
        request.executable       = fields[2];
        request.arguments        = fields[3];
        request.output_directory = fields[4];
        request.connection_name  = fields[5];
        request.tools_directory  = fields[6];
        request.save_as          = fields[7];
        request.kernel           = fields[8];
    }
    return error;
}

// A new rocprof-compute run needs no program: it reuses the last one.
bool
NamesWhatToRun(const ProfilerLauncherDialog::AssistantProfileRequest& request)
{
    return !request.profile.empty() || !request.executable.empty() ||
           request.profiler == "rocprof-compute";
}

AssistantToolStartResult
WaitForUser(const std::string& status,
            uint32_t           timeout_seconds = ASSISTANT_USER_ACTION_TIMEOUT_SECONDS)
{
    AssistantToolStartResult result;
    result.pending         = true;
    result.started_fetch   = true;
    result.fetch.kind      = AssistantFetchKind::kProfilerAction;
    result.status_line     = status;
    result.timeout_seconds = timeout_seconds;
    return result;
}

AssistantToolStartResult
ToolGetProfilingSetup(const AssistantToolContext& context, const jt::Json&,
                      const std::string&)
{
    AssistantToolStartResult refused;
    ProfilerLauncherDialog*  launcher = ProfilingLauncher(context, refused);
    if(launcher == nullptr)
    {
        return refused;
    }
    return DoneResult(launcher->DescribeAssistantSetup(), "Checked the profiling setup");
}

AssistantToolStartResult
ToolAddSshConnection(const AssistantToolContext& context, const jt::Json& args,
                     const std::string&)
{
    std::vector<std::string> fields;
    const std::string        error =
        ReadFields(args, { "host", "user", "port", "key_file", "name" }, fields);
    if(!error.empty())
    {
        return DoneResult(error, "Connection not added");
    }
    if(fields[0].empty() || fields[1].empty())
    {
        return DoneResult("Ask the user for the remote host and their username on it.",
                          "Connection details missing");
    }
    AssistantToolStartResult refused;
    ProfilerLauncherDialog*  launcher = ProfilingLauncher(context, refused);
    if(launcher == nullptr)
    {
        return refused;
    }

    SshConnectionConfig draft;
    draft.host = fields[0];
    draft.user = fields[1];
    if(!fields[2].empty())
    {
        draft.port = fields[2];
    }
    draft.identity_file = fields[3];
    draft.display_name  = fields[4];
    const std::string refusal = launcher->AddAssistantConnection(draft);
    if(!refusal.empty())
    {
        return DoneResult(refusal, "Connection not added");
    }
    return WaitForUser("Waiting for you to finish the connection form...");
}

AssistantToolStartResult
ToolPrepareRemoteProfile(const AssistantToolContext& context, const jt::Json& args,
                         const std::string&)
{
    ProfilerLauncherDialog::AssistantProfileRequest request;
    const std::string error = ReadProfileRequest(args, false, request);
    if(!error.empty())
    {
        return DoneResult(error, "Profile not prepared");
    }
    if(!NamesWhatToRun(request))
    {
        return DoneResult("Ask the user which program to profile on the remote machine, "
                          "or which saved launch profile to use.",
                          "Program missing");
    }
    AssistantToolStartResult refused;
    ProfilerLauncherDialog*  launcher = ProfilingLauncher(context, refused);
    if(launcher == nullptr)
    {
        return refused;
    }

    std::string       summary;
    const std::string refusal = launcher->PrepareAssistantProfile(request, summary);
    if(!refusal.empty())
    {
        return DoneResult(refusal, "Profile not prepared");
    }
    return DoneResult(summary + "Nothing has run. Call run_remote_profile once it is ready "
                                "and the user wants it run.",
                      "Prepared the profile");
}

AssistantToolStartResult
ToolTestSshConnection(const AssistantToolContext& context, const jt::Json& args,
                      const std::string&)
{
    std::vector<std::string> fields;
    const std::string        error = ReadFields(args, { "connection_name" }, fields);
    if(!error.empty())
    {
        return DoneResult(error, "Not tested");
    }
    AssistantToolStartResult refused;
    ProfilerLauncherDialog*  launcher = ProfilingLauncher(context, refused);
    if(launcher == nullptr)
    {
        return refused;
    }
    const std::string refusal = launcher->TestAssistantConnection(fields[0]);
    if(!refusal.empty())
    {
        return DoneResult(refusal, "Not tested");
    }
    return WaitForUser("Testing the connection...");
}

AssistantToolStartResult
ToolRunRemoteProfile(const AssistantToolContext& context, const jt::Json& args,
                     const std::string&)
{
    ProfilerLauncherDialog::AssistantProfileRequest request;
    const std::string error = ReadProfileRequest(args, true, request);
    if(!error.empty())
    {
        return DoneResult(error, "Not run");
    }
    const bool to_set_up = NamesWhatToRun(request);
    if(!to_set_up && (!request.arguments.empty() || !request.output_directory.empty() ||
                      !request.connection_name.empty() || !request.tools_directory.empty() ||
                      !request.save_as.empty() || !request.kernel.empty() ||
                      !request.profiler.empty()))
    {
        return DoneResult("Name the launch profile or the program those changes are for.",
                          "Not run");
    }
    AssistantToolStartResult refused;
    ProfilerLauncherDialog*  launcher = ProfilingLauncher(context, refused);
    if(launcher == nullptr)
    {
        return refused;
    }
    if(to_set_up)
    {
        std::string       summary;
        const std::string refusal = launcher->PrepareAssistantProfile(request, summary);
        if(!refusal.empty())
        {
            return DoneResult(refusal, "Not run");
        }
    }
    const std::string refusal = launcher->RequestAssistantRun();
    if(!refusal.empty())
    {
        return DoneResult(refusal, "Not run");
    }
    // Whatever the user decides, and however the run ends, it is the answer.
    // Its trace is then analyzed in a turn of its own, in its own tab.
    if(context.turn_limits != nullptr)
    {
        context.turn_limits->answer_now     = true;
        context.turn_limits->analyze_output = JsonUtils::GetBool(args, "analyze", true);
    }
    // A saved profile run as saved starts at once, without a confirmation.
    const std::string status = launcher->AssistantActionStatus();
    return WaitForUser(status.empty() ? std::string("Starting the run...") : status,
                       ASSISTANT_RUN_TIMEOUT_SECONDS);
}

const AssistantToolEntry k_profiling_tool_handlers[] = {
    { "get_profiling_setup", ToolGetProfilingSetup },
    { "add_ssh_connection", ToolAddSshConnection },
    { "prepare_remote_profile", ToolPrepareRemoteProfile },
    { "test_ssh_connection", ToolTestSshConnection },
    { "run_remote_profile", ToolRunRemoteProfile },
};

}  // namespace

AssistantToolTable
GetAssistantProfilingToolHandlers()
{
    AssistantToolTable table;
    table.entries = k_profiling_tool_handlers;
    table.count = sizeof(k_profiling_tool_handlers) / sizeof(k_profiling_tool_handlers[0]);
    return table;
}

bool
AssistantProfilerActionPending()
{
    ProfilerLauncherDialog* launcher = OptiqActions::ProfilerLauncher();
    return launcher != nullptr && launcher->AssistantActionPending();
}

std::string
FinishAssistantProfilerAction(std::string& opened_trace_out)
{
    opened_trace_out.clear();
    ProfilerLauncherDialog* launcher = OptiqActions::ProfilerLauncher();
    const std::string       result   = launcher != nullptr
                                           ? launcher->TakeAssistantActionResult(opened_trace_out)
                                           : std::string();
    return result.empty() ? std::string("The profiler launcher closed before it answered.")
                          : result;
}

std::string
AssistantProfilerActionStatus()
{
    ProfilerLauncherDialog* launcher = OptiqActions::ProfilerLauncher();
    return launcher != nullptr ? launcher->AssistantActionStatus() : std::string();
}

#else

AssistantToolTable
GetAssistantProfilingToolHandlers()
{
    return AssistantToolTable();
}

bool
AssistantProfilerActionPending()
{
    return false;
}

std::string
FinishAssistantProfilerAction(std::string& opened_trace_out)
{
    opened_trace_out.clear();
    return std::string();
}

std::string
AssistantProfilerActionStatus()
{
    return std::string();
}

#endif

}  // namespace View
}  // namespace RocProfVis
