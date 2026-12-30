// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// The C ABI of Ask Optiq. This file is the only one that knows both sides: the
// engine under assistant/ includes nothing of the controller's, and nothing else
// in the controller includes the engine.
#include "rocprofvis_controller_assistant.h"

#include "assistant/rocprofvis_controller_assistant_client.h"
#include "assistant/rocprofvis_controller_assistant_session.h"
#include "rocprofvis_controller_future.h"
#include "rocprofvis_controller_handle.h"
#include "rocprofvis_controller_reference.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace Controller
{

namespace
{

// The getters' string convention, for functions that have no handle.
rocprofvis_result_t
copy_string_out(const std::string& text, char* buffer, uint32_t* length)
{
    if(length == nullptr)
    {
        return kRocProfVisResultInvalidArgument;
    }
    const uint32_t size = static_cast<uint32_t>(text.size());
    if(buffer == nullptr || *length == 0)
    {
        *length = size;
        return kRocProfVisResultSuccess;
    }
    *length = std::min(*length, size);
    std::memcpy(buffer, text.data(), *length);
    return kRocProfVisResultSuccess;
}

// Empty when the argument is absent.
std::string
string_argument(Handle& args, rocprofvis_property_t property, uint64_t index = 0)
{
    uint32_t    length = 0;
    std::string text;
    if(args.GetString(property, index, nullptr, &length) == kRocProfVisResultSuccess &&
       length > 0)
    {
        text.resize(length);
        if(args.GetString(property, index, &text[0], &length) != kRocProfVisResultSuccess)
        {
            text.clear();
        }
    }
    return text;
}

uint64_t
uint64_argument(Handle& args, rocprofvis_property_t property, uint64_t default_value = 0)
{
    uint64_t value = default_value;
    return args.GetUInt64(property, 0, &value) == kRocProfVisResultSuccess
               ? value
               : default_value;
}

std::string
string_or_empty(char const* text)
{
    return text != nullptr ? std::string(text) : std::string();
}

rocprofvis_result_t
turn_end_result(AssistantTurnEnd end)
{
    rocprofvis_result_t result = kRocProfVisResultUnknownError;
    switch(end)
    {
        case AssistantTurnEnd::kAnswered: result = kRocProfVisResultSuccess; break;
        case AssistantTurnEnd::kCancelled: result = kRocProfVisResultCancelled; break;
        case AssistantTurnEnd::kFailed: result = kRocProfVisResultUnknownError; break;
    }
    return result;
}

class AssistantSessionHandle : public Handle
{
public:
    explicit AssistantSessionHandle(const AssistantToolSet& tools)
    : Handle(__kRPVAssistantSessionPropertiesFirst, __kRPVAssistantSessionPropertiesLast)
    , m_session(tools)
    {}

    rocprofvis_controller_object_type_t GetType(void) final
    {
        return kRPVControllerObjectTypeAssistantSession;
    }

    AssistantSession& Session() { return m_session; }

private:
    rocprofvis_result_t GetUInt64(rocprofvis_property_t property, uint64_t index,
                                  uint64_t* value) final
    {
        (void) index;
        rocprofvis_result_t result = kRocProfVisResultSuccess;
        switch(property)
        {
            case kRPVAssistantSessionHostCallId: *value = m_session.HostCall().id; break;
            case kRPVAssistantSessionAnswerCutOff:
                *value = m_session.AnswerCutOff() ? 1 : 0;
                break;
            case kRPVAssistantSessionNumNextSteps:
                *value = m_session.NextSteps().size();
                break;
            case kRPVAssistantSessionNumMessages:
                *value = m_session.ContextLoad().messages;
                break;
            case kRPVAssistantSessionHistoryCharacters:
                *value = m_session.ContextLoad().history;
                break;
            case kRPVAssistantSessionHistoryLimitCharacters:
                *value = m_session.ContextLoad().history_limit;
                break;
            case kRPVAssistantSessionOverheadCharacters:
                *value = m_session.ContextLoad().overhead;
                break;
            case kRPVAssistantSessionUsageReported:
                *value = m_session.Usage().reported ? 1 : 0;
                break;
            case kRPVAssistantSessionLastPromptTokens:
                *value = m_session.Usage().last_prompt_tokens;
                break;
            case kRPVAssistantSessionLastCompletionTokens:
                *value = m_session.Usage().last_completion_tokens;
                break;
            case kRPVAssistantSessionLastCachedReported:
                *value = m_session.Usage().last_cached_reported ? 1 : 0;
                break;
            case kRPVAssistantSessionLastCachedTokens:
                *value = m_session.Usage().last_cached_tokens;
                break;
            case kRPVAssistantSessionTotalPromptTokens:
                *value = m_session.Usage().total_prompt_tokens;
                break;
            case kRPVAssistantSessionTotalCompletionTokens:
                *value = m_session.Usage().total_completion_tokens;
                break;
            case kRPVAssistantSessionTotalRequests:
                *value = m_session.Usage().total_requests;
                break;
            default: result = UnhandledProperty(property); break;
        }
        return result;
    }

    rocprofvis_result_t GetString(rocprofvis_property_t property, uint64_t index,
                                  char* value, uint32_t* length) final
    {
        rocprofvis_result_t result = kRocProfVisResultSuccess;
        std::string         text;
        switch(property)
        {
            case kRPVAssistantSessionStatus: text = m_session.Status(); break;
            case kRPVAssistantSessionHostCallName:
                text = m_session.HostCall().name;
                break;
            case kRPVAssistantSessionHostCallArguments:
                text = m_session.HostCall().arguments;
                break;
            case kRPVAssistantSessionAnswer: text = m_session.Answer(); break;
            case kRPVAssistantSessionNextStepIndexed:
            {
                const std::vector<std::string> steps = m_session.NextSteps();
                if(index < steps.size())
                {
                    text = steps[index];
                }
                else
                {
                    result = kRocProfVisResultOutOfRange;
                }
                break;
            }
            case kRPVAssistantSessionErrorMessage: text = m_session.Error(); break;
            default: result = UnhandledProperty(property); break;
        }
        return result == kRocProfVisResultSuccess ? copy_string_out(text, value, length)
                                                  : result;
    }

    AssistantSession m_session;
};

class AssistantModelListHandle : public Handle
{
public:
    AssistantModelListHandle()
    : Handle(__kRPVAssistantModelListPropertiesFirst,
             __kRPVAssistantModelListPropertiesLast)
    {}

    rocprofvis_controller_object_type_t GetType(void) final
    {
        return kRPVControllerObjectTypeAssistantModelList;
    }

    AssistantModelCatalog& Catalog() { return m_catalog; }

private:
    rocprofvis_result_t GetUInt64(rocprofvis_property_t property, uint64_t index,
                                  uint64_t* value) final
    {
        (void) index;
        rocprofvis_result_t result = kRocProfVisResultSuccess;
        switch(property)
        {
            case kRPVAssistantModelListPending: *value = m_catalog.Poll() ? 1 : 0; break;
            case kRPVAssistantModelListRevision: *value = m_catalog.Revision(); break;
            case kRPVAssistantModelListNumModels:
                *value = m_catalog.Models().size();
                break;
            default: result = UnhandledProperty(property); break;
        }
        return result;
    }

    rocprofvis_result_t GetString(rocprofvis_property_t property, uint64_t index,
                                  char* value, uint32_t* length) final
    {
        rocprofvis_result_t result = kRocProfVisResultOutOfRange;
        switch(property)
        {
            case kRPVAssistantModelListUrl:
                result = copy_string_out(m_catalog.Url(), value, length);
                break;
            case kRPVAssistantModelListModelIndexed:
                if(index < m_catalog.Models().size())
                {
                    result = copy_string_out(m_catalog.Models()[index], value, length);
                }
                break;
            default: result = UnhandledProperty(property); break;
        }
        return result;
    }

    AssistantModelCatalog m_catalog;
};

// These ask a handle its type through Handle rather than through the class it
// should be. GetType() is final in each of those, so asked there the compiler
// answers it without looking at the object, and every handle passes.
typedef Reference<rocprofvis_controller_arguments_t, Handle,
                  kRPVControllerObjectTypeArguments>
    ArgumentsRef;
typedef Reference<rocprofvis_controller_future_t, Handle, kRPVControllerObjectTypeFuture>
    FutureRef;
typedef Reference<rocprofvis_assistant_session_t, Handle,
                  kRPVControllerObjectTypeAssistantSession>
    AssistantSessionRef;
typedef Reference<rocprofvis_assistant_model_list_t, Handle,
                  kRPVControllerObjectTypeAssistantModelList>
    AssistantModelListRef;

AssistantSession&
session_of(AssistantSessionRef& session)
{
    return static_cast<AssistantSessionHandle*>(session.Get())->Session();
}

// Starts the turn and has its end complete the future.
rocprofvis_result_t
ask(AssistantSession& session, Handle& args, char const* api_key, Future& future)
{
    AssistantQuestion question;
    question.endpoint_url  = string_argument(args, kRPVAssistantQuestionEndpointUrl);
    question.model         = string_argument(args, kRPVAssistantQuestionModel);
    question.text          = string_argument(args, kRPVAssistantQuestionText);
    question.explain_view  = uint64_argument(args, kRPVAssistantQuestionExplainView) != 0;
    question.briefing      = string_argument(args, kRPVAssistantQuestionBriefing);
    question.linked_traces = string_argument(args, kRPVAssistantQuestionLinkedTraces);
    if(question.endpoint_url.empty() || (question.text.empty() && !question.explain_view))
    {
        return kRocProfVisResultInvalidArgument;
    }
    question.api_key = string_or_empty(api_key);

    // The turn runs on the engine's own thread rather than the JobSystem's, so
    // this job only stands for it, as a script's does. The turn can end before
    // Ask() returns, so the job exists first and the future takes it after.
    std::unique_ptr<Job> job = std::make_unique<Job>(
        [](Future*) -> rocprofvis_result_t { return kRocProfVisResultUnknownError; },
        &future);
    Job*       turn_job = job.get();
    const bool started  = session.Ask(question, [turn_job](AssistantTurnEnd end) {
        turn_job->Complete(turn_end_result(end));
    });
    AssistantWipeSecret(question.api_key);
    if(!started)
    {
        return kRocProfVisResultPending;
    }
    future.Set(job.release());
    return kRocProfVisResultSuccess;
}

}  // namespace

}  // namespace Controller
}  // namespace RocProfVis

using namespace RocProfVis::Controller;

extern "C"
{

rocprofvis_assistant_session_t*
rocprofvis_assistant_session_alloc(rocprofvis_controller_arguments_t* options)
{
    AssistantToolSet tools;
    ArgumentsRef     args(options);
    if(options != nullptr && !args.IsValid())
    {
        return nullptr;
    }
    if(args.IsValid())
    {
        tools.is_compute = uint64_argument(*args, kRPVAssistantOptionTraceKind,
                                           kRPVAssistantTraceKindSystem) ==
                           kRPVAssistantTraceKindCompute;
        const uint64_t count = uint64_argument(*args, kRPVAssistantOptionNumHostTools);
        for(uint64_t i = 0; i < count; ++i)
        {
            tools.host_tools.push_back(
                string_argument(*args, kRPVAssistantOptionHostToolIndexed, i));
        }
    }
    AssistantSessionHandle* session = nullptr;
    try
    {
        session = new AssistantSessionHandle(tools);
    }
    catch(const std::exception&)
    {
        session = nullptr;
    }
    return reinterpret_cast<rocprofvis_assistant_session_t*>(session);
}

void
rocprofvis_assistant_session_free(rocprofvis_assistant_session_t* session)
{
    AssistantSessionRef session_ref(session);
    if(session_ref.IsValid())
    {
        delete session_ref.Get();
    }
}

rocprofvis_result_t
rocprofvis_assistant_ask_async(rocprofvis_assistant_session_t*    session,
                               rocprofvis_controller_arguments_t* question,
                               char const*                        api_key,
                               rocprofvis_controller_future_t*    future)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    AssistantSessionRef session_ref(session);
    ArgumentsRef        question_ref(question);
    FutureRef           future_ref(future);
    if(session_ref.IsValid() && question_ref.IsValid() && future_ref.IsValid())
    {
        Future& turn_future = static_cast<Future&>(*future_ref);
        // A future stands for one operation.
        if(!turn_future.IsValid())
        {
            result = ask(session_of(session_ref), *question_ref, api_key, turn_future);
        }
    }
    return result;
}

rocprofvis_result_t
rocprofvis_assistant_cancel(rocprofvis_assistant_session_t* session)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    AssistantSessionRef session_ref(session);
    if(session_ref.IsValid())
    {
        session_of(session_ref).Cancel();
        result = kRocProfVisResultSuccess;
    }
    return result;
}

rocprofvis_result_t
rocprofvis_assistant_clear(rocprofvis_assistant_session_t* session)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    AssistantSessionRef session_ref(session);
    if(session_ref.IsValid())
    {
        session_of(session_ref).Clear();
        result = kRocProfVisResultSuccess;
    }
    return result;
}

rocprofvis_result_t
rocprofvis_assistant_submit_host_reply(rocprofvis_assistant_session_t*    session,
                                       rocprofvis_controller_arguments_t* reply)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    AssistantSessionRef session_ref(session);
    ArgumentsRef        reply_ref(reply);
    if(session_ref.IsValid() && reply_ref.IsValid())
    {
        AssistantHostReply host_reply;
        host_reply.content = string_argument(*reply_ref, kRPVAssistantHostReplyContent);
        host_reply.settled =
            uint64_argument(*reply_ref, kRPVAssistantHostReplySettled) != 0;
        host_reply.skip_rest =
            uint64_argument(*reply_ref, kRPVAssistantHostReplySkipRest) != 0;
        const uint64_t call_id = uint64_argument(*reply_ref, kRPVAssistantHostReplyCallId);
        result = session_of(session_ref).SubmitHostReply(call_id, host_reply)
                     ? kRocProfVisResultSuccess
                     : kRocProfVisResultNotLoaded;
    }
    return result;
}

rocprofvis_assistant_model_list_t*
rocprofvis_assistant_model_list_alloc(void)
{
    AssistantModelListHandle* list = nullptr;
    try
    {
        list = new AssistantModelListHandle();
    }
    catch(const std::exception&)
    {
        list = nullptr;
    }
    return reinterpret_cast<rocprofvis_assistant_model_list_t*>(list);
}

void
rocprofvis_assistant_model_list_free(rocprofvis_assistant_model_list_t* list)
{
    AssistantModelListRef list_ref(list);
    if(list_ref.IsValid())
    {
        delete list_ref.Get();
    }
}

rocprofvis_result_t
rocprofvis_assistant_model_list_request(rocprofvis_assistant_model_list_t* list,
                                        char const* url, char const* api_key)
{
    rocprofvis_result_t   result = kRocProfVisResultInvalidArgument;
    AssistantModelListRef list_ref(list);
    if(list_ref.IsValid() && url != nullptr)
    {
        std::string key = string_or_empty(api_key);
        static_cast<AssistantModelListHandle*>(list_ref.Get())->Catalog().Request(url, key);
        AssistantWipeSecret(key);
        result = kRocProfVisResultSuccess;
    }
    return result;
}

rocprofvis_result_t
rocprofvis_assistant_url_get_origin(char const* url, char* buffer, uint32_t* length)
{
    return url != nullptr ? copy_string_out(AssistantUrlOrigin(url), buffer, length)
                          : kRocProfVisResultInvalidArgument;
}

rocprofvis_result_t
rocprofvis_assistant_url_get_deployment(char const* url, char* buffer, uint32_t* length)
{
    return url != nullptr ? copy_string_out(AssistantNamedDeployment(url), buffer, length)
                          : kRocProfVisResultInvalidArgument;
}

rocprofvis_result_t
rocprofvis_assistant_url_get_model_use(char const*                       url,
                                       rocprofvis_assistant_model_use_t* model_use)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(url != nullptr && model_use != nullptr)
    {
        switch(AssistantUrlModelUse(url))
        {
            case AssistantModelUse::kModelName:
                *model_use = kRPVAssistantModelUseName;
                break;
            case AssistantModelUse::kDeploymentId:
                *model_use = kRPVAssistantModelUseDeployment;
                break;
            case AssistantModelUse::kNotRead:
                *model_use = kRPVAssistantModelUseNone;
                break;
        }
        result = kRocProfVisResultSuccess;
    }
    return result;
}

rocprofvis_result_t
rocprofvis_assistant_url_is_cleartext(char const* url, uint64_t* cleartext)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(url != nullptr && cleartext != nullptr)
    {
        *cleartext = AssistantUrlIsCleartext(url) ? 1 : 0;
        result     = kRocProfVisResultSuccess;
    }
    return result;
}

rocprofvis_result_t
rocprofvis_assistant_redact_key(char const* api_key, char const* text, char* buffer,
                                uint32_t* length)
{
    rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
    if(text != nullptr)
    {
        std::string key      = string_or_empty(api_key);
        std::string redacted = text;
        AssistantRedactKey(key, redacted);
        AssistantWipeSecret(key);
        result = copy_string_out(redacted, buffer, length);
    }
    return result;
}

void
rocprofvis_assistant_shutdown(void)
{
    AssistantSession::Shutdown();
}

}
