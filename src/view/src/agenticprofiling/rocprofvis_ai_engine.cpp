// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_engine.h"

#include "rocprofvis_core_assert.h"
#include "rocprofvis_core_string_utils.h"

#include <functional>

namespace RocProfVis
{
namespace View
{

namespace
{

// The engine says a name is missing; where to put it is the View's to say.
constexpr const char* ASSISTANT_MISSING_DEPLOYMENT_REASON =
    "This Azure URL takes the deployment id in its path. Click No model in the Ask "
    "Optiq header and enter the deployment id.";
constexpr const char* ASSISTANT_MISSING_MODEL_REASON =
    "Set the model: click No model in the Ask Optiq header and enter its name.";
constexpr const char* ASSISTANT_MISSING_MODEL_LISTED_REASON =
    "Set the model: click No model in the Ask Optiq header and pick one from the "
    "list.";

// Runs a call that fills a buffer the way the controller's string getters do:
// asked for the byte count first, then for the bytes.
std::string
ReadText(const std::function<rocprofvis_result_t(char*, uint32_t*)>& read)
{
    std::string text;
    uint32_t    length = 0;
    if(read(nullptr, &length) == kRocProfVisResultSuccess && length > 0)
    {
        text.resize(length);
        if(read(&text[0], &length) == kRocProfVisResultSuccess)
        {
            // Shorter than announced when the turn moved on in between.
            text.resize(length);
        }
        else
        {
            text.clear();
        }
    }
    return text;
}

std::string
ReadProperty(rocprofvis_handle_t* handle, rocprofvis_property_t property,
             uint64_t index = 0)
{
    return ReadText([=](char* buffer, uint32_t* length) {
        return rocprofvis_controller_get_string(handle, property, index, buffer, length);
    });
}

void
SetText(rocprofvis_controller_arguments_t* args, rocprofvis_property_t property,
        const std::string& text)
{
    const rocprofvis_result_t result =
        rocprofvis_controller_set_string(args, property, 0, text.c_str());
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
}

void
SetNumber(rocprofvis_controller_arguments_t* args, rocprofvis_property_t property,
          uint64_t value)
{
    const rocprofvis_result_t result =
        rocprofvis_controller_set_uint64(args, property, 0, value);
    ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);
}

}  // namespace

AssistantSession::AssistantSession(bool                            is_compute,
                                   const std::vector<std::string>& host_tools)
: m_session(nullptr)
, m_future(nullptr)
, m_is_compute(is_compute)
{
    rocprofvis_controller_arguments_t* options = rocprofvis_controller_arguments_alloc();
    SetNumber(options, kRPVAssistantOptionTraceKind,
              is_compute ? kRPVAssistantTraceKindCompute : kRPVAssistantTraceKindSystem);
    SetNumber(options, kRPVAssistantOptionNumHostTools, host_tools.size());
    for(size_t i = 0; i < host_tools.size(); ++i)
    {
        rocprofvis_controller_set_string(options, kRPVAssistantOptionHostToolIndexed, i,
                                         host_tools[i].c_str());
    }
    m_session = rocprofvis_assistant_session_alloc(options);
    rocprofvis_controller_arguments_free(options);
    ROCPROFVIS_ASSERT(m_session != nullptr);
}

AssistantSession::~AssistantSession()
{
    // Freeing the session completes the future, which must not go first.
    rocprofvis_assistant_session_free(m_session);
    FreeFuture();
}

bool
AssistantSession::IsCompute() const
{
    return m_is_compute;
}

bool
AssistantSession::Ask(const AssistantQuestion& question, const std::string& api_key)
{
    if(m_future != nullptr)
    {
        return false;
    }
    rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
    SetText(args, kRPVAssistantQuestionEndpointUrl, question.endpoint_url);
    SetText(args, kRPVAssistantQuestionModel, question.model);
    SetText(args, kRPVAssistantQuestionText, question.text);
    SetNumber(args, kRPVAssistantQuestionExplainView, question.explain_view ? 1 : 0);
    SetText(args, kRPVAssistantQuestionBriefing, question.briefing);
    SetText(args, kRPVAssistantQuestionLinkedTraces, question.linked_traces);

    m_future = rocprofvis_controller_future_alloc();
    const bool started =
        rocprofvis_assistant_ask_async(m_session, args, api_key.c_str(), m_future) ==
        kRocProfVisResultSuccess;
    rocprofvis_controller_arguments_free(args);
    if(!started)
    {
        FreeFuture();
    }
    return started;
}

AssistantTurnState
AssistantSession::Poll()
{
    if(m_future == nullptr)
    {
        return AssistantTurnState::kNone;
    }
    if(rocprofvis_controller_future_wait(m_future, 0.0f) != kRocProfVisResultSuccess)
    {
        return AssistantTurnState::kRunning;
    }
    uint64_t result = kRocProfVisResultUnknownError;
    rocprofvis_controller_get_uint64(m_future, kRPVControllerFutureResult, 0, &result);
    FreeFuture();
    return result == kRocProfVisResultSuccess ? AssistantTurnState::kAnswered
                                              : AssistantTurnState::kFailed;
}

void
AssistantSession::Cancel()
{
    rocprofvis_assistant_cancel(m_session);
    FreeFuture();
}

void
AssistantSession::Clear()
{
    rocprofvis_assistant_clear(m_session);
    FreeFuture();
}

std::string
AssistantSession::Status() const
{
    return ReadProperty(m_session, kRPVAssistantSessionStatus);
}

bool
AssistantSession::WaitingCall(AssistantHostCall& call_out) const
{
    call_out.id = Number(kRPVAssistantSessionHostCallId);
    if(call_out.id == 0)
    {
        return false;
    }
    call_out.name      = ReadProperty(m_session, kRPVAssistantSessionHostCallName);
    call_out.arguments = ReadProperty(m_session, kRPVAssistantSessionHostCallArguments);
    return true;
}

void
AssistantSession::Reply(uint64_t call_id, const std::string& content, bool settled,
                        bool skip_rest)
{
    rocprofvis_controller_arguments_t* reply = rocprofvis_controller_arguments_alloc();
    SetNumber(reply, kRPVAssistantHostReplyCallId, call_id);
    SetText(reply, kRPVAssistantHostReplyContent, content);
    SetNumber(reply, kRPVAssistantHostReplySettled, settled ? 1 : 0);
    SetNumber(reply, kRPVAssistantHostReplySkipRest, skip_rest ? 1 : 0);
    rocprofvis_assistant_submit_host_reply(m_session, reply);
    rocprofvis_controller_arguments_free(reply);
}

AssistantAnswer
AssistantSession::Answer() const
{
    AssistantAnswer answer;
    answer.text          = ReadProperty(m_session, kRPVAssistantSessionAnswer);
    answer.cut_off       = Number(kRPVAssistantSessionAnswerCutOff) != 0;
    const uint64_t steps = Number(kRPVAssistantSessionNumNextSteps);
    for(uint64_t i = 0; i < steps; ++i)
    {
        answer.next_steps.push_back(
            ReadProperty(m_session, kRPVAssistantSessionNextStepIndexed, i));
    }
    return answer;
}

std::string
AssistantSession::Error() const
{
    return ReadProperty(m_session, kRPVAssistantSessionErrorMessage);
}

AssistantUsage
AssistantSession::Usage() const
{
    AssistantUsage usage;
    usage.reported                = Number(kRPVAssistantSessionUsageReported) != 0;
    usage.last_prompt_tokens      = Number(kRPVAssistantSessionLastPromptTokens);
    usage.last_completion_tokens  = Number(kRPVAssistantSessionLastCompletionTokens);
    usage.last_cached_reported    = Number(kRPVAssistantSessionLastCachedReported) != 0;
    usage.last_cached_tokens      = Number(kRPVAssistantSessionLastCachedTokens);
    usage.total_prompt_tokens     = Number(kRPVAssistantSessionTotalPromptTokens);
    usage.total_completion_tokens = Number(kRPVAssistantSessionTotalCompletionTokens);
    usage.total_requests          = Number(kRPVAssistantSessionTotalRequests);
    return usage;
}

AssistantContextLoad
AssistantSession::ContextLoad() const
{
    AssistantContextLoad load;
    load.messages      = Number(kRPVAssistantSessionNumMessages);
    load.history       = Number(kRPVAssistantSessionHistoryCharacters);
    load.history_limit = Number(kRPVAssistantSessionHistoryLimitCharacters);
    load.overhead      = Number(kRPVAssistantSessionOverheadCharacters);
    return load;
}

void
AssistantSession::FreeFuture()
{
    if(m_future != nullptr)
    {
        rocprofvis_controller_future_free(m_future);
        m_future = nullptr;
    }
}

uint64_t
AssistantSession::Number(rocprofvis_property_t property) const
{
    uint64_t value = 0;
    rocprofvis_controller_get_uint64(m_session, property, 0, &value);
    return value;
}

AssistantModelCatalog::AssistantModelCatalog()
: m_list(rocprofvis_assistant_model_list_alloc())
, m_revision(0)
{
    ROCPROFVIS_ASSERT(m_list != nullptr);
}

AssistantModelCatalog::~AssistantModelCatalog()
{
    rocprofvis_assistant_model_list_free(m_list);
}

void
AssistantModelCatalog::Request(const std::string& endpoint_url,
                               const std::string& api_key)
{
    rocprofvis_assistant_model_list_request(m_list, endpoint_url.c_str(),
                                            api_key.c_str());
    Refresh();
}

bool
AssistantModelCatalog::Poll()
{
    uint64_t pending = 0;
    rocprofvis_controller_get_uint64(m_list, kRPVAssistantModelListPending, 0, &pending);
    Refresh();
    return pending != 0;
}

// Copies the names out when they changed, so drawing them costs nothing.
void
AssistantModelCatalog::Refresh()
{
    uint64_t revision = 0;
    rocprofvis_controller_get_uint64(m_list, kRPVAssistantModelListRevision, 0,
                                     &revision);
    if(revision == m_revision)
    {
        return;
    }
    m_revision     = revision;
    m_url          = ReadProperty(m_list, kRPVAssistantModelListUrl);
    uint64_t count = 0;
    rocprofvis_controller_get_uint64(m_list, kRPVAssistantModelListNumModels, 0, &count);
    m_models.clear();
    for(uint64_t i = 0; i < count; ++i)
    {
        m_models.push_back(ReadProperty(m_list, kRPVAssistantModelListModelIndexed, i));
    }
}

const std::vector<std::string>&
AssistantModelCatalog::Models() const
{
    return m_models;
}

const std::string&
AssistantModelCatalog::Url() const
{
    return m_url;
}

uint64_t
AssistantModelCatalog::Revision() const
{
    return m_revision;
}

void
AssistantShutdown()
{
    rocprofvis_assistant_shutdown();
}

std::string
AssistantUrlOrigin(const std::string& url)
{
    return ReadText([&url](char* buffer, uint32_t* length) {
        return rocprofvis_assistant_url_get_origin(url.c_str(), buffer, length);
    });
}

bool
AssistantEndpointsShareOrigin(const std::string& first, const std::string& second)
{
    const std::string first_origin = AssistantUrlOrigin(first);
    return !first_origin.empty() && first_origin == AssistantUrlOrigin(second);
}

bool
AssistantUrlIsCleartext(const std::string& url)
{
    uint64_t cleartext = 0;
    rocprofvis_assistant_url_is_cleartext(url.c_str(), &cleartext);
    return cleartext != 0;
}

std::string
AssistantModelCaption(const std::string& url, const std::string& model)
{
    const std::string trimmed = Core::String::trim_copy(model);
    if(!trimmed.empty())
    {
        return trimmed;
    }
    return ReadText([&url](char* buffer, uint32_t* length) {
        return rocprofvis_assistant_url_get_deployment(url.c_str(), buffer, length);
    });
}

std::string
AssistantBlankModelReason(const std::string& url, const std::string& model,
                          bool models_listed)
{
    rocprofvis_assistant_model_use_t model_use = kRPVAssistantModelUseNone;
    rocprofvis_assistant_url_get_model_use(url.c_str(), &model_use);
    if(!Core::String::trim_copy(model).empty() || model_use == kRPVAssistantModelUseNone)
    {
        return std::string();
    }
    if(model_use == kRPVAssistantModelUseDeployment)
    {
        return ASSISTANT_MISSING_DEPLOYMENT_REASON;
    }
    return models_listed ? ASSISTANT_MISSING_MODEL_LISTED_REASON
                         : ASSISTANT_MISSING_MODEL_REASON;
}

void
AssistantWipeSecret(std::string& text)
{
    Core::String::wipe(text);
}

void
AssistantRedactKey(const std::string& api_key, std::string& text)
{
    if(text.empty())
    {
        return;
    }
    text = ReadText([&api_key, &text](char* buffer, uint32_t* length) {
        return rocprofvis_assistant_redact_key(api_key.c_str(), text.c_str(), buffer,
                                               length);
    });
}

}  // namespace View
}  // namespace RocProfVis
