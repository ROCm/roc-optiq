# Profiler launch

Configure with `-DROCPROFVIS_ENABLE_PROFILER=ON`. For [remote profiling](../remote/AGENTS.md) also enable `-DROCPROFVIS_ENABLE_REMOTE=ON`; neither flag alone builds the remote profiler session.

- Select the binary by `rocprofvis_profiler_tool_t`, never a path from settings or a profile. When set, `tool_directory` and `python_environment` must be absolute directories on the destination host.
- Tool and operation enums are saved as ints, so append only and decode with `ToolFromInt` / `OperationFromInt`.
- Use [SplitArguments](rocprofvis_launch_config.h) for target arguments and `ResolveToolPath` only for local previews. The controller resolves the executable at launch.
- For `rocprof-sys-instrument`, `--output` names a rewritten binary, not a directory. Set the output folder via `ROCPROFSYS_OUTPUT_PATH`. Only run and sample take `--preset` and `--trace`.
- In `TabDescriptor::render_fn`, combine the change flags from every control with `|=`. Short-circuiting with `||` can skip rendering later controls.

`roc-optiq-controller-profiler-tests` covers the controller, not the launch dialog. For dialog changes, add a [UI test](../../AGENTS.md) or verify the command preview manually.
