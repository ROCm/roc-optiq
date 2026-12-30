// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_controller_assistant_session.h"

#include "json.h"
#include "spdlog/spdlog.h"

#include "rocprofvis_controller_assistant_client.h"
#include "rocprofvis_controller_assistant_prompts.h"
#include "rocprofvis_core_string_utils.h"

#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

namespace RocProfVis
{
namespace Controller
{

namespace
{

// Covers a whole self-directed investigation, not a single lookup.
constexpr uint32_t ASSISTANT_MAX_TOOL_ROUNDS = 20;
// How much of the conversation travels upstream. Every round re-sends all of
// it, so this bounds what a long session costs per round instead of letting the
// bill grow with the square of its length. Comfortably more than one full tool
// budget, so a single turn is never cut short by it.
constexpr size_t ASSISTANT_MAX_CONVERSATION_MESSAGES = 60;
// The same bill measured the way it is actually charged. A message count
// cannot bound one investigation: that is a single question followed by round
// after round of tool replies, so it never reaches a second user message to cut
// on, and one reply alone can be tens of thousands of characters.
constexpr size_t ASSISTANT_MAX_CONVERSATION_CHARS = 120000;
// Tool replies newer than this are never compacted, however long the history
// has run. These are the rows the answer is about to be written from.
constexpr size_t ASSISTANT_RECENT_TOOL_REPLIES = 8;
// Replies this small are spared until the large ones are gone: they save
// little, and are the overview and summary every later claim leans on.
constexpr size_t ASSISTANT_COMPACT_SMALL_CHARS = 4000;

constexpr size_t ASSISTANT_MAX_NEXT_STEPS      = 3;
constexpr size_t ASSISTANT_MAX_NEXT_STEP_CHARS = 80;
// Longest JSON array a tool argument may be. The entries past a tool's own cap
// are ignored anyway, so refusing outright is both cheaper and more honest than
// silently reading the first few of a million.
constexpr size_t ASSISTANT_MAX_ARRAY_ENTRIES = 256;

constexpr const char* ASSISTANT_ROLE_USER      = "user";
constexpr const char* ASSISTANT_ROLE_ASSISTANT = "assistant";
constexpr const char* ASSISTANT_ROLE_TOOL      = "tool";
constexpr const char* ASSISTANT_THINKING       = "Thinking...";

// Stands in for a tool reply dropped from the history. Says plainly that the
// rows can be had again, so a model that still needs them asks rather than
// invents.
constexpr const char* ASSISTANT_COMPACTED_TOOL_REPLY =
    "(earlier result omitted to save room - call this tool again if you still "
    "need these rows)";
// Answers a queued call that never ran because switch_tab, earlier in the same
// round, moved the user to another trace.
constexpr const char* ASSISTANT_SKIPPED_TOOL_REPLY =
    "Not run because switch_tab moved the user to another trace. This "
    "conversation stays with its original trace.";
// Answers the call in flight, and those queued behind it, when the user stops
// the turn. The endpoint rejects a history in which a call has no reply.
constexpr const char* ASSISTANT_STOPPED_TOOL_REPLY =
    "Not finished: the user stopped this turn.";
// Closes a stopped turn in the history, so the next question is not read as a
// follow-up to one the user gave up on.
constexpr const char* ASSISTANT_STOPPED_REPLY =
    "(The user stopped this turn before an answer was written.)";

}  // namespace

// A turn in progress. Everything in it is guarded by the session's mutex. It
// belongs to the session only while session.turn points at it: a cancelled turn
// is dropped there, and its thread finds out when it next takes the lock.
struct assistant_turn_t
{
    AssistantQuestion             question;
    AssistantSession::EndCallback on_end;
    std::string                   status;

    // The request on the wire, for Cancel() to close.
    std::shared_ptr<AssistantChatCall> call;

    // The round being run, and the call in it that is next.
    std::vector<AssistantToolCall> calls;
    size_t                         next_call = 0;
    uint32_t                       round     = 0;
    // Set for the write-up round, which goes out without tools so the model
    // writes up what it gathered. A spent tool budget forces the same round.
    bool write_up = false;
    // Whether the round offered next steps, and whether everything else in it
    // was an action carried out as asked. Both true: the write-up comes next.
    bool offered_steps = false;
    bool settled       = false;
    // Held back until the answer is written, so the two appear together.
    std::vector<std::string> next_steps;

    AssistantHostCall  host_call;
    AssistantHostReply host_reply;
    bool               host_replied = false;
};

// Shared by the session and the threads of its turns, which can outlive it.
struct assistant_session_state_t
{
    // Fixed when the session is made, so they are read without the lock.
    AssistantToolSet tools;
    std::string      system_prompt;
    jt::Json         tool_schema;
    size_t           tool_schema_chars = 0;

    mutable std::mutex mutex;
    // A host reply arrived, or the turn waiting for one was cancelled.
    std::condition_variable wake;

    std::vector<AssistantMessage> messages;
    // Whether messages already carry the trace's briefing.
    bool briefed = false;
    // The linked-trace block the model was last given, so a change is announced
    // on the next turn instead of leaving it an outdated list.
    std::string    links_announced;
    AssistantUsage usage;

    std::shared_ptr<assistant_turn_t> turn;
    uint64_t                          last_host_call_id = 0;

    std::string              answer;
    bool                     answer_cut_off = false;
    std::vector<std::string> next_steps;
    std::string              error;
};

namespace
{

typedef std::shared_ptr<assistant_session_state_t> state_ptr_t;
typedef std::shared_ptr<assistant_turn_t>          turn_ptr_t;

/*
 * The threads turns run on, and the ones that close a cancelled turn's
 * connection. None of them can be a JobSystem job: a turn would hold a worker
 * for minutes, and closing a connection waits out a connect in progress.
 *
 * A finished thread is joined when the next one starts, or by StopAll().
 */
class AssistantThreads
{
public:
    static AssistantThreads& Get()
    {
        static AssistantThreads instance;
        return instance;
    }

    // stop makes body return early, and is called only by StopAll(). False when
    // no thread could be started.
    bool Run(const std::function<void()>& body, const std::function<void()>& stop)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        JoinFinished();
        thread_entry_t entry;
        entry.finished = std::make_shared<std::atomic<bool>>(false);
        entry.stop     = stop;
        bool started   = true;
        try
        {
            entry.thread = std::thread([body, finished = entry.finished]() {
                body();
                *finished = true;
            });
        } catch(const std::exception& e)
        {
            spdlog::error("Could not start an assistant thread: {}", e.what());
            started = false;
        }
        if(started)
        {
            m_entries.push_back(std::move(entry));
        }
        return started;
    }

    // Stopping a turn can start a thread of its own, hence the loop.
    void StopAll()
    {
        std::vector<thread_entry_t> entries = TakeAll();
        while(!entries.empty())
        {
            for(const thread_entry_t& entry : entries)
            {
                if(entry.stop)
                {
                    entry.stop();
                }
            }
            for(thread_entry_t& entry : entries)
            {
                entry.thread.join();
            }
            entries = TakeAll();
        }
    }

private:
    struct thread_entry_t
    {
        std::thread                        thread;
        std::shared_ptr<std::atomic<bool>> finished;
        std::function<void()>              stop;
    };

    // Made first, the log outlives the threads that write to it.
    AssistantThreads() { (void) spdlog::default_logger(); }
    ~AssistantThreads() { StopAll(); }

    std::vector<thread_entry_t> TakeAll()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<thread_entry_t> entries;
        entries.swap(m_entries);
        return entries;
    }

    void JoinFinished()
    {
        for(std::vector<thread_entry_t>::iterator it = m_entries.begin();
            it != m_entries.end();)
        {
            if(*it->finished)
            {
                it->thread.join();
                it = m_entries.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    std::mutex                  m_mutex;
    std::vector<thread_entry_t> m_entries;
};

// What one message costs to send, near enough to budget with.
size_t
MessageChars(const AssistantMessage& message)
{
    size_t chars = message.role.size() + message.name.size() + message.content.size();
    for(const AssistantToolCall& call : message.tool_calls)
    {
        chars += call.name.size() + call.arguments.size();
    }
    return chars;
}

size_t
HistoryChars(const std::vector<AssistantMessage>& messages)
{
    size_t total = 0;
    for(const AssistantMessage& message : messages)
    {
        total += MessageChars(message);
    }
    return total;
}

void
AppendMessage(assistant_session_state_t& state, const char* role,
              const std::string& content)
{
    AssistantMessage message;
    message.role    = role;
    message.content = content;
    state.messages.push_back(message);
}

void
ForgetHistory(assistant_session_state_t& state)
{
    state.messages.clear();
    state.briefed = false;
    state.links_announced.clear();
}

// The question as the model reads it.
//
// The briefing is what the trace holds and what is selected in it. Repeating it
// on every follow-up costs its length once per turn for the rest of the session,
// and puts several copies in context that disagree about the selection - the
// model then has to guess which is current. A conversation only ever covers one
// trace, so it is sent once, and again only after the history was cleared.
//
// Links can change between turns, so the current set goes out with the first
// message and with any message after a change. It travels in the user message
// rather than the system prompt, which has to stay identical from round to round
// for the endpoint's prompt cache to hold.
std::string
UserPrompt(assistant_session_state_t& state, const AssistantQuestion& question)
{
    const bool         with_briefing = state.messages.empty() || !state.briefed;
    std::ostringstream out;
    if(with_briefing)
    {
        out << "Briefing for the current Optiq view:\n";
        out << question.briefing;
        out << "\n";
        state.briefed = true;
    }

    if(with_briefing || question.linked_traces != state.links_announced)
    {
        if(!question.linked_traces.empty())
        {
            out << question.linked_traces << "\n";
        }
        else if(!with_briefing)
        {
            out << "linked_traces: none. The links listed earlier were removed.\n";
        }
        state.links_announced = question.linked_traces;
    }

    if(!question.text.empty())
    {
        out << "User question:\n" << question.text << "\n";
    }
    else if(state.tools.is_compute)
    {
        // Names the free tools, so an overview never spends a metric query the
        // user did not ask for. kernel_roofline follows compute_overview
        // because, with several kernels, it needs the id that call hands back.
        out << "Explain this view. Call compute_overview, then kernel_roofline with "
               "the kernel_id of the kernel that owns the most time, so the "
               "explanation uses real kernel names and numbers. Stay on the tools "
               "that need no query, and offer the deeper dives as next steps.\n";
    }
    else
    {
        out << "Explain this view. Call trace_overview and get_summary so the "
               "explanation uses real kernel names and numbers, keep it to the "
               "overview pass, and offer the deeper dives as next steps.\n";
    }
    return out.str();
}

/*
 * Bounds what the conversation costs to re-send, in two passes.
 *
 * Every round re-sends the whole conversation, so an investigation that runs
 * for many tool rounds pays for its own history again each time.
 *
 * Whole earlier exchanges go first, which is the cheapest thing to lose. Those
 * cuts land only on a user message: an assistant message carrying tool_calls
 * and the tool replies answering it have to travel together, and an orphan of
 * either kind is rejected by the endpoint. They also stop at the start of the
 * live turn, whose replies are the evidence the answer is about to be written
 * from. If no safe cut exists the history is left alone - growing is better
 * than sending something malformed, or something gutted.
 *
 * That pass alone cannot bound one investigation, which is a single question
 * followed by round after round of tool replies and so never reaches a second
 * user message to cut on. The second pass shrinks the oldest tool replies in
 * place instead: the rounds that followed have already read those numbers, and
 * keeping the message keeps its tool_call_id paired with the call that asked
 * for it, which is what dropping it outright would break.
 */
void
TrimHistory(assistant_session_state_t& state, const assistant_turn_t& turn)
{
    std::vector<AssistantMessage>& history = state.messages;
    if(history.size() > ASSISTANT_MAX_CONVERSATION_MESSAGES)
    {
        // Where the live investigation begins. Everything from here on is what
        // the answer is about to be written from, so the drop pass may not
        // reach into it however long it has run - only whole earlier exchanges
        // are cheap enough to lose.
        //
        // Finding it means the last user message, except on the final round:
        // BeginWriteUp appends a "write it up now" nudge in the user role, and
        // that nudge is the only later user message a single investigation ever
        // produces. Cutting to it dropped the question and every tool reply, and
        // asked the model to write up numbers that were no longer there - which
        // it rightly refused to do.
        size_t       turn_start = 0;
        size_t       user_seen  = 0;
        const size_t wanted     = turn.write_up ? 2 : 1;
        for(size_t i = history.size(); i-- > 0;)
        {
            if(history[i].role == ASSISTANT_ROLE_USER && ++user_seen == wanted)
            {
                turn_start = i;
                break;
            }
        }

        size_t drop = history.size() - ASSISTANT_MAX_CONVERSATION_MESSAGES;
        while(drop < turn_start && history[drop].role != ASSISTANT_ROLE_USER)
        {
            ++drop;
        }
        if(drop > 0 && drop < turn_start)
        {
            spdlog::info("Assistant history trimmed: dropping {} of {} messages", drop,
                         history.size());
            history.erase(history.begin(),
                          history.begin() + static_cast<ptrdiff_t>(drop));

            // The first user message carried the trace briefing and links. Prepend
            // a compact refresh onto the retained user message rather than adding
            // back-to-back user messages that re-trigger a 1-message drop next round.
            std::string refresh = "Refreshed context for the retained conversation:\n" +
                                  turn.question.briefing;
            if(!turn.question.linked_traces.empty())
            {
                refresh += "\n" + turn.question.linked_traces;
            }
            AssistantRedactKey(turn.question.api_key, refresh);
            history.front().content = refresh + "\n\n" + history.front().content;
            state.briefed           = true;
            state.links_announced   = turn.question.linked_traces;
        }
    }

    size_t total = HistoryChars(history);
    if(total <= ASSISTANT_MAX_CONVERSATION_CHARS)
    {
        return;
    }

    // Walk back over the newest replies to find where the protected tail
    // starts, so compaction can then run oldest-first.
    size_t protected_from = history.size();
    size_t recent         = 0;
    while(protected_from > 0 && recent < ASSISTANT_RECENT_TOOL_REPLIES)
    {
        --protected_from;
        if(history[protected_from].role == ASSISTANT_ROLE_TOOL)
        {
            ++recent;
        }
    }

    const std::string note      = ASSISTANT_COMPACTED_TOOL_REPLY;
    size_t            compacted = 0;
    // Large replies first, then every reply the note is shorter than.
    const size_t tiers[] = { ASSISTANT_COMPACT_SMALL_CHARS, note.size() };
    for(const size_t spared_up_to : tiers)
    {
        for(size_t i = 0; i < protected_from && total > ASSISTANT_MAX_CONVERSATION_CHARS;
            ++i)
        {
            AssistantMessage& message = history[i];
            if(message.role != ASSISTANT_ROLE_TOOL ||
               message.content.size() <= spared_up_to)
            {
                continue;
            }
            total -= message.content.size() - note.size();
            message.content = note;
            ++compacted;
        }
    }
    if(compacted > 0)
    {
        spdlog::info("Assistant history compacted: {} older tool replies, {} chars left",
                     compacted, total);
    }
}

AssistantChatRequest
MakeRequest(const assistant_session_state_t& state, const assistant_turn_t& turn)
{
    AssistantChatRequest request;
    request.endpoint_url = turn.question.endpoint_url;
    request.model        = turn.question.model;
    request.api_token    = turn.question.api_key;
    request.enable_tools = !turn.write_up;
    if(request.enable_tools)
    {
        request.tools = state.tool_schema;
    }

    AssistantMessage system_message;
    system_message.role    = "system";
    system_message.content = state.system_prompt;
    request.messages.push_back(system_message);
    request.messages.insert(request.messages.end(), state.messages.begin(),
                            state.messages.end());
    return request;
}

void
NoteUsage(AssistantUsage& usage, const AssistantChatResult& result)
{
    if(!result.has_usage)
    {
        return;
    }
    const uint64_t prompt_tokens     = static_cast<uint64_t>(result.prompt_tokens);
    const uint64_t completion_tokens = static_cast<uint64_t>(result.completion_tokens);
    usage.reported                   = true;
    usage.last_prompt_tokens         = prompt_tokens;
    usage.last_completion_tokens     = completion_tokens;
    usage.last_cached_reported       = result.has_cached_tokens;
    usage.last_cached_tokens         = static_cast<uint64_t>(result.cached_tokens);
    usage.total_prompt_tokens += prompt_tokens;
    usage.total_completion_tokens += completion_tokens;
    ++usage.total_requests;
}

void
AppendToolReply(assistant_session_state_t& state, const assistant_turn_t& turn,
                const AssistantToolCall& call, const std::string& content)
{
    AssistantMessage message;
    message.role         = ASSISTANT_ROLE_TOOL;
    message.name         = call.name;
    message.tool_call_id = call.id;
    message.content      = content.empty() ? "(empty)" : content;
    // An approved script can print the key and a trace can have recorded it,
    // so it is blanked before the reply is logged or kept.
    AssistantRedactKey(turn.question.api_key, message.content);

    // The whole exchange, as the model was given it, so an answer can be
    // checked against what it actually read rather than what it says it read.
    // Nothing else records this. At debug level, so a normal session does not
    // pay for it - raise the log level to inspect a turn.
    spdlog::debug("Assistant tool {} args: {}", call.name,
                  call.arguments.empty() ? "{}" : call.arguments);
    spdlog::debug("Assistant tool {} result:\n{}", call.name, message.content);

    state.messages.push_back(message);
}

// Asks for the write-up with tools off. The only round whose prose the user
// ever reads.
void
BeginWriteUp(assistant_session_state_t& state, assistant_turn_t& turn)
{
    std::string content =
        "Do not call any more tools. Write your answer now, reading the numbers you "
        "already gathered and saying what they mean for this workload.";
    // The buttons were chosen before this answer is written, so remind the model
    // what they offer, or the answer can drift from the threads it left open.
    if(!turn.next_steps.empty())
    {
        content += " These follow-ups will be shown as buttons under your answer, "
                   "as the threads you chose to leave for later, so do not list "
                   "them again in the prose:";
        for(const std::string& step : turn.next_steps)
        {
            content += "\n- " + step;
        }
    }
    AppendMessage(state, ASSISTANT_ROLE_USER, content);
    turn.write_up = true;
}

// Takes the write-up request back out once the turn is over. Left in, it tells
// every later turn not to call tools.
void
DropWriteUpRequest(assistant_session_state_t& state, const assistant_turn_t& turn)
{
    if(turn.write_up && !state.messages.empty() &&
       state.messages.back().role == ASSISTANT_ROLE_USER)
    {
        state.messages.pop_back();
    }
}

// Lets go of the turn and reports how it ended. What it left has to be in place
// by now, because the front end reads it as soon as it hears.
void
EndTurn(assistant_session_state_t& state, AssistantTurnEnd end)
{
    const turn_ptr_t turn = state.turn;
    state.turn.reset();
    AssistantWipeSecret(turn->question.api_key);
    if(turn->on_end)
    {
        turn->on_end(end);
    }
}

void
FailTurn(assistant_session_state_t& state, const std::string& error)
{
    DropWriteUpRequest(state, *state.turn);
    state.error = error;
    EndTurn(state, AssistantTurnEnd::kFailed);
}

void
CancelTurn(const state_ptr_t& state)
{
    std::shared_ptr<AssistantChatCall> call;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        const turn_ptr_t            turn = state->turn;
        if(turn == nullptr)
        {
            return;
        }
        // Only a round being run leaves calls unanswered: a request goes out
        // after every call of its round has a reply.
        for(size_t i = turn->next_call; i < turn->calls.size(); ++i)
        {
            AppendToolReply(*state, *turn, turn->calls[i], ASSISTANT_STOPPED_TOOL_REPLY);
        }
        DropWriteUpRequest(*state, *turn);
        AppendMessage(*state, ASSISTANT_ROLE_ASSISTANT, ASSISTANT_STOPPED_REPLY);
        call = turn->call;
        EndTurn(*state, AssistantTurnEnd::kCancelled);
    }
    state->wake.notify_all();

    // Closing the connection waits out a connect in progress, which whoever
    // cancelled - usually a UI thread - must not.
    if(call != nullptr &&
       !AssistantThreads::Get().Run([call]() { call->Cancel(); }, nullptr))
    {
        call->Cancel();
    }
}

// A next step as a button shows it, which a click sends as the user's own words.
// Dear ImGui hides what follows "##", so that and control characters go.
std::string
PrintableStep(const std::string& text)
{
    std::string step;
    step.reserve(text.size());
    for(const char c : text)
    {
        if(c == '#' && !step.empty() && step.back() == '#')
        {
            continue;
        }
        const bool control = static_cast<unsigned char>(c) < 0x20 || c == 0x7F;
        step += control ? ' ' : c;
    }
    step = Core::String::trim_copy(step);
    if(step.size() > ASSISTANT_MAX_NEXT_STEP_CHARS)
    {
        step.resize(Core::String::utf8_floor(step, ASSISTANT_MAX_NEXT_STEP_CHARS));
        step += "...";
    }
    return step;
}

// Runs offer_next_steps, which only records what to show with the answer. False
// when it recorded nothing; reply_out says why.
bool
OfferNextSteps(assistant_turn_t& turn, const std::string& arguments,
               std::string& reply_out)
{
    jt::Json args;
    args.setObject();
    if(!arguments.empty())
    {
        std::pair<jt::Json::Status, jt::Json> parsed = jt::Json::parse(arguments);
        if(parsed.first != jt::Json::success || !parsed.second.isObject())
        {
            reply_out = "Those arguments were not a JSON object, so none of them were "
                        "read. Send arguments as one JSON object.";
            return false;
        }
        args = parsed.second;
    }
    if(!args.contains("steps") || !args["steps"].isArray())
    {
        reply_out = "offer_next_steps needs a steps array of 1 to 3 strings.";
        return false;
    }
    std::vector<jt::Json>& entries = args["steps"].getArray();
    if(entries.size() > ASSISTANT_MAX_ARRAY_ENTRIES)
    {
        reply_out = "steps has too many entries. Use at most " +
                    std::to_string(ASSISTANT_MAX_ARRAY_ENTRIES) + ".";
        return false;
    }

    std::vector<std::string> steps;
    for(size_t i = 0; i < entries.size() && steps.size() < ASSISTANT_MAX_NEXT_STEPS; ++i)
    {
        const std::string step =
            entries[i].isString() ? PrintableStep(entries[i].getString()) : std::string();
        if(!step.empty())
        {
            steps.push_back(step);
        }
    }
    if(steps.empty())
    {
        reply_out = "offer_next_steps needs at least one non-empty step.";
        return false;
    }
    turn.next_steps    = steps;
    turn.offered_steps = true;
    reply_out          = "Offered next steps under the chat.";
    return true;
}

// Hands a call to the front end and waits for its reply, for as long as it
// takes: only the front end knows whether it is waiting on a query or a person.
// False when the turn was cancelled first.
bool
WaitForHost(assistant_session_state_t& state, const turn_ptr_t& turn,
            const AssistantToolCall& call, std::unique_lock<std::mutex>& lock)
{
    turn->host_replied        = false;
    turn->host_call.id        = ++state.last_host_call_id;
    turn->host_call.name      = call.name;
    turn->host_call.arguments = call.arguments.empty() ? "{}" : call.arguments;
    state.wake.wait(lock, [&]() { return state.turn != turn || turn->host_replied; });
    return state.turn == turn;
}

// Answers every call of one round, in the order the model made them. False when
// the turn was cancelled on the way.
bool
RunToolCalls(assistant_session_state_t& state, const turn_ptr_t& turn,
             const AssistantChatResult& result, std::unique_lock<std::mutex>& lock)
{
    AssistantMessage message;
    message.role       = ASSISTANT_ROLE_ASSISTANT;
    message.content    = result.reply;
    message.tool_calls = result.tool_calls;
    state.messages.push_back(message);

    turn->calls         = result.tool_calls;
    turn->next_call     = 0;
    turn->offered_steps = false;
    turn->settled       = true;
    bool skip_rest      = false;
    while(turn->next_call < turn->calls.size())
    {
        const AssistantToolCall call = turn->calls[turn->next_call];
        std::string             content;
        // A call that never ran, a refusal, or rows to read all leave something
        // the model may want to react to.
        bool settled = false;
        if(skip_rest)
        {
            // The endpoint still needs a reply to every call.
            content = ASSISTANT_SKIPPED_TOOL_REPLY;
        }
        else
        {
            spdlog::info("Assistant tool {} ({})", call.name, call.id);
            turn->status = AssistantToolStatusLabel(call.name);
            if(call.name == ASSISTANT_NEXT_STEPS_TOOL)
            {
                settled = OfferNextSteps(*turn, call.arguments, content);
            }
            else if(state.tools.OffersHostTool(call.name))
            {
                if(!WaitForHost(state, turn, call, lock))
                {
                    return false;
                }
                content   = turn->host_reply.content;
                settled   = turn->host_reply.settled;
                skip_rest = turn->host_reply.skip_rest;
            }
            else
            {
                content = "Unknown tool \"" + call.name +
                          "\". Available tools: " + AssistantToolNameList(state.tools) +
                          ".";
            }
        }
        turn->settled = turn->settled && settled;
        AppendToolReply(state, *turn, call, content);
        ++turn->next_call;
    }
    turn->calls.clear();
    turn->next_call = 0;

    // An offer of next steps beside actions carried out as asked leaves nothing
    // to react to, so skip the draft round, which would only be discarded.
    if(turn->offered_steps && turn->settled)
    {
        BeginWriteUp(state, *turn);
    }
    return true;
}

// One request, and everything its reply asks for. False once the turn is over.
bool
RunRound(const state_ptr_t& state, const turn_ptr_t& turn)
{
    AssistantChatRequest                     request;
    const std::shared_ptr<AssistantChatCall> call = std::make_shared<AssistantChatCall>();
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if(state->turn != turn)
        {
            return false;
        }
        TrimHistory(*state, *turn);
        request      = MakeRequest(*state, *turn);
        turn->call   = call;
        turn->status = ASSISTANT_THINKING;
        spdlog::info("Assistant HTTP round {} ({} messages)", turn->round,
                     request.messages.size());
    }

    const AssistantChatResult result = call->Send(request);
    AssistantWipeSecret(request.api_token);

    std::unique_lock<std::mutex> lock(state->mutex);
    if(state->turn != turn)
    {
        return false;
    }
    turn->call.reset();
    // A length-limit error can still name what was spent, so this comes before
    // the reply is judged.
    NoteUsage(state->usage, result);
    if(!result.ok)
    {
        FailTurn(*state, result.error);
        return false;
    }

    // Once the write-up was asked for, further tool calls are ignored, so a
    // model that keeps reaching for them cannot loop.
    if(!result.tool_calls.empty() && !turn->write_up)
    {
        ++turn->round;
        if(turn->round <= ASSISTANT_MAX_TOOL_ROUNDS)
        {
            return RunToolCalls(*state, turn, result, lock);
        }
        BeginWriteUp(*state, *turn);
        return true;
    }

    // It stopped reaching for tools, but that draft was written with the tool
    // schema still in the request. Discard it and ask once more with tools off,
    // so the model writes prose instead of weighing up another call.
    if(!turn->write_up && turn->round > 0)
    {
        BeginWriteUp(*state, *turn);
        return true;
    }

    // Never empty here: the client turns a reply with neither prose nor tool
    // calls into an error, and no tool call survives to this point.
    DropWriteUpRequest(*state, *turn);
    AppendMessage(*state, ASSISTANT_ROLE_ASSISTANT, result.reply);
    state->answer         = result.reply;
    state->answer_cut_off = result.finish_reason == "length";
    state->next_steps     = turn->next_steps;
    EndTurn(*state, AssistantTurnEnd::kAnswered);
    return false;
}

// The body of a turn's thread.
void
RunTurn(const state_ptr_t& state, const turn_ptr_t& turn)
{
    try
    {
        while(RunRound(state, turn))
        {
        }
    } catch(const std::exception& e)
    {
        spdlog::error("Assistant turn stopped by an exception: {}", e.what());
        std::lock_guard<std::mutex> lock(state->mutex);
        if(state->turn == turn)
        {
            FailTurn(*state, "The assistant ran into an internal error.");
        }
    }
}

}  // namespace

AssistantSession::AssistantSession(const AssistantToolSet& tools)
: m_state(std::make_shared<assistant_session_state_t>())
{
    m_state->tools = tools;
    m_state->tools.host_tools =
        KnownAssistantHostTools(tools.is_compute, tools.host_tools);
    m_state->system_prompt     = AssistantSystemPrompt(m_state->tools);
    m_state->tool_schema       = BuildAssistantToolsJson(m_state->tools);
    m_state->tool_schema_chars = m_state->tool_schema.toString().size();
}

AssistantSession::~AssistantSession() { CancelTurn(m_state); }

bool
AssistantSession::Ask(const AssistantQuestion& question, const EndCallback& on_end)
{
    const turn_ptr_t turn = std::make_shared<assistant_turn_t>();
    turn->question        = question;
    turn->on_end          = on_end;
    turn->status          = ASSISTANT_THINKING;
    // A key pasted into the question would otherwise stay in the history.
    AssistantRedactKey(turn->question.api_key, turn->question.text);
    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        if(m_state->turn != nullptr)
        {
            AssistantWipeSecret(turn->question.api_key);
            return false;
        }
        if(turn->question.explain_view)
        {
            ForgetHistory(*m_state);
        }
        m_state->answer.clear();
        m_state->answer_cut_off = false;
        m_state->next_steps.clear();
        m_state->error.clear();
        AppendMessage(*m_state, ASSISTANT_ROLE_USER,
                      UserPrompt(*m_state, turn->question));
        m_state->turn = turn;
    }

    const state_ptr_t state = m_state;
    if(!AssistantThreads::Get().Run([state, turn]() { RunTurn(state, turn); },
                                    [state]() { CancelTurn(state); }))
    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        if(m_state->turn == turn)
        {
            FailTurn(*m_state, "The assistant could not start a thread for this turn.");
        }
    }
    return true;
}

void
AssistantSession::Cancel()
{
    CancelTurn(m_state);
}

void
AssistantSession::Clear()
{
    CancelTurn(m_state);
    std::lock_guard<std::mutex> lock(m_state->mutex);
    ForgetHistory(*m_state);
    m_state->usage = AssistantUsage();
    m_state->answer.clear();
    m_state->answer_cut_off = false;
    m_state->next_steps.clear();
    m_state->error.clear();
}

bool
AssistantSession::SubmitHostReply(uint64_t call_id, const AssistantHostReply& reply)
{
    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        const turn_ptr_t&           turn = m_state->turn;
        if(turn == nullptr || turn->host_call.id == 0 || turn->host_call.id != call_id)
        {
            return false;
        }
        turn->host_reply   = reply;
        turn->host_replied = true;
        turn->host_call    = AssistantHostCall();
    }
    m_state->wake.notify_all();
    return true;
}

bool
AssistantSession::Running() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->turn != nullptr;
}

std::string
AssistantSession::Status() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->turn != nullptr ? m_state->turn->status : std::string();
}

AssistantHostCall
AssistantSession::HostCall() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->turn != nullptr ? m_state->turn->host_call : AssistantHostCall();
}

std::string
AssistantSession::Answer() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->answer;
}

std::vector<std::string>
AssistantSession::NextSteps() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->next_steps;
}

std::string
AssistantSession::Error() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->error;
}

bool
AssistantSession::AnswerCutOff() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->answer_cut_off;
}

AssistantUsage
AssistantSession::Usage() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->usage;
}

AssistantContextLoad
AssistantSession::ContextLoad() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    // The write-up round goes out with the schema omitted. Every other round,
    // including the one a new question is about to start, carries it.
    const bool with_tools = m_state->turn == nullptr || !m_state->turn->write_up;
    AssistantContextLoad load;
    load.messages      = m_state->messages.size();
    load.history       = HistoryChars(m_state->messages);
    load.history_limit = ASSISTANT_MAX_CONVERSATION_CHARS;
    load.overhead =
        m_state->system_prompt.size() + (with_tools ? m_state->tool_schema_chars : 0);
    return load;
}

void
AssistantSession::Shutdown()
{
    AssistantThreads::Get().StopAll();
}

}  // namespace Controller
}  // namespace RocProfVis
