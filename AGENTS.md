# ROCm Optiq

`roc-optiq` is a C++17 desktop viewer for ROCm traces (`.db`, `.rpd`, `.rpv`) using Dear ImGui and GLFW. Keep public library APIs C11-compatible.

## Where changes belong

These rules apply repo-wide. Read the linked `AGENTS.md` files for the layers and features you change if they aren't already in context.

Keep calls flowing `app` → `view` → `controller` → `model` through the next layer's public `inc/` headers. The app enters the UI through [rocprofvis_view_module.h](src/view/inc/rocprofvis_view_module.h).

- [View](src/view/AGENTS.md) (`src/view/` and `src/app/test/`): fetch trace data through `DataProvider` and the controller C API. Never query SQLite or call model functions from the UI.
  - For [Ask Optiq](src/view/src/agenticprofiling/AGENTS.md), [profiler launch](src/view/src/profiler/AGENTS.md) or [remote/SSH](src/view/src/remote/AGENTS.md), also follow the feature guide.
- [Controller](src/controller/AGENTS.md): owns trace lifetimes, jobs and caches. Keep `src/controller/src/` private. Use the model's query builders instead of writing SQL.
- [Model](src/model/AGENTS.md): owns trace I/O, SQLite and the in-memory data model. See the [model API](src/model/README.md).
- [Python](src/python/AGENTS.md): applies to the runtime, `src/controller/src/python/` bindings and changes to the [script API](PYTHON.md). The runtime must not depend on the controller.

## Implementation rules

- Plan non-trivial changes and their tests. Reuse existing helpers, types and service instances. New APIs and settings need a production caller; keep fakes in tests.
- Use the layer's existing async mechanism. Don't start ad hoc threads.
- Return status codes such as `rocprofvis_result_t`; don't throw exceptions. A failed lookup by ID or name is an error. A successful query with no rows is not.
- Report unknown enum values with `kRocProfVisResultInvalidEnum` or an error log. Handle invalid values after exhaustive switches so the compiler can flag missing cases.
- Use `spdlog` for logging and `ROCPROFVIS_ASSERT` for invariants. Its condition can run twice; handle recoverable failures explicitly.
- Store API keys and SSH credentials only in `SecretStore`, never in logs or JSON. Require human approval before running model-written scripts. The Python allowlist is not a sandbox.
- Follow [CODING.md](CODING.md) over legacy style. Add the AMD/MIT header to new source files. Use `git clang-format` on changed lines only.
- Don't edit `thirdparty/` except `thirdparty/CMakeLists.txt`. Change build inputs, not generated headers (`rocprofvis_version.h`, `rocprofvis_icon_data.h`, `rocprofvis_memory_chart_layouts_generated.h`).

## Build and test

See [BUILDING.md](BUILDING.md) for prerequisites. From the repo root, substitute `linux-debug` or `x64-debug` for `macos-debug` as needed. On Windows add `--config Debug` to the build and `-C Debug` to CTest.

```sh
git submodule update --init --recursive  # for a non-recursive clone
cmake --preset macos-debug -DBUILD_TESTING=ON
cmake --build build/macos-debug --parallel 8
ctest --test-dir build/macos-debug --output-on-failure --no-tests=error -R '^(roc-optiq|datamodel)-'
```

- Enable the feature you're changing or its code may not compile into the build. `-DROCPROFVIS_ENABLE_EXPERIMENTAL=ON` sets defaults; cached options still win. Profiler Hub and UI tests have separate switches.
- For focused checks, build with `--target <target>` and narrow CTest's `-R`. For manual runs, pass `-f` a copy of a trace from `sample/`; opening it can write cached tables.
- Test new logic and public API changes, including the failure or excluded case. Changes spanning controller and model need coverage in both suites.
- Record user-visible changes under the unreleased version in [CHANGES.md](CHANGES.md). Update docs for workflow changes.
- Follow [CONTRIBUTING.md](CONTRIBUTING.md). Use imperative PR titles prefixed by the Jira key when available.
