# AGENTS.md - Ask Optiq (src/view/src/agenticprofiling)

Use this when changing the assistant. `src/view/AGENTS.md` and the root `AGENTS.md` still apply. Built only with `-DROCPROFVIS_ENABLE_AGENTIC_PROFILING=ON`.

- A tool needs a schema entry in `rocprofvis_ai_tool_schema.cpp` and a body in a `*_tools.cpp` handler table; one without the other is unreachable. System and compute traces have separate tool sets, so register the tool in the set it belongs to.
- Treat tool arguments as hostile. Build filters with `BuildAssistantFilterExpression`, which allows only `ASSISTANT_QUERY_COLUMNS` and `ASSISTANT_QUERY_OPERATORS`, quotes literals, and escapes `LIKE` wildcards. Check its `error_out`, because no filters also returns an empty string.
- Model-written scripts are offered for approval and never run on their own.
- The API key lives only in `SecretStore`, keyed by provider name. When an endpoint's origin changes, clear its stored key (`AssistantEndpointsShareOrigin`, `ClearAssistantToken`). HTTP clients keep `set_follow_location(false)` and send the key only where `OriginMayCarryToken` allows.
- Pending requests carry their `project_id` (`AssistantFetchState`); never keep a `Project*`, `DataProvider*`, or view pointer across frames.
- Tests: `roc-optiq-assistant-tests` needs no GPU, trace, or endpoint; `roc-optiq-assistant-client-tests` runs the HTTP client against a loopback server.
