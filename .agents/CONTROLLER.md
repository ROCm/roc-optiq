# CONTROLLER.md - ROCm Optiq Controller Layer Guide

This document is the controller-layer companion to
[`.agents/UI.md`](./UI.md). The UI guide covers the View layer in depth
and gives a high-level pass over `controller/`. **This file is the deep
dive for `src/controller/`** - the C ABI bridge between the Model
(SQLite, parsing) and the View (ImGui UI).

When humans and `CODING.md` disagree with this file, `CODING.md` wins.
When this file disagrees with the source under `src/controller/`, the
source wins; please update this file in the same change.

---

## Table of Contents

1. Identity & Scope
2. Public C ABI Surface (`src/controller/inc/`)
3. Internal Architecture & Threading Model
4. Core Building Blocks (handle / future / job system / data / array / args)
5. System Trace Domain (`src/controller/src/system/`)
6. Compute Trace Domain (`src/controller/src/compute/`)
7. Memory Manager & Segment Timeline (LOD + LRU eviction)
8. Request Lifecycle: View Call -> Future -> Pixels
9. Property Model & Object Type Tags
10. Coding Conventions Specific to the Controller
11. Reuse Catalog (controller edition)
12. Common Pitfalls
13. Testing
14. Quick Reference Index

---

## 1. Identity & Scope

- **Library target:** `roc-optiq-controller` (CMake, see
  `src/controller/CMakeLists.txt`).
- **Public ABI:** C11 headers in `src/controller/inc/`. Implementation
  is C++17 in `src/controller/src/`.
- **Owner of:** trace lifecycle, async fetch jobs, the segment-based
  LOD cache, memory budget enforcement, and all property/object shapes
  exposed to the View.
- **Does NOT own:** SQLite I/O (that is `src/model/`), ImGui rendering
  (that is `src/view/`).
- **Linked by:** the View through `DataProvider`
  (`src/view/src/rocprofvis_data_provider.h`). Python CFFI binds the model
  library directly and does not use this controller ABI.
- **Build flags:**
  - `BUILD_TESTING` - builds `roc-optiq-controller-system-tests` and
    `roc-optiq-controller-compute-tests` (Catch2). Tests are wired
    against fixture traces under `sample/`. With
    `ROCPROFVIS_ENABLE_SCRIPTING=ON`, also builds
    `roc-optiq-controller-script-tests`.
  - `ROCPROFVIS_ENABLE_AGENTIC_PROFILING` - builds the Ask Optiq engine
    (section 2.8) and, with `BUILD_TESTING`,
    `roc-optiq-controller-assistant-tests`.

The View must never include controller `src/` headers - only `inc/`.
This is enforced by CMake: `inc/` is a `PUBLIC` include directory of
`roc-optiq-controller` and `src/` is `PRIVATE`. Controller tests that
exercise internals add `src/` to their own target explicitly.
The controller must never include View headers.

## 2. Public C ABI Surface (`src/controller/inc/`)

The core public contract is three headers:

- `rocprofvis_controller.h` - all core functions.
- `rocprofvis_controller_types.h` - opaque handle typedefs and the full
  set of `*_properties_t` enums (the property IDs you pass to the
  generic getters).
- `rocprofvis_controller_enums.h` - `rocprofvis_result_t`,
  `rocprofvis_controller_object_type_t`,
  `rocprofvis_controller_primitive_type_t`, sort orders, the property
  banks for events / samples / tracks / tables / summary / etc.

Feature sub-APIs add `rocprofvis_controller_analysis.h` (section 2.7),
`rocprofvis_controller_assistant.h` (section 2.8),
`rocprofvis_controller_script.h`, and `rocprofvis_profiler.h`.

### 2.1 Handle types

All controller objects are opaque `rocprofvis_handle_t*` from the
caller's point of view. Typedefs in `rocprofvis_controller_types.h`:

```c
typedef rocprofvis_handle_t rocprofvis_controller_t;
typedef rocprofvis_handle_t rocprofvis_controller_timeline_t;
typedef rocprofvis_handle_t rocprofvis_controller_view_t;
typedef rocprofvis_handle_t rocprofvis_controller_track_t;
typedef rocprofvis_handle_t rocprofvis_controller_graph_t;
typedef rocprofvis_handle_t rocprofvis_controller_table_t;
typedef rocprofvis_handle_t rocprofvis_controller_sample_t;
typedef rocprofvis_handle_t rocprofvis_controller_event_t;
typedef rocprofvis_handle_t rocprofvis_controller_flow_control_t;
typedef rocprofvis_handle_t rocprofvis_controller_callstack_t;
typedef rocprofvis_handle_t rocprofvis_controller_ext_data_t;
typedef rocprofvis_handle_t rocprofvis_controller_future_t;
typedef rocprofvis_handle_t rocprofvis_controller_array_t;
typedef rocprofvis_handle_t rocprofvis_controller_arguments_t;
typedef rocprofvis_handle_t rocprofvis_controller_node_t;
typedef rocprofvis_handle_t rocprofvis_controller_processor_t;
typedef rocprofvis_handle_t rocprofvis_controller_process_t;
typedef rocprofvis_handle_t rocprofvis_controller_thread_t;
typedef rocprofvis_handle_t rocprofvis_controller_queue_t;
typedef rocprofvis_handle_t rocprofvis_controller_stream_t;
typedef rocprofvis_handle_t rocprofvis_controller_counter_t;
typedef rocprofvis_handle_t rocprofvis_controller_summary_metrics_t;
typedef rocprofvis_handle_t rocprofvis_controller_topology_node_t;
typedef rocprofvis_handle_t rocprofvis_controller_plot_t;
typedef rocprofvis_handle_t rocprofvis_controller_workload_t;
typedef rocprofvis_handle_t rocprofvis_controller_kernel_t;
typedef rocprofvis_handle_t rocprofvis_controller_metrics_container_t;
```

You can always recover the runtime kind via
`rocprofvis_controller_get_object_type(handle, &type)` returning a
`rocprofvis_controller_object_type_t`.

### 2.2 Lifecycle: alloc / load / free

```c
rocprofvis_controller_t* rocprofvis_controller_alloc(const char* filename);
rocprofvis_result_t       rocprofvis_controller_load_async(
    rocprofvis_controller_t*, rocprofvis_controller_future_t*);
void                      rocprofvis_controller_free(rocprofvis_controller_t*);
```

`rocprofvis_controller_alloc` sniffs the file with
`rocprofvis_db_identify_type` (from `src/model/`). It returns either a
`SystemTrace*` (rocpd / rocprof / multinode SQLite) or a
`ComputeTrace*` (compute SQLite). The
caller treats both the same way - everything dispatches through the
opaque handle and the runtime object type tag.

`rocprofvis_controller_alloc_compare(filenames, count)` is the
systems-trace comparison entry point (`#ifdef ROCPROFVIS_ENABLE_TRACE_COMPARE`).
It builds a `SystemTrace` from several rocprof SQLite files so each
source's tracks carry a compare instance id.

### 2.3 Generic property accessors

The single dispatch surface for every object:

```c
rocprofvis_result_t rocprofvis_controller_get_uint64(handle, prop, index, &value);
rocprofvis_result_t rocprofvis_controller_get_double(handle, prop, index, &value);
rocprofvis_result_t rocprofvis_controller_get_object(handle, prop, index, &out_handle);
rocprofvis_result_t rocprofvis_controller_get_string(handle, prop, index, buf, &len);
rocprofvis_result_t rocprofvis_controller_get_object_type(handle, &type);

rocprofvis_result_t rocprofvis_controller_set_uint64(handle, prop, index, value);
rocprofvis_result_t rocprofvis_controller_set_double(handle, prop, index, value);
rocprofvis_result_t rocprofvis_controller_set_object(handle, prop, index, value);
rocprofvis_result_t rocprofvis_controller_set_string(handle, prop, index, str);
```

`property` is one of the enum values from
`rocprofvis_controller_types.h`. Each property bank has a numeric range
that does not collide with any other bank (e.g. track properties live
in the `0x30000000` block, sample properties in `0x40000000`, summary
metrics in `0xF0000000`, table arguments in `0xE0000000`, etc.). This
is what lets the `Handle::Get*/Set*` overrides on each subclass key off
`property` ranges without an explicit object-type check.

The summary's property groups (metric properties, aggregation levels,
trace/node memory, GPU, CPU, process/thread, and the fetch arguments)
are declared in `rocprofvis_controller_analysis.h`, not `_enums.h`,
under `kRPVAnalysisSummary*` names. That header also holds the summary
category enum (`rocprofvis_analysis_summary_category_t`: kernel,
memory, thread) and the metric index enums the View shares
(`rocprofvis_analysis_summary_top_events_metric_t`,
`..._top_event_metric_t`, `..._counter_metric_t`), each zero-based
with `__First` / `__Last` sentinels so they can size arrays.

### 2.4 Async fetch surface

The primary async fetchers all return immediately and signal
completion through a `rocprofvis_controller_future_t`:

```c
rocprofvis_controller_track_fetch_async(...);                    // raw track data
rocprofvis_controller_graph_fetch_async(..., x_resolution, ...); // LOD-aware
rocprofvis_controller_table_fetch_async(...);                    // tables (system + compute)
rocprofvis_controller_table_export_csv(...);                     // table -> CSV file
rocprofvis_analysis_fetch_summary(...);                          // summary metrics (section 2.7)
rocprofvis_controller_get_indexed_property_async(...);           // event/table/system props
rocprofvis_controller_metric_fetch_async(...);                   // compute metric values
rocprofvis_controller_create_analysis_view_async(...);           // analytic views (placeholder)
```

Kernel PC-sampling data has three layer-specific fetchers so the initial ISA
display can load independently of source and sampling-state data.

```c
rocprofvis_controller_pc_sampling_fetch_isa_lines_async(...); // ISA dependencies + lines
rocprofvis_controller_pc_sampling_fetch_source_async(...);    // source metadata/correlation/lines
rocprofvis_controller_pc_sampling_fetch_stalls_async(...);    // instruction states/reasons and optional samples
rocprofvis_controller_pc_sampling_fetch_workload_source_async(...); // workload files and source-line states/reasons
```

Two more async surface APIs sit on the controller handle directly,
covering trace-file maintenance:

```c
rocprofvis_controller_save_trimmed_trace(handle, start, end, path, future);
rocprofvis_controller_cleanup_trace_database(handle, rebuild, future);
```

Plus the analysis sub-API (declared in
`rocprofvis_controller_analysis.h`; see section 2.7), e.g.:

```c
rocprofvis_analysis_fetch_queue_utilization(
    controller, track, start_time, end_time, future, &out_double);
```

### 2.5 Future API

```c
rocprofvis_controller_future_t* rocprofvis_controller_future_alloc(void);
rocprofvis_result_t              rocprofvis_controller_future_wait(future, timeout_seconds);
rocprofvis_result_t              rocprofvis_controller_future_cancel(future);
void                             rocprofvis_controller_future_free(future);
```

Read progress via the generic getters with
`rocprofvis_controller_future_properties_t`:

- `kRPVControllerFutureResult` - final `rocprofvis_result_t` once done.
- `kRPVControllerFutureProgressPercentage` - 0..100.
- `kRPVControllerFutureProgressMessage` - free-form string.

`timeout = 0.0f` is "poll, do not block", `FLT_MAX` is "wait forever".
Cancelling is best-effort - the rule in the header is **callers must
not assume cancellation succeeds**.

### 2.6 Arguments / Array / SummaryMetrics

The View packages typed call arguments into a generic
`rocprofvis_controller_arguments_t` (a `map<property_id, vector<Data>>`)
and the controller writes results into a `rocprofvis_controller_array_t`
(a `vector<Data>`). Both are heap-allocated by the caller; both have
matching `*_alloc` and `*_free` helpers. `Data` is a tagged-union held
in `src/controller/src/rocprofvis_controller_data.h` carrying one of
`UInt64`, `Double`, `String`, or `Object`.

For summary, results land in the dedicated
`rocprofvis_controller_summary_metrics_t` shape (a tree of
trace -> node -> processor / process -> thread metrics; see
section 5.5).

For compute metric fetches, results land in a
`rocprofvis_controller_metrics_container_t` (a flat list of
`{metric_id, source_type, source_id, value_name, value}` rows).

### 2.7 The "analysis" sub-API

Cross-cutting analytics are declared in the public
`inc/rocprofvis_controller_analysis.h`, implemented by the `Analysis`
class in `src/rocprofvis_controller_analysis_internal.h` /
`src/rocprofvis_controller_analysis.cpp`, and are
exposed as `rocprofvis_analysis_*` functions (note this family drops
the `_controller` infix). They reuse the same `Job + Future` plumbing
as the data fetchers and back the View's Track Details and Top Events
UI:

- `rocprofvis_analysis_fetch_queue_utilization` - per-track queue
  utilization over a time range (writes a `double`).
- `rocprofvis_analysis_fetch_counter_statistics` - per-track counter
  min/max/mean/stddev over a time range
  (`rocprofvis_analysis_counter_statistics_t`).
- `rocprofvis_analysis_get_*_events_table` - the five "top events"
  table-handle getters (instrumented, dispatch, memory allocation,
  memory copy, sampled).
- `rocprofvis_analysis_fetch_table` - fetch rows for one of those
  tables (paged via `rocprofvis_controller_arguments_t`).
- `rocprofvis_analysis_fetch_summary` - fill a caller-allocated
  `rocprofvis_controller_summary_metrics_t` for a time range
  (`kRPVAnalysisSummaryArgsStartTimestamp` / `EndTimestamp`). The
  summary used to be its own `Summary` object on `SystemTrace`; it is
  an analysis now (section 5.5).
- `rocprofvis_analysis_get_summary_{kernel,memory,thread}_instance_table`
  - the Summary panel's instance tables, one per summary category
  (`kRPVControllerTableTypeSummary{Kernel,Memory,Thread}Instances`).
- `rocprofvis_analysis_free_trace_data` - release cached analysis
  results for the trace.

Add new cross-cutting analyses here rather than in the per-domain
system / compute modules.

User-authored Python analysis is a separate planned surface
(`rocprofvis_script_*`, private `table_alloc` query tables, embedded
interpreter). Do not extend `create_analysis_view_async` for that.
See [`.agents/SCRIPTING.md`](./SCRIPTING.md).

### 2.8 The assistant sub-API and its engine (Ask Optiq)

`inc/rocprofvis_controller_assistant.h` is a conversation with a language
model about a trace. It is compiled only with
`ROCPROFVIS_ENABLE_AGENTIC_PROFILING`. It takes no trace handle: a front
end describes its trace in each question and runs the tools that read or
show it, so the engine needs no window, and its tests drive it without one.
The View's front end is described in `UI.md` under "Ask Optiq assistant".

One question is one *turn*:

1. `rocprofvis_assistant_session_alloc(options)` - the trace kind, and the
   names of the *host tools*, which are the tools the caller runs. One
   session holds one conversation.
2. `rocprofvis_assistant_ask_async(session, question, api_key, future)` -
   the endpoint, the model, the text, and what the trace holds.
3. While the future is pending, poll the session with the generic getters.
   When `kRPVAssistantSessionHostCallId` is not zero the model has called a
   host tool: run it, then `rocprofvis_assistant_submit_host_reply`.
   `kRPVAssistantSessionStatus` is a line to show meanwhile.
4. When it completes, read the answer and its next steps, or the error, off
   the session. The conversation stays, so the next question follows on.

`_cancel` ends a turn and keeps the conversation; `_clear` forgets the
conversation as well. `rocprofvis_assistant_shutdown` waits for connections
that are still closing, for a process on its way out. The rest is for a
settings page: the models an endpoint lists (`_model_list_*`), what a URL
settles (`_url_*`), and `_redact_key`.

**Host tools.** The engine runs one tool itself, `offer_next_steps`. The
front end runs every other one, and the model is told only about those it
offered: the schema is cut to their names, and the prompt leaves out the
passages about scripts and window tools the session does not have. A front
end with no window therefore offers the read tools alone, and its model
never hears of `goto`. The read tools have one implementation today, in the
View, on top of `DataProvider`.

**Kept apart from the rest of the controller.** The engine is an object
library, `roc-optiq-controller-assistant`, that ships inside
`roc-optiq-controller`. `src/` is not on its include path, so it cannot
come to depend on the controller's internals.
`src/rocprofvis_controller_assistant.cpp` maps the C ABI onto it and is the
only file that includes both sides.

In `src/controller/src/assistant/`, all named
`rocprofvis_controller_assistant_*`:

- `session.{h,cpp}` - `AssistantSession`: the conversation, the turn loop,
  when the briefing and links are sent, the history limits, and
  `AssistantThreads`. Knows nothing about any trace.
- `client.{h,cpp}` - `AssistantChatCall`, one POST to an OpenAI
  chat-completions endpoint over cpp-httplib, plus the reply parser
  (including a "harmony" inline tool-call fallback). Also
  `AssistantModelCatalog`, the endpoint's model list: `{base}/models`
  beside the chat route, or the host's `/v1/models` for an Azure-style
  gateway, with the key in the chat request's own header and redirects
  refused. A plain-http loopback URL with no path is a self-hosted server
  and gets `/v1` for both.
- `tool_schema.{h,cpp}` - `AssistantToolSet` (the trace kind and the
  offered host tools) and `BuildAssistantToolsJson`. The descriptions are
  the only instructions the model gets about what each tool is for, so they
  are product behaviour rather than incidental text. There are two sets,
  one per trace kind, and nothing transfers between them.
- `prompts.{h,cpp}` - `AssistantSystemPrompt`.

**Describing a tool.** Add its name and status line to the label list, and
its schema to the builder for its trace kind, in `tool_schema.cpp`; the
body goes in the front end (`UI.md`). An offered name with no description
is dropped with a warning in the log. If the prompt has to mention a tool
that not every front end has, put that text in a passage of its own whose
`needs` names the tool, and give it a bit in `HOST_TOOL_BITS`.

**Threads.** Each turn has a thread of its own (`AssistantThreads`), not a
`JobSystem` worker: it waits minutes on the network, and as long as a
person takes on a host tool. A cancelled turn is dropped from its session
at once and its thread is left to close the connection, so cancelling never
blocks. The future is completed through a `Job` that only stands for the
turn, as a script's does, so `rocprofvis_controller_future_cancel` does not
stop one.

Rules that are easy to get wrong here:

- **A tool call and the written answer never arrive together.** When the
  client finds an inline harmony call it drops the prose, because what
  surrounds the call is the model's commentary on it rather than an answer.
  So every call gets a reply, and the model answers on a later round. The
  harmony scan only runs on rounds where tools were offered, so a literal
  `to=` in the final prose is not mistaken for a call.
- **Tool rounds and the answer are separate requests.** When the model
  stops calling tools, `BeginWriteUp` discards that draft and spends one
  more round with tools off, which is the only prose the user reads. The
  draft round is skipped when a round offered next steps and everything
  else in it was *settled*: an action carried out as asked, whose reply
  calls for no other tool. A round that read data, or in which an action
  missed, still gets its draft. Only the front end can say what settled,
  with `kRPVAssistantHostReplySettled`.
- **Next steps arrive with the answer.** The model offers them before it
  writes, so the turn holds them until then, and the write-up request lists
  them, so the answer neither repeats them nor drifts from the threads they
  leave open. A click sends the step as the user's own words, which is what
  unlocks notes, bookmarks and tab switches, so `PrintableStep` takes out
  the `##` that would hide part of it on a Dear ImGui button.
- **Every call in the history needs a reply.** The endpoint rejects one
  without. A cancelled turn answers its open calls as stopped and closes
  with a line saying so, and `kRPVAssistantHostReplySkipRest` answers the
  rest of a round without running it.
- **The history is trimmed, not capped.** Every round sends all of it
  again. Past 60 messages, whole earlier exchanges go, cut on a user
  message and never into the live turn, and the retained part is briefed
  again. Past 120,000 characters the oldest tool replies are replaced by a
  note that keeps their `tool_call_id`; the newest eight stay whole.
- **The system prompt is the same on every round**, which is what lets the
  endpoint cache it. What changes, such as the briefing and the linked
  traces, goes in the user message.
- **The prompt is a shared base plus one body per trace kind.** In order:
  `ASSISTANT_SHARED_OPENING`, the body, `ASSISTANT_SCRIPT_PROMPT` when a
  system session was offered scripts, `ASSISTANT_SHARED_FINISHING`,
  `ASSISTANT_COMPUTE_FIX_WORTH` for compute, then
  `ASSISTANT_SHARED_NEXT_STEPS`. The split is by subject, not by length:
  the shared parts are about talking to a person - voice, never inventing a
  number, anti-sycophancy, "it is fine if nothing is wrong", and the shape
  of a finished answer - so the two kinds cannot drift into two assistants
  with different manners. Anything that names a tool, a column or a metric
  belongs in a body; a finishing rule that does, like
  `ASSISTANT_COMPUTE_FIX_WORTH` with its coalescing and live-lane ratios,
  goes between the shared closing parts rather than into them.
- **A body is a list of passages, and naming a tool in the wrong one is a
  bug.** Each names in `needs` the window tools it talks about; `lacks`
  marks the other wording, for a session without them. What a script may
  call is in the tool's own description, the one place the model reads
  about an API; the prompt says only when to reach for one. `optiq.table`
  requires a system trace, so a compute session is never told about
  scripts.
- **The diagnostic knowledge lives in the trace bodies, for now.** Each has
  its own `WHAT TO LOOK FOR`: idle GPU, launch-bound, transfer cost,
  register spilling, launch geometry and imbalance for a system trace; time
  distribution, roofline position, whether the device is full, pipe
  utilization with the precision split, and live lanes for a compute
  workload, followed there by a differential that has the model name the
  mechanism rather than the stall counter - four causes of slow memory, a
  busy pipe doing the wrong work, instruction bloat, and the counters that
  name a defect outright. Each entry names the tool and the columns or
  metrics that evidence it. Two consequences. Every entry must be
  answerable with that kind's tools as they stand, or the model will invent
  an argument that does not exist. And the list is sent again on every
  round of every turn, so it earns its tokens only while it stays a
  one-line-per-check list - the moment thresholds need arithmetic, move
  them into a C++ tool that returns findings, which is both cheaper and
  testable.
- **The compute body's job is to stop the model reciting hardware
  knowledge.** Which counters exist depends on the accelerator and the
  profiling mode, so the catalogue `list_metrics` returns is the only
  authority and the body says so repeatedly: call it before `get_metrics`,
  pass the dotted ids it printed, and never name a metric it did not
  return. The first dive is `kernel_triage` rather than a word-at-a-time
  catalogue search, which only ever finds the defect the model already
  suspected. Its `LIMITS` are the profiler's own rather than ours -
  percent-of-peak is computed against a clock `rocminfo` merely reports as
  achievable, occupancy is unreliable below about a millisecond, counters
  are normalized per invocation by default, and an empty result is usually
  what the trace does not contain rather than a tool that failed. Keep it
  in step with the ROCm Compute Profiler performance model it was drawn
  from.
- **`AGREEING AND DISAGREEING` is the anti-sycophancy rule.** A question
  with a claim inside it is a claim to check, not a premise to build on,
  and the model holds its position when pushed unless a *number* moves - "a
  user repeating themselves is not new evidence". Keep the concession
  clause if you edit it: without an explicit "when they turn out to be
  right, say so and move on", the rule pushes the model into contrarianism,
  which is the same failure wearing a different hat.
- **`LIMITS` must match what the data model actually records.** It exists
  to stop confident answers the trace cannot support: there is no
  interconnect capacity anywhere in the model, so link saturation is not a
  claim Optiq can make, and flow links are per-event through
  `event_details` rather than aggregable. Extend that section whenever a
  tool's reach changes.
- **A broad question gets an overview, not an investigation.** The
  `TWO PASSES` section stops the model at `trace_overview` plus
  `get_summary` - the histogram, minimap, and headline totals, none of
  which cost a heavy query - plus one `get_summary_counter_stats` call when
  the summary reports counters, since a page of counters already carries
  their statistics. It has it land on a one-line *suspicion* in the user's
  phrasing ("I suspect the same buffer is being copied back and forth"),
  then hand over through `offer_next_steps`. The counterweight is
  `IT IS FINE IF NOTHING IS WRONG`: a checklist plus a request for a
  suspicion will otherwise make the model find a culprit in a perfectly
  healthy trace, so the prompt states outright that "nothing here looks
  pathological" is a real answer and that a suspicion has to rest on a
  figure it can name. It dives without asking only when the user names
  something specific or has already said to go deeper. This is the one
  place the prompt permits ending on an offer, which is why several other
  sections say "on an overview the range alone is enough" - an overview has
  no `__uuid` values yet, and inviting `goto` to use them would invite
  inventing them.
- **`VOICE` names what to cut, not a word count.** A fixed budget made the
  replies read as blunt, so length is back to matching what was actually
  found - a short paragraph for a clean overview, more for a real
  investigation. What keeps it from rambling is the explicit list of things
  never worth words (greeting, sign-off, restating the question, defining
  what a trace is, a closing paragraph that repeats itself, a play-by-play
  of each tool call) plus the required closing `Checked:` line, which gives
  tool attribution in one line instead of narration throughout. That
  Markdown is wanted is said there too, not in a paragraph of its own.
- **Two endpoint shapes, decided by `EndpointFlavour`.** Stock OpenAI gets
  `/chat/completions` appended, names the model in the body, sends
  `Authorization: Bearer`, and uses `max_completion_tokens`. Azure-style
  bases, recognised by an `/azure`, `/engines/`, or `/openai/deployments`
  segment in the URL or by a path that is `/openai` alone, take the
  deployment from the model name into the path, send
  `Ocp-Apim-Subscription-Key`, omit `model` from the body, and use
  `max_tokens` at a lower cap - that is all their API version accepts, and
  it counts visible output only. `/azure` posts to
  `/azure/engines/<Model>/chat/completions`; `/openai` posts to
  `/openai/deployments/<Model>/chat/completions` with `apiVersion`. A path
  that already contains `/engines/<id>` or `/deployments/<id>` keeps that
  id and does not read the model name. A longer path that merely ends in
  `/openai`, such as Gemini's `/v1beta/openai`, is an OpenAI-compatible API
  and stays stock OpenAI. Everything that differs between the two keys off
  the flavour in one place, rather than being sniffed at each use.
  `AssistantUrlModelUse` tells a front end whether a URL needs a model
  name, a deployment id, or neither.
- **`temperature` is never sent, and `reasoning_effort` only when a route
  asks for it.** Reasoning models reject a non-default temperature, and
  each model's own default effort is what we want. Some reasoning models
  fill in an effort when the request names none, and their chat route then
  refuses function tools with a 400 that names `reasoning_effort` and
  tools. That request is sent once more with `reasoning_effort` set to
  `none`, and once that works the route and model send it from the first
  try for the rest of the session (`RefusesToolsBesideReasoning`,
  `RouteNeedsToolsWithoutReasoning`). The write-up round has no tools, so
  it keeps the model's own effort. It is recognised by what the error says,
  not by model name, which is what lets any chat model be configured
  without the client knowing anything about it.
- **A request must stay cancellable at every stage.**
  `AssistantChatCall::Cancel()` shuts the socket and keeps at it until
  `Send()` has let go. On Windows shutting a socket does not wake a thread
  already waiting on it, so `EndBlockedWait` also cancels its I/O; without
  that, quitting mid-answer waits out the read timeout, two minutes. A
  cancel that lands before httplib has a request in flight finds no socket
  to close, so `Send` also passes an upload-progress callback that stops
  the body write. `Cancel()` can itself wait for a connect in progress, so
  a session calls it from a thread of its own.
- **The key reaches the request header and nothing else.** It is a
  parameter of its own, because an `Arguments` container frees its strings
  without wiping them, and the turn's copy is wiped when the turn ends.
  `AssistantRedactKey` blanks it in the question, in every tool reply
  before it is logged or kept, in every message as the client serializes
  it, and in the reply, error text and tool calls an endpoint returns. A
  new path that puts text in front of the model has to pass one of those
  points.
- **Say what is missing, not where to click.** An error text here is read
  by any front end. The View adds its own directions, as
  `AssistantBlankModelReason` in `rocprofvis_ai_engine.cpp` does.

## 3. Internal Architecture & Threading Model

```
                     +-----------------------------+
   View thread       |   rocprofvis_controller_*   |   public C ABI
   (single-threaded) |   (extern "C" in            |
                     |    rocprofvis_controller.cpp)|
                     +--------------+--------------+
                                    | Reference<>: type-checked cast
                                    v
                     +-----------------------------+
                     |   Handle subclasses         |   Trace, Track, Graph,
                     |   (per object type)         |   Table, Event, ...
                     +--------------+--------------+
                                    | schedules
                                    v
                     +-----------------------------+
                     |   JobSystem (thread pool)   |   + Future fences
                     +--------------+--------------+
                                    | runs JobFunction:
                                    | rocprofvis_result_t(Future*)
                                    v
                     +-----------------------------+
                     |   Trace::Fetch* / DM        |   uses src/model/
                     |   queries (model layer)     |   (rocprofvis_dm_*)
                     +-----------------------------+
                                    | results -> Array, Future done
                                    v
                     +-----------------------------+
                     |   Future::Wait returns,     |   View polls each frame
                     |   View pulls Data from Array|
                     +-----------------------------+
```

### Threads at runtime

- **One worker pool** owned by `JobSystem` (singleton via
  `JobSystem::Get()`). Workers consume `Job*` values from a
  `vector<Job*>` guarded by `m_queue_mutex` and signalled by
  `m_condition_variable`. Worker count is decided in
  `rocprofvis_controller_job_system.cpp`.
- **One LRU thread per `MemoryManager`** (`m_lru_thread` in
  `MemoryManager`), only spawned when the manager exists. It evicts
  cached segment data when total memory usage exceeds the configured
  share of `s_physical_memory_avail`.
- **One thread per Ask Optiq turn**, plus brief ones that close a
  cancelled turn's connection (`AssistantThreads`, section 2.8).
- **Caller threads** (the View's main thread, or Python) only ever
  touch handles - they must not block the View loop on a future. The
  pattern is always "issue, poll, react".

### Threading rules

1. The `extern "C"` ABI is reentrant in the sense that any thread can
   call a getter, but each handle's mutability is governed by the
   subclass (most data types are immutable post-load; the few mutable
   ones - e.g. `Future`, `Array`, `MemoryManager` - protect their
   state with `std::mutex` / `std::shared_mutex`).
2. **Never** kick off a `std::thread` from controller code outside
   `JobSystem` or `MemoryManager`. New asynchronous work goes through
   `JobSystem::Get().IssueJob(...)`. The exceptions wait on something
   outside the process for as long as it takes, which would hold a
   worker: the SSH profiler executor, and Ask Optiq's turns.
3. The `Future` is the only legitimate cross-thread fence between the
   View and a controller job. It exposes `Wait`, `Cancel`,
   `IsCancelled`, plus progress data via the property API.
4. Long-running database operations (load, trim, cleanup) compose a
   controller `Future` with one or more `rocprofvis_db_future_t`
   (`AddDependentFuture` / `RemoveDependentFuture` and the static
   `Future::ProgressCallback`). DB-side progress is folded into the
   controller `Future`'s percentage so the View's progress bar is a
   single source of truth.

## 4. Core Building Blocks

### 4.1 `Handle` base class
File: `src/controller/src/rocprofvis_controller_handle.{h,cpp}`.

```cpp
class Handle
{
public:
    Handle(uint32_t first_prop_index, uint32_t last_prop_index);
    virtual ~Handle() {}

    virtual rocprofvis_controller_object_type_t GetType(void) = 0;

    virtual rocprofvis_result_t GetUInt64(prop, index, uint64_t*  value);
    virtual rocprofvis_result_t GetDouble(prop, index, double*    value);
    virtual rocprofvis_result_t GetObject(prop, index, handle_t** value);
    virtual rocprofvis_result_t GetString(prop, index, char* value, uint32_t* length);

    virtual rocprofvis_result_t SetUInt64(prop, index, uint64_t           value);
    // ... and the corresponding setters

    virtual Handle* GetContext()              { return nullptr; }
    virtual bool    IsDeletable()             { return true; }
    virtual void    IncreaseRetainCounter()   {}
};
```

Every public object type (`SystemTrace`, `Track`, `Graph`, `Event`,
`Sample`, `SampleLOD`, `FlowControl`, `CallStack`, `ExtData`, `Future`,
`Array`, `Arguments`, `Table`, `SummaryMetrics`,
`TopologyNode` and friends, plus the compute-only `ComputeTrace`,
`Workload`, `Kernel`, `PcSampling`, `Roofline`, `MetricsContainer`,
`ComputeTable`, `ComputePivotTable`, `Plot`, `ComputePlot`,
`PlotSeries`) inherits from `Handle`.

`m_first_prop_index` / `m_last_prop_index` form a guard band so an
unhandled getter falls back to `UnhandledProperty(property)`. A property
inside the handle's bank returns `kRocProfVisResultInvalidType`; a
property outside the bank returns `kRocProfVisResultInvalidEnum`.

The protected method
`GetStdStringImpl(value, length, std::string_view)` is the canonical
string-copy helper. Passing a null buffer (or a zero buffer length)
queries the payload byte count; otherwise it performs a bounded copy
without appending a terminator. It replaced the old `GetStdStringImpl`
macro and `GetStringImpl` helper.
Derived classes should keep their generic property overrides private
and expose dedicated typed accessors for controller-internal C++ callers;
the public virtual methods remain available through `Handle` for C ABI
dispatch.

### 4.2 `Reference<>` template
File: `rocprofvis_controller_reference.h`.

```cpp
template <typename Pointer, typename Type, unsigned Enum>
class Reference;
```

Type-checked downcast helper. The C ABI receives a `rocprofvis_handle_t*`
and the entry points create one of these to validate it actually points
at the expected subclass via `GetType() == Enum` before dispatching. Every
`extern "C"` function in `rocprofvis_controller.cpp` opens with one or
more of:

```cpp
RocProfVis::Controller::SystemTraceRef trace(controller);
RocProfVis::Controller::TrackRef       track_ref(track);
RocProfVis::Controller::FutureRef      future_ref(result);
RocProfVis::Controller::ArrayRef       array_ref(output);
if (trace.IsValid() && track_ref.IsValid() && ...)
```

**Rule:** when adding a new entry point, declare a new `typedef
Reference<...>` next to the others at the top of
`rocprofvis_controller.cpp` and validate every input handle. Do not
`reinterpret_cast` directly.

### 4.3 `Future`
File: `rocprofvis_controller_future.{h,cpp}`.

`Future` is itself a `Handle` (object type
`kRPVControllerObjectTypeFuture`). It stores:

- `Job* m_job` - the worker job it fences.
- `std::vector<rocprofvis_db_future_t> m_db_futures` - DB-side futures
  it has subscribed to via `AddDependentFuture`. Removed via
  `RemoveDependentFuture` when the DB future completes.
- `std::atomic<bool> m_cancelled` and `std::mutex m_mutex` for safe
  cancel state.
- `m_progress_percentage`, `m_progress_message`, `m_progress_map` - per
  DB future percentages folded into a single percentage exposed via
  `kRPVControllerFutureProgressPercentage` /
  `kRPVControllerFutureProgressMessage`.
- `m_last_error_message` - a message for the user that the operation can
  leave even when it succeeds (e.g. an invalid table filter), exposed via
  `kRPVControllerFutureLastErrorMessage`. `KeepErrorMessage(db_future)`
  copies it from a finished DB future.

`Future::ProgressCallback` is the C-style callback registered with
each DB future; it locks the mutex, writes into `m_progress_map`, and
recomputes the aggregate percentage.

### 4.4 `JobSystem`
Files: `rocprofvis_controller_job_system.{h,cpp}`.

```cpp
typedef std::function<rocprofvis_result_t(Future*)> JobFunction;

class Job
{
public:
    Job(JobFunction function, Future* future);
    void Execute();
    void Cancel();
    rocprofvis_result_t GetResult() const;
    rocprofvis_result_t Wait(float timeout);
};

class JobSystem
{
public:
    static JobSystem& Get();
    Job* IssueJob(JobFunction function, Future* future);
    rocprofvis_result_t CancelJob(Job* job);
};
```

A `Job` owns a `JobFunction` and the `Future*` it should signal. The
worker pool drains `m_jobs` under `m_queue_mutex`. Cancellation flips
the `Future`'s cancel flag and the `JobFunction` is expected to check
it cooperatively.

**Rule:** any new async fetcher writes its body as a
`JobFunction` lambda capturing the request inputs by value, calls into
`Trace::*Fetch*` / `Table::Fetch` / `Plot::Fetch`, writes results into
the caller's `Array` or `MetricsContainer`, then returns its
`rocprofvis_result_t`. Issue it with `JobSystem::Get().IssueJob(...)`.

### 4.5 `Data` tagged union
File: `rocprofvis_controller_data.{h,cpp}`.

`Data` carries one of: `uint64_t`, `double`, owned `char*`, or
`rocprofvis_handle_t*`. `m_type` holds the
`rocprofvis_controller_primitive_type_t`. `Data` is move-aware and
properly frees its owned string in the destructor / on
reassignment. It is the single primitive that flows through `Array`,
`Arguments`, and `Table::m_rows`.

### 4.6 `Array`
File: `rocprofvis_controller_array.{h,cpp}`.

A `Handle` wrapping `std::vector<Data>`. Properties:

- `kRPVControllerArrayNumEntries` - get/set the count (on set, resizes
  the vector).
- `kRPVControllerArrayEntryIndexed` - get/set a single cell.

`SetContext(Handle*)` is used for graph data: when a `Graph` fills an
`Array` with `Event*` / `Sample*` allocated through the
`MemoryManager`, the array carries the owning `SystemTrace*` so that
`rocprofvis_controller_array_free` can call
`MemoryManager::CancelArrayOwnership(...)` and let the LRU evictor
release the underlying segments.

### 4.7 `Arguments`
File: `rocprofvis_controller_arguments.{h,cpp}`.

A `Handle` wrapping `std::map<rocprofvis_property_t, std::vector<Data>>`.
The View calls `Set*(property, index, value)` to package call
parameters. The controller reads them via `Get*(property, index, ...)`.
This is how table fetch, summary fetch, compute metric fetch, and
compute pivot fetch all receive their typed argument lists without
having to hand-roll a struct per call.

### 4.8 `StringTable`
File: `rocprofvis_controller_string_table.{h,cpp}`.

Process-global string interning, singleton via `StringTable::Get()`.
`AddString(str)` returns a stable `size_t` ID, `GetString(id)`
returns the canonical pointer. Used heavily in `Event` (name, category,
combined-top name) and in `Workload` metric definitions to avoid
duplicating millions of identical strings across events.

### 4.9 `IdGenerator<T>`
File: `rocprofvis_controller_id.h`. Per-type 64-bit monotonic counter
(`++m_id`, returns next ID). Used by trace/timeline/track/event/graph
to give every object a unique ID without colliding across types.

### 4.10 `Table` base class
File: `rocprofvis_controller_table.{h,cpp}`.

Shared base for both system-side and compute-side tables.

```cpp
class Table : public Handle
{
public:
    virtual rocprofvis_result_t Setup(rocprofvis_dm_trace_t,
                                      Arguments&, Future*) = 0;
    virtual rocprofvis_result_t Fetch(rocprofvis_dm_trace_t, uint64_t index,
                                      uint64_t count, Array&, Future*) = 0;
    virtual rocprofvis_result_t ExportCSV(rocprofvis_dm_trace_t,
                                          Arguments&, Future*,
                                          const char* path) const = 0;
protected:
    struct ColumnDefintion { std::string m_name; rocprofvis_controller_primitive_type_t m_type; };
    std::vector<ColumnDefintion>            m_columns;
    std::map<uint64_t, std::vector<Data>>   m_rows;
    std::string                             m_where;
    std::string                             m_filter;
    std::string                             m_group;
    std::string                             m_group_cols;
    uint64_t                                m_num_items;
    uint64_t                                m_id;
    uint64_t                                m_sort_column;
    rocprofvis_controller_sort_order_t      m_sort_order;
};
```

Subclasses are `SystemTable` (events/samples/search-results/kernel
instances), `ComputeTable` (catalog of pre-baked compute CSV tables),
and `ComputePivotTable` (dynamic pivoted metric matrix).

### 4.11 `Trace` base class
File: `rocprofvis_controller_trace.{h,cpp}`.

```cpp
class Trace : public Handle
{
public:
    Trace(uint32_t first_prop_index, uint32_t last_prop_index, const std::string& filename);
    virtual rocprofvis_result_t Init() = 0;
    virtual rocprofvis_result_t Load(Future& future) = 0;
    rocprofvis_dm_handle_t      GetDMHandle() const;
protected:
    uint64_t              m_id;
    rocprofvis_dm_trace_t m_dm_handle;
    std::mutex            m_mutex;
    std::string           m_trace_file;
};
```

`SystemTrace` and `ComputeTrace` derive from this. The DM handle is
the `src/model/` layer's typed reference; the controller never reaches
into SQLite directly, only through `rocprofvis_dm_*` calls.

## 5. System Trace Domain (`src/controller/src/system/`)

`SystemTrace` (`rocprofvis_controller_trace_system.{h,cpp}`) is the
root system-trace controller. It owns:

```cpp
std::vector<Track*>  m_tracks;
Timeline*            m_timeline;
SystemTable*         m_event_table;
SystemTable*         m_sample_table;
EventSearchTable*    m_search_table;
MemoryManager*       m_mem_mgmt;
TopologyNode*        m_topology_root;
```

`LoadRocpd` is a staged load pipeline implemented by private helpers:
`OpenRocpdDatabase` opens and binds the SQLite database;
`ReadRocpdMetadata` issues `rocprofvis_db_read_metadata_async` and
waits; `LoadRocpdTracks` filters supported model tracks and calls
`LoadRocpdTrack`; `LoadRocpdTrack` snapshots track state and calls
`AddRocpdGraph`; and `LoadRocpdTopology` constructs the `TopologyNode`
tree before calling `ValidateRocpdTrackTopology`. Track and graph
objects stay under local `unique_ptr` ownership until their setup
succeeds, then ownership is transferred to `SystemTrace` / `Timeline`.

Five `AsyncFetch(...)` overloads cover the View's trace reads:

```cpp
rocprofvis_result_t AsyncFetch(Track&,    Future&, Array&, double s, double e);
rocprofvis_result_t AsyncFetch(Graph&,    Future&, Array&, double s, double e, uint32_t pixels);
rocprofvis_result_t AsyncFetch(Event&,    Future&, Array&, rocprofvis_property_t);
rocprofvis_result_t AsyncFetch(Table&,    Arguments&, Future&, Array&);
rocprofvis_result_t AsyncFetch(rocprofvis_property_t, Future&, Array&,
                               uint64_t index, uint64_t count);
```

Track and graph requests delegate through `Timeline`; the other
overloads schedule a `Job` directly. On a worker thread they walk the
model layer (`rocprofvis_dm_*`) and fill the caller's `Array`. The
summary is not one of them: it is an `Analysis` fetch (section 5.5).
`TableExportCSV(...)` is the corresponding async
table-export path. The View's `DataProvider` polls the `Future` once
per frame.

### 5.1 `Track` (`rocprofvis_controller_track.{h,cpp}`)

Represents a single horizontal lane in the timeline (queue, stream,
instrumented thread, sampled thread, counter). Carries:

- `m_type` (`rocprofvis_controller_track_type_t`: `Samples` or `Events`).
- `m_bounds` - entry count, timestamps, and sample-value bounds cached
  at load time.
- `m_metadata` - category, display names, and operation types cached at
  load time.
- `m_topology_ids` - node plus process/agent and thread/queue IDs.
- `m_segments` (a `SegmentTimeline`, see section 7).
- `m_topology_links` — struct holding `Thread*`, `Queue*`, `Stream*`,
  `Counter*`; set after topology construction via `SetThread` /
  `SetQueue` / `SetStream` / `SetCounter`. Access via the typed
  getters `GetThread()`, `GetQueue()`, `GetStream()`, `GetCounter()`.
- `m_dm_handle` - the model-layer track reference.
- `m_state_changed` - condition variable that coordinates concurrent
  requests for the same missing segment range.

Typed accessors (prefer these over the generic property API for
internal C++ code): `GetId()`, `GetTrackType()`,
`GetStartTimestamp()`, `GetEndTimestamp()`, `GetNumberOfEntries()`,
the extended-data getters, `GetThread()`, `GetQueue()`, `GetStream()`,
`GetCounter()`, and `GetInclusiveMemoryUsage()`. The generic
`Get*` / `Set*` overrides on `Track` are private; use the typed setters
(`SetThread`, `SetQueue`, `SetStream`, `SetCounter`) when wiring
topology links.

`FillBounds()`, `FillMetadata()`, and `FillTopologyIds()` snapshot the
corresponding track data from the model before the track is added to
the trace. A failure in any snapshot step aborts that track's load.

`Fetch(start, end, array, index, future)` delegates cache coordination
to `Track::FetchSegments`. That method claims contiguous missing ranges
with `SegmentTimeline`'s processed bits, waits on `m_state_changed` when
another request owns a range, calls `FetchFromDataModel`, marks the
range valid only on success, and finally walks the resident segments.
`Graph` reuses this path to obtain raw LOD-0 entries.

`FetchFromDataModel` is split into focused helpers. It aligns the
request with `CalculateFetchRange`, estimates density from the track
histogram, schedules model reads with `ScheduleTraceReadRequests`, and
then waits and dispatches each returned slice through
`ProcessTraceReadRequest`. `ProcessEventRecords` and
`ProcessPmcSampleRecords` allocate pooled controller objects and insert
them into the segment timeline. Model slices and dependent futures are
released after processing, including cancellation/error paths.

Track properties are exposed under
`rocprofvis_controller_track_properties_t` (start at `0x30000000`):
`kRPVControllerTrackId`, `kRPVControllerTrackType`,
`kRPVControllerTrackMin/MaxTimestamp`, `kRPVControllerTrackNumberOfEntries`,
`kRPVControllerTrackEntry`, `kRPVControllerCategory`,
`kRPVControllerMainName`, `kRPVControllerSubName`,
`kRPVControllerTrackDescription`, `kRPVControllerTrackMin/MaxValue`,
`kRPVControllerTrackNode/Processor/Thread/Queue/Counter/Stream`,
`kRPVControllerTrackExtData*Indexed`, histogram buckets, and the
agent/queue id helpers.

### 5.2 `Event` / `Sample` / `SampleLOD`
Files: `rocprofvis_controller_event.h`, `rocprofvis_controller_sample.h`,
`rocprofvis_controller_sample_lod.h`.

`Event` (`kRPVControllerObjectTypeEvent`):

- Carries `m_id`, `m_start_timestamp`, `m_end_timestamp`,
  `m_name` / `m_category` / `m_combined_top_name` (all `size_t` IDs
  into `StringTable`), `m_level`, `m_retain_counter`.
- `m_children` (`Array*`) holds synthetic LOD children; only populated
  on summary events emitted by `Graph::GenerateLODEvent`.
- Static helpers `FetchDataModelFlowTraceProperty`,
  `FetchDataModelStackTraceProperty`,
  `FetchDataModelExtendedDataProperty` populate an output `Array` from
  the model layer. These are what
  `rocprofvis_controller_get_indexed_property_async` calls when the
  property is a flow / callstack / ext-data ID.
- Has `IsDeletable() / IncreaseRetainCounter()` overrides because the
  same `Event*` can be retained by both a `Track` segment cache and a
  `Graph` LOD; the count keeps it alive until both release.

`Sample` (`kRPVControllerObjectTypeSample`):

- A primitive value sample with a timestamp. Bound by
  `rocprofvis_controller_sample_properties_t` (`0x40000000`).

`SampleLOD : Sample` (`kRPVControllerObjectTypeSample` reused):

- Wraps a `std::vector<Sample*> m_children` and exposes the aggregate
  child statistics (`min`, `mean`, `median`, `max`,
  `min_timestamp`, `max_timestamp`) via the
  `kRPVControllerSampleChild*` family of properties.

### 5.3 `Graph` (`rocprofvis_controller_graph.{h,cpp}`)

A `Graph` represents a per-track LOD pyramid keyed by `m_lods`
(`map<uint32_t, SegmentTimeline>`). `Fetch(pixels, start, end, array,
index, future)` figures out which LOD level fits the requested pixel
density, calls `GenerateLOD(lod_to_generate, ...)` if the level is not
yet built, and emits the resulting `Event*` / `Sample*` into the
caller's `Array`.

`GenerateLODEvent` coalesces a vector of `Event*` into a single
synthetic event whose `m_combined_top_name` is the longest contained
event name. `CombineEventInfo` produces the shared display label and
the `max_duration_str_index`. Controller-internal graph logic reads
track type, bounds, and entry count through `Track`'s typed getters.
LOD generation propagates invalid data/reference failures instead of
depending on assertions alone.

### 5.4 `Timeline` (`rocprofvis_controller_timeline.{h,cpp}`)

Wrapper around the trace-wide collection of `Graph*`s plus the global
`min_ts` / `max_ts`. Property bank:
`rocprofvis_controller_timeline_properties_t` (`0x10000000`). Fetch
delegates to `SystemTrace::AsyncFetch(Graph& ...)`.

### 5.5 `SummaryMetrics` and the summary fetch
Files: `rocprofvis_controller_summary_metrics.{h,cpp}`, plus
`Analysis::AsyncFetchSummary` / `FetchSummaryMetrics` /
`FetchTopEvents` / `FetchCounterStatistics` in
`rocprofvis_controller_analysis.cpp`.

There is no summary controller object any more. `rocprofvis_analysis_fetch_summary`
queues `Analysis::AsyncFetchSummary`, whose `FetchSummaryMetrics` walks
the topology and fills the caller-allocated `SummaryMetrics`:

```
trace
  node
    processor   - top dispatch events; top memory events (GPU or CPU
                  properties by processor type); every counter
    process
      thread    - top launch events
```

Only processors and threads are queried. Node, process and trace values
come entirely from aggregating their children. Events that cannot be
attributed to a topology processor (dispatch or memory events whose agent
matches no processor) or to a thread are not counted, and neither are
nodes without processors or processes without threads. Progress is
reported through `kRPVControllerFutureProgressPercentage`.

`FetchTopEvents(ops, criteria, properties, ...)` is the one top-events query
for every category. `criteria` is the `rocprofvis_dm_query_criteria_t` for the
level (node, plus agent / process / thread). The internal
`top_event_properties_t` bundles the operation-property array, event-property
array and event-name property. Four immutable `constexpr` bundles describe GPU
dispatch, GPU memory, CPU memory and thread launch events. They map the shared
metric enums (`..._top_events_metric_t`, `..._top_event_metric_t`) to the output
properties that `DataProvider::CreateSummaryTopOpEventsData` reads back.
It reads the **full** per-name list, never a top-N.

Every top-events and counter-statistics fetch in `FetchSummaryMetrics`
propagates a failure immediately, before a later topology getter can overwrite
it. The async wrapper only publishes its temporary metrics on success; failed
fetches leave the caller's output unchanged. Successful queries with no rows
remain successful.

Each `SummaryMetrics` carries:

- `m_aggregation_level` (`kRPVAnalysisSummaryAggregationLevel{Trace,
  Node, Processor, Process, Thread}`) and `m_metadata`, a union of the
  level's `SystemTrace` / `Node` / `Processor` / `Process` / `Thread`.
- `m_gpu` (dispatch `TopOpEvents`, memory `TopOpEvents`, counters),
  `m_cpu` (memory, counters), `m_memory` (memory events of every GPU and
  CPU below, merged at node / trace level), `m_launch` (launch events). All
  `optional<...>`.
- `TopOpEvents` = `top` (name, invocations, duration sum / min / max,
  percentage of the category) plus the category's `op_invocations` /
  `op_duration` totals.
- `m_sub_metrics` - children at the next level down.

Property groups (all in `rocprofvis_controller_analysis.h`): metric
container `0xF0000000`, trace/node memory `0xF0100000`, GPU
`0xF0300000`, CPU `0xF0400000`, process/thread `0xF0500000`. Each
top-event group also exposes `...DurationAvgIndexed`, computed on read
as `duration_sum / invocations` rather than stored, so it stays exact
through merging.

`AggregateSubMetrics()` rolls children into each parent:

- Top events: every child's **full** list is merged by name
  (`AggregateTopEvents`), and only after the parent has merged them are
  the children trimmed to the top 10 plus an `"Others"` remainder
  (`PruneTopEvents` / `AppendTopEventsRemainder`). The trace level trims
  itself last. Merging already-trimmed lists would drop names that are
  small per child but large overall.
- Counters: merged by name / units / value type. Means and standard
  deviations are pooled with `Counter::duration`, the counter's active
  time in the range (`FetchCounterStatistics`'s `active_duration`, set
  through `kRPVAnalysisSummary{Gpu,Cpu}PropertyCounterDurationIndexed`
  and summed up the levels). A counter with no active time is left out
  at the processor level, so it never reaches aggregation.

The Summary panel's instance tables are owned by `Analysis` as
`summary_instance_tables`, one `EventSearchTable` per
`rocprofvis_analysis_summary_category_t`.

### 5.6 `SystemTable` (`rocprofvis_controller_table_system.{h,cpp}`)

Single class implementing three logical tables, distinguished by
`rocprofvis_dm_table_use_case_enum_t m_use_case`:

- `kRPVControllerTableTypeEvents` - per-track event detail table.
- `kRPVControllerTableTypeSamples` - per-track sample detail table.
- `kRPVControllerTableTypeSearchResults` - global event search table.

The Summary panel's instance tables
(`kRPVControllerTableTypeSummary{Kernel,Memory,Thread}Instances`) are
`EventSearchTable`s owned by `Analysis` (section 5.5).

`Setup()` unpacks an `Arguments` (track IDs, start/end ns, sort
column, sort order, filter/group strings, op-type filters,
string-table filters, and the source filter: optional
`kRPVControllerTableArgsNodeId` / `AgentId` / `ProcessId` /
`ThreadId`, packed into a `rocprofvis_dm_query_criteria_t` that the
model turns into SQL - there is no raw `where` string) into a `QueryArguments` struct, then queries
the model. `Fetch(index, count, ...)` returns a row range from
`m_rows`. Argument property bank:
`rocprofvis_controller_table_arguments_t` (`0xE0000000`).

### 5.7 `TopologyNode` family
File: `rocprofvis_controller_topology.{h,cpp}`.

`TopologyNode` is the polymorphic base for the topology tree:
`TopologyRoot`, `Node`, `Process`, `Processor`, `Thread`, `Queue`,
`Stream`, `Counter`. Each one carries:

- `m_dm_topology_node` - the model-layer reference.
- `m_node_type` (`rocprofvis_controller_topology_node_type_t`).
- `m_name`.
- `m_children` (`map<type, vector<TopologyNode*>>`).
- `m_parent`.
- `m_track` - the optional `Track*` that this leaf node represents.

`GetParent(type)` walks up the chain to the nearest ancestor of a
given type. The View mirrors this tree into its own `TopologyTree`
(`src/view/src/model/rocprofvis_topology_model.h`) at load; do not add a
new topology kind without also extending both. Track-to-topology links
come from the model node's `kRPVControllerTopologyNodeTrack` ID while the
controller tree is constructed. The ID is resolved through
`kRPVControllerSystemTrackIndexed`, then the typed `Track::Set*` method
for the leaf kind records the reverse link. Track extended-data records
are not a secondary wiring source. `SystemTrace::LoadRocpdTopology`
checks whether every supported track received the expected thread,
queue, stream, or counter link and logs incomplete topology without
failing the trace load.

### 5.8 `FlowControl`, `CallStack`, `ExtData`, `ArgumentData`
Files: `rocprofvis_controller_flow_control.h`,
`rocprofvis_controller_call_stack.h`,
`rocprofvis_controller_ext_data.h`.

- `FlowControl` - one outgoing/incoming arrow target on an event;
  property bank `kRPVControllerFlowControlPropertiesFirst` (`0x50000000`).
- `CallStack` - one call-stack frame attached to an event; property
  bank `kRPVControllerCallstackPropertiesFirst` (`0x60000000`).
- `ExtData` - one extended-data row (category / name / value / type),
  property bank `kRPVControllerExtDataPropertiesFirst` (`0xD0000000`).
- `ArgumentData : ExtData` - same shape plus position and arg type;
  carries event-argument metadata.

These are filled into an `Array` by the static
`Event::FetchDataModelFlowTraceProperty` /
`FetchDataModelStackTraceProperty` /
`FetchDataModelExtendedDataProperty` helpers and surfaced via
`rocprofvis_controller_get_indexed_property_async`.

### 5.9 Memory management & segments
See section 7. The other system-side files,
`rocprofvis_controller_segment.{h,cpp}` and
`rocprofvis_controller_mem_mgmt.{h,cpp}`, implement the LOD cache
and LRU eviction.

## 6. Compute Trace Domain (`src/controller/src/compute/`)

The compute-side public API and `src/controller/src/compute/` sources
are always compiled. The compute objects all share the same `Handle` base,
the same `Reference<>` validation, the same `JobSystem` / `Future`
plumbing.

Build note: `src/controller/CMakeLists.txt` currently compiles the
active compute controller set (`trace_compute`, `workload`, `kernel`,
`metrics_container`, `roofline`, and `table_compute_pivot`). Older /
experimental compute table and plot sources also exist in
`src/controller/src/compute/`; keep them documented for discoverability,
but check CMake before assuming a class is linked into
`roc-optiq-controller`.

### 6.1 `ComputeTrace` (`rocprofvis_controller_trace_compute.{h,cpp}`)

Root of the compute trace. Owns:

```cpp
std::vector<Workload*>      m_workloads;
QueryArgumentStore          m_query_arguments;
QueryDataStore              m_query_output;
std::atomic<uint64_t>       m_async_fetch_counter;
ComputePivotTable*          m_kernel_metric_table;
std::string                 m_profiler_version;
std::string                 m_profiler_git_version;
std::string                 m_schema_version;
```

`LoadRocpd` calls `FetchMetadata` (use case `kRPVComputeFetchMetadata`)
before loading workloads and stores the single `compute_metadata` row.
The strings are exposed through `GetString` as
`kRPVControllerComputeProfilerVersion`,
`kRPVControllerComputeProfilerGitVersion`, and
`kRPVControllerComputeSchemaVersion`. A failed metadata read logs a
warning and leaves the strings empty; it does not fail the load.

Two `AsyncFetch` overloads:

```cpp
rocprofvis_result_t AsyncFetch(Arguments&, Future&, MetricsContainer&);
rocprofvis_result_t AsyncFetch(Table&, Arguments&, Future&, Array&);
```

PC sampling uses `AsyncFetchPcSamplingIsaData`,
`AsyncFetchPcSamplingSource`, and `AsyncFetchPcSamplingStalls` for the three
kernel layers, plus `AsyncFetchWorkloadSourceSampling` for workload files and
stored source-line sampling. Each schedules a controller `Job`. Kernel jobs
lock the relevant layer on their `PcSampling` handle. Kernel source requests
can supply `kRPVControllerPcSamplingArgsWorkloadId` to resolve and validate the
kernel and its output handle through that workload's kernel ID index.
Requests without a workload ID check the index of each workload to find the
owner. The kernel source job also takes the workload source-layer lock when
it reads or fills the line cache.
The workload job takes the source-layer lock for file discovery, then the
stalls-layer lock for the states and stall details.

The fetch helpers create model DB futures through `ExecuteQuery`, add them as
dependent controller futures, wait for their result on the worker, copy the
temporary model table into `QueryDataStore`, and delete that table.
`PcSamplingJobResult` passes `kRocProfVisDmResultNotSupported` through as
`kRocProfVisResultNotSupported` for a compute schema older than 2.2.

Internal helper `ExecuteQuery(...)` runs a database query through the
compute model layer and dispatches rows into a callback. The nested
`MetricID` class formats `"category.table.entry"` strings the View can
parse back into typed metric refs. A valid kernel/workload request for an
unavailable metric completes successfully with an empty `MetricsContainer`;
omitting metric selectors remains an invalid request.

### 6.2 `Workload` (`rocprofvis_controller_workload.{h,cpp}`)

One profiling run / kernel session. Carries:

- `m_id`, `m_name`, `m_sub_name`.
- `JsonData m_system_info` and `m_profiling_config` - displayed in the
  Workload view.
- `std::vector<MetricDefinition> m_available_metrics` - catalog of the
  metrics that can be queried (each row carries category id, table
  id, name / description / unit string-table indices).
- `std::vector<MetricValueName> m_metric_value_names` - the value-name
  axis for each metric.
- `std::vector<Kernel*> m_kernels` preserves indexed enumeration order.
- `m_kernel_indices` maps kernel IDs to positions for
  `kRPVControllerWorkloadKernelById`. Loading a kernel adds its index entry.
  Changes to an existing kernel ID or slot update the index and preserve the
  first match in workload order.
- `WorkloadSourceSampling m_source_sampling`.
- `Roofline* m_roofline`.

Property bank: `rocprofvis_controller_workload_properties_t`.
`kRPVControllerWorkloadSourceSampling` returns the borrowed source-sampling
handle for this workload. The workload fetch requires
`kRPVControllerPcSamplingArgsWorkloadId` and the matching handle from the
same trace. It loads the source-file list and, when available, the
source-line-owned states, stall reasons, and lookup texts. Source-line
sampling needs schema 2.5.0 and a `source_line_uuid` column. A database with
source files and no source-line sampling support completes the sampling
groups with empty rows. Successful groups are cached for later requests.

### 6.3 `Kernel` (`rocprofvis_controller_kernel.{h,cpp}`)

A kernel within a workload. Carries `m_id`, `m_name`,
`m_invocation_count`, the duration set (`total/min/max/median/mean`),
and `m_has_isa_lines`, which lets the View determine ISA availability
without eagerly fetching PC-sampling rows. Property bank:
`rocprofvis_controller_kernel_properties_t`.

Each kernel owns a `PcSampling` handle. The ISA fetch loads the code objects,
kernel symbols, and ISA lines needed for the initial ISA View. The source fetch
loads the files reached by that kernel and its instruction/source mappings.
Each mapping includes the owning source-file UUID so ISA View can switch files
for cross-pane navigation. Any file of the kernel's workload can be requested
by UUID. Source file ID 0 selects the first kernel file or, if the kernel has
no files, the first workload file. The workload's source-layer mutex protects
its file list and the cache keyed by source-file UUID. The cache and each
kernel that selects a file share the same immutable line rows. Direct
source-line property writes make a private copy for the edited handle.
A line with a missing line number is transferred as line 0.

The kernel stall fetch loads instruction-owned states and stall details. It
also loads instruction-sample metadata by default. ISA View opts out with
`kRPVControllerPcSamplingArgsIncludeInstructionSamples` set to zero.
`kRPVControllerPCSamplingPcSampleStateInstructionUuid` identifies the
instruction on a kernel state. The workload's stored source-line states carry
`kRPVControllerPCSamplingPcSampleStateSourceLineUuid` and instruction ID 0.
Each handle provides the stall reasons and lookups for its own states.

Sample states retain issued/stalled counts and wave-occupancy / active-thread
percentages as optional values. The existing percentage `GetDouble` properties
return `kRocProfVisResultNotLoaded` without writing the output for a SQL NULL;
measured `0.0` returns success. `StorePcSamplingRows` replaces the row vector
before populating it, so empty SQL cells leave fresh optionals unset. Percentages
are part of the completed state group and remain available after a stall-detail
failure or retry. The View performs percentage-range validation and aggregation.

The kernel fetches require `kRPVControllerPcSamplingArgsKernelId`. The source
fetch also requires `kRPVControllerPcSamplingArgsSourceFileUuid`. The stall
fetch accepts the optional instruction-sample flag.

### 6.4 `Roofline` (`rocprofvis_controller_roofline.{h,cpp}`)

Holds the roofline geometry: vectors of `CeilingBandwidth`,
`CeilingCompute`, `CeilingRidge`, `Intensity` (kernel point in 2D). The
public types
`rocprofvis_controller_roofline_ceiling_compute_type_t`,
`rocprofvis_controller_roofline_ceiling_bandwidth_type_t`,
`rocprofvis_controller_roofline_kernel_intensity_type_t` enumerate
every supported ceiling. Property bank:
`rocprofvis_controller_roofline_properties_t`.

### 6.5 `MetricsContainer` (`rocprofvis_controller_metrics_container.{h,cpp}`)

The output handle for `rocprofvis_controller_metric_fetch_async`. A
flat `vector<Metric>` where each row is:

```cpp
struct Metric {
    size_t                                 id_idx;        // StringTable id
    size_t                                 name_idx;      // StringTable id
    rocprofvis_controller_metric_source_type_t source_type; // Workload | Kernel
    uint32_t                               source_id;
    size_t                                 value_name_idx; // StringTable id
    double                                 value;
};
```

Property bank: `rocprofvis_controller_metrics_container_properties_t`.

### 6.6 `ComputeTable` and `ComputePivotTable`
Files: `rocprofvis_controller_table_compute.{h,cpp}`,
`rocprofvis_controller_table_compute_pivot.{h,cpp}`,
`rocprofvis_controller_compute_metrics.h`.

`ComputePivotTable` is part of the active controller target.
`ComputeTable` source exists but is not currently listed in
`src/controller/CMakeLists.txt`; treat it as older / auxiliary code
unless you wire it into the build.

`ComputeTable` is the catalog wrapper for the pre-baked compute CSV
tables. The mapping from CSV filename to logical table type lives in
`COMPUTE_TABLE_DEFINITIONS` inside
`rocprofvis_controller_compute_metrics.h` (top-kernels, sysinfo,
speed-of-light, memory chart, command processor, workgroup manager,
wavefront launch / runtime, instruction mixes, compute units, LDS,
caches, fabric, etc.). `Setup()` loads the CSV into `m_metrics_map`;
`Fetch(index, count, ...)` returns rows; `GetMetric(key, &out)` and
`GetMetricFuzzy(key, &out)` look metrics up by name.

`ComputePivotTable` is the dynamic pivot used by the
"Add Metric" workflow in the View. `Setup()` accepts:

- `kRPVControllerCPTArgsWorkloadId`,
- `kRPVControllerCPTArgsNumMetricSelectors` +
  `kRPVControllerCPTArgsMetricSelectorIndexed` (strings of the form
  `"category.table.entry:value_name"`, e.g. `"2.1.4:peak"`),
- `kRPVControllerCPTArgsSortColumnIndex`, `kRPVControllerCPTArgsSortOrder`,
- `kRPVControllerCPTArgsNumColumnFilters` plus column index +
  expression for each filter.

It pivots metric values into a `kernel x metric` matrix and exposes
the result like any other table. A filter the model can't apply
returns Success with every column and no rows, and its message is
copied to `kRPVControllerFutureLastErrorMessage`. `Fetch` deletes the
DM table after reading it, so the same query runs (and reports) again.

### 6.7 `PcSampling` (`rocprofvis_controller_pc_sampling.{h,cpp}`)

Object type `kRPVControllerObjectTypePCSampling`. Each `Kernel`
owns one `PcSampling` handle (accessed via
`kRPVControllerKernelPcSampling`). `WorkloadSourceSampling` uses the same
property bank with the distinct `kRPVControllerObjectTypeWorkloadSourceSampling`
tag. Kernel data is split into three independent
layers, each with its own `std::recursive_mutex` so a completed ISA
pane stays readable while source or stall data loads:

| Layer   | Mutex                | Data vectors |
|---------|----------------------|--------------|
| ISA     | `m_isa_data_mutex`   | `m_code_object_store`, `m_kernel_symbols`, `m_instruction_lines` |
| Source  | `m_source_data_mutex`| `m_source_files`, `m_source_lines`, `m_cached_source_lines`, `m_instruction_source_lines` |
| Stalls  | `m_stalls_data_mutex`| `m_pc_sample_states`, `m_pc_sample_stall_reasons`, `m_pc_sample_stall_reason_lookups`, `m_instruction_type_lookups`, `m_instruction_samples`, `m_instruction_sample_lookups` |

Each cached query group has a separate completion boolean guarded by its
owning layer mutex. ISA owns the code-object, kernel-symbol and instruction-line
flags; source owns the source-file and instruction-correlation flags; stalls
owns the sample-state, stall-detail and instruction-sample flags. Distinct scalar
booleans avoid shared read-modify-write state across independently locked layers.
The completion properties read `m_pc_sample_states_loaded` and `m_stalls_loaded`
under the same stalls mutex used by their fetchers.
Row-count setters clear their destination vectors before resizing so a failed
fetch followed by a retry cannot preserve fields from an earlier result.
Read-only uint64 properties `kRPVControllerPCSamplingSampleStatesLoaded` and
`kRPVControllerPCSamplingStallDetailsLoaded` expose completed query groups under
the stalls-layer lock. They are appended to the property bank to preserve existing
IDs. They remain readable after a later query fails; a successful empty query is
loaded as well. Stall details are complete only after both reasons and lookups
succeed. Retrying the same request reuses completed groups and queries the failed
group again.

`GetLayerMutex(DataLayer)` and `GetPropertyMutex(property)` route
locking to the right mutex for each property ID.

`QueryToPropertyEnum(rocprofvis_db_compute_column_enum_t, property&,
type&)` is the internal helper `ComputeTrace` uses to map a DB column
enum to the right `kRPVControllerPCSampling*` property ID.

PC-sample-state `issue_count` and `stall_count` are optional because host-trap
sampling does not measure progress state. Empty database cells leave the
corresponding `std::optional` unset. Their UInt64 getters return
`kRocProfVisResultNotLoaded` for an unset value, while a measured zero returns
success with zero; `total_count` remains a required UInt64 value.

Property bank: `rocprofvis_controller_pc_sampling_data_properties_t`
(guarded by `__kRPVControllerPCSamplingPropertiesFirst` and
`__kRPVControllerPCSamplingPropertiesLast`). Its three groups have fixed high
nibbles: source `0x10000000`, ISA `0x20000000`, and stalls `0x30000000`.
Instruction/source correlation properties include both source-line and owning
source-file UUIDs, one row per inline frame. A frame whose line number is
unknown has source-line UUID 0 and keeps its file UUID. Each ISA instruction line stores its instruction-type UUID
as `std::optional<uint64_t>`. A NULL database value returns
`kRocProfVisResultNotLoaded`; a stored zero returns success with zero. The ISA
load builds a UUID-to-text map from present ids only, inserting each UUID once
so repeated types reuse their stored text and a missing type does not share
lookup id 0. The type-text getter returns an empty string when the UUID is
unset.

### 6.8 `ComputePlot`, `Plot`, `PlotSeries`
Files: `rocprofvis_controller_plot.{h,cpp}`,
`rocprofvis_controller_plot_compute.{h,cpp}`,
`rocprofvis_controller_plot_series.{h,cpp}`.

These plot classes exist in source but are not currently listed in
`src/controller/CMakeLists.txt`; the current View-side compute roofline
path does not depend on these controller plot classes being linked.

`Plot` is the abstract base for any data plot (axes + named series).
`ComputePlot : Plot` consumes one or more `ComputeTable`s and
populates the `m_series` map keyed on series name. `PlotSeries` is the
concrete `(x, y)` value vector exposed to callers via the property
API. The static catalog of built-in compute plots is
`COMPUTE_PLOT_DEFINITIONS` in
`rocprofvis_controller_compute_metrics.h` (kernel duration pie,
SOL plots, instruction mix plots, cache stalls, etc.). Roofline plots
are configured by `ROOFLINE_DEFINITION` in the same header.

## 7. Memory Manager & Segment Timeline

This is the trickiest part of the controller; it is also the only
place that owns dedicated threads outside the `JobSystem`. Read
`rocprofvis_controller_segment.h` and
`rocprofvis_controller_mem_mgmt.h` together with this section.

### 7.1 `Segment` and `SegmentTimeline`

Every track owns a `SegmentTimeline` - a sparse `map<double,
unique_ptr<Segment>>` with two parallel `BitSet`s:

- `m_valid_segments` - which segments have been loaded from the model.
- `m_processed_segments` - which segments have been post-processed
  (e.g. LOD generated).

A `Segment` is a fixed time slice (`kSegmentDuration` ns by default
`1e9`, scalable to `kScalableSegmentDuration = 1e4` for high-density
tracks) holding `map<level, map<timestamp, Handle*>>`. `Insert(...)`
adds an event/sample, `Fetch(start, end, array, ...)` emits the
matching items into the caller's array.

`SegmentTimeline::FetchSegments(start, end, user_ptr, future, func)`
walks resident segments overlapping the requested range and invokes
`func` for each one. It does not populate missing data. Raw-track cache
population and duplicate-request coordination live in
`Track::FetchSegments`; graph LOD cache population lives in
`Graph::GenerateLOD`. Both use the timeline's valid/processed bitsets
and condition variables before delegating the final resident-segment
walk to `SegmentTimeline::FetchSegments`.

### 7.2 `MemoryManager`

Owns memory pools for `Event`, `Sample`, `SampleLOD` plus a
process-wide LRU eviction policy. Constructor:
`MemoryManager(uint64_t id)`; one is created per `SystemTrace`.

```cpp
void Init(size_t num_objects);
void Configure(double weight);
void AddLRUReference(SegmentTimeline* owner, Segment* reference,
                     uint32_t lod, void* array_ptr);
rocprofvis_result_t EnterArrayOwnership(void* array_ptr,
                                        rocprofvis_owner_type_t type);
rocprofvis_result_t CancelArrayOwnership(void* array_ptr,
                                         rocprofvis_owner_type_t type);
void Delete(Handle* handle, SegmentTimeline* owner);
Event*     NewEvent(uint64_t id, double s, double e, SegmentTimeline*);
Sample*    NewSample(rocprofvis_controller_primitive_type_t,
                     uint64_t id, double ts, SegmentTimeline*);
SampleLOD* NewSampleLOD(rocprofvis_controller_primitive_type_t,
                        uint64_t id, double ts,
                        std::vector<Sample*>& children, SegmentTimeline*);
```

Internals worth knowing:

- `MemoryPool` - one pool per `(object_size, object_type, num_objects)`
  triple. Allocations are slot-based with a `BitSet` mask so they are
  O(1) and contiguous.
- `m_lru_thread` - one background thread per manager that calls
  `ManageLRU()` on a condition variable. When total `m_lru_storage_memory_used`
  exceeds `m_lru_size_limit` (computed from `s_physical_memory_avail`,
  `kUseVailMemoryPercent`, and per-trace weight) it walks `m_lru_array`
  (sorted by oldest timestamp) and evicts segments by removing their
  `array_ptr`s, deleting the resident `Event*` / `Sample*` / `SampleLOD*`s
  through the pools, and clearing the `valid` bit on the segment.
- Static `s_memory_manager_instances` and `Configure(weight)` let
  multiple traces share the global memory budget proportionally.
- `kShortTracksMemoryPoolIdentifier = 1` partitions short, dense
  tracks into a separate pool so they are not evicted as easily as
  large sparse tracks.
- `Delete(handle, owner)` is the *only* legitimate destructor for
  pooled objects - it returns the slot to the pool and decrements LRU
  bookkeeping. Calling `delete` directly on a pooled `Event*` will
  corrupt the pool.

### 7.3 Array ownership and free-time eviction

When a `Graph` fills an `Array` with pooled events, it calls
`MemoryManager::EnterArrayOwnership(&array_vector, kRocProfVisOwnerTypeGraph)`
to mark every reachable segment as in-use so the LRU thread will not
evict them while the View holds the data. When the View later calls
`rocprofvis_controller_array_free`, the controller-side free path
checks whether the array was created by a `Trace` and, if so, calls
`CancelArrayOwnership(...)` to release the in-use marker. This is why
graph-output arrays carry a `Trace*` context and ordinary arrays do
not. **Do not skip this step** when adding a new fetch path that
returns pooled objects.

## 8. Request Lifecycle: View Call -> Future -> Pixels

This is the sequence the View and the controller follow for every
async fetch. It is the same shape for every request type.

```
View thread (frame N):
    DataProvider::FetchTrack(track_id, start, end, ...)
        -> rocprofvis_controller_track_fetch_async(
               controller, track, start, end, future, output_array)

extern "C" entry (rocprofvis_controller.cpp):
    SystemTraceRef trace(controller); TrackRef track_ref(track); ...
    if (all valid) trace->AsyncFetch(*track_ref, *future, *array, start, end);

SystemTrace::AsyncFetch -> Timeline::AsyncFetch:
    JobSystem::Get().IssueJob([=](Future* f) {
        // worker thread:
        track_ref.Fetch(...) -> Track::FetchSegments(...)
        for each unclaimed missing range:
            Track::FetchFromDataModel(...)
                -> ScheduleTraceReadRequests(...) -> rocprofvis_dm_*
                -> ProcessEventRecords(...) / ProcessPmcSampleRecords(...)
                -> MemoryManager::NewEvent(...) / NewSample(...)
                -> segment->Insert(ts, level, handle);
        SegmentTimeline::FetchSegments(...)
            -> segment->Fetch(start, end, array, ...);
        return kRocProfVisResultSuccess;
    }, future);

View thread (frame N+1..M):
    rocprofvis_controller_future_wait(future, 0.0f) until kRocProfVisResultSuccess
    (or read kRPVControllerFutureProgressPercentage to drive UI spinner)

View thread (frame M, success):
    Read array entries via rocprofvis_controller_get_object/uint64/...
    Render as pixels.

View thread on dispose:
    rocprofvis_controller_array_free(array)
        -> CancelArrayOwnership -> LRU may now evict the underlying segments.
```

When a request needs cancellation (e.g. tab close, view shutdown),
the View calls `rocprofvis_controller_future_cancel`. The
`JobFunction` is responsible for cooperatively checking
`Future::IsCancelled()` at safe checkpoints. Cleanup work runs through
`AppWindow::m_provider_cleanup_jobs` on the View side.

## 9. Property Model & Object Type Tags

Every controller object carries:

1. A `rocprofvis_controller_object_type_t` returned by
   `Handle::GetType()`. This is the runtime kind tag.
2. A property range `[m_first_prop_index, m_last_prop_index)` that
   every getter/setter call checks before dispatching.

Property bank starting points (`uint32_t` enum bases):

| Bank                                  | Base         |
|---------------------------------------|--------------|
| System controller                     | `0x00000000` |
| Timeline                              | `0x10000000` |
| View                                  | `0x20000000` |
| Track                                 | `0x30000000` |
| Sample                                | `0x40000000` |
| Flow Control                          | `0x50000000` |
| Callstack                             | `0x60000000` |
| Event                                 | `0x70000000` |
| Graph                                 | `0x80000000` |
| Array                                 | `0x90000000` |
| Table                                 | `0xA0000000` |
| Future                                | `0xB0000000` |
| Event Data (flow / callstack / ext)   | `0xC0000000` |
| Ext Data                              | `0xD0000000` |
| Table Arguments                       | `0xE0000000` |
| Summary Metrics (`_analysis.h`)       | `0xF0000000` |
| Assistant options (`_assistant.h`)    | `0x16000000` |
| Assistant question                    | `0x17000000` |
| Assistant host reply                  | `0x18000000` |
| Assistant session                     | `0x19000000` |
| Assistant model list                  | `0x1A000000` |
| Common (memory usage, etc.)           | `0xFFFF0000` |

Most compute-side banks start at the
`__kRPVControllerComputePropertiesFirst` family. The auto-incrementing
`__first / __last` brackets in each enum are an extension hint - if
you add a new property to an existing bank, declare it inside the
brackets.

`PcSampling` is the exception: its source, ISA, and stalls groups start at
fixed values `0x10000000`, `0x20000000`, and `0x30000000`. Its
`__kRPVControllerPCSamplingPropertiesFirst` / `Last` sentinels guard the full
range across those groups, while `GetPropertyMutex` uses the high nibble to
select the layer lock.

When you add a new object type:

1. Add a value to `rocprofvis_controller_object_type_t` (after the
   existing range, never reorder).
2. Add a typedef in `rocprofvis_controller_types.h`.
3. Add a property bank enum in `rocprofvis_controller_types.h` with a
   fresh base.
4. Subclass `Handle` and implement only the getters/setters you need;
   pass `(first, last)` to the base ctor.
5. Add a `Reference<>` typedef in `rocprofvis_controller.cpp`.
6. Add `*_alloc` / `*_free` if it is caller-allocated; otherwise hang
   it off the parent and let `~ParentHandle()` delete it.

## 10. Coding Conventions Specific to the Controller

These supplement `CODING.md`. When the two disagree, `CODING.md` wins.

- **C ABI is C11.** No C++ types in the public headers crossing the
  ABI boundary. Use `typedef enum`, `typedef struct`, fixed-width
  integers from `<stdint.h>`, opaque `rocprofvis_handle_t*`.
- **Implementation is C++17.** Use `nullptr`, fixed-width integers,
  RAII, `std::unique_ptr` / `std::shared_ptr` for ownership. Prefer
  stack allocation when feasible.
- **Namespaces:** all C++ code lives in `RocProfVis::Controller`
  (close blocks with the trailing `// namespace Controller / //
  namespace RocProfVis` comments).
- **No exceptions** across the C ABI boundary (and avoid them
  internally). Return `rocprofvis_result_t`. Existing allocation, load,
  worker, and parsing boundaries catch locally and translate to a result
  code (for example `rocprofvis_controller_alloc`, `JobSystem`, and
  `SystemTrace::LoadRocpd`); do the same when a throwing dependency
  cannot be avoided.
- **Logging:** `spdlog::info/warn/error` only. Never `std::cout` /
  `printf` / `iostream`.
- **Asserts:** `ROCPROFVIS_ASSERT` for runtime invariants;
  `static_assert` for compile-time. Asserts must be side-effect free.
- **Memory:** controller-pooled `Event` / `Sample` / `SampleLOD` MUST
  go through `MemoryManager::New*`. Free with `MemoryManager::Delete`.
  Do not call `new`/`delete` on these classes directly.
- **Threading:** schedule async work via `JobSystem::Get().IssueJob`.
  The only sanctioned long-lived thread outside `JobSystem` is
  `MemoryManager::m_lru_thread`; if you must add another, follow the
  same shutdown / atomic-flag pattern. Section 3 names the exceptions
  that last as long as one operation.
- **String interning:** any high-cardinality string (event names,
  metric names, file paths in callstacks) goes through `StringTable`.
- **No globals.** Use `static T& Get()` singletons (matches
  `JobSystem`, `StringTable`, `Analysis`).

## 11. Reuse Catalog (controller edition)

| You want to...                                          | Use this                                                                |
|---------------------------------------------------------|-------------------------------------------------------------------------|
| Validate a `rocprofvis_handle_t*` cast                  | `Reference<HandleT, MyType, kRPVControllerObjectType...>`               |
| Schedule async work                                     | `JobSystem::Get().IssueJob(jobfn, future)`                              |
| Wait or poll on async work                              | `Future::Wait(timeout)` / `kRPVControllerFutureProgressPercentage`      |
| Cancel async work                                       | `Future::Cancel()` + check `Future::IsCancelled()` in your `JobFunction` |
| Compose with a model-layer DB future                    | `Future::AddDependentFuture` + `Future::ProgressCallback`               |
| Pass typed call arguments                               | `Arguments` (`Set*`/`Get*` per `property` bank)                         |
| Return a list of typed values                           | `Array` (heap-allocated via `rocprofvis_controller_array_alloc`)        |
| Return a primitive cell                                 | `Data` tagged union                                                     |
| Hold an interned string                                 | `StringTable::Get().AddString(s)`                                       |
| Allocate an `Event` / `Sample` / `SampleLOD`            | `MemoryManager::NewEvent` / `NewSample` / `NewSampleLOD`                |
| Mark an array as in-use so segments survive eviction    | `MemoryManager::EnterArrayOwnership(arr, kRocProfVisOwnerTypeGraph)`    |
| Release an array's in-use grip                          | `MemoryManager::CancelArrayOwnership(arr, type)` (called by `array_free`) |
| Walk segments inside `[start, end]`                     | `SegmentTimeline::FetchSegments(start, end, user_ptr, future, func)`    |
| Populate missing raw-track segments                     | `Track::FetchSegments(...)` / `Track::Fetch(...)`                       |
| Read controller-internal track state                    | `Track` typed getters; reserve generic properties for C ABI dispatch    |
| Identify a topology node's nearest typed ancestor       | `TopologyNode::GetParent(rocprofvis_controller_object_type_t)`          |
| Get a track's linked topology node                      | `Track::GetThread()` / `GetQueue()` / `GetStream()` / `GetCounter()`   |
| Wire a topology node to a track                         | `Track::SetThread()` / `SetQueue()` / `SetStream()` / `SetCounter()`   |
| RAII-wrap a `rocprofvis_db_future_t`                    | `DataModelFuturePtr` (file-scope in `rocprofvis_controller_trace_system.cpp`) |
| Implement a new table                                   | Subclass `Table`, override `Setup` / `Fetch` / `ExportCSV`              |
| Implement a new system table use case                   | Add to `rocprofvis_dm_table_use_case_enum_t` and switch in `SystemTable` |
| Implement a new compute pre-baked table                 | Add a `ComputeTableDefinition` row in `COMPUTE_TABLE_DEFINITIONS`       |
| Implement a new compute plot                            | Add a `ComputeTablePlotDefinition` row in `COMPUTE_PLOT_DEFINITIONS`    |
| Fetch one PC-sampling layer                             | Use the matching `ComputeTrace::AsyncFetchPcSampling*` method and the kernel-owned `PcSampling` handle |
| Implement a new analysis function                       | Extend `Analysis` and add a free function in `inc/rocprofvis_controller_analysis.h` |
| Add a new object type                                   | See section 9 (six-step recipe)                                         |
| Add a new property to an existing object type           | Append to that bank's enum inside the `__first / __last` brackets       |
| Generate / consume a unique 64-bit per-type id          | `IdGenerator<MyType>` (see `rocprofvis_controller_id.h`)                |
| Ask a language model about a trace                      | `rocprofvis_assistant_*` (section 2.8)                                  |
| Empty a string that held a password or key              | `Core::String::wipe` (`rocprofvis_core_string_utils.h`)                 |

## 12. Common Pitfalls

- **Calling `delete` on pooled objects.** `Event`, `Sample`,
  `SampleLOD` come from `MemoryManager`; deleting them with `delete`
  corrupts the underlying pool. Always go through
  `MemoryManager::Delete(handle, owner)`.
- **Forgetting `EnterArrayOwnership`.** A `Graph` that fills an array
  with pooled events but does not register ownership will see those
  events evicted under it the moment the LRU thread runs. Pair every
  pooled-fill with an `EnterArrayOwnership` and rely on
  `CancelArrayOwnership` in `array_free`.
- **`reinterpret_cast` from `rocprofvis_handle_t*`.** Always use a
  `Reference<>` so the type tag is checked.
- **Trusting that check when the class's `GetType()` is `final`.** It is
  in many of them, `Future`, `Arguments` and both trace classes included.
  A `Reference` typed on such a class has its check answered at compile
  time, so a handle of any type passes.
  `rocprofvis_controller_assistant.cpp` types its references on `Handle`
  instead, which makes the check real.
- **Calling a derived class's generic property override internally.**
  Keep those overrides private and add/use a typed getter or setter;
  generic properties are the C ABI bridge, not the controller's C++
  object interface.
- **Treating `SegmentTimeline::FetchSegments` as a loader.** It only
  walks resident segments. Use `Track::FetchSegments` when missing
  raw-track ranges must be coordinated and populated.
- **Spawning `std::thread` from a fetch.** Use
  `JobSystem::Get().IssueJob`. Section 3 lists the legitimate non-job
  threads.
- **Throwing exceptions.** Return `rocprofvis_result_t`. Do not let
  exceptions cross any `extern "C"` boundary.
- **Logging via `iostream` / `printf`.** Use `spdlog`.
- **Adding properties without minding the bank base.** Property
  values are bit-packed numerically, not symbolically; collisions
  between banks will surface as silent dispatch errors.
- **Holding a pointer returned by `GetString` past the next
  `Set*`.** The buffer is owned by the caller; if you read into a
  thread-local buffer and then call `SetString`, the pointer is stale.
  Copy into a `std::string` immediately if you need to retain it.
- **Calling `Future::Wait(FLT_MAX)` from the View thread.** That
  blocks the UI. The View should call `Wait(0.0f)` (poll) or read the
  progress percentage; it should never block the main loop.
- **Mixing `SystemTrace` and `ComputeTrace` in one validation.** Only
  one of `SystemTraceRef` / `ComputeTraceRef` is valid for a given
  controller handle - use `rocprofvis_controller_get_object_type` first
  if both paths are reachable (see
  `rocprofvis_controller_table_fetch_async` for the canonical
  example).

## 13. Testing

Catch2 tests live in `src/controller/tests/`:

- `rocprofvis_controller_system_tests.cpp` - run twice in CI: against
  `sample/trace_70b_1024_32.rpd` and `sample/rocpd-transpose.db`. Tests
  the public ABI (alloc, load, fetch tracks / graphs / tables /
  summary, save trimmed trace, cleanup, queue utilization), the
  `MemoryManager` LRU eviction logic, and segment timeline behaviour.
- `rocprofvis_controller_summary_tests.cpp` - part of the system test target.
  Uses a private copy of `sample/rocpd-transpose.db` to inject top-event SQL
  failures and a broken counter association. Checks the future result and that
  failed requests do not publish partial metrics; also covers successful empty
  time ranges.
- `rocprofvis_controller_compute_tests.cpp` - runs against
  `sample/rocprof_compute_23ed6f36.db`. Tests the compute load,
  workload + kernel + roofline + metric-fetch + pivot-table flows.
- `rocprofvis_controller_remote_tests.cpp` - built only with
  `ROCPROFVIS_ENABLE_REMOTE=ON`, as `roc-optiq-controller-remote-tests`.
  Needs no SSH server: a host name and a prompt answer longer than any
  fixed buffer arrive whole, a host key is named by its port
  (`KnownHostName`), and trusting a host appends one line and leaves the
  rest of `known_hosts` byte for byte (`AppendKnownHostLine`).
- `rocprofvis_controller_assistant_tests.cpp` and
  `rocprofvis_controller_assistant_client_tests.cpp` - built only with
  `ROCPROFVIS_ENABLE_AGENTIC_PROFILING=ON`, together as
  `roc-optiq-controller-assistant-tests`. No View and no sample trace: an
  HTTP server on loopback plays the model. The first drives whole turns
  through the C ABI, running the host tools itself - tool rounds, stopping,
  trimming, the key - and checks that a session is told only about the tools
  it was offered. The second covers the endpoint client. A change to the
  turn loop, the prompt or the schema belongs here.
- `rocprofvis_controller_script_tests.cpp` - built only with
  `ROCPROFVIS_ENABLE_SCRIPTING=ON`. Phase 0: execute a source string
  and read `optiq.result.text`. Phase 1: load
  `sample/trace_70b_1024_32.rpd`, fetch events / a private query
  table from Python, and confirm `table_alloc` is not the UI Event
  Table singleton. Accepts `--input_file`.

`rocprofvis_controller_pc_sampling_tests.cpp` is part of the compute test target.
It augments a private copy of the compute fixture with schema-2.2 sampling tables
and exercises the public ABI. Missing state, reason, and lookup tables inject query
failures; tests verify group completion, retained counts, recovery, cache reuse on
retry, and successful empty results. A concurrent ISA/source/stalls test removes
the backing tables after loading and retries all layers to verify retained cache
completion across layers. Dedicated instruction-type scenarios synthesize ISA
rows even when the input fixture predates ISA support. They check exact names for
different and repeated lookup UUIDs, NULL type IDs, missing lookup rows, NULL
lookup text, and successful all-unavailable results. Each ISA fetch checks the
future's job result before reading its output. Changes to PC-sampling fetchers
or their property bank should extend this coverage.
Percentage scenarios cover the reported hotspot values, measured zero, independent
NULLs, row replacement, invalid getter arguments, and retained metrics across a
stall-detail failure and retry.
Additional schema scenarios remove either or both percentage columns before
controller loading and verify that sample counts, stall details, and any remaining
metric are still loaded successfully. Workload scenarios cover schema-2.5
source-line ownership, lookup failure and retry, cached line reuse across
kernels, and successful file discovery on an older schema.

`rocprofvis_controller_test_database.h` provides the shared `TemporaryDatabase`
utility for PC-sampling and summary fixtures. It owns a copied database file,
executes SQLite statements with diagnostics, and removes the copy on destruction.
Declare it before controller handles so the file outlives their cleanup. Scenario
schemas and failure injection remain in the individual fixtures.

Both binaries accept `--input_file <path>` (parsed by Catch2 + Clara).
Logs land in `Testing/Temporary/rocprofvis_controller_*_tests/`.

When you add a new public API or a new domain class, add a
corresponding test case here. Use the existing tests as templates -
they show the canonical "alloc, load_async, wait, fetch, validate,
free" sequence.

## 14. Quick Reference Index

### Public ABI

- `rocprofvis_controller.h` -> all C functions.
- `rocprofvis_controller_types.h` -> opaque handle typedefs and all
  property banks.
- `rocprofvis_controller_enums.h` -> `rocprofvis_result_t`,
  `rocprofvis_controller_object_type_t`,
  `rocprofvis_controller_primitive_type_t`, sort orders, table types,
  table arguments, and PC-sampling property groups/arguments.
- `rocprofvis_controller_analysis.h` -> `rocprofvis_analysis_*`
  functions and `rocprofvis_analysis_counter_statistics_t`.
- `rocprofvis_controller_assistant.h` -> `rocprofvis_assistant_*`
  functions and the assistant's property banks (Ask Optiq flag).

### Core building blocks (`src/controller/src/`)

- `rocprofvis_controller.cpp` -> all `extern "C"` entry points.
- `rocprofvis_controller_handle.{h,cpp}` -> `Handle` base.
- `rocprofvis_controller_reference.h` -> typed cast wrapper.
- `rocprofvis_controller_id.h` -> `IdGenerator<T>`.
- `rocprofvis_controller_data.{h,cpp}` -> `Data` tagged union.
- `rocprofvis_controller_array.{h,cpp}` -> `Array`.
- `rocprofvis_controller_arguments.{h,cpp}` -> `Arguments`.
- `rocprofvis_controller_string_table.{h,cpp}` -> `StringTable`.
- `rocprofvis_controller_future.{h,cpp}` -> `Future`.
- `rocprofvis_controller_job_system.{h,cpp}` -> `Job`, `JobSystem`.
- `rocprofvis_controller_table.{h,cpp}` -> `Table` base.
- `rocprofvis_controller_trace.{h,cpp}` -> `Trace` base.
- `rocprofvis_controller_analysis_internal.h` /
  `rocprofvis_controller_analysis.cpp` -> `Analysis` (queue
  utilization, counter statistics, top-events tables, and the
  summary fetch with its instance tables).
- `rocprofvis_controller_script.{h,cpp}` / `script_engine.h` ->
  `ScriptEngine`, `rocprofvis_script_*` (when scripting is enabled).
- `python/rocprofvis_controller_python.{h,cpp}` -> `optiq` bindings.
- `rocprofvis_controller_assistant.cpp` -> the `rocprofvis_assistant_*`
  entry points; the only file that includes the engine below.

### Ask Optiq engine (`src/controller/src/assistant/`)

Its own object library, without the controller's `src/` on its include
path. See section 2.8.

- `rocprofvis_controller_assistant_session.{h,cpp}` ->
  `AssistantSession`, `AssistantThreads`.
- `rocprofvis_controller_assistant_client.{h,cpp}` ->
  `AssistantChatCall`, `AssistantModelCatalog`, the endpoint URL and key
  helpers.
- `rocprofvis_controller_assistant_tool_schema.{h,cpp}` ->
  `AssistantToolSet`, `BuildAssistantToolsJson`, `AssistantToolNameList`,
  `AssistantToolStatusLabel`, `KnownAssistantHostTools`.
- `rocprofvis_controller_assistant_prompts.{h,cpp}` ->
  `AssistantSystemPrompt`.

### System trace (`src/controller/src/system/`)

- `rocprofvis_controller_trace_system.{h,cpp}` -> `SystemTrace`.
- `rocprofvis_controller_track.{h,cpp}` -> `Track`.
- `rocprofvis_controller_event.{h,cpp}` -> `Event`.
- `rocprofvis_controller_sample.{h,cpp}` -> `Sample`.
- `rocprofvis_controller_sample_lod.{h,cpp}` -> `SampleLOD`.
- `rocprofvis_controller_segment.{h,cpp}` -> `Segment`,
  `SegmentTimeline`.
- `rocprofvis_controller_mem_mgmt.{h,cpp}` -> `MemoryManager`,
  `MemoryPool`, `BitSet`, LRU thread.
- `rocprofvis_controller_graph.{h,cpp}` -> `Graph` (LOD per track).
- `rocprofvis_controller_timeline.{h,cpp}` -> `Timeline`.
- `rocprofvis_controller_table_system.{h,cpp}` -> `SystemTable`.
- `rocprofvis_controller_summary_metrics.{h,cpp}` -> `SummaryMetrics`.
- `rocprofvis_controller_topology.{h,cpp}` -> `TopologyNode`,
  `TopologyRoot`, `Node`, `Process`, `Processor`, `Thread`, `Queue`,
  `Stream`, `Counter`.
- `rocprofvis_controller_flow_control.{h,cpp}` -> `FlowControl`.
- `rocprofvis_controller_call_stack.{h,cpp}` -> `CallStack`.
- `rocprofvis_controller_ext_data.{h,cpp}` -> `ExtData`,
  `ArgumentData`.

### Compute trace (`src/controller/src/compute/`)

- `rocprofvis_controller_trace_compute.{h,cpp}` -> `ComputeTrace`.
- `rocprofvis_controller_workload.{h,cpp}` -> `Workload`.
- `rocprofvis_controller_kernel.{h,cpp}` -> `Kernel`.
- `rocprofvis_controller_pc_sampling.{h,cpp}` -> `PcSampling` for kernels and
  `WorkloadSourceSampling` for workload files, stored source-line sampling, and the file-line cache.
- `rocprofvis_controller_roofline.{h,cpp}` -> `Roofline`.
- `rocprofvis_controller_metrics_container.{h,cpp}` -> `MetricsContainer`.
- `rocprofvis_controller_table_compute.{h,cpp}` -> `ComputeTable`
  (source present; not currently compiled by `src/controller/CMakeLists.txt`).
- `rocprofvis_controller_table_compute_pivot.{h,cpp}` -> `ComputePivotTable`.
- `rocprofvis_controller_plot.{h,cpp}` -> `Plot` base (source present;
  not currently compiled by `src/controller/CMakeLists.txt`).
- `rocprofvis_controller_plot_compute.{h,cpp}` -> `ComputePlot`
  (source present; not currently compiled by `src/controller/CMakeLists.txt`).
- `rocprofvis_controller_plot_series.{h,cpp}` -> `PlotSeries`
  (source present; not currently compiled by `src/controller/CMakeLists.txt`).
- `rocprofvis_controller_compute_metrics.h` -> static catalog
  (`COMPUTE_TABLE_DEFINITIONS`, `COMPUTE_PLOT_DEFINITIONS`,
  `COMPUTE_METRIC_DEFINITIONS`, `ROOFLINE_DEFINITION`).

### Tests (`src/controller/tests/`)

- `rocprofvis_controller_system_tests.cpp`
- `rocprofvis_controller_compute_tests.cpp`
- `rocprofvis_controller_remote_tests.cpp` (remote flag)
- `rocprofvis_controller_assistant_tests.cpp`,
  `rocprofvis_controller_assistant_client_tests.cpp` (Ask Optiq flag)

---

**End of CONTROLLER.md.** When you change the controller, update the
section that covers the area you touched (especially section 14 and
the Reuse Catalog). Keep this file the single source of truth for
"where does X live in the controller" and "what should I reuse instead
of writing it." If you find a duplicate of something listed here,
prefer to delete the duplicate and route callers through the canonical
entry.
