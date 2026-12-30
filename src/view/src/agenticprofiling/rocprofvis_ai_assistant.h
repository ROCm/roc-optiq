// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_ai_engine.h"
#include "rocprofvis_ai_tools.h"
#include "rocprofvis_event_manager.h"
#include "rocprofvis_widget.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace RocProfVis
{
namespace View
{

class MarkdownView;

enum class Colors;

/*
 * The Ask Optiq dock. The conversation with the model and the turn that answers
 * a question run in the controller, behind AssistantSession. The panel asks,
 * draws what came of it, and runs the tools the engine asks for in between.
 */
class AssistantPanel : public RocWidget
{
public:
    static AssistantPanel* GetInstance();
    static void            DestroyInstance();

    void  ToggleVisible();
    bool* VisiblePtr();

    // Width the docked panel wants, including its splitter. Zero when closed, so
    // AppWindow can lay out the main view against it.
    float DockedWidth() const;

    // Follows the turn. The only place tools run, so a tool can never reorder
    // panels in the middle of the frame that draws them.
    void Update() override;

    // Renders as a docked column, called by AppWindow inside the main window.
    // Render() is kept for the RocWidget contract and forwards here.
    void RenderDocked();
    void Render() override;

    // Toolbar control for the system trace toolbar.
    static void RenderToolbarButton();

    // Ask for models again the next time we render the saved endpoint.
    void RefreshModelCatalog();

private:
    friend struct AssistantPanelTestPeer;

    enum class Speaker
    {
        kUser,
        kAssistant,
        kStatus,
        // Drawn from live model data rather than a stored snapshot.
        kChart
    };

    enum class Phase
    {
        kIdle,
        // The engine is working on the turn.
        kEngineWait,
        // A read is in flight: for the tool the engine asked for, or for the
        // summary a question waits on before it is asked.
        kToolWait
    };

    struct ChatLine
    {
        Speaker     speaker;
        std::string text;
        uint64_t    track_id    = 0;      // kChart only
        bool        show_source = false;  // reply drawn with its markers
        // kChart only: the trace the chart draws, which a read of a linked
        // trace makes different from the conversation's own.
        std::string project_id;
        // kChart only: the strip as last cut. The minimap is built once per
        // load, so it is cut again only for another bin count or a closed tab.
        size_t                            chart_bin_count = 0;
        std::vector<double>               chart_bins;
        std::vector<AssistantActivityRow> chart_rows;
    };

    /*
     * One trace's chat. Each open trace keeps its own, so nothing said about
     * one is ever sent with a question about another, and switching tabs swaps
     * which one is shown instead of mixing them.
     */
    struct Conversation
    {
        std::vector<ChatLine> lines;
        // Parallel to lines. Text rows create one; charts do not. Cleared with
        // the transcript so a new conversation does not keep an old highlight.
        std::vector<std::unique_ptr<MarkdownView>> message_views;
        // The same conversation as the model has it. Null until it is needed.
        std::unique_ptr<AssistantSession> session;
        // Clickable follow-ups the model offered, set with the answer they
        // follow. Cleared on a new turn.
        std::vector<std::string> next_steps;
        std::string              input;
        // Where the transcript is headed when it is next drawn: the bottom, for
        // activity that is not an answer, or the first line of an answer. Kept
        // here because a turn can write to a trace that is not on screen.
        bool scroll_to_bottom = false;
        bool scroll_to_answer = false;
        // Frames still to spend pinning the transcript. ImGui applies a scroll
        // request on the next frame, and a new message's height is not final until
        // then, so the pin has to outlast the frame that asked for it.
        uint32_t scroll_settle_frames = 0;
        size_t   scroll_target_line   = 0;
    };

    // The tool call the engine is waiting on, and what its reply will say.
    struct HostTool
    {
        AssistantHostCall call;
        // The engine's line for the tool, shown when it has none of its own.
        std::string status;
        // Cleared by any run of the tool that left something to react to.
        bool settled   = true;
        bool skip_rest = false;
    };

    // One tool parked until the fetches behind it land.
    struct FetchWait
    {
        bool active = false;
        // False when the tool piggybacked on a fetch already in flight: the rows
        // that land answer someone else's query, so the tool must run again.
        bool started_fetch = false;
        // A track_statistics read that was voided while it waited, so the
        // numbers in the shared slot are not this tool's.
        bool stats_dropped = false;
        // This turn started the request ids, so it may cancel them when it
        // ends, or when a read that holds a slot outlives its deadline.
        bool owns_requests = false;
        // The summary preload, which has no tool call to answer and asks the
        // queued question instead.
        bool                  warmup = false;
        std::vector<uint64_t> request_ids;
        AssistantFetchState   fetch;
        std::string           prefix;
        // What the slow-wait counter is appended to: the tool's own status
        // line when it gave one.
        std::string           status;
        std::chrono::steady_clock::time_point started;
        // Zero takes the default fetch deadline. A tool waiting on the user
        // rather than on a query sets its own, much longer.
        uint32_t timeout_seconds = 0;
        // Set from SummaryEvent while parked on a summary. A failure stops this
        // wait instead of asking the provider for the same summary again.
        bool summary_settled   = false;
        bool summary_succeeded = false;
        // The user pressed Run on the script this waits on, which restarted
        // the clock: reading it and running it are two waits.
        bool script_running = false;
    };

    // ModelNameWidth()'s last measurement, with the list revision, face, and
    // size it was measured for.
    struct ModelWidthCache
    {
        uint64_t revision  = 0;
        ImFont*  font      = nullptr;
        float    font_size = 0.0f;
        float    width     = 0.0f;
    };

    AssistantPanel();
    ~AssistantPanel() override;

    // Created on first use, so a trace that is never asked about holds nothing.
    Conversation& ConversationFor(const std::string& project_id);
    // The conversation the turn writes to, and the one on screen.
    Conversation& TurnConversation();
    Conversation& ViewConversation();
    // The engine's side of an open trace's conversation, made on first use.
    AssistantSession& SessionFor(const std::string& project_id);
    void HandleTabClosed(const std::string& project_id);
    // A summary finished on some trace. Recorded only when this turn is parked
    // on that trace's summary, whoever started the request.
    void HandleSummaryEvent(const SummaryEvent& event);

    void AppendLine(Speaker speaker, const std::string& text);
    // Pins a transcript to its newest activity, for long enough that the view
    // actually moves. One frame never does.
    void FollowTranscript(Conversation& conversation);
    // Cancels the visible scroll target and pauses activity follow for its turn.
    void CancelTranscriptScroll(Conversation& conversation);
    // Puts the first line of a complete assistant answer at the top instead of
    // skipping the reader to its conclusion.
    void ShowAnswerStart(Conversation& conversation, size_t line_index);
    void        AppendChart(const std::string& project_id, uint64_t track_id);
    void        RenderActivityChart(const std::string& project_id, ChatLine& line);
    void        RenderHeaderCard();
    void        RenderLinkMenu();
    // The model, context, and token-usage pill under the title.
    void        RenderContextChip(const std::string& model, const std::string& endpoint);
    void        RenderSetupChip();
    // The model editor under the pill: a text name, the endpoint's list when
    // it has one, and the way to the URL and key. A pick, a finished edit, or
    // closing the editor saves the name.
    void        RenderModelMenu(const ImVec2& anchor, const std::string& endpoint);
    // Writes the editor's text into the saved model, trimmed. An empty name
    // clears it. Unchanged text is not written again.
    void        CommitModelDraft();
    // The widest listed name, measured again when the list or font changes.
    float       ModelNameWidth();
    void        RenderTranscript();
    void        RenderMessageCard(Conversation& conversation, size_t index,
                                  ChatLine& line);
    void        RenderSelectableMessage(Conversation& conversation, size_t index,
                                        const std::string& text, Colors text_color);
    MarkdownView* MessageView(Conversation& conversation, size_t index);
    // Selectable, and plain unless this is a reply left in its formatted view.
    uint32_t MessageFlags(const ChatLine& line) const;
    void     RenderComposer();
    // Explain this view on an empty chat, or the model's offered follow-ups
    // after a turn.
    void RenderSuggestedActions();
    void RenderSplitter();
    // The panel width drawn: the dragged width, within what the window can spare.
    float DockWidth() const;
    // Transient progress text, kept outside the transcript so it disappears
    // with the spinner when the turn ends.
    void SetStatus(const std::string& text);
    // Serializes a transcript to a Markdown string, shared by copy and export.
    std::string BuildTranscriptText(const Conversation& conversation,
                                    const std::string&  trace_name) const;
    void        CopyTranscript();
    void        ExportTranscript();
    void        ClearConversation();
    void SendCurrentInput(bool explain_view);
    void ResetTurn();
    // The Stop button: ends the running turn and keeps the conversation.
    void StopTurn();
    // Declines a script still waiting on Run or Reject for a turn that is over,
    // and lets go of one the user already answered.
    void WithdrawScriptOffer();
    // Cancels the requests the parked tool started itself.
    void CancelOwnedFetch();
    // Hands the question to the engine, with what the trace holds right now.
    void AskEngine(const std::string& question);
    // Runs the tool the engine is waiting on, or shows how the turn ended.
    void PollEngine();
    void ShowAnswer(const AssistantAnswer& answer);
    void ShowFailure(const std::string& error);
    void PollToolFetch();
    void RunHostTool();
    void BeginFetchWait(const AssistantToolStartResult& started, bool warmup);
    void FinishHostTool(const std::string& content);
    bool TryStartSummaryWarmup(const std::string& question);
    bool AnyFetchPending(const AssistantToolContext& context) const;
    // What the tools may touch on the trace the turn is pinned to.
    AssistantToolContext MakeToolContext() const;
    // The context a tool call runs under: the trace's, with the turn's limits.
    AssistantToolContext MakeToolCallContext(const std::string& project_id);
    std::string          CurrentProjectId() const;
    bool                 Busy() const;

    // The conversation on screen against the size it is held to, plus the
    // standing prompt and tool schema that ride along with every request. The
    // pill draws the first against its budget and reports the overhead apart, so
    // an empty chat reads as empty. Tokens are characters over four.
    struct ContextLoad
    {
        size_t         history_chars         = 0;
        size_t         history_budget_chars  = 0;
        size_t         history_tokens        = 0;
        size_t         history_budget_tokens = 0;
        size_t         overhead_tokens       = 0;
        bool           empty                 = true;
        AssistantUsage usage;
    };
    ContextLoad MeasureContext();
#ifdef ROCPROFVIS_DEVELOPER_MODE
    // Hover card for the context pill. Release builds do not show it.
    void RenderContextTooltip(const ContextLoad& load, float fill,
                              const std::string& model,
                              const std::string& endpoint) const;
#endif

    static AssistantPanel* s_instance;

    bool  m_visible;
    float m_dock_width;
    Phase m_phase;

    std::string m_status;
    // Measured height of the composer block, so the transcript reserves exactly
    // the right amount instead of guessing and overflowing.
    float m_composer_height;

    // Every open trace's conversation, keyed by Project::GetID(). Held by
    // pointer so a Conversation& stays valid when another trace's is added.
    std::unordered_map<std::string, std::unique_ptr<Conversation>> m_conversations;
    // The trace whose conversation is on screen. Read while drawing, after the
    // tab bar has applied a switch: during Update() the active tab can still be
    // the one the user just left.
    std::string m_view_project_id;

    std::string m_queued_question;
    HostTool    m_host_tool;
    // Keeps contention retries on the first wait's timeout deadline.
    uint32_t m_fetch_retries;
    // The trace the turn belongs to. Its tools read this trace and its replies
    // go to this trace's conversation, whichever tab is in front while it runs.
    // Moves only when a question is asked.
    std::string m_turn_project_id;
    // Manual scrolling on the turn's own transcript pauses activity follow
    // until the turn ends, even if the user switches traces in the meantime.
    bool m_turn_activity_scroll_paused = false;
    // The endpoint, model, and key the question goes out with. Preferences may
    // change while it waits on the summary, so they are taken when it is asked.
    // The engine keeps its own from then on, and the key is wiped here.
    std::string m_turn_endpoint_url;
    std::string m_turn_model;
    std::string m_turn_api_token;
    bool        m_turn_explains_view;
    // What this turn's tools have used up, handed to them with each call.
    AssistantTurnLimits m_turn_limits;
    FetchWait           m_fetch_wait;

    EventManager::SubscriptionToken m_tab_closed_token;
    EventManager::SubscriptionToken m_summary_event_token;

    AssistantModelCatalog m_model_catalog;
    // The name being typed in the header's model editor. Saved when the edit
    // finishes, so a half-typed name is not what the next request sends.
    std::string m_model_draft;
    // Set while the editor is drawn, so the frame after it closes can save
    // what was typed.
    bool m_model_editor_open = false;
    // Set once the open panel has asked for the saved endpoint's models.
    // Cleared when the panel closes or the saved endpoint or key changes.
    bool            m_models_requested;
    ModelWidthCache m_model_width_cache;
};

}  // namespace View
}  // namespace RocProfVis
