// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_assistant.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
// ~AssistantPanel() destroys every conversation's MarkdownViews, which needs
// the complete type.
#include "widgets/rocprofvis_markdown.h"

#include "rocprofvis_ai_actions.h"
#include "rocprofvis_ai_tools_internal.h"
#include "rocprofvis_appwindow.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_events.h"
#include "rocprofvis_project.h"
#include "rocprofvis_render_scheduler.h"
#include "rocprofvis_settings_manager.h"
#include "widgets/rocprofvis_gui_helpers.h"
#include "widgets/rocprofvis_notification_manager.h"
#ifdef ROCPROFVIS_ENABLE_SCRIPTING
#    include "widgets/rocprofvis_script_editor.h"
#endif

namespace RocProfVis
{
namespace View
{

namespace
{

// Only the starting width lives here, because the constructor seeds the member
// with it. The rest of the panel geometry belongs to the drawing half, in
// rocprofvis_ai_assistant_render.cpp.
constexpr float  ASSISTANT_DEFAULT_WIDTH  = 520.0f;
// Characters to a token, near enough to show a conversation's size in tokens.
constexpr size_t ASSISTANT_CHARS_PER_TOKEN = 4;
// How long a tool waits for its rows. Sized for a query over a large trace
// rather than a small one: cutting a live query off and telling the model it
// timed out is worse than making the user wait, because the model answers
// around the gap instead of reporting it. Past this the user is better served
// by being told the query is too broad than by a spinner, and Clear cancels it
// at any point.
constexpr int      ASSISTANT_FETCH_TIMEOUT_SECONDS = 350;
// When a fetch passes this, the status starts counting up. Long enough that an
// ordinary query never shows a timer, short enough that a slow one is visibly
// working rather than stuck.
constexpr int64_t  ASSISTANT_SLOW_FETCH_NOTICE_SECONDS = 5;
// Frames to keep pinning the transcript after something new lands. The scroll
// request is applied the frame after it is made, and a message's real height
// arrives a frame after it is first drawn, so fewer than this leaves the view
// where it was.
constexpr uint32_t ASSISTANT_SCROLL_SETTLE_FRAMES = 4;
// How long a question waits for the summary preload. Past it the question goes
// out and get_summary parks on the same request, alongside the first round.
constexpr uint32_t ASSISTANT_WARMUP_TIMEOUT_SECONDS = 10;
// How often a read asks again after the UI dropped what it waited for, so one
// that keeps being dropped answers well before the deadline.
constexpr uint32_t ASSISTANT_MAX_DROPPED_RERUNS = 4;

}  // namespace

AssistantPanel* AssistantPanel::s_instance = nullptr;

AssistantPanel*
AssistantPanel::GetInstance()
{
    if(s_instance == nullptr)
    {
        s_instance = new AssistantPanel();
    }
    return s_instance;
}

void
AssistantPanel::DestroyInstance()
{
    delete s_instance;
    s_instance = nullptr;
}

AssistantPanel::AssistantPanel()
: m_visible(false)
, m_dock_width(ASSISTANT_DEFAULT_WIDTH)
, m_phase(Phase::kIdle)
, m_composer_height(0.0f)
, m_fetch_retries(0)
, m_turn_explains_view(false)
, m_tab_closed_token(EventManager::InvalidSubscriptionToken)
, m_summary_event_token(EventManager::InvalidSubscriptionToken)
, m_models_requested(false)
{
    m_widget_name = GenUniqueName("AssistantPanel");

    // A closed trace takes its conversation with it, and a turn pinned to it has
    // nothing left to read. Every tab bar sends this event for its own tabs, so
    // only the main one's count.
    m_tab_closed_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kTabClosed), [this](std::shared_ptr<RocEvent> event) {
            std::shared_ptr<TabEvent> tab_event =
                std::dynamic_pointer_cast<TabEvent>(event);
            AppWindow* app = AppWindow::GetInstance();
            if(tab_event != nullptr && app != nullptr &&
               tab_event->GetSourceId() == app->GetMainTabSourceName())
            {
                HandleTabClosed(tab_event->GetTabId());
            }
        });

    m_summary_event_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kSummaryComplete),
        [this](std::shared_ptr<RocEvent> event) {
            std::shared_ptr<SummaryEvent> summary_event =
                std::dynamic_pointer_cast<SummaryEvent>(event);
            if(summary_event != nullptr)
            {
                HandleSummaryEvent(*summary_event);
            }
        });
}

// Ends anything in flight, so quitting mid-answer does not wait on the endpoint.
AssistantPanel::~AssistantPanel()
{
    m_conversations.clear();
    AssistantShutdown();
    AssistantWipeSecret(m_turn_api_token);
    EventManager::GetInstance()->Unsubscribe(static_cast<int>(RocEvents::kTabClosed),
                                             m_tab_closed_token);
    EventManager::GetInstance()->Unsubscribe(static_cast<int>(RocEvents::kSummaryComplete),
                                             m_summary_event_token);
}

void
AssistantPanel::ToggleVisible()
{
    m_visible = !m_visible;
}

bool*
AssistantPanel::VisiblePtr()
{
    return &m_visible;
}

bool
AssistantPanel::Busy() const
{
    return m_phase != Phase::kIdle;
}

void
AssistantPanel::RefreshModelCatalog()
{
    m_models_requested = false;
}

AssistantPanel::Conversation&
AssistantPanel::ConversationFor(const std::string& project_id)
{
    std::unique_ptr<Conversation>& slot = m_conversations[project_id];
    if(slot == nullptr)
    {
        slot = std::make_unique<Conversation>();
    }
    return *slot;
}

AssistantPanel::Conversation&
AssistantPanel::TurnConversation()
{
    return ConversationFor(m_turn_project_id);
}

AssistantPanel::Conversation&
AssistantPanel::ViewConversation()
{
    return ConversationFor(m_view_project_id);
}

// Which kind of trace it is picks what the model is told and which tools it has,
// so it is settled when the session is made. Without compute support every
// session is a system one, and a compute trace is turned away before it is asked
// anything.
AssistantSession&
AssistantPanel::SessionFor(const std::string& project_id)
{
    Conversation& conversation = ConversationFor(project_id);
    if(conversation.session == nullptr)
    {
#ifdef ROCPROFVIS_ENABLE_AGENTIC_COMPUTE
        const bool is_compute = MakeAssistantToolContext(project_id).is_compute;
#else
        const bool is_compute = false;
#endif
        conversation.session = std::make_unique<AssistantSession>(
            is_compute, AssistantHostToolNames(is_compute));
    }
    return *conversation.session;
}

void
AssistantPanel::HandleSummaryEvent(const SummaryEvent& event)
{
    if(!m_fetch_wait.active)
    {
        return;
    }
    const AssistantFetchKind kind = m_fetch_wait.fetch.kind;
    if(kind != AssistantFetchKind::kSummary && kind != AssistantFetchKind::kCompareTraces)
    {
        return;
    }
    const std::string& waited =
        m_fetch_wait.fetch.project_id.empty() ? m_turn_project_id
                                              : m_fetch_wait.fetch.project_id;
    if(event.GetSourceId() != waited)
    {
        return;
    }
    m_fetch_wait.summary_settled   = true;
    m_fetch_wait.summary_succeeded = event.Succeeded();
}

void
AssistantPanel::HandleTabClosed(const std::string& project_id)
{
    if(Busy() && project_id == m_turn_project_id)
    {
        ResetTurn();
    }
    m_conversations.erase(project_id);
    // A chart another conversation drew of this trace, through a link, kept a
    // strip cut from the model that just went. Reopened, it is cut again.
    for(std::pair<const std::string, std::unique_ptr<Conversation>>& entry :
        m_conversations)
    {
        for(ChatLine& line : entry.second->lines)
        {
            if(line.speaker == Speaker::kChart && line.project_id == project_id)
            {
                line.chart_bin_count = 0;
                line.chart_bins.clear();
                line.chart_rows.clear();
            }
        }
    }
}

void
AssistantPanel::AppendLine(Speaker speaker, const std::string& text)
{
    Conversation& conversation = TurnConversation();
    ChatLine      line;
    line.speaker = speaker;
    line.text    = text;
    conversation.lines.push_back(line);
    if(speaker == Speaker::kAssistant)
    {
        ShowAnswerStart(conversation, conversation.lines.size() - 1);
    }
    else
    {
        FollowTranscript(conversation);
    }
}

void
AssistantPanel::FollowTranscript(Conversation& conversation)
{
    if(!m_turn_activity_scroll_paused)
    {
        conversation.scroll_to_bottom     = true;
        conversation.scroll_to_answer     = false;
        conversation.scroll_settle_frames = ASSISTANT_SCROLL_SETTLE_FRAMES;
    }
}

void
AssistantPanel::CancelTranscriptScroll(Conversation& conversation)
{
    conversation.scroll_to_bottom     = false;
    conversation.scroll_to_answer     = false;
    conversation.scroll_settle_frames = 0;
    if(Busy() && m_view_project_id == m_turn_project_id)
    {
        m_turn_activity_scroll_paused = true;
    }
}

void
AssistantPanel::ShowAnswerStart(Conversation& conversation, size_t line_index)
{
    conversation.scroll_to_bottom     = false;
    conversation.scroll_to_answer     = true;
    conversation.scroll_settle_frames = ASSISTANT_SCROLL_SETTLE_FRAMES;
    conversation.scroll_target_line   = line_index;
}

// Adds an activity strip for one track, or a whole trace when track_id is
// invalid. Deduplicated: the chart reads live model data, so a repeat would be
// a pixel-identical copy of one already in the transcript.
void
AssistantPanel::AppendChart(const std::string& project_id, uint64_t track_id)
{
    Conversation& conversation = TurnConversation();
    for(const ChatLine& existing : conversation.lines)
    {
        if(existing.speaker == Speaker::kChart && existing.track_id == track_id &&
           existing.project_id == project_id)
        {
            return;
        }
    }

    ChatLine line;
    line.speaker    = Speaker::kChart;
    line.track_id   = track_id;
    line.project_id = project_id;
    conversation.lines.push_back(line);
    FollowTranscript(conversation);
}

void
AssistantPanel::SetStatus(const std::string& text)
{
    // The slow-fetch timer rewrites this every frame. Restarting the pin each
    // time would drag the reader back down the moment they scrolled up, so a
    // repeat changes nothing, and a new line only extends a pin that is already
    // on. The answer itself still pins, through AppendLine.
    if(text == m_status)
    {
        return;
    }
    m_status                   = text;
    Conversation& conversation = TurnConversation();
    if(m_turn_project_id != m_view_project_id)
    {
        // Another trace's transcript is on screen, so there is no reader here
        // to drag, and the scroll area the two share will be wherever that one
        // left it. Come back on the status line instead.
        FollowTranscript(conversation);
    }
    else if(conversation.scroll_to_bottom)
    {
        conversation.scroll_settle_frames = ASSISTANT_SCROLL_SETTLE_FRAMES;
    }
}

AssistantToolContext
AssistantPanel::MakeToolContext() const
{
    return MakeAssistantToolContext(m_turn_project_id);
}

AssistantToolContext
AssistantPanel::MakeToolCallContext(const std::string& project_id)
{
    AssistantToolContext context = MakeAssistantToolContext(project_id);
    context.turn_limits          = &m_turn_limits;
    return context;
}

std::string
AssistantPanel::CurrentProjectId() const
{
    AppWindow* app = AppWindow::GetInstance();
    if(app == nullptr || app->GetCurrentProject() == nullptr)
    {
        return std::string();
    }
    return app->GetCurrentProject()->GetID();
}

// Lets go of the script a turn was waiting on when it ends with nobody left to
// hear the outcome. The offer sits on the turn's own trace, whichever tab is
// in front.
void
AssistantPanel::WithdrawScriptOffer()
{
#ifdef ROCPROFVIS_ENABLE_SCRIPTING
    if(!m_fetch_wait.active || m_fetch_wait.fetch.kind != AssistantFetchKind::kScript)
    {
        return;
    }
    const AssistantToolContext context = MakeToolContext();
    OptiqActions               actions(context.data_provider, context.timeline_selection,
                                       context.trace_view);
    if(actions.ScriptProposalState() == ScriptApproval::kPending)
    {
        // Declined rather than cleared, so the editor does not go on to present
        // the unapproved script as the user's own.
        actions.RejectScriptProposal();
    }
    else
    {
        // Already answered. A run the user approved carries on as their own,
        // so the editor must not report it as never run.
        actions.ClearScriptProposal();
    }
#endif
}

// Ends the running turn and keeps the conversation, which Clear does not.
void
AssistantPanel::StopTurn()
{
    if(!Busy())
    {
        return;
    }
    ResetTurn();
    TurnConversation().next_steps.clear();
    AppendLine(Speaker::kStatus, "Stopped before an answer was written.");
}

// Cancels the requests the parked tool started itself, on the provider they
// went to. A wait behind someone else's request leaves that request alone.
void
AssistantPanel::CancelOwnedFetch()
{
    if(!m_fetch_wait.active || !m_fetch_wait.owns_requests ||
       m_fetch_wait.fetch.kind == AssistantFetchKind::kScript)
    {
        return;
    }
    const std::string          project_id = m_fetch_wait.fetch.project_id.empty()
                                                ? m_turn_project_id
                                                : m_fetch_wait.fetch.project_id;
    const AssistantToolContext context    = MakeAssistantToolContext(project_id);
    if(context.data_provider != nullptr)
    {
        for(uint64_t request_id : m_fetch_wait.request_ids)
        {
            context.data_provider->CancelRequest(request_id);
        }
    }
    // The track's pill shares this slot and may by now own the request under
    // the same id, so the cancel must not leave it waiting.
    if(m_fetch_wait.fetch.kind == AssistantFetchKind::kTrackStatistics)
    {
        ReleaseAssistantTrackStatistics(context, m_fetch_wait.fetch.track_id);
    }
}

// Ends the turn, whatever it was doing. One the engine is still working on is
// closed there as stopped, so the model does not go on answering it later.
void
AssistantPanel::ResetTurn()
{
    WithdrawScriptOffer();
    CancelOwnedFetch();
    Conversation& conversation = TurnConversation();
    if(conversation.session != nullptr)
    {
        conversation.session->Cancel();
    }
    ResetAssistantPcRead();
    m_turn_limits = AssistantTurnLimits();
    m_turn_endpoint_url.clear();
    m_turn_model.clear();
    AssistantWipeSecret(m_turn_api_token);
    m_turn_explains_view          = false;
    m_phase                       = Phase::kIdle;
    m_host_tool                   = HostTool();
    m_fetch_retries               = 0;
    m_fetch_wait                  = FetchWait();
    m_turn_activity_scroll_paused = false;
    m_status.clear();
    m_queued_question.clear();
}

void
AssistantPanel::AskEngine(const std::string& question_text)
{
    const AssistantToolContext context = MakeToolContext();
    AssistantQuestion          question;
    question.endpoint_url  = m_turn_endpoint_url;
    question.model         = m_turn_model;
    question.text          = question_text;
    question.explain_view  = m_turn_explains_view;
    question.briefing      = BuildAssistantBriefing(context);
    question.linked_traces = BuildAssistantLinkBlock(context);

    AssistantSession& session = SessionFor(m_turn_project_id);
    const bool        asked   = session.Ask(question, m_turn_api_token);
    AssistantWipeSecret(m_turn_api_token);
    if(!asked)
    {
        ResetTurn();
        AppendLine(Speaker::kStatus, "Ask Optiq could not start on this question.");
        return;
    }
    m_phase = Phase::kEngineWait;
    SetStatus(session.Status());
}

// Preloads an empty summary so the briefing carries real numbers, not zeros.
// False when there is nothing to preload.
//
// A compute trace needs no warmup at all: its kernel list and metric catalogue
// are loaded with the file, so the compute briefing already has real counts to
// report and compute_overview answers without a query.
bool
AssistantPanel::TryStartSummaryWarmup(const std::string& question)
{
    const AssistantToolContext context = MakeToolContext();
    if(context.data_provider == nullptr || context.is_compute || context.is_compare)
    {
        return false;
    }
    if(context.data_provider->GetState() != ProviderState::kReady)
    {
        return false;
    }
    if(AssistantSummaryLoaded(context))
    {
        return false;
    }

    const AssistantToolStartResult started =
        StartAssistantTool(context, "get_summary", "{}");
    if(!started.pending)
    {
        return false;
    }

    m_queued_question = question;
    BeginFetchWait(started, true);
    SetStatus("Loading summary...");
    return true;
}

void
AssistantPanel::SendCurrentInput(bool explain_view)
{
    if(Busy())
    {
        return;
    }

    // The turn belongs to the trace on screen when it is asked, and stays with
    // it whichever tab the user moves to while it runs.
    m_turn_project_id                       = m_view_project_id;
    Conversation&              conversation = TurnConversation();
    const AssistantToolContext context      = MakeToolContext();
    std::string                unavailable;
    if(context.data_provider == nullptr)
    {
        unavailable = "Open a trace before asking Optiq about it.";
    }
#ifndef ROCPROFVIS_ENABLE_AGENTIC_COMPUTE
    else if(context.is_compute)
    {
        unavailable = "This build of Ask Optiq reads system traces, not compute traces.";
    }
#endif
    else if(context.is_compare)
    {
        unavailable =
            "Ask Optiq does not read a side-by-side compare tab, because its tools "
            "would add both runs together. Open the two files on their own and link "
            "them with the Link runs button instead.";
    }
    if(!unavailable.empty())
    {
        AppendLine(Speaker::kStatus, unavailable);
        NotificationManager::GetInstance().Show(unavailable, NotificationLevel::Warning);
        return;
    }

    SettingsManager&         settings = SettingsManager::GetInstance();
    const AssistantProvider* provider = settings.GetActiveAssistantProvider();
    if(provider == nullptr || provider->endpoint_url.empty())
    {
        AppendLine(Speaker::kStatus,
                   "Set the assistant URL from the header pill, or in "
                   "Edit > Preferences > Assistant.");
        NotificationManager::GetInstance().Show(
            "Assistant URL is not set", NotificationLevel::Warning);
        return;
    }
    if(AssistantUrlOrigin(provider->endpoint_url).empty())
    {
        AppendLine(Speaker::kStatus,
                   "Enter a valid HTTP or HTTPS URL in Edit > Preferences > Assistant.");
        NotificationManager::GetInstance().Show(
            "Assistant URL is invalid", NotificationLevel::Warning);
        return;
    }

    // A path that already names an Azure deployment does not need a model name.
    const bool models_listed = !m_model_catalog.Models().empty() &&
                               m_model_catalog.Url() == provider->endpoint_url;
    const std::string model_reason = AssistantBlankModelReason(
        provider->endpoint_url, provider->model, models_listed);
    if(!model_reason.empty())
    {
        AppendLine(Speaker::kStatus, model_reason);
        NotificationManager::GetInstance().Show("Assistant model is not set",
                                                NotificationLevel::Warning);
        return;
    }

    std::string question = conversation.input;
    if(!explain_view && question.empty())
    {
        return;
    }

    // Preferences edits apply live so their preview can redraw, but a question
    // goes to the host, model, and key it was asked with, even when it waits on
    // the summary first. Nothing below returns without starting the turn, so
    // AskEngine or ResetTurn wipes the key copy.
    AssistantProvider endpoint = *provider;
    ApplyAssistantEndpointDefaults(endpoint);
    m_turn_endpoint_url = endpoint.endpoint_url;
    m_turn_model        = endpoint.model;
    settings.GetAssistantToken(endpoint.name, m_turn_api_token);
    // A key pasted into the question would sit in the transcript, and from
    // there go into an export or onto the clipboard.
    AssistantRedactKey(m_turn_api_token, question);

    conversation.next_steps.clear();

    const std::string display =
        explain_view ? (question.empty() ? std::string("Explain this view") : question)
                     : question;
    AppendLine(Speaker::kUser, display);
    conversation.input.clear();

    // The turn state is already clean: every way a turn ends goes through
    // ResetTurn. The limits start afresh regardless.
    m_turn_limits        = AssistantTurnLimits();
    m_turn_explains_view = explain_view;

    if(!TryStartSummaryWarmup(question))
    {
        AskEngine(question);
    }
}

AssistantPanel::ContextLoad
AssistantPanel::MeasureContext()
{
    const auto tokens = [](uint64_t chars) {
        return (static_cast<size_t>(chars) + ASSISTANT_CHARS_PER_TOKEN - 1) /
               ASSISTANT_CHARS_PER_TOKEN;
    };
    // The pill follows the conversation on screen, even while another trace's
    // turn is running.
    const AssistantSession&    session = SessionFor(m_view_project_id);
    const AssistantContextLoad sizes   = session.ContextLoad();
    ContextLoad                load;
    load.history_chars         = static_cast<size_t>(sizes.history);
    load.history_budget_chars  = static_cast<size_t>(sizes.history_limit);
    load.history_tokens        = tokens(sizes.history);
    load.history_budget_tokens = tokens(sizes.history_limit);
    load.overhead_tokens       = tokens(sizes.overhead);
    load.empty                 = sizes.messages == 0;
    load.usage                 = session.Usage();
    return load;
}

void
AssistantPanel::PollEngine()
{
    AssistantSession&        session = SessionFor(m_turn_project_id);
    const AssistantTurnState state   = session.Poll();
    if(state == AssistantTurnState::kAnswered)
    {
        ShowAnswer(session.Answer());
    }
    else if(state == AssistantTurnState::kFailed)
    {
        ShowFailure(session.Error());
    }
    else if(session.WaitingCall(m_host_tool.call))
    {
        m_host_tool.status    = session.Status();
        m_host_tool.settled   = true;
        m_host_tool.skip_rest = false;
        m_fetch_retries       = 0;
        RunHostTool();
    }
    else
    {
        SetStatus(session.Status());
    }
}

void
AssistantPanel::ShowAnswer(const AssistantAnswer& answer)
{
    ResetTurn();
    AppendLine(Speaker::kAssistant, answer.text);
    // Say so, or a write-up that stops short reads as the whole thing.
    if(answer.cut_off)
    {
        AppendLine(Speaker::kStatus,
                   "The answer was cut off at the model's output limit. Ask it to "
                   "continue, or ask something narrower.");
    }
    // Set with the answer, so the buttons and the answer they follow appear in the
    // same frame.
    TurnConversation().next_steps = answer.next_steps;
}

void
AssistantPanel::ShowFailure(const std::string& error)
{
    ResetTurn();
    TurnConversation().next_steps.clear();
    AppendLine(Speaker::kStatus, error);
    NotificationManager::GetInstance().Show(error, NotificationLevel::Error);
}

// Tools run against the turn's own trace, never whichever tab is in front, so
// a tab switch mid-turn cannot mix two traces' numbers.
void
AssistantPanel::RunHostTool()
{
    m_status = m_host_tool.status;
    // A tool kept waiting on a busy shared request re-runs every frame, so only
    // its first run scrolls the transcript down to the status.
    if(m_fetch_retries == 0)
    {
        FollowTranscript(TurnConversation());
    }

    const AssistantToolStartResult started =
        StartAssistantTool(MakeToolCallContext(m_turn_project_id), m_host_tool.call.name,
                           m_host_tool.call.arguments);
    if(!started.status_line.empty())
    {
        m_status = started.status_line;
    }
    if(started.chart)
    {
        // The trace the tool read, which a linked read makes another one.
        AppendChart(started.fetch.project_id.empty() ? m_turn_project_id
                                                     : started.fetch.project_id,
                    started.chart_track_id);
    }
    // Rows to read, a refusal, or an action that missed: the model may want
    // another call once it has seen this reply.
    m_host_tool.settled   = m_host_tool.settled && started.settled;
    m_host_tool.skip_rest = m_host_tool.skip_rest || started.stop_tool_queue;

    if(started.pending)
    {
        BeginFetchWait(started, false);
        return;
    }

    FinishHostTool(started.content);
}

void
AssistantPanel::BeginFetchWait(const AssistantToolStartResult& started, bool warmup)
{
    const std::chrono::steady_clock::time_point started_at =
        m_fetch_retries > 0 && !warmup ? m_fetch_wait.started
                                        : std::chrono::steady_clock::now();
    m_phase                    = Phase::kToolWait;
    m_fetch_wait.active        = true;
    m_fetch_wait.started_fetch = started.started_fetch;
    m_fetch_wait.stats_dropped = false;
    m_fetch_wait.owns_requests = started.owns_requests;
    m_fetch_wait.warmup        = warmup;
    m_fetch_wait.request_ids   = started.request_ids;
    m_fetch_wait.fetch         = started.fetch;
    m_fetch_wait.prefix        = started.content;
    m_fetch_wait.status =
        started.status_line.empty() ? m_host_tool.status : started.status_line;
    m_fetch_wait.started = started_at;
    m_fetch_wait.timeout_seconds =
        warmup ? ASSISTANT_WARMUP_TIMEOUT_SECONDS : started.timeout_seconds;
}

// Hands the tool's output to the engine, which gives it to the model or moves on
// to the next call. Warmup never arrives here: it has no tool call to answer, so
// PollToolFetch takes every exit itself.
void
AssistantPanel::FinishHostTool(const std::string& content)
{
    // kernel_pc_samples re-enters through RunHostTool, never here, so this runs
    // only once its call is over.
    ResetAssistantPcRead();

    SessionFor(m_turn_project_id)
        .Reply(m_host_tool.call.id, content, m_host_tool.settled, m_host_tool.skip_rest);
    m_host_tool     = HostTool();
    m_fetch_wait    = FetchWait();
    m_fetch_retries = 0;
    m_phase         = Phase::kEngineWait;
}

bool
AssistantPanel::AnyFetchPending(const AssistantToolContext& context) const
{
    // A script waits on the user reading it, then on the run they approved.
    // Neither has a request id, so the tool answers for itself.
    if(m_fetch_wait.fetch.kind == AssistantFetchKind::kScript)
    {
        return AssistantScriptFetchPending(context);
    }
    // Nothing was queried yet: this tool is waiting on the trace itself, so the
    // provider's own state is what says whether the wait is over.
    if(m_fetch_wait.fetch.kind == AssistantFetchKind::kTraceLoading)
    {
        return context.data_provider->GetState() != ProviderState::kReady;
    }
    // Refused because the UI was loading a table of the same type. That load is
    // what has to finish: the tool's own request id is idle, and polling it
    // would re-run the tool every frame.
    if(m_fetch_wait.fetch.waits_for_ui_table &&
       context.data_provider->IsTableRequestPending(m_fetch_wait.fetch.ui_table_type))
    {
        return true;
    }
    for(uint64_t request_id : m_fetch_wait.request_ids)
    {
        if(context.data_provider->IsRequestPending(request_id))
        {
            return true;
        }
    }
    return false;
}

void
AssistantPanel::PollToolFetch()
{
    if(m_phase != Phase::kToolWait || !m_fetch_wait.active)
    {
        return;
    }

    RenderScheduler::GetInstance().RequestRender();

    // The provider the requests went to: a linked trace's when the tool read
    // one, the turn's own otherwise. Request ids repeat in every provider, so
    // polling any other would report someone else's query as this one's.
    const std::string          fetch_project_id = m_fetch_wait.fetch.project_id.empty()
                                                      ? m_turn_project_id
                                                      : m_fetch_wait.fetch.project_id;
    const AssistantToolContext context = MakeToolCallContext(fetch_project_id);
    if(context.data_provider == nullptr)
    {
        // Warmup has no tool call to answer: the question was never asked.
        if(m_fetch_wait.warmup)
        {
            ResetTurn();
            AppendLine(Speaker::kStatus,
                       "The trace closed before the summary finished loading.");
            return;
        }
        FinishHostTool(fetch_project_id == m_turn_project_id
                           ? "The trace closed while a tool was running."
                           : "The linked trace closed before its data arrived, so "
                             "nothing was read from it.");
        return;
    }

    // Approved late in the reading time, a run would be reported unfinished
    // moments after it started.
    if(m_fetch_wait.fetch.kind == AssistantFetchKind::kScript &&
       !m_fetch_wait.script_running && AssistantScriptRunning(context))
    {
        m_fetch_wait.script_running = true;
        m_fetch_wait.started        = std::chrono::steady_clock::now();
        m_fetch_wait.status         = m_host_tool.status;
        m_status                    = m_fetch_wait.status;
    }

    const std::chrono::seconds elapsed = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now() - m_fetch_wait.started);
    const int64_t deadline = m_fetch_wait.timeout_seconds > 0
                                 ? static_cast<int64_t>(m_fetch_wait.timeout_seconds)
                                 : ASSISTANT_FETCH_TIMEOUT_SECONDS;
    const bool pending   = AnyFetchPending(context);
    const bool timed_out = elapsed.count() >= deadline;

    // A range change voids a statistics read in flight, and a drawn track's
    // pill then replaces it under the same request id. Noted while it shows,
    // or the pill's numbers land as this tool's.
    if(m_fetch_wait.fetch.kind == AssistantFetchKind::kTrackStatistics &&
       AssistantTrackStatisticsDropped(context, m_fetch_wait.fetch.track_id, pending))
    {
        m_fetch_wait.stats_dropped = true;
    }

    if(pending && !timed_out)
    {
        // Say how long, so a slow query reads as working rather than frozen.
        // Assigned directly: every frame, SetStatus would pin the transcript
        // to the bottom for the whole wait.
        if(elapsed.count() >= ASSISTANT_SLOW_FETCH_NOTICE_SECONDS)
        {
            m_status =
                m_fetch_wait.status + " (" + std::to_string(elapsed.count()) + "s)";
        }
        return;
    }

    // The warmup has no tool call to answer, so the queued question goes out
    // whether it landed or timed out.
    if(m_fetch_wait.warmup)
    {
        m_fetch_wait               = FetchWait();
        const std::string question = std::move(m_queued_question);
        m_queued_question.clear();
        AskEngine(question);
        return;
    }

    // The summary request this wait was parked on finished without writing one.
    // Reporting it here stops compare_traces from requesting that same summary
    // again on the re-entry that follows a completed wait.
    if(m_fetch_wait.summary_settled && !m_fetch_wait.summary_succeeded &&
       (m_fetch_wait.fetch.kind == AssistantFetchKind::kSummary ||
        m_fetch_wait.fetch.kind == AssistantFetchKind::kCompareTraces))
    {
        const std::string name =
            context.trace_name.empty() ? std::string("this trace") : context.trace_name;
        if(m_fetch_wait.fetch.kind == AssistantFetchKind::kCompareTraces)
        {
            FinishHostTool(
                "The summary of " + name +
                " failed to load, so the runs cannot be compared. Call get_summary on "
                "that trace to retry, or use top_events on each trace instead.");
        }
        else
        {
            FinishHostTool("The summary of " + name +
                           " failed to load. Use top_events or track_events instead.");
        }
        return;
    }

    // The trace never finished opening. Say that rather than naming the tool,
    // which did not get as far as running.
    if(pending && m_fetch_wait.fetch.kind == AssistantFetchKind::kTraceLoading)
    {
        FinishHostTool("The trace is still loading after a long wait, so "
                       "nothing could be read. Tell the user the trace is "
                       "still opening rather than answering without it.");
        return;
    }

    // A script is answered by its own tool even when the wait runs out: only
    // that side knows whether the user never replied or the run was abandoned,
    // and it has an outstanding offer to clear either way.
    if(pending && m_fetch_wait.fetch.kind != AssistantFetchKind::kScript)
    {
        // Left to run, a table or metric query keeps the assistant's slot from
        // the narrower read tried next, and late statistics land as the pill's.
        const AssistantFetchKind kind    = m_fetch_wait.fetch.kind;
        const bool               metrics = kind == AssistantFetchKind::kComputeMetrics;
        const bool               stats   = kind == AssistantFetchKind::kTrackStatistics;
        if(m_fetch_wait.owns_requests &&
           (metrics || stats || kind == AssistantFetchKind::kTopEvents ||
            kind == AssistantFetchKind::kEventInstances ||
            kind == AssistantFetchKind::kDataTable))
        {
            CancelOwnedFetch();
            const char* advice = "Narrow the window, the tracks or the filters and call "
                                 "it again.";
            if(metrics)
            {
                advice = "Read less at once: one table with get_metrics, for one kernel.";
            }
            else if(stats)
            {
                advice = "Narrow the window and call it again.";
            }
            FinishHostTool(m_fetch_wait.prefix + "Timed out waiting for " +
                           m_host_tool.call.name + ", so its query was cancelled. " +
                           advice);
            return;
        }
        FinishHostTool("Timed out waiting for " + m_host_tool.call.name + ".");
        return;
    }

    // The trace is ready now, so run the tool that was parked before it could
    // query anything. The clock starts again for the query: retries are zeroed
    // so BeginFetchWait stamps a fresh deadline, because waiting out a long
    // load must not leave the query it was blocking with no time to run.
    if(m_fetch_wait.fetch.kind == AssistantFetchKind::kTraceLoading)
    {
        m_fetch_retries     = 0;
        m_fetch_wait        = FetchWait();
        RunHostTool();
        return;
    }

    // Each side of a comparison loads its own summary. A finished one is a new
    // wait, not another try of the same one, so the clock starts again for
    // whichever side comes next. Keeping the original deadline would leave a
    // slow baseline's target almost no time, and a summary that landed as the
    // deadline passed would be reported as still busy.
    if(m_fetch_wait.fetch.kind == AssistantFetchKind::kCompareTraces)
    {
        m_fetch_retries = 0;
        m_fetch_wait    = FetchWait();
        RunHostTool();
        return;
    }

    // The rows that landed answer someone else's query, so never format them as
    // this tool's result. Re-run until we issue our own query, bounded by the
    // original wait deadline even though BeginFetchWait runs again.
    const bool not_our_rows = !m_fetch_wait.started_fetch &&
                              m_fetch_wait.fetch.kind != AssistantFetchKind::kSummary;
    if(not_our_rows && timed_out)
    {
        // kernel_pc_samples parks every layer this way, its own reads included,
        // so here the slot was not busy: a layer landed, but past the deadline.
        if(m_fetch_wait.fetch.kind == AssistantFetchKind::kPcSampling)
        {
            FinishHostTool("kernel_pc_samples ran out of time reading the PC "
                           "samples. The layers it did read are kept, so calling "
                           "it again carries on from there.");
            return;
        }
        FinishHostTool("Timed out waiting to run " + m_host_tool.call.name +
                       " because its shared data request remained busy.");
        return;
    }

    // Our own rows are asked for again, inside the same deadline, when the UI
    // dropped them in flight or the sort column came from a stale header.
    const bool dropped = m_fetch_wait.stats_dropped ||
                         AssistantEventDetailsDropped(context, m_fetch_wait.fetch);
    if(not_our_rows ||
       (!timed_out && ((dropped && m_fetch_retries < ASSISTANT_MAX_DROPPED_RERUNS) ||
                       AssistantFetchNeedsRerun(context, m_fetch_wait.fetch))))
    {
        ++m_fetch_retries;
        m_fetch_wait.active = false;
        RunHostTool();
        return;
    }

    // Out of re-runs or time. Anything the slot holds now is a pill's, for its
    // own window.
    if(m_fetch_wait.stats_dropped)
    {
        FinishHostTool(m_fetch_wait.prefix +
                       "The track statistics were dropped before they could be "
                       "read: the selection or view changed while the query ran, "
                       "or it failed. Call track_statistics again.");
        return;
    }

    std::string body = FinishAssistantFetch(context, m_fetch_wait.fetch);
    if(!m_fetch_wait.prefix.empty())
    {
        body = m_fetch_wait.prefix + body;
    }
    FinishHostTool(body);
}

// Follows the turn once a frame: the engine, or the fetch a tool it asked for is
// waiting on. Tools run only from here, never Render(), so they cannot reorder
// panels halfway through the frame that draws them.
void
AssistantPanel::Update()
{
    // A closed dock is not drawn, so finish the edit and allow discovery to
    // retry here instead of waiting for RenderDocked().
    if(!m_visible)
    {
        RefreshModelCatalog();
        if(m_model_editor_open)
        {
            CommitModelDraft();
            m_model_editor_open = false;
        }
    }
    // The app draws only on demand, so keep frames coming until the list lands.
    if(m_model_catalog.Poll())
    {
        RenderScheduler::GetInstance().RequestRender();
    }
    if(m_phase == Phase::kToolWait)
    {
        PollToolFetch();
    }
    else if(m_phase == Phase::kEngineWait)
    {
        RenderScheduler::GetInstance().RequestRender();
        PollEngine();
    }
}

}  // namespace View
}  // namespace RocProfVis
