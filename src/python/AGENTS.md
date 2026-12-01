# AGENTS.md - src/python (embedded CPython for scripts)

Use this when changing the script runtime or what scripts can reach. The root `AGENTS.md` still applies; the user-facing script API is `PYTHON.md`.

- Human approval before a model-written script runs is the security boundary. The import allowlist (`ALLOWLISTED_MODULES`), the builtin set (`SAFE_BUILTIN_NAMES`), and the source screen in `src/python/src/rocprofvis_python_runtime.cpp` are defense in depth with known bypasses (`operator.attrgetter`), not a sandbox. Never describe them as containment.
- Never expose anything that evaluates code or reads attributes by string (`getattr`, `eval`, `__import__`). Keep the builtins coherent with the allowlist: a `class` statement needs `__build_class__`, so `dataclasses` and `enum` break without it.
- When you allow a module or builtin, add a test for each promise in `src/controller/tests/rocprofvis_controller_script_tests.cpp` (build with `-DROCPROFVIS_ENABLE_SCRIPTING=ON`).
- This library links only `roc-optiq-core`, `spdlog`, and libpython, never the controller. The bindings in `src/controller/src/python/` call only the public C ABI.
