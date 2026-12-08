// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_view_cli.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <list>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "spdlog/spdlog.h"

#include "rocprofvis_ai_answer_key.h"
#include "rocprofvis_ai_assistant.h"
#include "rocprofvis_ai_client.h"
#include "rocprofvis_ai_eval.h"
#include "rocprofvis_ai_tools.h"
#include "rocprofvis_appwindow.h"
#include "rocprofvis_assistant_url.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_settings_manager.h"

namespace RocProfVis
{
namespace View
{

namespace
{

constexpr int CLI_EXIT_OK           = 0;
constexpr int CLI_EXIT_WRONG_ANSWER = 1;
constexpr int CLI_EXIT_CANNOT_RUN   = 2;
// How often a slow load says it is still going.
constexpr double LOAD_PROGRESS_SECONDS = 15.0;
// As long as the panel lets one tool wait on its query.
constexpr double TOOL_TIMEOUT_SECONDS = 350.0;
// How often a tool call runs again because its rows were dropped or sorted
// against an earlier header, the same bound the panel keeps.
constexpr uint32_t MAX_TOOL_RERUNS = 4;

enum class CliJob : uint8_t
{
    kAsk,
    kTool,
    kEval,
    kFingerprint
};

enum class CliPhase : uint8_t
{
    kLoading,
    // Waiting for the summary a tool run starts from.
    kWarmingUp,
    kRunning,
    kDone
};

std::string
FormatFixed(double value, const char* format)
{
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), format, value);
    return buffer;
}

// Enough digits to read the same double back, which is what a fingerprint
// is compared by.
std::string
FormatExact(double value)
{
    return FormatFixed(value, "%.17g");
}

std::string
JsonQuoted(const std::string& text)
{
    std::string quoted = "\"";
    for(char c : text)
    {
        if(c == '"' || c == '\\')
        {
            quoted += '\\';
        }
        quoted += c;
    }
    return quoted + "\"";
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

// Runs one job against one trace for roc-optiq-cli: a question, a tool, an
// answer-key eval, or the fingerprint that ties a key to its trace.
class AssistantCli
{
public:
    bool        Start(const rocprofvis_view_cli_options_t& options);
    bool        Update();
    std::string TakeOutput();
    std::string TakeMessages();
    int         ExitCode() const;

private:
    double Seconds(std::chrono::steady_clock::time_point since) const;
    void   Say(const std::string& line);
    void   Note(const std::string& line);
    void   NoteEndpoint();
    void   Finish(int exit_code);
    void   UpdateLoading();
    void   UpdateWarmup();
    void   StartJob(const AssistantToolContext& context);
    void   UpdateAsk();
    void   UpdateTool();
    void   UpdateEval();
    void   PrintResult(const AssistantEval::Result& result);
    void   WriteReport();

    rocprofvis_view_cli_options_t         m_options;
    CliJob                                m_job       = CliJob::kAsk;
    CliPhase                              m_phase     = CliPhase::kDone;
    int                                   m_exit_code = CLI_EXIT_CANNOT_RUN;
    std::string                           m_project_id;
    std::string                           m_output;
    std::string                           m_messages;
    std::chrono::steady_clock::time_point m_started;
    std::chrono::steady_clock::time_point m_last_progress;
    AssistantAnswerKey                    m_key;
    AssistantEval                         m_eval;
    // Eval answers already printed, and the status last shown.
    size_t      m_printed = 0;
    std::string m_last_status;
    // A tool call parked on its rows, and how often it ran again.
    AssistantToolStartResult m_tool_result;
    bool                     m_tool_waiting = false;
    uint32_t                 m_tool_reruns  = 0;
};

double
AssistantCli::Seconds(std::chrono::steady_clock::time_point since) const
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - since)
        .count();
}

void
AssistantCli::Say(const std::string& line)
{
    m_output += line;
    m_output += "\n";
}

void
AssistantCli::Note(const std::string& line)
{
    m_messages += line;
    m_messages += "\n";
}

void
AssistantCli::NoteEndpoint()
{
    const AssistantProvider* provider =
        SettingsManager::GetInstance().GetActiveAssistantProvider();
    if(provider != nullptr && !provider->endpoint_url.empty())
    {
        const std::string model =
            AssistantModelCaption(provider->endpoint_url, provider->model);
        Note("Ask Optiq: " + AssistantStorableUrl(provider->endpoint_url) + ", model " +
             (model.empty() ? std::string("(endpoint default)") : model));
    }
}

void
AssistantCli::Finish(int exit_code)
{
    m_exit_code = exit_code;
    m_phase     = CliPhase::kDone;
}

std::string
AssistantCli::TakeOutput()
{
    std::string output;
    output.swap(m_output);
    return output;
}

std::string
AssistantCli::TakeMessages()
{
    std::string messages;
    messages.swap(m_messages);
    return messages;
}

int
AssistantCli::ExitCode() const
{
    return m_exit_code;
}

bool
AssistantCli::Start(const rocprofvis_view_cli_options_t& options)
{
    m_options   = options;
    m_phase     = CliPhase::kDone;
    m_exit_code = CLI_EXIT_CANNOT_RUN;

    const int jobs = (options.question.empty() ? 0 : 1) + (options.explain ? 1 : 0) +
                     (options.tool.empty() ? 0 : 1) +
                     (options.answer_key_path.empty() ? 0 : 1) +
                     (options.fingerprint ? 1 : 0);
    std::error_code error_code;
    if(options.trace_path.empty())
    {
        Note("Name the trace to open with --file.");
        return false;
    }
    if(jobs != 1)
    {
        Note(
            "Ask for exactly one of --ask, --explain, --tool, --eval, or --fingerprint.");
        return false;
    }
    if(!std::filesystem::exists(options.trace_path, error_code))
    {
        Note("There is no file at " + options.trace_path + ".");
        return false;
    }
    if(!options.tool.empty())
    {
        m_job = CliJob::kTool;
    }
    else if(!options.answer_key_path.empty())
    {
        m_job = CliJob::kEval;
        std::string error;
        if(!LoadAssistantAnswerKey(options.answer_key_path, m_key, error))
        {
            Note(error);
            return false;
        }
    }
    else if(options.fingerprint)
    {
        m_job = CliJob::kFingerprint;
    }
    else
    {
        m_job = CliJob::kAsk;
    }

    SettingsManager& settings = SettingsManager::GetInstance();
    if(!options.model.empty())
    {
        // In memory only: nothing a headless run does saves the settings file.
        AssistantSettings& assistant = settings.GetUserSettings().assistant;
        if(assistant.active < assistant.providers.size())
        {
            assistant.providers[assistant.active].model = options.model;
        }
    }

    // The recent-files list belongs to the app's user, not to a headless run.
    const std::list<std::string> recent_files =
        settings.GetInternalSettings().recent_files;
    AppWindow::GetInstance()->OpenFile(options.trace_path);
    settings.GetInternalSettings().recent_files = recent_files;

    // The id Project::Open gives a trace.
    m_project_id =
        std::filesystem::weakly_canonical(options.trace_path, error_code).string();
    if(error_code || AppWindow::GetInstance()->GetProject(m_project_id) == nullptr)
    {
        Note("Optiq could not open " + options.trace_path + ".");
        return false;
    }
    m_started       = std::chrono::steady_clock::now();
    m_last_progress = m_started;
    m_phase         = CliPhase::kLoading;
    Note("Loading " + std::filesystem::path(m_project_id).filename().string() + "...");
    return true;
}

bool
AssistantCli::Update()
{
    switch(m_phase)
    {
        case CliPhase::kLoading:
        {
            UpdateLoading();
            break;
        }
        case CliPhase::kWarmingUp:
        {
            UpdateWarmup();
            break;
        }
        case CliPhase::kRunning:
        {
            if(m_job == CliJob::kAsk)
            {
                UpdateAsk();
            }
            else if(m_job == CliJob::kTool)
            {
                UpdateTool();
            }
            else if(m_job == CliJob::kEval)
            {
                UpdateEval();
            }
            break;
        }
        case CliPhase::kDone:
        {
            break;
        }
    }
    return m_phase != CliPhase::kDone;
}

void
AssistantCli::UpdateLoading()
{
    const AssistantToolContext context = MakeAssistantToolContext(m_project_id);
    if(context.data_provider == nullptr ||
       context.data_provider->GetState() == ProviderState::kError)
    {
        Note("Optiq could not load " + m_options.trace_path + ".");
        Finish(CLI_EXIT_CANNOT_RUN);
        return;
    }
    if(context.data_provider->GetState() != ProviderState::kReady)
    {
        if(Seconds(m_last_progress) >= LOAD_PROGRESS_SECONDS)
        {
            m_last_progress = std::chrono::steady_clock::now();
            Note("Still loading (" + FormatFixed(Seconds(m_started), "%.0f") + " s)...");
        }
        return;
    }
    Note("Loaded " + context.trace_name + " in " +
         FormatFixed(Seconds(m_started), "%.1f") + " s.");
    // A question always finds the summary loaded, because the panel warms it up
    // before the first round, so a tool run on its own starts there too.
    if(m_job == CliJob::kTool && !context.is_compute && !context.is_compare &&
       !AssistantSummaryLoaded(context) && context.data_provider->FetchSummary())
    {
        Note("Loading summary...");
        m_phase = CliPhase::kWarmingUp;
        return;
    }
    StartJob(context);
}

void
AssistantCli::UpdateWarmup()
{
    const AssistantToolContext context = MakeAssistantToolContext(m_project_id);
    if(context.data_provider == nullptr)
    {
        Note("The trace closed while its summary loaded.");
        Finish(CLI_EXIT_CANNOT_RUN);
        return;
    }
    if(context.data_provider->IsRequestPending(DataProvider::SUMMARY_REQUEST_ID))
    {
        return;
    }
    StartJob(context);
}

void
AssistantCli::StartJob(const AssistantToolContext& context)
{
    m_started = std::chrono::steady_clock::now();
    switch(m_job)
    {
        case CliJob::kFingerprint:
        {
            const TraceFingerprint fingerprint = AssistantTraceFingerprint(context);
            Say("{");
            Say("  \"file_name\": " + JsonQuoted(context.trace_name) + ",");
            Say("  \"fingerprint\": { \"start_ns\": " +
                FormatExact(fingerprint.start_ns) +
                ", \"end_ns\": " + FormatExact(fingerprint.end_ns) +
                ", \"track_count\": " + std::to_string(fingerprint.track_count) + " }");
            Say("}");
            Finish(CLI_EXIT_OK);
            break;
        }
        case CliJob::kAsk:
        {
            NoteEndpoint();
            std::string       error;
            const std::string question =
                m_options.explain ? std::string() : m_options.question;
            if(!AssistantPanel::GetInstance()->AskScripted(m_project_id, question, error))
            {
                Note(error);
                Finish(CLI_EXIT_CANNOT_RUN);
                return;
            }
            m_phase = CliPhase::kRunning;
            break;
        }
        case CliJob::kTool:
        {
            m_tool_waiting = false;
            m_tool_reruns  = 0;
            m_phase        = CliPhase::kRunning;
            break;
        }
        case CliJob::kEval:
        {
            NoteEndpoint();
            std::string error;
            if(!m_eval.Start(m_project_id, m_key, m_options.passes, error))
            {
                Note(error);
                Finish(CLI_EXIT_CANNOT_RUN);
                return;
            }
            Note("Asking " + std::to_string(m_key.questions.size()) + " question(s), " +
                 std::to_string(m_eval.Passes()) + " pass(es), from " +
                 m_options.answer_key_path + ".");
            m_printed = 0;
            m_last_status.clear();
            m_phase = CliPhase::kRunning;
            break;
        }
    }
}

void
AssistantCli::UpdateAsk()
{
    AssistantPanel* panel = AssistantPanel::GetInstance();
    if(panel->IsAnswering())
    {
        return;
    }
    const AssistantScriptedAnswer answer = panel->ScriptedAnswer(m_project_id);
    for(const std::string& notice : answer.notices)
    {
        Note(notice);
    }
    std::vector<std::string> tools;
    for(const AssistantToolCall& call : answer.tool_calls)
    {
        tools.push_back(call.name);
    }
    if(!tools.empty())
    {
        Note("Tools: " + JoinTexts(tools, ", "));
    }
    if(answer.rounds > 0)
    {
        Note("Tokens: " + std::to_string(answer.prompt_tokens) + " prompt, " +
             std::to_string(answer.completion_tokens) + " completion over " +
             std::to_string(answer.rounds) + " round(s), " +
             FormatFixed(Seconds(m_started), "%.1f") + " s.");
    }
    if(answer.reply.empty())
    {
        Finish(CLI_EXIT_CANNOT_RUN);
        return;
    }
    Say(answer.reply);
    Finish(CLI_EXIT_OK);
}

void
AssistantCli::UpdateTool()
{
    const AssistantToolContext context = MakeAssistantToolContext(m_project_id);
    if(context.data_provider == nullptr)
    {
        Note("The trace closed before " + m_options.tool + " finished.");
        Finish(CLI_EXIT_CANNOT_RUN);
        return;
    }
    if(Seconds(m_started) >= TOOL_TIMEOUT_SECONDS)
    {
        Note(m_options.tool + " did not finish in " +
             FormatFixed(TOOL_TIMEOUT_SECONDS, "%.0f") + " s.");
        Finish(CLI_EXIT_CANNOT_RUN);
        return;
    }
    if(!m_tool_waiting)
    {
        m_tool_result =
            StartAssistantTool(context, m_options.tool, m_options.tool_arguments);
        if(m_tool_result.fetch.kind == AssistantFetchKind::kScript)
        {
            Note("run_analysis_script waits for a person to press Run, so roc-optiq-cli "
                 "does not run it.");
            Finish(CLI_EXIT_CANNOT_RUN);
            return;
        }
        if(!m_tool_result.pending)
        {
            Say(m_tool_result.content);
            Finish(CLI_EXIT_OK);
            return;
        }
        m_tool_waiting = true;
        return;
    }

    const AssistantFetchState& fetch   = m_tool_result.fetch;
    bool                       pending = false;
    if(fetch.kind == AssistantFetchKind::kTraceLoading)
    {
        pending = context.data_provider->GetState() != ProviderState::kReady;
    }
    else
    {
        pending = fetch.waits_for_ui_table &&
                  context.data_provider->IsTableRequestPending(fetch.ui_table_type);
        for(uint64_t request_id : m_tool_result.request_ids)
        {
            pending = pending || context.data_provider->IsRequestPending(request_id);
        }
    }
    if(pending)
    {
        return;
    }

    // A tool that waited on the trace, on someone else's rows, or on one layer of
    // a longer read answers by running again now that the wait is over.
    const bool waited_for_its_turn =
        fetch.kind == AssistantFetchKind::kTraceLoading ||
        fetch.kind == AssistantFetchKind::kCompareTraces ||
        fetch.kind == AssistantFetchKind::kPcSampling ||
        (!m_tool_result.started_fetch && fetch.kind != AssistantFetchKind::kSummary);
    const bool read_again =
        m_tool_reruns < MAX_TOOL_RERUNS && (AssistantFetchNeedsRerun(context, fetch) ||
                                            AssistantEventDetailsDropped(context, fetch));
    if(waited_for_its_turn || read_again)
    {
        if(read_again)
        {
            ++m_tool_reruns;
        }
        m_tool_waiting = false;
        return;
    }
    Say(m_tool_result.content + FinishAssistantFetch(context, fetch));
    Finish(CLI_EXIT_OK);
}

void
AssistantCli::PrintResult(const AssistantEval::Result& result)
{
    const AssistantEvalQuestion& question = m_eval.Key().questions[result.question_index];
    Say("[pass " + std::to_string(result.pass_index + 1) + "] " + question.title + ": " +
        AssistantEval::VerdictName(result.verdict) + " (" +
        FormatFixed(result.seconds, "%.1f") + " s)");
    for(const AssistantEval::CheckResult& check : result.checks)
    {
        if(check.outcome.verdict == FactCheckVerdict::kPass)
        {
            continue;
        }
        std::string detail = "    " + check.expectation.label + ": expected " +
                             FormatFactCheckExpectation(check.expectation);
        detail += check.outcome.found.empty() ? std::string(", found nothing")
                                              : ", found \"" + check.outcome.found + "\"";
        if(!check.outcome.note.empty())
        {
            detail += " (" + check.outcome.note + ")";
        }
        Say(detail);
    }
    if(!result.unverified.empty())
    {
        std::vector<std::string> figures;
        for(const FactCheckNumber& number : result.unverified)
        {
            figures.push_back(number.text);
        }
        Say("    unverified: " + JoinTexts(figures, ", "));
    }
    if(!result.error.empty())
    {
        Say("    " + result.error);
    }
}

void
AssistantCli::WriteReport()
{
    if(m_options.report_path.empty())
    {
        return;
    }
    const std::string report = m_eval.BuildReport();
    std::ofstream     file(m_options.report_path, std::ios::binary);
    if(file.is_open())
    {
        file.write(report.data(), static_cast<std::streamsize>(report.size()));
        // A buffered write that fails only shows once the file closes.
        file.close();
    }
    Note(file.fail() ? "Could not write the report to " + m_options.report_path + "."
                     : "Report written to " + m_options.report_path + ".");
}

void
AssistantCli::UpdateEval()
{
    m_eval.Update();
    const std::vector<AssistantEval::Result>& results = m_eval.Results();
    while(m_printed < results.size())
    {
        PrintResult(results[m_printed]);
        ++m_printed;
    }
    if(m_eval.IsRunning())
    {
        if(m_eval.Status() != m_last_status)
        {
            m_last_status = m_eval.Status();
            Note(m_last_status + "...");
        }
        return;
    }
    if(!m_eval.Failure().empty())
    {
        Note(m_eval.Failure());
    }
    Say(m_eval.Summary());
    WriteReport();
    if(!m_eval.Failure().empty())
    {
        Finish(CLI_EXIT_CANNOT_RUN);
    }
    else
    {
        Finish(m_eval.Passed() ? CLI_EXIT_OK : CLI_EXIT_WRONG_ANSWER);
    }
}

// roc-optiq-cli runs one job per process.
AssistantCli&
TheCli()
{
    static AssistantCli cli;
    return cli;
}

}  // namespace

}  // namespace View
}  // namespace RocProfVis

bool
rocprofvis_view_cli_start(const rocprofvis_view_cli_options_t& options)
{
    return RocProfVis::View::TheCli().Start(options);
}

bool
rocprofvis_view_cli_update()
{
    return RocProfVis::View::TheCli().Update();
}

std::string
rocprofvis_view_cli_take_output()
{
    return RocProfVis::View::TheCli().TakeOutput();
}

std::string
rocprofvis_view_cli_take_messages()
{
    return RocProfVis::View::TheCli().TakeMessages();
}

int
rocprofvis_view_cli_exit_code()
{
    return RocProfVis::View::TheCli().ExitCode();
}
