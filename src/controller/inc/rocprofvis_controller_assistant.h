// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*
 * Ask Optiq: conversations with a language model about a trace. Built only with
 * ROCPROFVIS_ENABLE_AGENTIC_PROFILING.
 *
 * A session is one conversation. rocprofvis_assistant_ask_async starts a turn,
 * which runs on a thread of its own until the model has written its answer. The
 * caller polls the future as it would any other, and while it is pending also
 * polls the session with the generic getters, for two things:
 *
 *  - kRPVAssistantSessionStatus, a line saying what the turn is doing.
 *  - kRPVAssistantSessionHostCallId. When it is not zero, the model has called a
 *    tool the caller offered to run. The turn waits until the caller answers it
 *    with rocprofvis_assistant_submit_host_reply, however long that takes.
 *
 * Once the future completes, the answer or the error is on the session.
 */
typedef rocprofvis_handle_t rocprofvis_assistant_session_t;
typedef rocprofvis_handle_t rocprofvis_assistant_model_list_t;

/*
 * Which kind of trace a session is about. It settles what the model is told and
 * which tools exist.
 */
typedef enum rocprofvis_assistant_trace_kind_t : uint32_t
{
    kRPVAssistantTraceKindSystem  = 0,
    kRPVAssistantTraceKindCompute = 1,
} rocprofvis_assistant_trace_kind_t;

/*
 * Options for rocprofvis_assistant_session_alloc.
 */
typedef enum rocprofvis_assistant_session_options_t : uint32_t
{
    // rocprofvis_assistant_trace_kind_t (uint64). System when not set.
    kRPVAssistantOptionTraceKind = 0x16000000,
    // How many tools the caller runs for the session (uint64). None when not set.
    kRPVAssistantOptionNumHostTools,
    // Indexed name of a tool the caller runs (string). The model is told about
    // these and no other host tools, so leave out what the caller cannot do.
    kRPVAssistantOptionHostToolIndexed,
} rocprofvis_assistant_session_options_t;

/*
 * The question a turn answers, for rocprofvis_assistant_ask_async.
 */
typedef enum rocprofvis_assistant_question_properties_t : uint32_t
{
    // Base URL of an OpenAI-compatible or Azure-style endpoint (string). Required.
    kRPVAssistantQuestionEndpointUrl = 0x17000000,
    // Model name, or the Azure deployment id (string). See
    // rocprofvis_assistant_url_get_model_use for when it is needed.
    kRPVAssistantQuestionModel,
    // What the user asked (string). Required unless ExplainView is set.
    kRPVAssistantQuestionText,
    // Not zero to start the conversation over, and to ask for an overview when
    // there is no text (uint64).
    kRPVAssistantQuestionExplainView,
    // What the trace holds, for a model that has read none of it (string). Sent
    // only when the conversation does not carry it yet.
    kRPVAssistantQuestionBriefing,
    // The traces linked to this one (string). Sent only when it has changed.
    kRPVAssistantQuestionLinkedTraces,
} rocprofvis_assistant_question_properties_t;

/*
 * The result of a tool the caller ran, for rocprofvis_assistant_submit_host_reply.
 */
typedef enum rocprofvis_assistant_host_reply_properties_t : uint32_t
{
    // The kRPVAssistantSessionHostCallId being answered (uint64). Required.
    kRPVAssistantHostReplyCallId = 0x18000000,
    // What the model reads (string).
    kRPVAssistantHostReplyContent,
    // Not zero when the tool did exactly what was asked and nothing in the
    // content calls for another (uint64).
    kRPVAssistantHostReplySettled,
    // Not zero when the calls after this one were planned for a state it has
    // changed, such as which trace is in front. They are not run (uint64).
    kRPVAssistantHostReplySkipRest,
} rocprofvis_assistant_host_reply_properties_t;

/*
 * Properties of a session. All are read-only.
 */
typedef enum rocprofvis_assistant_session_properties_t : uint32_t
{
    __kRPVAssistantSessionPropertiesFirst = 0x19000000,
    // What the running turn is doing (string). Empty between turns.
    kRPVAssistantSessionStatus = __kRPVAssistantSessionPropertiesFirst,

    // The tool call waiting for the caller, or zero (uint64).
    kRPVAssistantSessionHostCallId,
    // Its tool (string), and its arguments as one JSON object (string).
    kRPVAssistantSessionHostCallName,
    kRPVAssistantSessionHostCallArguments,

    // The last turn's answer, as Markdown (string).
    kRPVAssistantSessionAnswer,
    // Not zero when it stops short, at the model's output limit (uint64).
    kRPVAssistantSessionAnswerCutOff,
    // Follow-up questions the model offered with it.
    kRPVAssistantSessionNumNextSteps,
    kRPVAssistantSessionNextStepIndexed,
    // Why the last turn has no answer (string). Empty when it has one.
    kRPVAssistantSessionErrorMessage,

    // Messages in the conversation, and their size in characters against the size
    // past which older tool results are shortened (uint64).
    kRPVAssistantSessionNumMessages,
    kRPVAssistantSessionHistoryCharacters,
    kRPVAssistantSessionHistoryLimitCharacters,
    // Characters every request carries besides the conversation (uint64).
    kRPVAssistantSessionOverheadCharacters,

    // Whether the endpoint reported token counts, and those it reported for the
    // last reply and for the whole conversation (uint64).
    kRPVAssistantSessionUsageReported,
    kRPVAssistantSessionLastPromptTokens,
    kRPVAssistantSessionLastCompletionTokens,
    kRPVAssistantSessionLastCachedReported,
    kRPVAssistantSessionLastCachedTokens,
    kRPVAssistantSessionTotalPromptTokens,
    kRPVAssistantSessionTotalCompletionTokens,
    kRPVAssistantSessionTotalRequests,
    __kRPVAssistantSessionPropertiesLast
} rocprofvis_assistant_session_properties_t;

/*
 * Properties of a model list. All are read-only.
 */
typedef enum rocprofvis_assistant_model_list_properties_t : uint32_t
{
    __kRPVAssistantModelListPropertiesFirst = 0x1A000000,
    // Not zero while a lookup is running (uint64). Reading this is what collects
    // a finished one, so read it first.
    kRPVAssistantModelListPending = __kRPVAssistantModelListPropertiesFirst,
    // Changes whenever the properties below do (uint64).
    kRPVAssistantModelListRevision,
    // The endpoint the names belong to (string).
    kRPVAssistantModelListUrl,
    kRPVAssistantModelListNumModels,
    kRPVAssistantModelListModelIndexed,
    __kRPVAssistantModelListPropertiesLast
} rocprofvis_assistant_model_list_properties_t;

/*
 * What an endpoint does with the model name.
 */
typedef enum rocprofvis_assistant_model_use_t : uint32_t
{
    // Names the model in the request, so one is needed.
    kRPVAssistantModelUseName = 0,
    // Becomes the deployment in an Azure path, so one is needed.
    kRPVAssistantModelUseDeployment = 1,
    // Is not read, because the URL already names a deployment.
    kRPVAssistantModelUseNone = 2,
} rocprofvis_assistant_model_use_t;

/*
 * Starts an empty conversation.
 * @param options rocprofvis_assistant_session_options_t, or null for a system
 * trace and no host tools
 * @returns The session or nullptr
 */
rocprofvis_assistant_session_t* rocprofvis_assistant_session_alloc(
    rocprofvis_controller_arguments_t* options);

/*
 * Cancels the session's turn, if one is running, and frees it. Does not wait for
 * the turn's connection to close.
 */
void rocprofvis_assistant_session_free(rocprofvis_assistant_session_t* session);

/*
 * Asks a question. One turn runs at a time in a session; several sessions can
 * each run one.
 * @param session The conversation the question belongs to
 * @param question rocprofvis_assistant_question_properties_t. Read before this
 * returns.
 * @param api_key The endpoint's key, or null for none. A parameter of its own so
 * that the only copy made is the turn's, which is wiped when the turn ends.
 * @param future A future not used before. Completes with
 * kRocProfVisResultSuccess once there is an answer, kRocProfVisResultCancelled,
 * or kRocProfVisResultUnknownError with kRPVAssistantSessionErrorMessage set.
 * rocprofvis_controller_future_cancel does not stop a turn; use
 * rocprofvis_assistant_cancel.
 * @returns kRocProfVisResultSuccess, kRocProfVisResultPending when a turn is
 * already running, or an error code.
 */
rocprofvis_result_t rocprofvis_assistant_ask_async(
    rocprofvis_assistant_session_t*    session,
    rocprofvis_controller_arguments_t* question,
    char const*                        api_key,
    rocprofvis_controller_future_t*    future);

/*
 * Ends the running turn, if any, and keeps the conversation. The turn's future
 * has completed by the time this returns. Never blocks.
 */
rocprofvis_result_t rocprofvis_assistant_cancel(rocprofvis_assistant_session_t* session);

/*
 * Cancels the running turn, if any, and forgets the conversation.
 */
rocprofvis_result_t rocprofvis_assistant_clear(rocprofvis_assistant_session_t* session);

/*
 * Answers the host tool call that is waiting.
 * @param reply rocprofvis_assistant_host_reply_properties_t
 * @returns kRocProfVisResultNotLoaded when the call is no longer waiting, which
 * is what a reply to a cancelled turn gets.
 */
rocprofvis_result_t rocprofvis_assistant_submit_host_reply(
    rocprofvis_assistant_session_t*    session,
    rocprofvis_controller_arguments_t* reply);

/*
 * The models an endpoint offers, looked up in the background. A list handle is
 * used from one thread.
 */
rocprofvis_assistant_model_list_t* rocprofvis_assistant_model_list_alloc(void);
void rocprofvis_assistant_model_list_free(rocprofvis_assistant_model_list_t* list);

/*
 * Looks an endpoint up and replaces what the list holds. A lookup already
 * running for the same URL and key is left to finish; any other is dropped.
 */
rocprofvis_result_t rocprofvis_assistant_model_list_request(
    rocprofvis_assistant_model_list_t* list, char const* url, char const* api_key);

/*
 * What an endpoint URL settles, for a front end that edits one or stores its key.
 * A string is returned as the generic getters return one: a null buffer or a zero
 * length asks for the byte count, and no terminator is written.
 *
 * origin: "scheme://host[:port]" in lower case, which is what a stored key
 * belongs to. Empty when the URL is not an http or https address.
 * deployment: the deployment an Azure path already names, or empty.
 * cleartext: not zero when the conversation would cross a network unencrypted.
 */
rocprofvis_result_t rocprofvis_assistant_url_get_origin(char const* url, char* buffer,
                                                        uint32_t* length);
rocprofvis_result_t rocprofvis_assistant_url_get_deployment(char const* url, char* buffer,
                                                            uint32_t* length);
rocprofvis_result_t rocprofvis_assistant_url_get_model_use(
    char const* url, rocprofvis_assistant_model_use_t* model_use);
rocprofvis_result_t rocprofvis_assistant_url_is_cleartext(char const* url,
                                                          uint64_t*   cleartext);

/*
 * Copies text with every occurrence of the key blanked, for text a front end is
 * about to show or store.
 */
rocprofvis_result_t rocprofvis_assistant_redact_key(char const* api_key, char const* text,
                                                    char* buffer, uint32_t* length);

/*
 * Cancels every turn still running and waits for all of their connections to
 * close. For a process on its way out, after its sessions are freed.
 */
void rocprofvis_assistant_shutdown(void);

#ifdef __cplusplus
}
#endif
