# Embedded Python and script bindings

Scripts run inside the Optiq process. Human approval before a model-written script runs is the security boundary. The import allowlist, reduced builtins and source checks are not a sandbox.

- Keep approval in the [script editor](../view/src/widgets/rocprofvis_script_editor.cpp). `ScriptEditor::ProposeScript` must leave the script pending until the user decides.
- Keep CPython initialization and restrictions in the [runtime](src/rocprofvis_python_runtime.cpp). The [controller bindings](../controller/src/python/) expose trace data through the controller's public C API, never SQLite or UI objects.
- When changing `ALLOWLISTED_MODULES` or `SAFE_BUILTIN_NAMES`, check their dependencies together. For example, scripts defining dataclasses need `__build_class__`. Don't expose unrestricted imports, dynamic code evaluation or attribute lookup by name.
- Update [PYTHON.md](../../PYTHON.md) for script API changes and cover allowed and rejected cases in [script tests](../controller/tests/rocprofvis_controller_script_tests.cpp).

Configure with `-DROCPROFVIS_ENABLE_SCRIPTING=ON`, build `roc-optiq-controller-script-tests` and run it via CTest so it gets the required system trace.
