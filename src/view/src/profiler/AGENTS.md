# AGENTS.md - Profiler launch (src/view/src/profiler)

Use this when changing profiler launch. `src/view/AGENTS.md` and the root `AGENTS.md` still apply; the contracts are in comments in `rocprofvis_launch_config.h`. Built only with `-DROCPROFVIS_ENABLE_PROFILER=ON`.

- The binary is chosen by `rocprofvis_profiler_tool_t`, never a path from settings or a profile. `tool_directory` and `python_environment` must be absolute directories.
- Tool and operation enums are saved as ints, so append only and decode with `ToolFromInt` / `OperationFromInt`.
- `ResolveToolPath` is for local launches only; a remote launch resolves the tool on the remote host.
- Word-split target arguments with `SplitArguments`, never by hand.
- rocprof-sys flags differ per subcommand: `--output` and `--preset` exist only on run and sample, so instrument takes its output folder from `ROCPROFSYS_OUTPUT_PATH`.
- A backend tab's `TabDescriptor::render_fn` returns whether the user changed a setting that frame: OR together the return value of every control rather than inferring it from ImGui state.
- Tests: `roc-optiq-controller-profiler-tests` covers the controller side of launch.
