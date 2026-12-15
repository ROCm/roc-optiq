# Ask Optiq

Configure the app with `-DROCPROFVIS_ENABLE_AGENTIC_PROFILING=ON`. Compute tools also require `ROCPROFVIS_ENABLE_AGENTIC_COMPUTE` (on by default with Ask Optiq); script tools require `-DROCPROFVIS_ENABLE_SCRIPTING=ON`.

- Register a tool in both the [schema](rocprofvis_ai_tool_schema.cpp) and the appropriate `*_tools.cpp` handler table. Match names, feature guards and trace kinds: system and compute tools have separate dispatch paths.
- Treat tool arguments as untrusted. Use [`BuildAssistantFilterExpression`](rocprofvis_ai_tool_query.cpp) for column and operator validation, quoting and `LIKE` escaping. Check `error_out`: an empty expression can also mean no filters.
- Send generated scripts to `OptiqActions::ProposeScript` for [user approval](../../../python/AGENTS.md). Never call `ExecuteScript` directly from a tool.
- If `AssistantEndpointsShareOrigin` reports an origin change, clear the provider's key with `ClearAssistantToken`. Keep redirects disabled and send keys only where `OriginMayCarryToken` allows.
- Pending requests carry their `project_id` (`AssistantFetchState`); never keep a `Project*`, `DataProvider*`, or view pointer across frames.

`roc-optiq-assistant-tests` covers trace links and comparison even when the assistant is disabled. `roc-optiq-assistant-client-tests` requires the feature and runs against a loopback server. For panel changes enable the [UI tests](../../AGENTS.md) too.
