# UI.md - ROCm Optiq View Layer Guide

This document is the source-of-truth guide for `src/view/` and its
UI-facing integration with `src/app/` and `src/controller/`. Read the
root [`AGENTS.md`](../AGENTS.md) first for the guide map.

**Scope:** View-layer class architecture, ownership and data flow,
where UI code lives, and a reuse catalog so contributors do not
duplicate existing widgets, events, or utilities. Sections 1-5 retain
the project context needed to work safely in the View; the sibling
guides are authoritative for controller and model internals. For
per-method API details, read the headers under `src/view/src/`. When
this file and the source disagree, the source is authoritative; update
this file in the same change.

It pairs with the human-facing docs:

- `README.md` - User-facing usage instructions and UI tour.
- `BUILDING.md` - Build instructions per platform.
- `CODING.md` - Hard rules on style, naming, formatting (READ THIS FIRST
  before changing any C++).
- `.github/CONTRIBUTING.md` - Contribution workflow.

It also pairs with sibling agent guides under `.agents/`:

- [`.agents/CONTROLLER.md`](./CONTROLLER.md) - controller-layer deep
  dive (C ABI, async fetch, memory manager, segment timeline). Read
  this when your change touches `src/controller/`. The brief
  controller summary in section 5 of this file is the high-level
  pass; `CONTROLLER.md` is the source of truth.
- [`.agents/DATABASE.md`](./DATABASE.md) - database / model layer
  deep dive (SQLite adapters, query pipeline, packed table, data
  model, topology, metadata versioning, CFFI). Read this when your
  change touches `src/model/`. The brief model summary in section
  5 of this file is the high-level pass; `DATABASE.md` is the
  source of truth.
- [`.agents/SCRIPTING.md`](./SCRIPTING.md) - planned in-app Python
  analysis (editor sends source strings; controller owns execution).
  Read this when adding script UI or Ask Optiq script tools.

When humans and `CODING.md` disagree with this file, `CODING.md` wins.

---

## Table of Contents

1. Project Identity
2. Build & Run
3. Repository Layout
4. Architectural Pillars
5. Module Boundaries
6. The View Layer - Top-Down Tour
7. Widget Library Reference (`src/view/src/widgets/`)
8. Track Item Hierarchy (Timeline rendering primitives)
9. Trace View Internals (System Profiler UI)
10. Compute View Internals (Compute Profiler UI)
11. UI Models (`src/view/src/model/`)
12. Cross-cutting Services (Events, Monitoring, Settings, Logging, Persistence, Ask Optiq)
13. Remote / SSH and Profiler Launch UI
14. Data Flow: Requests, Remote Operations, and Profiler Runs
15. Coding Conventions in this Repo
16. Comment & Documentation Style
17. Reuse Catalog: Before You Write a New X
18. Common Pitfalls
19. Quick Reference Index of Every UI Class

---

## 1. Project Identity

- **Name:** ROCm Optiq - `roc-optiq`
- **Owner:** AMD / ROCm
- **License:** MIT (`LICENSE.md`)
- **Language:** C++17. Public C library headers use C11.
- **GUI toolkit:** Dear ImGui (immediate-mode), `thirdparty/imgui/`. The repo
  does **not** use Qt, GTK, wxWidgets, or any retained-mode toolkit.
- **Plotting:** ImPlot (`thirdparty/implot/`).
- **Window/input:** GLFW (`thirdparty/glfw/`).
- **Render backend:** Vulkan (preferred) with OpenGL fallback. Selected by
  `src/app/src/rocprofvis_imgui_backend.cpp`.
- **Persistence / parsing:** SQLite (`thirdparty/sqlite3/`), jsoncpp, yaml-cpp.
- **HTTPS (Ask Optiq):** cpp-httplib (`thirdparty/cpp-httplib/`, a submodule
  pinned to v0.53.1). TLS follows `CRYPTO_BACKEND`: vendored mbedTLS by
  default, or a system OpenSSL when `-DCRYPTO_BACKEND=OpenSSL` (the same
  choice as remote/SSH). Targets the OpenAI chat-completions API. Built
  only under `ROCPROFVIS_ENABLE_AGENTIC_PROFILING` (default OFF).
- **Markdown and selectable text:** `MarkdownView`
  (`src/view/src/widgets/rocprofvis_markdown.h`). It is app code, not a
  third-party library. Parsing lives in `rocprofvis_markdown_parser` and
  layout and drawing in `rocprofvis_markdown_layout`, beside the widget.
  Mouse input, selection, and copy/paste stay in the widget. All of it
  depends only on Dear ImGui. It draws Markdown or plain text wrapped
  to the window. Selection can be turned off per view
  (`MARKDOWN_SELECTABLE`) or app-wide
  (`MarkdownView::SetSelectionEnabled`). Compiled into the app in every
  build; Ask Optiq messages are its first user.
- **Logging:** spdlog (`thirdparty/spdlog/`). Use `spdlog::info/warn/error`,
  never `std::cout` / `printf` / `iostream`.
- **File dialog:** Native via `nativefiledialog-extended` on most platforms,
  with `ImGuiFileDialog` as a built-in fallback (used automatically over
  SSH / remote display sessions). See `BUILDING.md` -> "File dialog
  behavior on Linux".
- **Trace formats consumed:** `*.db`, `*.rpd`, and `*.rpv` (project files).

## 2. Build & Run

Use CMake presets (`CMakePresets.json`). Don't hand-write CMake commands.

- Windows: `cmake --preset x64-debug` then build with the matching build preset.
- Linux:   `cmake --preset linux-release` -> `cmake --build build/linux-release`.
- macOS:   `cmake --preset macos-release` -> `cmake --build build/macos-release`.

Output executable:

- Windows debug: `build/x64-debug/Debug/roc-optiq.exe`
- Linux:         `build/<preset>/roc-optiq`
- macOS:         `build/<preset>/roc-optiq`

CMake options worth knowing:

- `ROCPROFVIS_ENABLE_EXPERIMENTAL` - umbrella that flips the default of
  every in-development option below (profiler, remote, Ask Optiq,
  scripting, trace compare, multi-window) to on; an explicit
  `-DROCPROFVIS_ENABLE_<X>=OFF` still wins. CI experimental builds set only
  this, so new in-development options need no workflow change. Add new ones
  with `${ROCPROFVIS_EXPERIMENTAL_DEFAULT}` as the default.
  `ROCPROFVIS_ENABLE_PROFILER_HUB` is intentionally excluded while unstable.
- `ROCPROFVIS_ENABLE_INTERNAL_BANNER` - draws a watermark on internal builds.
- `ROCPROFVIS_DEVELOPER_MODE` - enables extra menus, the Debug Window, and
  `ComputeTester`. Guarded with `#ifdef ROCPROFVIS_DEVELOPER_MODE` in code.
- `ROCPROFVIS_ENABLE_PROFILER` - enables the in-app profiler launcher
  (default off).
- `ROCPROFVIS_ENABLE_REMOTE` - enables SSH connection, browse, transfer,
  and remote-trace UI (default off). Remote profiling needs both remote
  and profiler support.
- `ROCPROFVIS_ENABLE_TRACE_COMPARE` - enables the in-development systems
  trace comparison UI (`File > Compare`, default off). Guarded with
  `#ifdef ROCPROFVIS_ENABLE_TRACE_COMPARE` in code.
- `ROCPROFVIS_MULTI_WINDOW` - enables the in-development multi-window
  support (default off).
- `USE_NATIVE_FILE_DIALOG` - off disables `nativefiledialog-extended`.

The CLI flag `--file-dialog={auto|imgui|native}` overrides dialog selection
at runtime (see `src/app/src/rocprofvis_cli_parser.h`).

## 3. Repository Layout

```
.
+-- src/                  # All first-party code
|   +-- app/              # Entry point: window, GLFW, ImGui backend, CLI
|   |   +-- inc/          # rocprofvis_imgui_backend.h, rocprofvis_version.h
|   |   +-- src/          # main.cpp, app_shell, rocprofvis_glfw_util, imgui_(opengl|vulkan), cli_parser, platform_helpers
|   +-- core/             # Tiny core lib: assert macros, profile markers
|   |   +-- inc/          # rocprofvis_core.h, rocprofvis_core_assert.h
|   |   +-- src/
|   +-- model/            # Trace I/O & data model. Builds the C ABI.
|   |   +-- inc/          # rocprofvis_c_interface.h, rocprofvis_interface.h
|   |   +-- python/       # CFFI bindings
|   |   +-- src/common/   # Error handling, C interface impl
|   |   +-- src/database/ # SQLite, RocPD/RocProf adapters, query factories
|   |   +-- src/datamodel # In-memory dm_* types (events, tracks, samples)
|   |   +-- src/test*/    # Unit tests (Catch2)
|   +-- controller/       # Coordinates model + view, owns async futures/handles
|   |   +-- inc/          # rocprofvis_controller.h + rocprofvis_profiler.h
|   |   +-- src/          # Generic controller plumbing
|   |   +-- src/system/   # System-profile-specific (events, samples, tracks...)
|   |   +-- src/compute/  # Compute-profile-specific (kernels, roofline...)
|   |   +-- src/remote/   # SSH bridge/client/known-host handling
|   |   +-- src/profiler/ # Local/remote profiler process execution
|   |   +-- tests/        # System & compute Catch2 tests
|   \-- view/             # << This is the UI. Read sections 6-14. >>
|       +-- inc/          # rocprofvis_view_module.h (entry: init/render/destroy)
|       +-- src/          # All UI classes
|       |   +-- compute/  # Compute-only views
|       |   +-- icons/    # Icon font glyph constants & ranges
|       |   +-- model/    # UI-side data models (cached projections)
|       |   |   +-- compute/
|       |   +-- profiler/ # Profiler launcher/session UI (optional)
|       |   +-- remote/   # SSH profiles, sessions, dialogs (optional)
|       |   +-- welcome/  # WelcomePage empty state
|       |   +-- widgets/  # Reusable widget library (use these first!)
+-- thirdparty/           # Vendored libs (imgui, glfw, sqlite3, spdlog, ...)
+-- resources/            # Icons, fonts, AMD logo, embedded assets
+-- sample/               # Sample traces (.db, .rpd, .rpv)
+-- docs/                 # ReadTheDocs sources, screenshots
+-- wix/                  # WiX v4 MSI sources (PACKAGE_WIX)
+-- docker/               # Container build helpers
+-- .github/workflows/    # CI: ubuntu, oracle, rocky, windows, macos
+-- CMakeLists.txt        # Root build
+-- CMakePresets.json     # Build presets (preferred entrypoint)
+-- CODING.md             # Coding standards (HARD RULES)
+-- BUILDING.md           # Per-platform build steps
+-- README.md             # Public README + UI tour
+-- AGENTS.md             # Root pointer to .agents/ guides
\-- .agents/              # AI/agent architecture guides
    +-- UI.md             # This file: View-layer guide
    +-- CONTROLLER.md     # Controller-layer deep dive
    \-- DATABASE.md       # Model/database-layer deep dive
```

## 4. Architectural Pillars

ROCm Optiq is layered model -> controller -> view, with a thin app shell
on top. The same trace can drive multiple parallel projects (one per tab).

```
                   +-------------------------+
                   |  app/ (main, GLFW,      |
                   |  Vulkan/GL backend, CLI)|
                   +------------+------------+
                                | calls rocprofvis_view_init/render/destroy
                                v
                   +-------------------------+
                   |  view/  (ImGui UI)      |
                   |  AppWindow singleton    |
                   |  N projects in tabs     |
                   +------------+------------+
                                | DataProvider per project
                                v
                   +-------------------------+
                   |  controller/  (C ABI)   |
                   |  rocprofvis_controller* |
                   |  futures / data handles |
                   +------------+------------+
                                |
                                v
                   +-------------------------+
                   |  model/ (SQLite, parse) |
                   |  rocprofvis_dm_* types  |
                   +-------------------------+
```

Key invariants:

1. **The view never touches SQLite or trace files directly.** It calls
   `controller`'s C API through `DataProvider`.
2. **The controller exposes a stable C ABI** (`src/controller/inc/`) to
   C/C++ callers. All long-running operations are asynchronous via
   `rocprofvis_controller_future_t`. Python CFFI binds the model ABI
   directly; it does not call the controller.
3. **The view is single-threaded immediate mode.** All ImGui calls happen on
   the main thread inside the per-frame `Render()` traversal. Heavy work
   (queries, remote I/O, profiler runs, save, cleanup) is offloaded to
   controller futures, `AppMonitor`, or owned `std::future<...>` jobs.
4. **Ownership is explicit.** Every `ProjectItem` owns one `DataProvider`. Every
   widget that subscribes to events stores its `EventManager::SubscriptionToken`
   and unsubscribes in its destructor.
5. **Normal project state is keyed by trace path.** Compare projects are
   the exception: `AppWindow::MakeCompareId()` creates a synthetic ID
   and `ProjectItem::OpenCompare()` persists both source paths.
6. **The app supports both system traces (`TraceView`) and compute traces
   (`ComputeView`)**, both deriving from `RootView` and selected by
   `ProjectItem::TraceType`.
7. **Long-running UI operations are non-blocking.** SSH and profiler
   sessions register with `AppMonitor`; status changes become typed
   `RocEvent`s and teardown is deferred until controller futures resolve.

## 5. Module Boundaries

### `src/app/`

Owns the OS-level shell. Code declared here lives in
`namespace RocProfVis::App`, except the GLFW window helpers and OS
workarounds in `RocProfVis::Platform`. Platform code talks only to GLFW and
the OS and never calls into the View; the app shell reports window changes
to the View. Specifically:

- `main.cpp` - GLFW window and the lazy frame loop that calls
  `rocprofvis_view_render()` and sleeps unless
  `rocprofvis_view_wants_continuous_render()` or an input/event wake
  requires more frames. `test/test_main.cpp` is the UI test harness's
  counterpart with its own frame loop.
- `rocprofvis_app_shell.{h,cpp}` - startup code shared by both
  executables: log setup, common CLI options with `--help`/`--version`
  handling, `--backend`/`--file-dialog` parsing, the drop/close/resize
  callbacks, and fullscreen toggles, including telling the View about
  fullscreen changes. Put code both executables need here instead of
  copying it.
- `rocprofvis_glfw_util.{h,cpp}` - cross-platform GLFW window helpers in
  `RocProfVis::Platform`: `FullscreenState`, `toggle_fullscreen`,
  `sync_fullscreen_state`, `get_current_monitor`. Use these instead of
  touching GLFW directly.
- `rocprofvis_platform_helpers.{h,cpp}` /
  `rocprofvis_platform_helpers_macos.mm` - per-OS workarounds such as the
  Linux content-scale fallback and floating-viewport fixes. Each is only
  implemented for its platform, so guard calls with the matching macro.
- `rocprofvis_imgui_backend.{h,cpp}` plus `rocprofvis_imgui_opengl.cpp` /
  `rocprofvis_imgui_vulkan.cpp` - selects renderer at runtime, sets up
  ImGui's backend, and exposes the texture-creation callback that
  `GuiTexture::SetBackend()` plugs into.
- `rocprofvis_cli_parser.{h,cpp}` - generic short/long flag parser
  (`CLIParser::AddOption`). Flags both executables take are registered in
  `add_common_cli_options` (`rocprofvis_app_shell.cpp`):
  `-v/--version [hash]`, `-f/--file <path>`, `-b/--backend {auto|vulkan|opengl}`,
  `-d/--file-dialog {auto|native|imgui}`, `-h/--help`. Each executable's
  `parse_command_line_args` adds its own flags (`-r/--drag-repair` in Linux
  multi-window builds, `-t/--run-tests` in the test harness). `-v` prints the
  version. `-v hash` also prints the
  git commit. Official builds print the hash alone. An unofficial build
  prints `unknown` and a line that the commit hash is not recorded. About
  shows the same text.

### `src/core/`

Tiny library reused by every other module. Its job is to be header-light:

- `rocprofvis_core_assert.h` - `ROCPROFVIS_ASSERT(cond)` and related
  assert/return helpers. Use language `static_assert` for compile-time
  invariants. Do not use bare `assert()`.
- `rocprofvis_core_profile.h` - lightweight profiling markers used to
  instrument hot paths. Wrap costly work in these instead of adding
  ad-hoc timers.
- `rocprofvis_core.h` - umbrella header.

### `src/model/`

Owns the on-disk trace and produces typed in-memory records. The view
should not include anything from this directory directly.

- `inc/rocprofvis_interface.h` - model C ABI declarations parsed by
  Python CFFI.
- `inc/rocprofvis_c_interface.h` - C++ convenience wrappers/helpers.
- `src/database/` - SQLite adapters (`rocprofvis_db_sqlite`), source-format
  adapters (`rocprofvis_db_rocpd`, `rocprofvis_db_rocprof`), packed storage,
  query builders/factories, expression filter, schema versioning.
- `src/datamodel/` - in-memory data structures with the prefix `dm_`:
  `dm_event_record`, `dm_event_track_slice`, `dm_pmc_record`,
  `dm_pmc_track_slice`, `dm_flow_trace`, `dm_stack_trace`, `dm_table`,
  `dm_table_row`, `dm_topology`, `dm_track`, `dm_track_slice`, `dm_trace`,
  `dm_ext_data`. These are the canonical model types.
- `src/common/rocprofvis_error_handling.{h,cpp}` - error propagation
  primitives (`rocprofvis_dm_result_t` codes).
- `src/model/src/tests/` - Catch2 model tests
  (`src/model/src/test/` contains exploratory drivers).
- `python/` - CFFI build script (`rocprofvis_cffi_build.py`) and tests.

### `src/controller/`

The bridge between model and view. **Public** API in `inc/`:

- `rocprofvis_controller.h` - the full C function set. Highlights:
  - `rocprofvis_controller_alloc(filename)` / `rocprofvis_controller_load_async`.
  - `rocprofvis_controller_alloc_compare(filenames, count)` for
    multi-source compare projects (`#ifdef ROCPROFVIS_ENABLE_TRACE_COMPARE`).
  - `rocprofvis_controller_future_alloc/free` for async fences.
  - `rocprofvis_controller_array_alloc` and `_arguments_alloc` for batched
    calls.
  - `rocprofvis_controller_get_uint64/double/object/string/...` - generic
    property accessor (see `rocprofvis_property_t`).
  - Specialized fetchers per category (events, samples, summary, kernels,
    roofline, metrics, queue utilization, cleanup, save trim, etc).
- `rocprofvis_controller_enums.h` / `_types.h` - all opaque handles
  (`rocprofvis_handle_t`, `rocprofvis_controller_t`, ...) and result codes.
- `rocprofvis_profiler.h` - profiler config/session C API used by the
  optional launcher, including local and remote async launch.
- `rocprofvis_controller_analysis.h` - `rocprofvis_analysis_*` C API
  (queue utilization, counter statistics, top-events tables, the
  summary fetch and its per-category instance tables), plus every
  summary enum: categories, aggregation levels, the property groups,
  and the metric index enums `SummaryInfo` uses to index its arrays.

Only `inc/` is exported to consumers; `src/` is a `PRIVATE` include
directory of `roc-optiq-controller`, so a View include of a controller
`src/` header fails to compile.

Internal source layout under `src/controller/src/`:

- `rocprofvis_controller.cpp` - lifecycle, dispatch.
- `rocprofvis_controller_future.{h,cpp}` - the async future type.
- `rocprofvis_controller_array.{h,cpp}` - growable array used in args.
- `rocprofvis_controller_arguments.{h,cpp}` - typed argument lists for
  controller calls.
- `rocprofvis_controller_data.{h,cpp}` - shared "result data" wrapper.
- `rocprofvis_controller_handle.{h,cpp}` - common opaque handle base;
  retention is selective for pooled object types, not universal
  reference counting.
- `rocprofvis_controller_id.h` - 64-bit ID encoding helpers.
- `rocprofvis_controller_job_system.{h,cpp}` - small thread pool for
  async work. Prefer scheduling controller async work here; if a
  dedicated thread is necessary, follow the ownership/lifetime pattern
  used by `MemoryManager`.
- `rocprofvis_controller_string_table.{h,cpp}` - intern-style table.
- `rocprofvis_controller_table.{h,cpp}` - generic table support.
- `rocprofvis_controller_trace.{h,cpp}` - trace-file lifecycle.
- `rocprofvis_controller_analysis.cpp` /
  `rocprofvis_controller_analysis_internal.h` - cross-cutting analytics
  (e.g. queue utilization).
- `system/` - per-domain modules covering events, ext_data, flow
  control, graphs, memory management, samples (and sample LOD),
  segments, summary (+metrics), tables, timeline, topology, traces,
  tracks, call stack.
- `compute/` - per-domain modules covering kernel, metrics container,
  plots (+compute, +series), roofline, table compute (+pivot), trace
  compute, workload.
- `remote/` - SSH bridge/client/known-host implementation behind the
  controller C API; the View never links libssh2 directly.
- `profiler/` - profiler command construction, process execution, and
  optional SSH executor.
- `tests/` - Catch2 system + compute tests.

### `src/view/`

This is the entire UI and the largest target. The remainder of this
document focuses on it. The single public entry surface is
`src/view/inc/rocprofvis_view_module.h`:

```cpp
bool rocprofvis_view_init(std::function<void(int)> notification_callback,
                          rocprofvis_view_file_dialog_preference_t pref);
void rocprofvis_view_render(const rocprofvis_view_render_options_t& opts);
void rocprofvis_view_destroy();
void rocprofvis_view_open_files(const std::vector<std::string>& paths);
void rocprofvis_view_set_fullscreen_state(bool is_fullscreen);
void rocprofvis_view_set_texture_backend(...);
std::string rocprofvis_get_application_config_path();
bool rocprofvis_view_is_remote_display_session();
std::string rocprofvis_get_application_log_path();
bool rocprofvis_view_wants_continuous_render();
```

These are the only symbols `app/` should call from `view/`. Internally
they all forward to `RocProfVis::View::AppWindow`.

## 6. The View Layer - Top-Down Tour

Everything in the view lives in `namespace RocProfVis::View`. The widget
hierarchy is rooted at `AppWindow` and looks like this for a typical
"opened a system trace" session:

```
AppWindow (singleton, RocWidget)
|
|  ImGui menu bar (rendered inline before m_main_view->Render():
|    File / Edit / View / Help [+ Developer in dev mode])
|
+-- VFixedContainer m_main_view  (vertical fixed layout, 3 slots)
|   +-- [0] toolbar slot (RootView::GetToolbar(), per active project)
|   +-- [1] main_area_item : RocCustomWidget
|   |       renders m_tab_container OR WelcomePage if no tabs
|   |       Per-tab widget = ProjectItem::GetView() = RootView
|   |         |
|   |         +-- TraceView : RootView                 (system trace)
|   |         |   +-- m_tool_bar      : RocCustomWidget (slotted into [0])
|   |         |   +-- m_horizontal_split_container : HSplitContainer
|   |         |   |   +-- left  : SideBar (topology tree)
|   |         |   |   +-- right : VSplitContainer
|   |         |   |              +-- top    : VFixedContainer
|   |         |   |              |           +-- TimelineView (+ Minimap below)
|   |         |   |              +-- bottom : AnalysisView
|   |         |   +-- m_event_search   : EventSearch (toolbar pop-down)
|   |         |   +-- m_summary_view   : SummaryView (separate sub-window)
|   |         |   +-- AnnotationsManager (per-project, drives StickyNote items)
|   |         |   +-- MeasurementController (two-point timeline measurement)
|   |         |   +-- TimelineSelection (per-project, owns selection state)
|   |         |
|   |         \-- ComputeView : RootView                 (compute trace)
|   |             +-- m_tool_bar       : RocCustomWidget (slotted into [0])
|   |             +-- m_summary_view   : ComputeSummaryView (floating "Summary" window)
|   |             +-- m_kernel_details : ComputeKernelDetailsView (the whole view, no
|   |             |     tab bar: resizable panes incl. ComputeTableView,
|   |             |     ComputeIsaView and ComputeWorkloadView; compare A/B)
|   |             +-- (m_compute_tester : ComputeTester, dev mode only, floating window)
|   +-- [2] status bar (RocCustomWidget calling AppWindow::RenderStatusBar)
+-- WelcomePage              : empty-state landing page
+-- CompareFilesDialog       : two-trace compare modal (File > Compare, ROCPROFVIS_ENABLE_TRACE_COMPARE)
+-- m_settings_panel        : SettingsPanel (modal, opened via menu or AppWindow::ShowSettings(category))
+-- m_confirmation_dialog   : ConfirmationDialog
+-- m_message_dialog        : MessageDialog
+-- ProfilerLauncherDialog   : optional profiler UI
+-- SshTestDialog            : File > Open Remote... (ROCPROFVIS_ENABLE_REMOTE)
+-- AppMonitor               : singleton; polls background controller operations
+-- LogViewer                : singleton production log overlay
+-- NotificationManager     : singleton, drawn last (toasts overlay)
+-- DebugWindow             : singleton, dev mode only
```

### `AppWindow` - the root singleton

File: `src/view/src/rocprofvis_appwindow.{h,cpp}`. Owns global UI state:

- `static AppWindow* GetInstance() / DestroyInstance()` - lifetime is
  managed via these. **Never `new` an `AppWindow` directly.**
- `bool Init()` - one-time setup (settings, fonts, event manager, image
  helpers). Called by `rocprofvis_view_init`.
- `void Render()` / `void Update()` - per-frame entry points.
- `void OpenFile(std::string file_path)` - opens a trace or `.rpv`
  project. Routes via `ProjectItem::Open()` and adds a tab. A duplicate
  open (`OpenResult::Duplicate`) focuses the existing tab and shows a
  "Trace Already Open" message rather than opening a second tab. While
  the Compare dialog is open (`ROCPROFVIS_ENABLE_TRACE_COMPARE`),
  dropped/opened files fill its slots instead of opening standalone tabs.
- `void OpenCompare(base_path, target_path)` / `MakeCompareId(files)` -
  creates a synthetic compare project containing two trace sources. The
  `File > Compare` entry point, the dialog, and these methods are gated
  behind `ROCPROFVIS_ENABLE_TRACE_COMPARE`.
- `void ShowConfirmationDialog(title, message, on_confirm)` /
  `ShowMessageDialog` - centralized modal dialogs. Always go through
  these, do not create your own popups for ok/cancel flows.
- `void ShowSaveFileDialog(...)` / `ShowOpenFileDialog(...)` - file
  pickers. Auto-routes between native and ImGui implementations based on
  `m_file_dialog_preference`.
- `void ShowPathPickerDialog(...)` - folder picker used by workflows
  such as profiler output selection.
- `void ApplyPanelVisibilitySettings()` - applies the global toolbar,
  details, topology, and histogram flags to every live layout. The
  View menu and programmatic UI actions must both use this path.
- `void ShowProfilerLauncher()` - lazy-opens the optional profiler
  launcher (`ROCPROFVIS_ENABLE_PROFILER`).
- `ProjectItem* GetCurrentItem() / GetItem(id)` - lookup helpers.
- `BeginAppShutdown()` - graceful shutdown that drains async
  `DataProvider` cleanup jobs and `AppMonitor` operations. Use this
  rather than terminating the process.
- `WantsContinuousRender()` - keeps the lazy app loop awake while any
  of these need frames: provider cleanup jobs, shutdown/disable flags,
  pending events (`EventManager::HasPendingEvents()`), active
  notifications, `AppMonitor::HasPendingOperations()`,
  `LogViewer::IsLiveUpdating()`, any project still loading or with
  pending requests, or the active `RootView::WantsContinuousRender()`
  (which itself covers the `LoadingTimer`, an in-progress sticky-note
  drag, and reorder auto-scroll).
- `SetTabLabel(label, id)` - pushed to the `TabContainer` via the
  `ProjectItem` system; useful when a child view wants to indicate dirty
  state.

State of note:
- `m_main_view` (`shared_ptr<VFixedContainer>`) - 3-slot vertical layout
  for the main window: `[0]` toolbar slot (filled from
  `RootView::GetToolbar()` of the active tab via the `m_tool_bar_index`
  index), `[1]` `RocCustomWidget` that renders `m_tab_container` or
  `WelcomePage`, `[2]` status bar. The ImGui menu bar is rendered
  inline by `AppWindow::Render()` before this view, not slotted in.
- `m_tab_container` (`shared_ptr<TabContainer>`) - the open-tab strip;
  source name is `TAB_CONTAINER_SRC_NAME` (`"MainTabContainer"`).
  `RenderTabContextMenu(tab)` supplies the copy entries of its
  right-click menu (rendered after the project-group entries from
  `RenderTabGroupContextMenu`): "Copy file name" (the tab label) and
  "Copy full path" (the tab id, which is what the tab tooltip shows). A
  compare tab has no single file - its id is the synthetic
  `compare://a|b` - so `GetTabCompareSources(tab)` pulls the
  `CompareSourceInfo` list off the item's `TraceDataModel` and both
  entries become submenus listing each source by its A / B badge, plus
  an "All" entry that copies every value one per line.
- `m_items` (`unordered_map<string, unique_ptr<ProjectItem>>`) - one
  entry per open tab (normal trace path or synthetic compare ID).
- `m_projects` (`vector<unique_ptr<Project>>`) - the Chrome-style tab
  groups; each `Project` references a subset of `m_items` by id.
- `m_provider_cleanup_jobs` - async cleanup of in-flight `DataProvider`
  requests when a tab closes or the app exits.
- `m_status_message`, `m_status_show_busy_indicator` -
  `UpdateStatusBar()` combines active-project request progress,
  provider cleanup jobs, monitored SSH/profiler operations, and idle
  SSH-session counts.
- Subscribed events: `kTabClosed`, `kTabSelected`, `kFontSizeChanged`.

`AppWindow::Update()` polls `AppMonitor`, dispatches queued events, then
polls `LogViewer`. Keep controller polling and ImGui rendering on the
main thread; callbacks may enqueue events from worker threads, but
widgets consume them during normal frame dispatch.

### `ProjectItem` - per-tab bundle

File: `rocprofvis_project.{h,cpp}`. Wraps everything tied to a single
trace file:

- `OpenResult Open(std::string& file_path)` - opens a `.rpv`/trace and
  attaches a `RootView` (either `TraceView` or `ComputeView`). Returns
  `Success`, `Duplicate`, or `Failed`.
- `OpenResult OpenCompare(project_id, file_paths)` - builds a system
  trace project through
  `rocprofvis_controller_alloc_compare(file_ptrs.data(), count)`,
  then attaches compare-source metadata and the supplied synthetic ID.
  Compiled only under `ROCPROFVIS_ENABLE_TRACE_COMPARE`; opening a
  compare `.rpv` without that flag fails with a rebuild message.
- `void Save()` / `void SaveAs(file_path)` - serializes registered
  `ProjectItemSetting`s into a single-item `.rpv`.
- `jt::Json ExportSettingsJson(base_dir)` / `OpenFromSettingsJson(json,
  base_dir, out_id)` - export/restore this item's full settings JSON so it
  can be embedded in, and reopened from, a saved project group.
- `void RegisterSetting(ProjectItemSetting*)` - any per-item state that
  must persist participates by deriving from `ProjectItemSetting` and
  registering itself in its constructor. Examples:
  `TimelineViewProjectItemSettings`, `SystemTraceProjectItemSettings`,
  `AnnotationsManagerProjectItemSettings`, and the per-track `TrackOptions`
  family (persisted via the nested `TrackOptions::TrackProjectItemSetting`).
- `jt::Json& GetSettingsJson()` - the in-memory JSON tree. JSON keys
  used in `.rpv` files are the `JSON_KEY_*` constants in this header.
- `TraceType GetTraceType()` - `Undefined | System | Compute`.
- `GetID()` - the trace path (or synthetic compare ID); used as event
  source ID and the `PresetManager` registration key.

### `Project` - tab group (Chrome-style)

File: `rocprofvis_project.{h,cpp}`. A named, colored, ordered group of
`ProjectItem`s (like a browser tab group), plus a memory of closed items
for reopening. `AppWindow::m_projects` owns these; each references its
members in `m_items` by id.

- Members: `GetItemIds()` / `AddItem` / `RemoveItem` / `SetItemOrder`,
  `GetName`/`SetName`, `GetColor`/`SetColor` (a color from
  `SettingsManager::GetColorWheel()`), `IsCollapsed`/`SetCollapsed`,
  `GetClosedItems`/`AddClosedItem`, and `GetFilePath`/`SetFilePath`/
  `IsSaved` (the associated `.rpv`).
- **A `.rpv` is always a project.** New files store `name`, `color`, and an
  `items` array where each entry embeds a `ProjectItem`'s full settings
  JSON (so track order/heights, bookmarks, annotations restore). Old
  single-item `.rpv`s (no `items` array) open as a one-tab project.
  `AppWindow::SaveProjectGroup` / `OpenProjectGroupFile` handle both, and
  `Save` / `Save As` operate on the whole project when the active tab is
  grouped.
- `AppWindow` group ops: `CreateProject`, `AssignItemToProject`,
  `RemoveItemFromProjectMembership`, `UngroupProject`, `CloseProjectTabs`,
  `ReopenClosedItem`, and `RefreshTabGroups` (pushes color/label onto tabs
  and keeps group members contiguous). `RenderProjectMenuBody` is shared by
  the `File > Projects` submenu and the tab-strip chip context menu.

### `RootView` - polymorphic per-trace view

File: `rocprofvis_root_view.{h,cpp}`. Tiny base class that the two
concrete views derive from:

```cpp
class RootView : public RocWidget {
public:
    virtual std::shared_ptr<RocWidget>          GetToolbar();
    virtual void                                RenderEditMenuOptions();
    virtual std::optional<DataProviderCleanupWork> DetachProviderCleanup();
    virtual DataProvider* GetDataProvider();
    virtual bool WantsContinuousRender() const;
protected:
    void                 RenderLoadingScreen(const char* progress_label);
    SettingsManager&     m_settings_manager;
};
```

Implementations: `TraceView` (system) and `ComputeView` (compute).
When you add a new project type, you derive
from `RootView`, fill `GetToolbar`, `RenderEditMenuOptions`, and
`DetachProviderCleanup`, then teach `ProjectItem::Open` to instantiate it.

### `WelcomePage` and compare projects

- `WelcomePage` (`welcome/rocprofvis_welcome_page.{h,cpp}`) is the
  no-tabs landing page. It renders Open Trace, recent files, and
  resource links using `FlexContainer`; do not recreate an empty state
  in `AppWindow`.
- `CompareFilesDialog` (`rocprofvis_compare_files_dialog.{h,cpp}`)
  collects base and target traces. `AppWindow::OpenCompare()` routes
  them through `ProjectItem::OpenCompare()`,
  `TraceDataModel::SetCompareSources()`, and per-track
  `CompareSourceInfo` badges/colors. `FileSlot {kFirst, kSecond}`
  identifies the two drop targets; while the dialog `IsOpen()`,
  `AppWindow::OpenFile()` routes files into it via `AddDroppedFile()`,
  and `Validate()` rejects picking the same file twice. The
  `File > Compare` menu item, the dialog, and `OpenCompare` are behind
  `ROCPROFVIS_ENABLE_TRACE_COMPARE`.

## 7. Widget Library Reference (`src/view/src/widgets/`)

**Always look here before writing a new piece of UI.** These are the
shared, theme-aware building blocks. Headers are listed with the
reusable types they expose.

### 7.1 `rocprofvis_widget.{h,cpp}` - base classes

- `class RocWidget` - base for every drawable. Has `Render()`, `Update()`,
  `GenUniqueName(prefix)` (collision-safe ImGui IDs), `GetWidgetName()`,
  and a `m_widget_name` slot. **Every widget must own a unique
  `m_widget_name`** (set via `GenUniqueName(...)`). It is used as the
  ImGui scope ID and as the event source ID.
- `class LayoutItem` - struct describing one slot in a container. Carries
  width/height, visibility, background color, child/window flags,
  spacing, and the wrapped `RocWidget`. Use `LayoutItem::CreateFromWidget`.
- `class RocCustomWidget : public RocWidget` - wraps a free-standing
  `std::function<void()>` callback. Used to host inline custom rendering
  inside a layout slot (toolbars, ad-hoc panels). Prefer this over
  defining a one-off `RocWidget` subclass for trivial content.
- `struct TabItem` - `{ label, id, widget, can_close }` plus optional
  group fields (`group_color`, `group_id`, `group_label`) that drive the
  inline group chip/tint when the tab belongs to a `Project`.
- `class PopUpStyle` - RAII helper that pushes consistent popup colors,
  borders, and centering. Use this around `BeginPopupModal` instead of
  hand-rolling style pushes.

### 7.2 `rocprofvis_dialog.{h,cpp}` - confirm/message dialogs

- `class ConfirmationDialog` - title/message, OK/Cancel callbacks,
  optional "don't ask again" checkbox bound to a `bool&` setting.
  Instantiate inside the owning widget; call `Show(...)` to request
  open and `Render()` from inside the owner's `Render()`.
- `class MessageDialog` - one-button info popup. Requests are queued while a
  message is already pending or open, so callers do not overwrite one another.

### 7.3 `rocprofvis_split_containers.{h,cpp}` - layout

- `class VFixedContainer : public RocWidget` - vertical fixed slots,
  used as the app skeleton.
- `class SplitContainerBase : public RocWidget` - shared logic for
  splitters with grip drag, min sizes, and ratio.
- `class HSplitContainer : public SplitContainerBase` - left/right
  splitter. Used for sidebar+timeline, kernel-details flex, etc.
- `class VSplitContainer : public SplitContainerBase` - top/bottom
  splitter. Used between Timeline and Analysis panels.

When you need a resizable two-pane layout, use these. Don't reinvent
splitter dragging.

Dragging maps the mouse to a split ratio relative to the window
position. `SplitContainerBase::Render` first subtracts the layout gap
between the first pane and the splitter (`splitter_min - first_max`):
a vertical split has no `SameLine(0, 0)`, so ImGui puts the first
pane's item spacing there, and without the correction the splitter
lands that far below the cursor.

### 7.4 `rocprofvis_flex_container.{h,cpp}` - flex layout

- `struct FlexItem` - `{ id, widget, min_width, height, flex_grow,
  full_row }`.
- `class FlexContainer : public RocWidget` - flexbox-style row layout
  that wraps when items don't fit. Set `subcomponent_layout = true` to
  paint a single shared card with separators between items.

### 7.5 `rocprofvis_tab_container.{h,cpp}` - tabs

- `class TabContainer : public RocWidget` - drives tabs and emits
  `kTabClosed` / `kTabSelected` `RocEvent`s. Set the event source name
  with `SetEventSourceName(...)`. Toggle close/change events via
  `EnableSendCloseEvent` / `EnableSendChangeEvent`. Used in `AppWindow`
  for the open-tab strip and in `ComputeView` for sub-tabs. `TabItem::m_enabled`
  controls whether a tab is dimmed and selectable; disabled tabs may provide
  `m_disabled_tooltip`. `SetTabEnabled(id, enabled, disabled_tooltip)` updates
  both properties at runtime. Programmatic selection ignores disabled tabs, and
  disabling the active tab selects the first enabled tab.
- It renders a **custom tab strip** (not ImGui's `BeginTabBar`) so it can
  draw Chrome-style `Project` groups: an inline colored **chip** per group
  (click to collapse/expand), tinted + underlined member tabs,
  **drag-to-reorder** tabs, and **dragging a whole group** via its chip
  (collapses while dragging, restores on drop) with a floating drag ghost.
  `SetTabGroup`, `ReorderTabs`, and the `SetTabContextMenuCallback` /
  `SetChipContextMenuCallback` / `SetTabsReorderedCallback` hooks wire it
  to `AppWindow`'s project logic. Group decorations only draw when tabs
  carry group info, so the plain sub-tab bar (e.g. `ComputeView`) is
  unaffected.
- `SetTabContextMenuCallback(cb)` - opt into a right-click menu on the
  tab headers. `cb` is called inside the open popup with the
  right-clicked `TabItem` and fills in the entries. Without a callback
  tabs have no context menu.

### 7.6 `rocprofvis_gui_helpers.{h,cpp}` - low-level UI helpers

Use these instead of inlining their logic anywhere new.

- `RenderLoadingIndicator(color, window_id, centering, dot_radius,
  num_dots, dot_spacing, anim_speed)` and the lower-level
  `RenderLoadingIndicatorDots` / `MeasureLoadingIndicatorDots`. Use
  these any time you need the standard bouncing-dots spinner.
  `LoadingIndicatorCentering` enum =
  `kCenterNone | kCenterHorizontal | kCenterVertical | kCenterBoth`.
- `ApplyAlpha(color, alpha)` - mix alpha into an `ImU32`.
- `ToggleSwitch(label, &value)` / `ToggleSwitchWidth()` - animated on/off
  switch with a trailing label, shared by the profiler launcher and ISA View.
- `ThemeColor(settings, Colors color, alpha)` - fetch a themed color
  with alpha applied. Use this rather than reading
  `settings.GetColor(...)` then composing alpha by hand.
- `GetResponsiveWindowSize(desired, min, viewport_margin)` - clamp a
  modal size to a fraction of the viewport.
- `PushComboStyles()` / `PopComboStyles()` - paired style pushes that
  make ImGui combo boxes visually distinct from plain text inputs.
- `IconButton(icon, icon_font, size, tooltip, frameless, ...)` - the
  canonical glyph button. Must use the icon font from `FontManager`.
- `CopyableTextUnformatted(text, unique_id, ...)` - clickable copy-to-
  clipboard text with optional one-click copy, context menu, and custom
  menu callback. It renders content literally through `TextUnformatted`,
  including `##`, while a separate identified interaction target handles clicks
  and popups. Its popup restores the themed selectable colors even when a parent
  table makes row headers transparent. Use this for values users may need to copy.
- `CellMenuTarget`, `PositionCell`, `RenderRowHitbox`,
  `CaptureCellRightClick`, `BeginCellContextMenu`,
  `EndCellContextMenu`, `AddCopyRowCellMenuItems` - shared table
  right-click/copy scaffolding. Shared cell popups restore themed selectable
  colors even under parent style overrides. Reuse it so cell and row hitboxes
  agree.
- `IconMenuItem(icon, label, enabled)` / `IconBeginMenu(icon, label)` -
  menu entries with a leading icon-font glyph. Use inside
  `BeginPopup`/`BeginPopupContextItem` blocks instead of plain
  `ImGui::MenuItem` / `ImGui::BeginMenu` when you want an icon.
- `COPY_DATA_NOTIFICATION` / `COPY_ROW_DATA_NOTIFICATION` - canonical
  "data was copied" toast strings for a single cell / a whole row.
- `IsMouseReleasedWithDragCheck(button, drag_threshold)` - "click
  vs drag" disambiguator.
- `InputTextWithClear(id, hint, buf, buf_size, icon_font, bg_color,
  style, width)` - standard text input with an X-button to clear.
- `InputTextString(...)` / `InputTextStringWithHint(...)` -
  resize-aware `std::string` inputs used by profiler and SSH forms.
- `SetTooltipStyled / BeginTooltipStyled / BeginItemTooltipStyled /
  EndTooltipStyled` - themed tooltip helpers; use these instead of
  `ImGui::SetTooltip` so font/color/padding stay consistent.
- `enum Alignment { Left, Center, Right }` and `ElidedText(text,
  available_width, tooltip_width, alignment, align_to_frame)` -
  ellipsizes text and shows the full text in a tooltip on hover.
- `ElideWithEllipsis(text, available_width)` - returns an elided
  string for callers that draw text themselves.
- `CenterNextTextItem` / `CenterNextItem` - centers the next ImGui
  draw within the current row.
- `XButton(id, tool_tip, settings)` - the small "x" close button
  reused everywhere (tabs, event details, search box).
- `SectionTitle(text, large, settings)` - the standard heading style.
- `VerticalSeparator(settings)` - themed vertical rule.
- `TableRowHeight()` - canonical row height; align tables to this.
- `DrawInternalBuildBanner(text)` - watermark, gated by
  `ROCPROFVIS_ENABLE_INTERNAL_BANNER`.

### 7.7 `rocprofvis_image_helpers.{h,cpp}` - GPU textures

- `class GuiTexture` - owns one renderer-side texture. `CreateRGBA32`,
  `Destroy`, `Render(top_left, target_width)`. Move-only.
  `SetBackend(create, destroy, user_data)` is called by the app shell
  exactly once at startup.
- `class EmbeddedImage` - decodes a PNG/JPG byte buffer (via
  `stb_image`) into RGBA8, retains CPU pixels for callers like
  `glfwSetWindowIcon`, and lazily uploads on first `Render()`.
  Used for the AMD logo, app icon, and other compiled-in assets.

### 7.8 `rocprofvis_notification_manager.{h,cpp}` - toast/notifications

- `enum NotificationLevel { Info, Success, Warning, Error }`.
- `struct Notification` - includes id, message, level, progress
  (`progress_pct`, `progress_message`), timing, `is_persistent`,
  `is_hiding`. `GetOpacity(now)` and `IsExpired(now)` drive the fade.
- `class NotificationManager` - singleton (`GetInstance()`). Show
  ephemeral toasts with `Show(message, level)` /
  `Show(message, level, duration)`. Show progress/sticky toasts with
  `ShowPersistent(id, message, level)` and update them with
  `UpdateProgress(id, pct, message)`. Hide persistent ones via
  `Hide(id)`. **Never use `ImGui::OpenPopup` for status messages -
  use this.** Drawn last in the frame.

### 7.9 `rocprofvis_infinite_scroll_table.{h,cpp}` - virtualized table

`class InfiniteScrollTable : public RocWidget`. Base class for any
table that wants:

- on-demand row fetching (chunked from controller),
- `where`/group-by filters and column hide/show,
- sort by clicking a header,
- right-click context menu, multi-row selection, "go to event" routing,
- export-to-CSV.

Subclasses must override:
- `void FormatData() const` - format raw cells for display.
- `void IndexColumns()` - record column indices for the
  `ImportantColumns` enum (`kUUId`, `kDbEventId`, `kName`, `kTrackId`,
  `kStreamId`).
- `void RowSelected(ImGuiMouseButton)` - what happens on row click.

Concrete subclasses already in the tree: `MultiTrackTable`,
`EventSearch`, `SummaryTopEvents::InstanceTable`. **Add new event/sample tables by
subclassing this; don't roll your own.**

### 7.10 `rocprofvis_query_builder.{h,cpp}` - 4-level metric picker

- `class QueryBuilder : public RocWidget` - guided picker for a
  Compute metric expression (Category -> Table -> Entry -> ValueName).
  `Show(on_confirm, on_cancel)`, `SetWorkload(WorkloadInfo*)`. Used by
  `ComputeTester`.

### 7.11 `rocprofvis_compute_widget.{h,cpp}` - metric tables

(Defined here, shared between Compute views.)

- `class MetricTableBase : public RocWidget` - rows of `MetricId`->`Row`
  (`RowMap`, ordered by `RowOrder`) with optional pin checkbox column.
  `RenderTooltip`, `RenderRowValues`, `RenderUnitValue`, `FillDefaultColumns`,
  `AddMetricToKernelDetails`. `SetEmbedded` drops the card and title;
  `SetMaxHeight` bounds an embedded table, whose rows then scroll.
- `class MetricTable : public MetricTableBase` - normal "all metrics in
  this table" view; `Populate(table, get_value_lambda)`.
- `class PinnedMetricTable : public MetricTableBase` - the cross-table
  "pinned" view, populated incrementally via `AddRow(metric_id)` and
  `RefillTable(pinned_ids)`.
- `class MetricTableWidget : public RocWidget` and
  `class WorkloadMetricTableWidget : public MetricTableWidget` -
  fetch-and-render wrappers used by `ComputeKernelDetailsView` (System
  Speed-of-Light) and `ComputeSummaryView`.

### 7.12 `rocprofvis_editable_textfield.{h,cpp}`

- `class EditableTextField` - inline "click to edit" text field with a
  reset-to-default button. Use this for editable labels (e.g.
  `LineTrackItem::VerticalLimits`).

### 7.13 `rocprofvis_debug_window.{h,cpp}` (developer mode only)

- `class DebugWindow` - singleton. Aggregates spdlog output into a
  scrollable panel. `AddDebugMessage`, `AddPersitentDebugMessage`
  (sic), max-message limit, transient/persistent split panes.

### 7.14 `rocprofvis_log_viewer.{h,cpp}` - production log viewer

- `class LogViewer` - singleton user-facing spdlog mirror with a
  bounded ring buffer, level filter, regex search, relative time, and
  auto-scroll. `AppWindow::Update()` calls `Poll()` and `Render()` draws
  the overlay.
- Settings live in `UserSettings::log_viewer`
  (`JSON_KEY_SETTINGS_LOG_VIEWER_*`); use this viewer for application
  logs. `DebugWindow` remains a separate developer-only diagnostic
  surface.
- Opened via `View > Show Log Viewer`. `Poll()` pulls entries through
  `rocprofvis_core_get_log_entries_ex`; `OpenLogFile()` opens the file
  at `get_application_log_path()`. `IsLiveUpdating()` feeds
  `AppWindow::WantsContinuousRender()`.

### 7.15 `rocprofvis_script_editor.{h,cpp}` - Python analysis editor

Gated on `ROCPROFVIS_ENABLE_SCRIPTING`. `class ScriptEditor` is the
**Script tab** of the details panel, built and owned by `AnalysisView`
beside Event Table / Top Events / Annotations. It is a plain
`RocWidget` - no `ImGui::Begin`, no singleton, no visibility flag - so
there is one editor per trace and `Run` reaches its own
`DataProvider` and `TimelineSelection` without asking which tab is in
front. Compute traces have no `AnalysisView`, so they have no Script
tab.

Run sends the source string through `DataProvider::ExecuteScript`
(selected tracks / time range, or all tracks and the full trace).
Cancel uses `CancelScript` (interpreter interrupt, not
`CancelRequest` / JobSystem). Load/Save go through `AppWindow` file
dialogs with a `.py` filter. Output is `optiq.result.text` / the error
string. No syntax highlighting; result tables are Phase 2.

Ask Optiq offers a script through `OptiqActions::ProposeScript`, which
fills this tab and selects it; nothing runs until the user presses Run
or Reject. `ScriptApproval` is that state machine, and
`ScriptExecuteCompleteEvent` is filtered by trace source id because
every editor hears every one of them. The source is read-only while an
offer waits, and Run is disabled for `SCRIPT_OFFER_MIN_READ_SECONDS`
after the offer first draws: it lands under a Run button that was
already there, so a click aimed at the user's own script must not run
the new one. A press that began before the offer drew is ignored for the
same reason, however long it was held. Save writes the text as it was
when Save was pressed, so an offer that lands while the dialog is open
is not saved under the name the user picked for their own script.

## 8. Track Item Hierarchy

Tracks are the horizontal lanes in the timeline. They live in
`src/view/src/`:

- `rocprofvis_track_item.{h,cpp}` - `class TrackItem` (base).
- `rocprofvis_flame_track_item.{h,cpp}` - `class FlameTrackItem :
  public TrackItem` for event/duration data.
- `rocprofvis_line_track_item.{h,cpp}` - `class LineTrackItem :
  public TrackItem` for counter/sample data.

### `TrackItem` (base) - what every track has

`TrackItem` is a standalone timeline render object, **not** a
`RocWidget`. Constructor:
`TrackItem(DataProvider& dp, uint64_t id, bool display,
shared_ptr<TimePixelTransform> tpt,
shared_ptr<TimelineSelection> selection)`.

Public:
- `Render(width)` / `Update()` - per-frame work.
- `GetID() / SetID(id)` - the controller's track id.
- `IsDisplayed() / SetDisplay(bool)` - timeline/sidebar visibility.
- `GetTrackHeight()` and `bool TrackHeightChanged()` - height
  bookkeeping that the parent timeline reads.
- `IsInViewVertical() / SetInViewVertical(bool)` - culling hint.
- `GetDistanceToView() / SetDistanceToView(float)` - drives data
  release for off-screen tracks.
- `GetReorderGripWidth()` - width of the drag handle.
- `IsSelected() / SetSelected(bool)` - selection state (mirrored to
  `TimelineSelection`).
- `IsMetaAreaClicked()` - did the user click the description column.
- `GetRequestState()` - returns `TrackDataRequestState`
  (`kIdle | kRequesting | kTimeout | kError`).
- `GetMaxMetaAreaScaleWidth()` / `UpdateMetaScaleAreaSize()` /
  `UpdateMaxMetaScaleAreaSize()` - global meta-scale width sync.
- Data-handling overrides: `HasData`, `ReleaseData`, `RequestData`,
  `RequestAnalysis`, `HandleTrackDataChanged`, `HasPendingRequests`,
  `IsCompactMode`. Override `ExtractPointsFromData()` to convert raw
  data into your renderable cache. `RequestAnalysis()` fetches the
  shared `AnalysisTrackStatistics` used by pills and Track Details.

Protected hooks every subclass implements:
- `RenderMetaArea()` - left "description" column (default impl is
  reused).
- `RenderMetaAreaScale()` - the in-meta numeric scale (per type).
- `RenderMetaAreaExpand()` - expand/collapse affordance.
- `RenderChart(graph_width)` - the actual graph drawing.
- `RenderResizeBar(parent_size)` - drag handle for height.

Per-track user options are no longer a per-type render hook (the old
gear icon was removed). They live in the `TrackOptions` family
(`rocprofvis_timeline_track_options.h`) and are edited through the
meta-area right-click context menu that
`TimelineTrackOptions::RenderContextMenu()` drives. That right-click
menu also copies the track name / ID; the hover tooltip (Node ID +
Process ID) is scoped to the name-label hitbox only.

State of note: `m_track_metadata` (`const TrackInfo*` from
`TimelineModel`), `m_track_statistics`, `m_options` (the track's
`TrackOptions`, which owns the persisted height), `m_pills` (multiple
labels/statistics in the meta area), `m_request_queue`, and
`m_pending_requests`. `SetNodeColor()` and the node pill implement the
optional `show_node_colors` display preference.

`class Pill` - the rounded label badge used inside meta areas.
Use `SetLabel`, `SetExtendedLabel`, `SetTooltip`, `SetAccentColor`,
`Activate/Deactivate`, `SetVisible`, and `Render`. `Sizing` supports
`kElided`, `kCompact`, and `kExtended`.

### `FlameTrackItem` - flame-chart for events

Used for queues, streams, and instrumented threads. It holds:

- `EventTrackOptions` / `QueueTrackOptions`
  (`rocprofvis_timeline_track_options.h`) - per-track options that
  persist the color mode (`EventTrackOptions::EventColorMode`, values
  `kNone` / `kByEventName` / `kByTimeLevel`), the compact flag, and
  (queues) the queue-utilization/analysis-pill toggle. The expand flag
  is transient.
- A cache of `ChartItem` (`TraceEvent` + selected/highlight + child
  info), refilled via `ExtractPointsFromData()`.
- Selection / highlight bookkeeping that listens to
  `kTimelineEventSelectionChanged` and
  `kTimelineEventHighlightChanged`.
- A static `s_max_event_label_width` and helper
  `CalculateMaxEventLabelWidth()` invoked when fonts change.
- Event rows use the font-responsive
  `SettingsManager::GetEventLevelHeight()` or the fixed-height
  `GetEventLevelCompactHeight()`, separated by
  `GetEventLevelSpacing()`. Track heights use a two-level default, an
  all-level expanded height, and the base meta-area minimum so titles
  and pills remain readable. The expand/contract affordance shows all
  event levels, and `MeasurementController` can anchor measure points
  to flame events.

### `LineTrackItem` - line/box-plot for counters

Holds `m_data` (`vector<TraceCounter>`) and:

- `class CounterTrackOptions : TrackOptions`
  (`rocprofvis_timeline_track_options.h`) - persists the box-plot
  toggle, stripes, highlight band, Y limits, and per-counter
  analysis/statistic-pill visibility. Reached via `m_counter_options`
  (guard before use).
- `class LineTrackItem::VerticalLimits` - inline editable Y-min/Y-max
  fields backed by `EditableTextField`.
- `BoxPlotRender(width)` and `RenderHighlightBand(...)`.
- `GenerateYAxisTicks(...)` / `UpdateYAxisTicks()` - interior Y-axis
  tick values (cached in `m_grid_ticks`), only shown once a track is
  taller than `2 * DEFAULT_TRACK_HEIGHT`. `RenderMetaAreaScale()` draws
  the tick marks/labels and `BoxPlotRender` draws the matching grid
  lines; all three use `CalculatePlotHeight()` so ImGui's whole-pixel
  child-window sizing cannot shift the chart and metadata coordinates.
- `MapToUI` helper that converts `(x, y)` data to screen.
- Counter tracks expose min/max/mean/standard-deviation pills from
  `AnalysisTrackStatistics::Counter`.

When you add a new track type:

1. Subclass `TrackItem`.
2. Implement `RenderChart`, `RenderMetaAreaScale`,
   `ExtractPointsFromData`, `ReleaseData`.
3. Add a `TrackOptions` subclass if any per-track state must persist;
   it self-registers a `ProjectItemSetting` via
   `TrackOptions::TrackProjectItemSetting`.
4. Construct from `TimelineView::MakeGraphView()` based on
   `TrackInfo::TrackType` / `rocprofvis_controller_track_type_t`.

## 9. Trace View Internals (System Profiler UI)

This section covers the `TraceView` workspace - the system-profile
view shown when a `.db` / `.rpd` / `.rpv` (system trace) is opened.

### `TraceView` (`rocprofvis_trace_view.{h,cpp}`)

Composition (members):

- `m_data_provider` (`DataProvider`) - the controller bridge.
- `m_timeline_selection` (`shared_ptr<TimelineSelection>`) - holds the
  currently selected tracks/events/time-range. Always pass this around
  to children rather than reinventing selection state.
- `m_annotations` (`shared_ptr<AnnotationsManager>`) - sticky-note
  annotations.
- `m_measurement` (`shared_ptr<MeasurementController>`) - two-point,
  event-aware timeline measurement state.
- `m_timeline_view` (`shared_ptr<TimelineView>`) - the grid + tracks +
  scrubber surface (described below).
- `m_horizontal_split_container` / `m_vertical_split_container` -
  layout. The left side is a `SideBar` (topology). The right side is
  vertically split into the timeline+minimap and the `AnalysisView`.
- `m_event_search` (`shared_ptr<EventSearch>`) - search popup for
  finding events by name/regex.
- `m_summary_view` (`shared_ptr<SummaryView>`) - independent panel
  that visualizes the summary: top kernels, memory and thread
  operations, and counters, per node / device / process / thread.
- `m_minimap` (`shared_ptr<Minimap>`) - density mini-map below the
  timeline.
- `m_tool_bar` (`RocCustomWidget`) - toolbar with bookmark/flow/search
  controls.
- `m_bookmarks` - 10 saved view positions; `RenderBookmarkControls()`,
  `HandleHotKeys()` keyed via `HotkeyManager`.

When a system database fails to load, `TraceView` queues the shared application
message dialog from its provider callback. Closing that dialog removes the
failed tab by database-path ID through `AppWindow::CloseProjectTab`,
which preserves the normal tab-close event and provider-cleanup flow. Save and
database-cleanup messages do not close the tab.
- `SystemTraceProjectItemSettings` - persists bookmarks via `ProjectItem`.

Public surface:
- `LoadTrace(controller, file_path)` / `CreateView()` / `DestroyView()`.
- `SaveSelection(file_path)`, `CleanupDatabase(rebuild, on_complete)`,
  `IsCleanupPending()`, `HasTrimActiveTrimSelection()`,
  `IsTrimSaveAllowed()`.
- `SetAnalysisViewVisibility / SetSidebarViewVisibility /
  SetHistogramVisibility` - toggled from the View menu.
- `GetTimelineSelection()` / `GetToolbar()` / `GetDataProvider()`.

### `TimelineView` (`rocprofvis_timeline_view.{h,cpp}`)

The big one. Owns the timeline rendering surface. Members worth knowing:

- `m_tracks` (`shared_ptr<vector<TrackItem*>>`) - ordered, indexed
  timeline tracks. Display and selection state live on each
  `TrackItem`; `TrackGraph` no longer exists.
- `m_tpt` (`shared_ptr<TimePixelTransform>`) - **the** time<->pixel
  conversion. All time math goes through this.
- `m_arrow_layer` (`TimelineArrow`) - draws fan/chain arrows for event
  flows.
- `m_loading_timer` - debounces showing the loading spinner.
- `m_grid_interval_ns / m_grid_interval_count` - cached "nice"
  intervals from `calculate_nice_interval` /
  `fit_graph_axis_interval` (in `rocprofvis_utils.h`).
- `m_track_position_y / m_track_height_total` - per-track layout
  caches; recomputed when heights change.
- `m_reorder_request` - drag-and-drop to reorder tracks.
- `m_dragging_selection_start / m_dragging_selection_end /
  m_is_selecting_region` - region (time-range) selection drag state.
- `m_pseudo_focus / m_histogram_pseudo_focus` -
  `TimelineFocusManager` integration so keyboard hotkeys only fire
  when the timeline (or histogram) "owns" focus.

Public surface:
- `MakeGraphView()` - rebuilds `m_tracks` from current track metadata.
- `ResetView()` - restores zoom/pan defaults.
- `RenderInteractiveUI`, `RenderGraphPoints`, `RenderHistogram`,
  `RenderTraceView`, `RenderGrid`, `RenderScrubber`, `RenderSplitter`,
  `RenderGraphView`, `RenderAnnotations` - composable render passes.
- `ScrollToTrack(track_id)`, `MoveToPosition(start_ns, end_ns,
  y_position, center)`, `SetViewableRangeNS(start, end)`,
  `GetViewCoords()`, `GetTransform()`, `GetGraphSize()`,
  `GetTotalTrackHeight() / GetTrackViewportHeight() /
  GetVisibleTrackFractions(...)` - everything needed to bookmark,
  navigate, or query the current view.
- `GetArrowLayer()` returns the `TimelineArrow` for flow visuals.
- `GetTracks()` exposes the shared track vector to the sidebar and
  project settings.

Subscribed events: `kNewTrackData`, `kHandleUserGraphNavigationEvent`
(carries `ScrollToTrackEvent`), `kSetViewRange`, `kFontSizeChanged`,
`kGoToTimelineSpot` (carries `NavigationEvent`),
`kTimelineTimeRangeChanged`. Always keep these tokens released in the
destructor.

Note: there is no `kScrollToTrack` enum value. The `ScrollToTrackEvent`
payload class is dispatched on `kHandleUserGraphNavigationEvent` and
disambiguated by `dynamic_pointer_cast`.

### `TimePixelTransform` (`rocprofvis_time_to_pixel.{h,cpp}`)

Owns the affine mapping `time_ns <-> pixel_x` for the timeline. **All**
time math should funnel through this object - never multiply
`pixels_per_ns` by hand in feature code.

Public:
- `SetMinMaxX(min, max)`, `SetViewTimeOffsetNs(v)`, `SetZoom(z)`,
  `SetGraphSize(x, y)`.
- `ZoomAtPixel(pixel_x, zoom_delta)` - the scroll-wheel zoom anchor.
- `Reset()`, `ValidateAndFixState()`.
- `TimeToPixel(time_ns)` / `RawTimeToPixel(time_ns)` /
  `PixelToTime(x)` / `NormalizeTime(t)` / `DenormalizeTime(t)`.
- Read accessors for everything.

### `SideBar` (`rocprofvis_sidebar.{h,cpp}`)

Renders the topology tree in the left pane. The topology itself lives in
the data model as a `TopologyTree` (see the UI models section below);
the sidebar owns only the *projection* of it that it draws:

- `Update()` rebuilds that projection when
  `TopologyTree::GetRevision()` changes (a trace loaded) or track
  metadata changed (labels moved). `BuildTree()` walks the tree and
  emits a `SidebarTree` of `TreeNode` / `LeafNode` (defined in
  `rocprofvis_tree_node.h`, `enum class NodeType` for the kind).
- Every timeline track gets at least one row. After walking the tree,
  `BuildTree()` buckets any track it emitted no row for under an
  "Uncategorized" list - keyed on that rather than on
  `TrackInfo::TrackType`, since a typed track whose queue or processor
  was unreachable at load still needs a home.
- Everything purely presentational lives here and not on the tree:
  group headers ("Queues (4)"), the eye-state cache, node color
  swatches, and the inline processor subtree shown under a stream.
- A `LeafNode` carries a `track_id`, never a position. Positions change
  on drag-reorder; ids do not. Rows resolve to a `TrackItem*` through
  the timeline metadata each frame (`FindTrack` / `TrackFromMetadata`).
- Tracks are leaves; branches are nodes/processes/processors.
- `EyeButtonState` (`kAllVisible|kAllHidden|kMixed`) is computed
  recursively to drive the show/hide eye icon at each level.
- `ApplyVisibility(node, visible)` toggles every leaf below `node` and
  pushes the change through the shared `TrackItem*` vector and
  `DataProvider`.
- The active-node accent mirrors timeline node coloring when
  `SettingsManager::ShowNodeColors()` is enabled.
- `SettingsManager::CompactSidebar()` drops the per-row eye and
  scroll-to-track buttons (leaf and branch) so labels sit flush against
  the tree. Nothing is reserved in their place; the context menus below
  remain the way to toggle visibility and jump to a track, and hidden
  tracks stay marked by their dimmed label.
- Right-click a leaf track (`##track_ctx`): Go to Track, Hide/Show
  Track, Show All Tracks, Hide All But This Track, and Show/Hide
  Selected Tracks (enabled when
  `TimelineSelection::HasSelectedTracks()`). Right-click a branch
  (`##branch_ctx`): Show All Tracks Below / Hide All Tracks Below.
  Visibility changes refresh the histogram via
  `UpdateHistogramForVisibility()`.

### `Minimap` (`rocprofvis_minimap.{h,cpp}`)

Density heatmap below the timeline. Bins per-track samples into
`MINIMAP_SIZE = 500` columns, supports event/counter color cache, and
exposes a draggable viewport (`HandleNavigation`) that pans the main
timeline. Drives navigation via `RangeEvent` -> `kSetViewRange`.

### `EventSearch` (`rocprofvis_event_search.{h,cpp}`)

A toolbar-attached `InfiniteScrollTable` subclass. `Show()` opens it;
`Search()` issues a fetch using
`DataProvider::EVENT_SEARCH_REQUEST_ID`. Right-click row -> "Go to
event" routes through `TimelineSelection::NavigateToEvent`.

### `SummaryView`, `SummaryOverview`, `SummaryTopEvents` (`rocprofvis_summary_view.{h,cpp}`)

The top-bar Summary panel. `SummaryView` fetches the summary when the
panel is shown (and again when the topology revision changes), shows a
progress bar fed by `kRequestProgressUpdate` while it loads, and then
hosts a `TabContainer`:

- **Overview** (`SummaryOverview`) - tiles (trace span, tracked events,
  nodes, GPUs, CPUs - the device counts come from `TopologyTree`), the
  event-composition bar (`CompositionBar`, one `CompositionBarSegment`
  per category), a preview tile per category whose Details button
  switches to that tab, the system-topology composition table (one row
  per node / processor / process / thread, with a button that loads its
  counters), and the counters tile (mean tick, std-dev band, min/max).
- **One `SummaryTopEvents` tab per category** (kernel executions, memory
  operations, thread operations; `m_top_events` is indexed by
  `rocprofvis_analysis_summary_category_t`). Each has pie / bar / table
  modes plus a legend, cascading filter combos (node, then GPU /
  processor / process and thread) that both pick which
  `AggregateMetrics` to show and build the
  `rocprofvis_dm_query_criteria_t` for instance lookups, and a nested
  `InstanceTable` (an `InfiniteScrollTable`) that lists the selected
  event's instances through the category's
  `kRPVControllerTableTypeSummary*Instances` table, scoped by the
  filters' criteria. The "Others" row / slice is the remainder bucket
  and cannot be selected.

Both classes take test-peer friendship (`SummaryViewTestPeer`,
`SummaryTopEventsTestPeer` in `src/view/test/`).

### `AnalysisView` (`rocprofvis_analysis_view.{h,cpp}`)

The bottom-right tabbed panel. Hosts, in source order:
- `m_tab_container` (`TabContainer`) with sub-tabs:
  - `MultiTrackTable` (event table) - cross-track event listing.
  - `MultiTrackTable` (sample table) - cross-track sample listing.
  - `EventsView` - per-event detail tab (basic info, ext data, flow,
    callstack, args).
  - `TrackDetails` - selected-track summary tab.
  - `TopEventsView` - category-specific top event/sample tables.
  - `AnnotationView` - sticky-note list.
- Listens to track / range / event selection events to keep tabs in
  sync.
- **Compare mode (two compare sources).** Every applicable tab splits
  into side-by-side, source-filtered A/B views; only `AnnotationView`
  stays single (notes are project-wide). The chrome of those panes is
  shared, see `rocprofvis_compare_panes.{h,cpp}` below - do not hand
  roll another split or card. `AnalysisView::CompareGroup` bundles the
  A/B `MultiTrackTable`s, their `HSplitContainer`, and the tab layout
  for the Event and Sample tables; `BuildCompareGroup` and
  `RenderCompareTab` are reused for both. The table pairs share one
  filter/aggregation form (`RenderSharedFilterControls` /
  `ApplySharedFiltersFrom`) without pooling results. The group-by combo
  is the union of each source's last ungrouped header (`BuildCompareGroupByChoices`);
  columns that exist on only one source are tagged (A) or (B), and
  `AdjustFilterForRequest` drops a group-by that the sending table does
  not have. `TopEventsView`
  renders each category header once with A/B tables side by side
  (per-source analysis-table slots `kAnalysisTop*TableB`). `EventsView`
  and `TrackDetails` partition their selected-item cards into A/B
  columns by each item's `TrackInfo::file_id`. A/B routing uses distinct
  client request IDs plus per-source `TablesModel` slots
  (`kCompareEventTableA/B`, `kCompareSampleTableA/B`); the two sources
  hit the same controller table type, so a fetch that loses the race is
  held in `InfiniteScrollTable::m_fetch_data` and reissued from
  `Update()` on a later frame.

### Compare panes (`rocprofvis_compare_panes.{h,cpp}`)

The pieces every side-by-side view needs, so the four compare layouts
stay identical:

- `COMPARE_SOURCE_A` / `COMPARE_SOURCE_B` / `COMPARE_SOURCE_COUNT` and
  `COMPARE_SOURCE_LABEL` - source order, which is also what
  `TrackInfo::file_id` counts.
- `IsCompareTrace(model)` - whether the trace was opened as an A/B
  project. Use it instead of probing `GetCompareSource()` twice.
- `MakeCompareSplit(pane_a, pane_b)` - the even `HSplitContainer` with
  borderless, inset items, because each pane draws its own card.
- `BeginCompareCard` / `EndCompareCard` - the bordered, padded surface
  holding one source's content, styled like the panel it sits in (the
  dialog `BeginPanelCard` look does not fit here).
- `RenderCompareCardTitle(source, settings, summary)` - source badge,
  elided source name, optional right-aligned summary, separator.
  `MultiTrackTable::SetHeaderRenderer` + `RenderCard` draw a table
  inside such a card.
- `BuildCompareGroupByChoices(columns_a, columns_b, names, labels)` -
  union of group-by column names for the shared combo (A's order, then
  B-only). `names` is what the query uses; `labels` tags A-only / B-only
  columns. Each table still filters with its own header in non-compare
  views.

### `EventsView` (`rocprofvis_events_view.{h,cpp}`)

Renders the currently-selected event(s). Subsections rendered via
`RenderBasicData / RenderEventExtData / RenderEventFlowInfo /
RenderCallStackData / RenderArgumentData`. Tracks a
`FlowHighlightState` so hovering an arg row in the flow table
highlights the linked event. The call-stack table highlights the
hovered row (`CallStackHoverState`), navigates on double-click / "Go To
Event" (`TimelineSelection::NavigateToEvent`), and exposes per-row copy
via `AddCopyRowCellMenuItems`.

### `MultiTrackTable` (`rocprofvis_multi_track_table.{h,cpp}`)

`InfiniteScrollTable` subclass that aggregates rows across multiple
selected tracks. Supports `group_by_choices`, custom filter store,
optional compare-source filtering, and context menu copy. Eligible
group-by columns are cached from the last ungrouped header so compare
mode can union A and B without changing the per-table combo used in
non-compare views.

### `TrackDetails` (`rocprofvis_track_details.{h,cpp}`)

Shows aggregated info per selected track, sourced from the data model's
`TopologyTree`. On a selection change `Resolve()` locates the track's
node in the tree (by track id) plus its parent node/process, and
`BuildTables()` turns those into the `DetailsTable`s it renders - built
for the selected tracks only, not precomputed for the trace. Each cell
carries a `Kind`; any kind other than `kText` holds a raw value and is
reformatted in place on `kTimeFormatChanged`. A change of
`TopologyTree::GetRevision()` re-resolves, since a rebuilt tree
invalidates the node pointers.
Real queue/counter statistics come from `AnalysisTrackStatistics`, the
same cache used by track pills.

### `TopEventsView` (`rocprofvis_top_events_view.{h,cpp}`)

Hosts five `TopEventsTable` instances for instrumented events,
dispatches, memory allocations, memory copies, and sampled launches.
Each is filtered by `TrackInfo::operation_types` and stays hidden until
a matching track is selected, and each maps to a dedicated
`TableType::kAnalysisTop*` + `RequestType::kFetchAnalysisTop*` pair
fetched through the normal `DataProvider` + `TablesModel` pipeline.

### `Annotations` and `StickyNote`

- `AnnotationsManager` (`rocprofvis_annotations.{h,cpp}`) - holds the
  list of `StickyNote`s and the visibility flag, creates new notes
  inline via `CreateStickyNote`, and removes user-deleted notes via
  `RemoveNotesPendingDelete`. Persisted via
  `AnnotationsManagerProjectItemSettings`.
- `StickyNote` (`rocprofvis_stickynote.{h,cpp}`) - one note. Carries
  position (time + track-relative y offset), optional track binding,
  lock state, size, text/title, and view-range metadata.
  `Render(draw_list, window_pos, tpt)` and `HandleDrag(...)`
  drag the timeline anchor (minimized or expanded), and the timeline
  auto-scrolls when the anchor nears a viewport edge. The expanded note
  is a floating window with an inline-editable title (click to edit) and
  body; `BeginInlineEdit()` opens a freshly created note focused for
  typing.
- Track binding + navigation: `TimelineView::BuildTrackLayout()` maps a
  note's `track_id` (`INVALID_TRACK_ID` for free-floating notes) to a
  lane. A note can be locked (`m_locked`), request "go to anchor"
  navigation (`WantsNavigate()` -> a `NavigationEvent`), and
  cross-highlight when its timeline marker is hovered. Persisted fields
  (under `JSON_KEY_ANNOTATION_*` in `rocprofvis_project_item.h`): `time_ns`,
  `y_offset`, `size_x/y`, `text`, `title`, `id`, `track_id`,
  `view_start_ns`/`view_end_ns`, `is_minimized`, `is_locked` (the
  expanded window's screen position is not persisted).
- `AnnotationView` (`rocprofvis_annotation_view.{h,cpp}`) - the
  sub-tab in `AnalysisView` that lists notes and lets the user
  select/hide them.

### `TimelineSelection` (`rocprofvis_timeline_selection.{h,cpp}`)

Single source of truth for tracks/events/time-range selection plus
"highlighted" event state. Sends `kTimelineTrackSelectionChanged`,
`kTimelineTimeRangeChanged`, `kTimelineEventSelectionChanged`,
`kTimelineEventHighlightChanged` `RocEvent`s. `NavigateToEvent` is the
canonical "scroll to and highlight an event" entry point - call this
instead of poking the timeline yourself.

### `TimelineArrow` (`rocprofvis_timeline_arrow.{h,cpp}`)

Renders the flow arrows between events on different tracks. Two
`RenderStyle`s: `kFan` and `kChain`. Two `FlowDisplayMode`s:
`kShowAll` and `kHide`. `Render(draw_list, window, track_position_y,
tracks, tpt)` is called from `TimelineView::RenderTraceView`.

### Measurement mode (`rocprofvis_measurement_controller.{h,cpp}`)

`MeasurementController` owns the
`kInactive | kWaitingForFirst | kWaitingForSecond | kComplete` state
machine and two `MeasurementPoint`s. Two modes: event-anchored (snaps
to event edges) or freehand (`SetFreehandMode()`, with `MeasureEdge
{kStart, kEnd}` choosing which edge each ruler uses and per-point
`m_freehand_offsets`). `GetEffectiveTimestamp()` resolves a point's
time. `TraceView::RenderMeasurementControls()` draws the toolbar
(Measure/Exit, Events vs Anywhere, an Options popup for the start/end
edge, Clear, and the live duration); `TimelineView::RenderMeasurement()`
draws the overlay and labels. Right-click a measurement label to copy
it (`MeasurementCopyTarget` + the timeline context menu). Reuse this
controller instead of storing measurement state in a widget.

### Click / focus arbitration: `TimelineFocusManager`

`rocprofvis_click_manager.{h,cpp}` (named "click_manager" for
historical reasons; the class is `TimelineFocusManager`).

- `enum class Layer { kNone, kGraphLayer, kInteractiveLayer,
  kScrubberLayer, kCount }`.
- Layered widgets (graph, interactive overlay, scrubber) each call
  `RequestLayerFocus(layer)` when they detect a hover/click; the
  manager picks the topmost (`EvaluateFocusedLayer`) and other layers
  defer their click handling. **Use this for layered hit-testing; do
  not invent new "who got the click" logic.**
- A separate "right click" channel
  (`SetRightClickLayer/GetRightClickLayer/ClearRightClickLayer`)
  persists across frames so the right context menu wins when several
  layers overlap a right-click.

### `LoadingTimer`

Defined in `rocprofvis_timeline_view.h`. Tiny timer that delays
showing the loading indicator until a request takes longer than a
threshold. Use this pattern (don't show spinners immediately) for any
new long-running fetch. Call `Tick()` while active; elapsed state does
not advance correctly if the lazy render loop is allowed to sleep.

## 10. Compute View Internals

All compute UI lives under `src/view/src/compute/`.

### `ComputeView : RootView` (`rocprofvis_compute_view.{h,cpp}`)

The compute analogue of `TraceView`. Owns:

- `m_compute_selection` (`shared_ptr<ComputeSelection>`) - the
  currently selected workload + kernel, and the only place that emits
  `kComputeWorkloadSelectionChanged` /
  `kComputeKernelSelectionChanged`.
- `m_preset_browser` (`unique_ptr<PresetBrowser>`) - load/save preset
  browser shared across compute sub-views.
- `m_summary_view` (`ComputeSummaryView`) - workload-wide overview (top
  kernels, workload SOL, workload roofline), rendered by
  `RenderFloatingWindow()` in a floating "Summary" window toggled by
  View > Show Summary (`AppWindowSettings::show_summary`, shared with the
  system-trace summary). Its `###` window id is per project.
- `m_kernel_details` (`ComputeKernelDetailsView`) - the whole compute UI,
  rendered directly (there is no compute tab bar). It hosts the metric tables
  (`ComputeTableView`), ISA (`ComputeIsaView`) and workload details
  (`ComputeWorkloadView`) panes, and comparing the selected kernel with a
  second one.
- `m_compute_tester` (`ComputeTester`) - dev-mode scratchpad
  (`#ifdef ROCPROFVIS_DEVELOPER_MODE`), drawn by `RenderFloatingWindow()`
  in a floating window per project while Developer Options > Show Compute
  Tester (`ComputeTester::VisiblePtr()`, one toggle for all projects) is on.
- `m_data_provider` - same `DataProvider` type as `TraceView`, but its
  `ComputeModel()` accessor exposes the compute data model.

`Update()` waits until the provider reaches `kReady` or `kError` before
creating the content. `CreateView()` validates the loaded model before it
constructs any selection state or views. A provider load error, an empty
workload list, or a model in which no workload has a kernel queues the shared
application message dialog, matching `TraceView` load-error handling, instead
of creating Kernel Details. The dialog distinguishes the failed condition
and includes the database path. Closing this dialog removes the failed
project's tab through the normal `TabContainer` close-event path so provider
cleanup still runs. Pending load-error dialogs are forwarded from `Update()`,
which runs for every project tab, so an invalid background project does not
have to become the active tab before its error is shown. A per-load terminal
error latch prevents `CreateView()` from retrying every frame and queuing
duplicate dialogs while the first dialog remains open.

`LoadTrace`, `CreateView`, `DestroyView`, `GetToolbar`,
`DetachProviderCleanup` mirror `TraceView`.

### `ComputeSelection` (`rocprofvis_compute_selection.{h,cpp}`)

Singleton-ish per-project. `SelectKernel(id)` and `SelectWorkload(id)`
are the only entry points. Always call these instead of mutating local
state - they emit the proper events. `INVALID_SELECTION_ID` is the
sentinel.

### `ComputeWorkloadView` (`rocprofvis_compute_workload_view.{h,cpp}`)

The Workload Details pane of Kernel Details (no tab of its own). Top to
bottom:

- **Analysis Tool** - `RenderAnalysisInfo(AnalysisInfo)` renders the
  trace-level `compute_metadata` row (ROCm Compute Profiler version, Git
  revision, database schema version) from
  `ComputeDataModel::GetAnalysisInfo()` in a bordered box. It does not depend
  on the selected workload, so it renders even when workload info is
  unavailable.
- A line naming the workload, then its two static tables,
  `RenderSystemInfo(WorkloadInfo)` and `RenderProfilingConfig(WorkloadInfo)`,
  side by side in an `HSplitContainer`.

All three tables draw rows through `RenderInfoRow` (two copyable cells). It
shows the selected kernel's workload
(`ComputeSelection::GetSelectedWorkload()`), or while comparing on side B the
compare target's (`ShowWorkload(id)` until `FollowSelection()`, mirroring
`ComputeIsaView`).

### `ComputeKernelDetailsView` (`rocprofvis_compute_kernel_details.{h,cpp}`)

Per-kernel workspace: the kernel rail (List mode's tabs, or Table mode's
`m_kernel_metric_table`, `KernelMetricTable` in fill mode), the box layout, and
the compare state. The workspace panels are pane wrappers (below); the view reaches them
only through their base class.

#### Pane wrappers

`ComputeKernelDetailsPane`, `ComputeSidedPane`, `IKernelCompare` and
`CompareSide` live in `rocprofvis_compute_kernel_details_panes.{h,cpp}`; each
concrete panel lives with the widget it wraps (`ComputeMemoryChartPane` in
`rocprofvis_compute_memory_chart`, `ComputeRooflinePane` in
`rocprofvis_compute_roofline`, `ComputeMetricTablesPane` /
`ComputePinnedMetricsPane` in `rocprofvis_compute_table_view`,
`ComputeIsaPane` in `isa/rocprofvis_compute_isa_view`, `ComputeWorkloadPane`
in `rocprofvis_compute_workload_view`).

`ComputeKernelDetailsPane` is the abstract panel. The view owns one per
`ComputePane` (`m_panes`, all created, available or not), draws its card and
header (title drag handle and panel picker) and asks it
for everything panel-specific:
- `Title()`, `IsAvailable()` - false when the database lacks the panel's
  data (ISA without ISA lines, Roofline without ceilings or kernel points,
  Memory Chart, Metric Tables and Pinned Metrics without metrics). Such a
  panel is still listed (dimmed, with `UnavailableMessage()` as its tooltip)
  and can be put in a box, which then shows `UnavailableMessage()` instead of
  `RenderBody()`, has no header buttons and the default minimum size.
- `HeaderButtons()` - its own buttons (`HeaderButton`: icon or label,
  tooltip, active, `id`), right-aligned on the header row;
  `OnHeaderButton(id)` handles a click. At most `MAX_HEADER_BUTTONS`.
- `RenderBody()`.
- `MinSize()` - the smallest box it fits in, in pixels at the current font
  (`DefaultMinSize()`: 12 em x 5 frames).
- `Update()`, `OnWorkloadSelected` / `OnKernelSelected` /
  `OnMetricsFetched(client_id)` (forwarded from the view's event handlers;
  the wrapped widgets do not subscribe to these events themselves, they
  expose calls the panel makes, e.g. `ComputeIsaView::SetSelectedKernel`,
  `ComputeTableView::OnKernelSelected`),
  `OnCompareStarted()`, `OnCompareSwapping(a_workload, b_workload)` (A and B
  trade places, by Swap or by selecting B; the metric tables remap their pins)
  and `ApplyCompare(target_changed)`.
- `SaveLayout` / `LoadLayout` / `ResetLayout` - its own settings as keys of
  the layout preset's JSON object.

Panels read the comparison through `IKernelCompare` (`IsComparing`,
`CompareWorkloadId` / `CompareKernelId` for B, `DeltaAvailable`), which the
view implements privately. `ComputeSidedPane` adds the A / B header buttons
and `m_side` (`CompareSide`; `ShownSide()` is A while not comparing;
`ShowSide()` = the button's effect, then the panel's own `ApplyCompare`).
Concrete panels (each owns its widget, chromeless):
- `ComputeMemoryChartPane` (sided) - `m_chart` (`ComputeMemoryChartView`), the
  cache-hierarchy schematic, and `m_chart_b`, the compare target's chart
  (`SetSource`) with the layout of B's own workload. Adds B - A (only when
  `DeltaAvailable()`; `OnCompareStarted` opens on it) and Fit (A and B share
  it, saved as `fit_memory_chart`). It draws at actual size, stretched to its
  box's height and scrolled, unless `SetFitToView` (Fit, default off) shrinks
  it to fit, centred. Only the Fit button fits it, so the button is always
  there, whatever the box's size. Delta sets
  `m_chart.SetDeltaTarget(&m_chart_b)`; B's metrics arriving refresh A's
  delta values.
- `ComputeRooflinePane` - `Roofline` (`SetMode` switches `SingleKernel` /
  `Compare`); min width `ROOFLINE_PANE_MIN_WIDTH_EMS` for its three labelled peak
  / bandwidth combos.
- `ComputeMetricTablesPane` - `ComputeTableView` (opt-in metric tables); min
  width in frame heights for its toolbar, wider while comparing (Compare
  options). `CreatePanes` makes the table view and shares it with
  `ComputePinnedMetricsPane`; only this panel `Update`s it.
- `ComputePinnedMetricsPane` - the same view's pins alone
  (`RenderPinnedMetricsPane`), so they stay in view while the tables scroll or
  are in another box. `SetShown`, called for every panel each frame
  (`UpdatePanesShown`: whether it is in a box), forwards to
  `SetPinnedMetricsPaneShown`, which drops the pinned header from Metric
  Tables while this panel is shown.
- `ComputeIsaPane` (sided) - `ComputeIsaView`, created only when the database
  has ISA lines. One view that `ShowKernel`s B, since the data provider has a
  single PC-sampling callback.
- `ComputeWorkloadPane` (sided) - `ComputeWorkloadView`; `ShowWorkload`s B's
  workload and notes when it is A's too.

Layout: `HSplit(kernel rail | workspace)` (`m_root_split`), or, for the
kernel table placed on top, `VSplit(kernel rail / workspace)` (`m_root_vsplit`;
`RebuildLayout()` gives the workspace to one of the two); all gutters
`PANE_GUTTER` and draggable. The workspace is a box layout, `ComputeLayoutTemplate` (Single,
Side by Side, Stacked (default), Main + Two Below, Main + Two Right, Three
Columns, Main + Three Below, 2 x 2 Grid; append only - stored as ints), built
by `BuildTemplate()` from nested splits over up to `COMPUTE_LAYOUT_MAX_SLOTS`
box panes, recorded as a tree (`m_layout_nodes`: a box or a split of two
nodes). Every frame `UpdatePaneMinSizes()` walks the tree: each split side gets
the minimum size of the panel(s) on it (across the split, the sum plus the
gutter; along it, the largest), and the workspace side of the rail split at
least the whole tree's width. When the panels' minimum widths would take more
than `PANE_MIN_MAX_WORKSPACE_SHARE` of the workspace, they are scaled down
together so a gutter always has room to move. `LAYOUT_TEMPLATES` holds each template's name,
box count and unit rectangles (the Layout menu thumbnails). Each box shows one `ComputePane`
(`kMemoryChart`, `kRoofline`, `kMetricTables`, `kIsa`, `kWorkloadDetails`,
`kPinnedMetrics`; append only); a panel lives in one box at most, so `AssignSlot` swaps when the
panel is shown elsewhere. Boxes are never left empty: `FillEmptySlots()` (on
construction, `SetTemplate`, `ResetLayout` and preset load) gives every box
whose value names no panel (all of them after a reset) or repeats an earlier
box's (an edited preset file) the first panel in no
box, panels with data first, so the default layout opens on data. A box keeps
its panel whether or not the database has data for it. There are more panels
than boxes, so every template in the Layout menu can be picked. The
kernel rail is the only place kernels are chosen (the compute toolbar has no
workload / kernel combos). Both of its modes show the kernel table's model:
Table mode draws `m_kernel_metric_table`, which lists every workload's kernels,
and List mode draws its rows (`KernelMetricTable::GetRowKernels`, so the table's
sort and column filters) as vertical tabs, workload by workload
(`ListedKernels`; until the table's first rows arrive, each workload's kernels
by total duration from `m_kernel_groups`). The name filter is the table's
(`Get/SetNameFilter`, plain text, no query): List mode's "Filter kernels" box and
the table's Name filter cell edit the same text. The List's sort button
(`RenderKernelSortMenu`) sets the table's sort (`KernelMetricTable::SetSort`),
and while the table has column filters the List says how many with a Clear
button. The shown list is cached and rebuilt when the table's rows or name
filter change (`GetRowsVersion`). With several workloads the List puts a header
over each workload. Clicking a kernel in another workload selects that workload
too.

State lives in the view's `m_layout` (`LayoutSettings`: `layout_template`,
`slots` - boxes beyond the template's count keep their panels for when it
grows - `show_kernel_list`, `kernel_list_table`, `kernel_table_top`), so each
open compute trace has its own layout and a new one starts from the default.
The `ComputeKernelDetailsLayout` preset (toolbar Presets) saves and restores it.
Panels are placed only through the boxes (drag, the header's panel picker);
there is no hide or maximize - fewer panels means a template with fewer boxes.
The rail's split ratio is kept per `RailMode` (List, Table left, Table top;
`m_rail_sizes`, saved by `SetKernelRailMode` before switching), so switching
modes returns each to the size it was dragged to. `RebuildLayout()` runs when
the template, the rail's visibility or its placement change, and rebuilds the
tree only for a new template or after `ResetLayout`, so the boxes keep the sizes
they were dragged to; box contents change without a rebuild. Box headers
(`RenderPaneHeader`): the title and the free space after the panel picker's
arrow are drag handles (`PaneDragSource`, ImGui drag-drop payload
`PANE_DRAG_PAYLOAD`), then the panel's own buttons, right-aligned. The title is
measured and drawn at the font's scaled size (`ImGui::GetFontSize()` after
`PushFont`), so it matches on any DPI. Each box's card child is its drop
target: right after `EndChild` it is the last item, so `HandleSlotDrop` uses the
public `BeginDragDropTarget()` (as `TimelineView` does for track reordering),
highlights the box and swaps on drop. Kernel Details uses no `imgui_internal.h`
API. `RenderLayoutControls()` draws the kernel rail's controls
(`RenderKernelRailControls`: Kernels List / Table, Left / Top while the table
shows, and an eye button that shows or hides the rail; View > Show Kernel List,
through `ComputeView::KernelListVisible()`, toggles the same flag), then the
Layout combo (thumbnails, Reset layout; the closed combo's thumbnail and name
are drawn with the draw list over its frame, clipped before the arrow). The rail
has no header row of its own. `ComputeView::RenderToolbar()` puts them at the
left of the app toolbar, on the same row as Presets (right-aligned), so the
workspace has no toolbar row of its own. Sending a metric to the kernel table
(the metric tables' "Add as kernel table column") switches the rail to Table
mode. The nested `Preset` saves the layout
with user presets (`PresetManager::ComputeKernelDetailsLayout`), including each
panel's `SaveLayout` keys. Each leaf pane comes from `MakeRenderPane()`: the pane itself carries zero item spacing (a
`VSplitContainer` advances past each pane with the pane's spacing, which
would widen the gutter) and its content is wrapped to get normal spacing; it
never scrolls (its card fills it and scrolls its own body).

Compare (`CompareState m_compare`): A is always the selection, B any other
kernel of any workload (two-way only). Both are picked in the kernel rail:
clicking a tab makes it A; each tab's right-hand marker column shows the A / B
badges and, on hover, a B button that makes that kernel B (clicking B's badge
stops comparing); tab and kernel-table context menus offer "Compare with this
kernel (B)" (`KernelMetricTable::SetCompareCallback`). While on,
`RenderCompareCard()` sits above the list: A and B at full width (each name
elided with a full-name tooltip, its workload directly under it when there are
several; both rows lay out identically), Follow A, Swap, the GPU architectures
and Stop. There is no compare control elsewhere. Selecting in the rail uses
`ComputeSelection::Select(workload, kernel)`, one notification even across
workloads (`SelectWorkload` alone picks the workload's busiest kernel, the top
of the list). Rules:
- Comparing starts from `SetCompareTarget()` (the rail's B) and stops with
  `DisableCompare()` (B's badge, the card's Stop, or a context menu).
- `OnBaselineChanged()` (every kernel-selection event, deduplicated against
  `baseline_*`): selecting B as A swaps them; otherwise with
  `follow_by_name` (default on, saved in presets) and B in another workload,
  B moves to A's namesake there. `SwapCompare()` presets `baseline_*` so its
  own selection events do not re-run the follow rule. Both swaps call every
  panel's `OnCompareSwapping()` with the old A's and B's workloads.
- `EnableCompare()` calls every panel's `OnCompareStarted()` (sides back to
  A; the memory chart opens on B - A when available).
- `ApplyCompare(target_changed)` marks B in the kernel table and calls every
  panel's `ApplyCompare`: roofline `SetMode(Compare)` + `SetCompareTarget`,
  `ComputeTableView::SetCompareTarget`, `m_chart_b` layout / source / fetch,
  and the A / B / delta sides.
- B - A in the memory chart needs the same layout, so `DeltaAvailable()` is
  "same workload or the same known `WorkloadArch`" (an empty arch never
  matches); otherwise the chart header offers
  A and B only and the bar shows the architectures in warning colour.
- `SetCompareTarget()` ignores A itself.

Handles `kComputeWorkloadSelectionChanged`,
`kComputeKernelSelectionChanged`, `kComputeMetricsFetched` (forwarded to the
panels: A's and B's charts, the metric tables), `kNewTableData`,
`kComputeShowMetricInKernelDetails` events.

### `Roofline` (`rocprofvis_compute_roofline.{h,cpp}`)

ImPlot-based roofline chart. Modes `SingleKernel | AllKernels | Compare`
(Compare plots the primary kernel against `SetCompareTarget`'s, with delta
markers and, across workloads, a choice of whose peaks to draw; when one of
the two has no roofline data the other is still plotted, with a note);
`SetMode` switches at runtime and keeps the plot's options. The ImPlot plot's
id is seeded from the widget (`m_plot_id`, `PushOverrideID`), not the window
drawing it, so zoom and pan survive moving the pane to another box.
Internal models:
- `ItemModel` - one ceiling or intensity entry; carries `Type`,
  `SubType` union, `Info` union, `ParentInfo` union, label, weight.
- `PresetModel` - FP4/FP6/FP8/FP16/FP32/FP64 presets that toggle
  groups of items.
- `ApplyPreset(type)` switches the active preset.
- `RenderMenus(...)` draws the legend / options panels in
  `InsideTopLeft|TopRight|BottomLeft|BottomRight|Outside` placements,
  and exposes a "Line thickness" slider (`m_line_thickness`,
  session-local, not persisted in settings).

### `ComputeMemoryChartView` (`rocprofvis_compute_memory_chart.{h,cpp}`)

Data-driven block diagram of the GPU memory hierarchy, built from a
**relational** layout ("nodes + edges") rather than hardcoded C++. The
layout model and its parser live in
`model/compute/rocprofvis_memory_chart_model.{h,cpp}`:

- `MemChartBlock` - one node: a string `id`, `column`, optional `order`,
  `title`, `content` (a list of `MemChartContentItem`, each a metric ref
  plus an optional label override and semantic `category`), and optional
  `children` (nested blocks, making the block a container box).
- `MemChartArrow` - one edge: `from`/`to` block ids, `direction`
  (`MemChartArrowDir::kForward|kBackward|kBoth`), a metric ref, an
  optional title override, and a semantic `category`.
  `OnLayoutLoaded()` resolves `from`/`to` to `from_block`/`to_block`
  pointers once, so layout and routing never look ids up.

Block ids are readable strings (`"l2"`, `"data_fabric"`), unique across
the whole layout including nested children, so an arrow reads as
`{ "from": "l2", "to": "data_fabric" }`. `ParseFromString()` rejects a
layout with a missing, numeric, or duplicate block id, or an arrow whose
`from`/`to` names no block; the caller then falls back to the next layout
source instead of drawing disconnected arrows.
- `MemChartMetricRef` - references a metric by its full dotted id
  `category.table.entry` (e.g. "3.1.0"), read from a content item's or
  arrow's `metric_id` key.
- `MemChartLayout` - the parsed set of blocks + arrows plus a `version`.
  No ImGui is pulled into the model file.

This shape mirrors what the data team stores in the `compute_workload`
table (block rows + arrow rows keyed by block id). `LoadWorkloadLayout()`
resolves a layout in priority order: a temporary dev override at
`<config-dir>/memory_chart.json` (forced template, metric ids remapped; remove
once template selection is stable) -> the per-workload JSON blob in
`compute_workload.memory_chart_layout_extdata` (dotted metric ids, used as authored)
-> an **architecture-specific embedded layout** (picked from the workload's
`gpu_arch`: an exact key such as gfx950, else a family file whose trailing
`x` is a wildcard, e.g. `gfx115x` for gfx1151; metric ids are remapped by
`metric_name`). If none of those exist, the chart shows "Memory chart is N/A
for this workload." The embedded layouts
are the per-arch JSON files under `resources/memory_chart/` (`gfx950.json`,
`gfx94x.json`, `gfx115x.json`); at build time
`cmake/embed_memory_chart_layouts.cmake` compiles them into
`rocprofvis_memory_chart_layouts_generated.h` (registry
`kMemChartEmbeddedLayouts`), so they ship inside the binary rather than as
runtime assets. To change the chart, edit the JSON and rebuild.

Each frame `Render()`:
1. `ComputeLayout()` measures every block (`MeasureBlock`, auto width/
   height from content; containers stack their children) and stacks
   blocks by column.
2. `BuildArrowRoutes()` classifies each arrow by column distance and
   routes it: **adjacent** columns get horizontal arrows fanned per
   block-pair; **same-column** arrows use stacked side lanes;
   **skipping** arrows run along packed "highway" lanes below the blocks
   (disjoint arrows share a lane, shorter spans nest inside) with their
   block-bottom connectors spread symmetrically. `ResolveLabelOverlaps()`
   then nudges overlapping labels.
3. All arrow lines are drawn first, then blocks, then labels on top;
   metric refs are resolved via `m_ptr_by_metric_id`, filled in
   `UpdateMetrics()`. `FetchMemChartMetrics()` fetches every metric
   category the layout references (a layout may span categories/tables,
   e.g. `3.x` Memory Chart, `17.x` L2 Cache) for the selected kernel;
   unresolved refs render as `N/A`.
4. Fit-to-view (`SetFitToView`, default off): the chart is still laid out and
   drawn at actual size, under a clip rect spanning the whole canvas so no
   text is culled, then its vertices are scaled about the origin by
   `min(1, avail / canvas)` (floored at `MIN_FIT_SCALE`, which only keeps the
   scale positive) and the window clip rect is restored. Hover tests map canvas rects
   through the same transform (`IsHoveringChartRect`); add new hit tests the
   same way, not with raw `IsMouseHoveringRect`.
5. Comparing: `SetSource(workload, kernel)` makes a chart show that kernel
   instead of the selection (the compare target's chart). `SetDeltaTarget(
   other)` makes every value read `other` - this (B - A, block rows adding
   the change as a % of A), coloured by direction (`kComparisonGreater` /
   `kComparisonLesser`), with A, B and B - A in the tooltips and a legend
   note. It finds `other`'s value of each metric by name
   (`ResolveCounterpart`, as ids can shift between workloads), and draws on
   this chart's layout, so both workloads must share one (same `WorkloadArch`).

Two optional annotations:
- **Scope** (`MemChartLayout::scopes`): labelled brackets drawn as
  `|---- label ----|` in a band of their own just above the main row
  (below rows stacked above it, such as xGMI), each across a column range.
  Version 1 layouts write `"scope": { "labels": [...], "split": "<block id>" }`
  (each split block starts the next label's columns); later versions write
  `"scope": [ { "label": ..., "columns": [first, last] } ]`. The parser turns
  both into column ranges and reads `version` as a major number (`"1.0.0"`
  is 1). A scope it can't resolve is dropped rather than failing the layout.
- **Arrow group** (`MemChartArrow::group`): adjacent-column arrows between
  the same two columns with the same group name are drawn inside one titled
  box (`BuildArrowGroupBoxes`, after `ResolveLabelOverlaps`). The port fan
  keeps a group's arrows together and leaves room for each box's title.

Arrow labels and group titles use the systems table's `ElideWithEllipsis`
helper. Layout measures the shortened captions so long names do not widen
the chart indefinitely. Arrow labels reserve room for the metric value;
hovering a shortened caption shows the full text, alongside existing
metric details for arrows. Grouping still uses the original names.

To change the chart: edit the per-arch JSON under `resources/memory_chart/`
(or the DB blob). C++ only needs to change for new routing behavior, not
new blocks.

### `KernelMetricTable` (`rocprofvis_compute_kernel_metric_table.{h,cpp}`)

The interactive kernel list with sortable, filterable, optionally
bar-chart columns. It lists every workload's kernels: the pivot query takes one
workload, so a fetch cycle (`StartFetchCycle` / `RequestWorkloadRows`) asks for
each in turn, `HandleNewData(success)` collects each response (a failed one is
skipped) and `FinishFetchCycle` merges and sorts them into `m_rows` /
`m_row_workloads`, which it renders (the model's table holds only the last
response). Metric ids differ between GPU architectures, so `BuildWorkloadQuery`
matches each picked metric by name in that workload (`MatchMetricEntry`) and
queries its ids; a metric it lacks is left out and its column filled empty
(N/A), a filter on one skips the workload, and a sort on one falls back to
duration there (the merge orders the rows). Each query is built from the
matched entry, never from the stored `m_metrics_params` (rewritten to the
selection's ids at the start of a cycle), and `HasMetric` spots a duplicate
by name, so a metric sent from another workload is not added twice. With
several workloads the hidden id column shows each row's workload (sorted client side, no filter), frozen with
the name; clicking a row calls `ComputeSelection::Select(workload, kernel)`.
Its rows are also the model of the rail's List (see Kernel Details): the name
filter (`m_name_filter`, plain text matched anywhere in the name, ignoring case)
is applied client side to both, without a query; the table draws
`m_visible_rows` (rebuilt when `m_rows_version` changes, on new rows or a new
name filter). The Name column's filter cell edits it; the other columns' cells
take a comparison (`> 100`), applied on Enter or Apply Filters. Columns are
`Resizable`; a value column is as wide as its header or ten digits.
The table stays `Sortable` during fetches, so columns added or removed keep the
chosen sort (ImGui matches them by name). The current sort column carries
`DefaultSort`, which ImGui applies only to a new table: a sort set from outside
(`SetSort`, the List's sort menu), or removing the sorted column
(`RemoveMetricColumn`, `ClearData`; the sort becomes Duration), bumps
`m_table_generation`, part of the table's ImGui id, so the
table is created afresh with that default sort. After a query or re-sort the
selected row is scrolled back into view. In fill mode only the table scrolls
(its card and container have no scrollbar). `SetMarkedKernel` tints the compare target's row.
Public:
- `FetchData(workload_id)` (the selection's workload; fetches only when
  empty), `HandleNewData(success)`, `ClearData()`.
- `SetExternalQuery(metric_id, value_name)` adds a metric column (the metric
  tables' "Add as kernel table column"); a header's X removes it.
- `Get/SetNameFilter`, `MatchesNameFilter`, `HasRows`, `GetRowKernels`,
  `GetRowsVersion`, `GetSortColumns`, `GetSortColumn`, `IsSortAscending`,
  `SetSort` - what the List reads and sets.
- Per-column filters (`ColumnFilter`) with `ApplyFilters` /
  `ClearAllFilters` (which clears the name filter too). Filters are not validated in the view: the model
  returns every column and no rows for a filter it can't apply, with the
  error on the `TableDataEvent`. `HandleNewData` shows that message once per
  fetch cycle and keeps the previous rows when every workload's fetch failed.
- Bar-chart columns (`m_bar_chart_columns`) computed via
  `ComputeColumnMaxValues`.
- Persistent state via the nested `Preset : PresetComponent`.

### `ComputeTableView` (`rocprofvis_compute_table_view.{h,cpp}`)

The "Metric Tables" pane of `ComputeKernelDetailsView`. Only System
Speed-of-Light (`DEFAULT_SHOWN_TABLE`) is listed until the user turns more on
(preset `Reset()` returns to it): the "Tables" combo (`RenderTablePicker`)
lists every `AvailableMetrics` table grouped by category, each category under
a checkbox that turns all its listed tables on or off (shown mixed when some
are on, `ImGui::CheckboxFlags`), with a search filter and Show all / Hide all
for the filtered set. Shown tables
(`m_enabled_tables`, keyed by `MetricId::GetTableKey`) render in category
order under closable `CollapsingHeader`s, with expand/collapse-all buttons,
inside the pane's scrolling `metric_tables_scroll` child. Their `MetricTable`s
are `SetEmbedded(true)` (no card or title) at full height (`SetMaxHeight(0)`),
so that child is the only thing that scrolls vertically. Such a table's header
row is sticky (`MetricTableBase::RenderStickyHeader`): once it scrolls above
the child's view while rows remain under it, a copy is drawn at the top of the
view (cells as `RenderHeaderRow` last placed them, so column widths, frozen
columns and horizontal scroll match), and the last row pushes it out. The copy
is appended to the table's own draw list after `EndTable`, so it covers the
rows but not popups, and creates no scroll region; rows are submitted
disabled (at full alpha) while the mouse is over it, so they take no input. `FetchAllMetrics()` still fetches every table so turning one on needs no
round trip; `m_metrics_loading` separates "Loading..." from "No data". Pinning
is delegated to `PinnedMetricTable`, shown as a "Pinned Metrics" header while
anything is pinned, fixed between the toolbar and the scrolling list and at
most `PINNED_MAX_HEIGHT_RATIO` of the pane (`RenderPinnedMetrics`), unless the
Pinned Metrics panel is shown, which then has them alone at full height
(`RenderPinnedMetricsPane`). If a
workload has no available metric tables, `FetchAllMetrics()`
leaves the view empty without submitting an invalid zero-selector request;
when the whole database has none, the pane shows `NO_METRICS_MESSAGE`.
Persistent via nested `Preset` (pins, shown tables under `"tables"`, and the
compare options). Pins and tables are saved even when empty, so a preset with
none restores none.

Comparing (`SetCompareTarget` / `ClearCompareTarget`, driven by Kernel
Details): B's metrics are fetched under `m_compare_client_id`
(`FetchCompareMetrics`, every table like A). `ListTables()` lists A's tables
paired with B's of the same key, then tables only B's workload has, once per
frame into `m_listed_tables` for the toolbar, picker and tables; the picker
and headers tag one-sided tables "A only" / "B only". Each table is built with
`MetricTable::PopulateComparison` and the pins with
`PinnedMetricTable::SetCompareSource`: per value the `MetricCompareOptions`
columns (A, B, delta, delta % of A; default A, B, delta %), metrics paired by
id then by name (ids can shift between architectures; unpaired ones dimmed,
hidden with "Metrics only one side has" off). B-only rows are keyed with
`COMPARE_B_ONLY_ENTRY_BIT` and `MetricTableBase::RowOrder` lists them by id
among A's (after A's row of the same id); pinning one pins that key, so it
stays apart from A's metric of the same id, and the pins show it as B's metric
with an empty A while comparing (unavailable otherwise). Swap, and selecting
B as A, call `SwapComparePins(a_workload, b_workload)` (through the Metric
Tables panel's `OnCompareSwapping()`), so every pin keeps naming the same
metric once A and B trade places (`SwappedComparePinKey`: A's metric becomes its match in the new
A, else B-only; a B-only metric becomes A's).
Changed values are shaded from `highlight_pct` up with an alpha that grows with
the change: A and B cells in `kComparisonBase` / `kComparisonTarget`, delta
cells by direction. Deltas are taken from the values as printed (two
decimals), so a change too small to show is no change. The Compare combo
next to the Tables picker edits the options.

### `ComputeSummaryView` and `ComputeTopKernels` (`rocprofvis_compute_summary.{h,cpp}`)

Workload-wide summary. `ComputeTopKernels` supports `Pie | Bar`
display modes, several `KernelInfo::DispatchMetric`s
(`InvocationCount`, `DurationTotal/Min/Max/Mean/Median`), and uses
`FlexContainer` for layout.

### `ComputeTester` (`rocprofvis_compute_tester.{h,cpp}`) - dev only

Internal scratchpad UI for exercising the metric / roofline APIs.
Behind `#ifdef ROCPROFVIS_DEVELOPER_MODE`. Not user-facing - keep
production code from depending on it. Shown in a floating window per compute
project while Developer Options > Show Compute Tester is on.
Dynamic text uses `ImGui::TextUnformatted` so names, descriptions,
and units containing percent signs are displayed literally.

### `ComputeIsaView` (`compute/isa/rocprofvis_compute_isa_view.{h,cpp}`)

All ISA implementation sources and headers live in `src/view/src/compute/isa/`.
The related data tests live in its `tests/` subfolder. CMake lists these files
explicitly; generated Visual Studio projects use their standard source/header
filters rather than a custom ISA group.

The ISA implementation is organized as follows:

- `rocprofvis_compute_isa_view.{h,cpp}` owns layer requests, selection,
  source-file controls, and pane visibility. Its private `IsaPane` and `SourcePane`
  compose a `PcSamplingFetchState` rather than inheriting request flags. Reset clears
  request state and pane metadata while retaining widget ownership. ISA, source,
  and stalls share one ordered layer list for queued submission and cancellation.
  Cancellation clears the in-flight flag before calling the provider, rejecting
  callbacks during cancellation and avoiding repeated cancel calls. Generation,
  request-token, kernel, and selected-source-file checks still reject stale results.
- `rocprofvis_compute_code_widgets.{h,cpp}` owns `BaseCodeWidget`,
  `SourceCodeWidget`, `IsaCodeWidget`, their shared `LineSelection`, and
  `CodeLoadState` (not loaded, loading, loaded, or failed).
  `BaseCodeWidget` shares row layout, selection, hover, and cached scroll navigation.
  Both tables scroll horizontally when the visible fixed columns plus a 40-character
  code column exceed the pane width. The minimum follows resolved column visibility,
  saved widths, and the current font; code stretches to fill wider panes.
  Each widget delegates sampling cells and headers to its composed
  `SamplingStateRenderer`; the cell returns clicks to the widget's row selection.
  Each widget directly balances table begin/end and style pushes, including
  skipped-table paths. Row styles begin after headers; centered line-number headers
  are rendered directly.
- `rocprofvis_compute_sampling_state_renderer.{h,cpp}` owns the sampling columns,
  bars, header color legend, tooltips, and sampled-percentage cells for
  `IsaDataBuilder::SamplingRow`.
  Its `Metric` enum identifies Sampling State, wave occupancy, and active threads.
  `SetupColumns`, `RenderHeaders`, and `RenderCells` share that contiguous column
  order. Compile-time assertions check the metric array against the enum, both
  widgets' sampling-column positions, and their total column counts. Sampling State
  is visible by default; both percentage columns use
  `DefaultHide` and can be enabled independently through the native header menu.
  Each cell builds a stack-local `BarPresentation` and uses one `DrawBar` path,
  without reaggregation. The presentation carries the fill percentage, color,
  availability, and a `show_value` option. Only a stacked state bar borrows its input
  row through `breakdown` for the duration of drawing; no per-row segment allocation
  or retained row pointer is needed.
  Line numbers use `NoReorder` and stay first. All three sampling columns are
  resizable, hideable, and reorderable. Their normal table headers retain context
  menus during loading/failure and share the existing header-tooltip content
  through `RenderHeaderWithTooltip`. Sampling State restores its color legend.
  Percentages use one
  decimal place over a monochrome `kPcSamplingMetricBar` fill on a fixed 0-100% scale.
  All modes share rectangular geometry, the `kBorderGray` outline around the filled
  extent, clipping, and value-label layout. Sampling State uses `show_value = false`;
  the two percentage modes use `true`. `DrawBarValue` uses `kTextOnAccent` inside
  fills that fit the label, or `kTextMain` beside short fills. Narrow columns that
  cannot fit either segment clip the same label in both colors at the fill boundary.
  Measured zero has no fill and shows `0.0%`; unavailable percentages show only a
  dim em dash. All modes share cell hit testing and forward clicks to row selection even
  when unavailable, and retained state metrics render while stall details fail or
  reload. Their availability is independent of the issued/stalled bar breakdown.
  Metric cells and the Sampling State tooltip share `RenderMetricValue` and
  `GetMetricStatusText`, including loading, failure, invalid, no-sample, and
  unrecorded statuses. Metric-cell tooltips show only the percentage with any brief
  availability status and the row's sample count. `CodePane` selects instruction
  or source aggregation explanations for headers only; cell tooltips and the
  Sampling State metric summary contain no descriptive paragraphs.
  `IsaDataBuilder::FormatSamplePercentage` shares one-decimal
  formatting between cells and tooltips, preserves measured zero, and returns an
  em dash for missing/invalid summaries.
  Each hovered valid cell builds one local list of tooltip rows (label, color,
  formatted count, formatted percentage), ordered as issued, stall reasons,
  unclassified stalls, and unclassified progress. Layout and drawing consume that
  same list, so neither repeats category branches or numeric formatting. Borrowed
  labels remain valid for the tooltip invocation; no row pointers are cached.
  Pane-specific hottest counts are supplied by the widgets. Colors are resolved
  from current settings. Missing/invalid data, overflow warnings, compact sizing,
  wrapping, and wheel ownership are handled here. `HeaderTooltipText` is declared
  at namespace scope alongside the renderer. Its static `RenderHeaderWithTooltip`
  method shares column headers and the developer-mode text guard between the
  renderer and both code widgets.
- `rocprofvis_compute_isa_data.{h,cpp}` owns `IsaDataBuilder`, a View-layer
  projection with no ImGui or settings dependency. It builds instruction rows,
  updates source mappings and sampling independently, and prepares count validity,
  percentages, reason identities, formatted legend counts, and reason/bar shares.
  `PrepareSampling` builds the kernel's instruction counts, normalized reason
  counts, and lookup names. The result shares the workload's prepared source-line
  maps. `WorkloadInfo::source_sampling_data` owns that snapshot alongside the
  source files, line text, stored states, stall reasons, lookups, and layer state.
  `DataProvider` prepares a new workload snapshot when source-line states or
  stall details arrive. Both scopes match stall reasons by state UUID and use
  their own lookup text. They use the same aggregation helpers to populate the
  `*_by_instruction` and `*_by_source_line` maps. An empty workload snapshot
  selects the kernel fallback.
  `AccumulateSampleCounts` handles missing values, malformed contributors, and checked
  addition for both sample-state-to-instruction and instruction-to-source grouping.
  `SampleCounts::invalid_counts` preserves invalid contributors and saturated
  overflow through every grouping stage; percentages and bar shares stay unavailable
  when that flag is set. Known invalid counts take precedence over missing fields.
  Sampled wave occupancy and active-thread measurements have independent
  `PercentageSummary` values on `SamplingRow`. `SamplePercentage` retains each
  metric's unrounded weighted sum, sample count, and missing/invalid flags in
  `PreparedSamplingData::metrics_by_instruction`. Both instruction and source
  grouping reuse the same checked accumulator; progress-count validity does not
  determine whether either sampled metric is available.
  `roc-optiq-isa-data-tests` exercises this interpretation under `BUILD_TESTING`
  without a database or GPU. With `ROCPROFVIS_ENABLE_UI_TESTS` enabled,
  `roc-optiq-workload-source-sampling-tests` drives workload and kernel
  selection against a private schema 2.5 fixture without a graphics backend.
  It checks that the second kernel starts no workload sampling request and
  shows the cached workload sample counts and source text. It also clicks the
  source pane's refetch link with an empty source file selected and verifies
  that the workload samples reload.

ISA completion builds instruction rows, and kernel source completion
updates correlations and selected source text. Kernel stalls completion
prepares the instruction maps, shares the cached workload snapshot, and updates
both panes. A later workload sampling completion updates the source pane with
the new workload snapshot. The ISA pane reports readiness from kernel stalls.
The source pane waits for both reads to settle, then uses the displayed scope's
load state.
`ComputeIsaView::m_sampling_data` owns the snapshot and is cleared on selection
reset. Later source/ISA layer arrivals and cached source-file changes reuse it,
without rebuilding sample counts or normalizing OTHER_WAIT again. Source mappings
are taken from current source-layer data rather than frozen in the sampling
snapshot, so correlations arriving after sampling remain correct. Changing metric
column visibility does not reaggregate rows. Instruction storage survives source and sampling updates.
The widgets address columns through named `IsaColumn` and `SourceColumn` logical
indices; `SetupColumns` and `RenderHeaders` keep registration and header rendering separate
from the clipped row loop. `SamplingStateRenderer` keeps tooltip summary, table,
footer, and size measurement separate, with one prepared tooltip-row list for
both measurement and drawing. `SamplingStateRenderer::CodePane` identifies the
headers' ISA/source context explicitly. Single-argument widget
constructors are explicit; value-producing APIs and click/status results use `[[nodiscard]]`.
Source selection is shared through `LineSelection`, with no unused forwarding getters.
The source-file dropdown uses the workload file list and the kernel's
source mappings. File text is reused from the workload cache by UUID.
The current kernel's own files come first. The "Files from other kernels"
separator introduces the remaining files (`RenderSourceFileItems`). A file is the
kernel's own when one of its instruction/source frames reaches it
(`IsaDataBuilder::BuildKernelSourceFiles`, kept in
`SourcePane::kernel_file_uuids`); the separator is omitted when there are no
other files. The pane opens on a kernel file when the kernel has any. A file of
another kernel shows samples only in the whole-workload scope.
When the source layer has loaded and no instruction of the kernel maps to a
source file (`ComputeIsaView::SourceMappingMissing()`), the pane opens no file.
`SourceCodeWidget::RenderMappingWarning()` replaces the "No file loaded" empty
state with a persistent warning (`MAPPING_MISSING_TITLE` / `MAPPING_MISSING_ADVICE`)
that recommends compiling the kernel with debug symbols. It is not a toast: it
would repeat on every kernel switch. The dropdown still offers the files from
other kernels, and picking one replaces the warning. While the pane is hidden,
`RenderSourceVisibilityButton()` draws a warning-tinted icon with the same text
as a tooltip before the "Show Source Code" button. The source layer is fetched
only while the pane is visible, so the icon appears only for a kernel whose
source layer was loaded before the pane was hidden. Instructions that lack a
mapping in a kernel that has some are not flagged.
Source-file dropdown items use the complete source UUID in their ImGui ID scope,
so equal basenames remain independently selectable without truncating 64-bit IDs.
Hovering an entry or the closed selector shows the full source path.

Correlates source code and ISA through `SourceCodeWidget` and
`IsaCodeWidget`, which both derive from `BaseCodeWidget` and share a
`LineSelection` so selecting a source line highlights the correlated
ISA (and vice versa). The ISA pane is the always-visible primary pane. The
source-code pane is visible on the right by default and can be hidden or shown
through the `Hide Source Code` / `Show Source Code` control.
It is shown by `ComputeIsaPane`, a panel of `ComputeKernelDetailsView` picked
in a box's header. `ComputeView` checks once, after trace metadata loads,
whether any kernel has ISA lines; if none does, the view is never constructed
and the panel, still selectable, shows its `UnavailableMessage()`. The view
follows the selection unless `ShowKernel()` pins
it to another kernel (the compare target) until `FollowSelection()`; there is
one view per compute tab because the data provider has a single PC-sampling
callback.
`RenderControlPanel()` hosts the source-file dropdown, the source scope toggle,
an always-visible Experimental notice, and the source-code visibility control,
in that order.
The source scope toggle is developer-only: `RenderSourceScopeToggle()`,
`SetSourceScope`, `m_source_scope`, the toggle strings and
`SourceCodeWidget::SetSamplingScope` are compiled only with
`ROCPROFVIS_DEVELOPER_MODE`. Without the flag the source pane always requests
`kWorkload` and relies on the `ResolveSourceScope` fallback below; the kernel
aggregation in `IsaDataBuilder` stays in every build because that fallback
needs it.
`RenderSourceScopeToggle()` draws the "Aggregated mode" `ToggleSwitch`
next to the dropdown while the source pane is visible. It selects
`IsaDataBuilder::SourceSamplingScope` for the source pane only: off (default,
`kWorkload`) shows the states the trace stores per source line for the whole
workload; on (`kKernel`) shows the current kernel's instruction states grouped
by highest frame. The switch between the two happens only in the View: both
arrive with the stalls layer, so `SetSourceScope` re-runs
`SourceCodeWidget::UpdateSampling` and issues no fetch. `m_source_scope` survives
kernel changes and is not saved with the project. When the trace stores no
source-line states the toggle is disabled, shown on, and explains why in its
tooltip; `IsaDataBuilder::ResolveSourceScope` is the single place that applies
this fallback. The ISA pane is never affected by the scope.
`RenderDevelopmentNotice(button_width)` owns the notice text, icon, tooltip,
and layout. It groups the `ICON_INFORMATION` glyph (`PanelIcon`, dim text
color) with the label and places that group immediately after the source-file
dropdown, using normal item spacing. When the dropdown is hidden it starts at
the left of the row. It then leaves the cursor ready for the visibility button
using that button's reserved width. Both icon and text
show the standard themed tooltip explaining that profiling data interpretation,
displayed values, layout, and controls may change in future releases. The notice
remains visible when no source file is available or the source pane is hidden.
The button wraps to another row when the notice would overlap it. Each pane's
sampling-column header selects Sampling State, Wave occupancy %, or Active threads %;
there is no sampling-details button or global selection flag. Kernel PC-sampling
data is fetched through `PcSamplingRequestParams` / `DataProvider::FetchPcSampling`
in three independent layers:

- `kIsa` runs when the view opens or its kernel changes and loads only the
  code-object, kernel-symbol, ISA instruction, instruction-type, and
  code-object-offset data needed by the primary pane. Instruction rows retain
  the type UUID, while `PcSamplingData` stores one UUID-to-text lookup map
  populated during the same instruction-line read.
- `kSource` runs when the source pane is shown or a different source file is
  selected. It loads source-file metadata, ISA/source correlations, and the
  selected file's source lines. Source-file ID 0 asks the controller to choose
  the first available file.
- `kStalls` runs automatically whenever the view selects a kernel, independently
  of column visibility. The View asks the controller for PC sample states plus stall-reason
  rows and lookups, explicitly excluding instruction-sample metadata that this
  view does not consume. The projection uses each state's UUID, instruction
  UUID and total count, plus nullable issued/stall counts and wave-occupancy /
  active-thread percentages, together with the stall-reason rows and lookup text.
  A controller getter returns `kRocProfVisResultNotLoaded` for an unmeasured count
  or percentage, and `DataProvider` preserves that distinction with `std::optional`.

`FetchPendingPcSampling()` submits all queued layers; ISA, source, and stalls
use distinct `DataProvider` request IDs and may be in flight together. A newer
request for the same kernel layer cancels and replaces the older one.
`ComputeIsaView` accepts the callback only when its layer, kernel, selection
generation, request token, and (for source) selected file still match. Do not
query the controller or model directly from this view.

`ComputeIsaView::SelectWorkload` submits the workload fetch whenever the shown
workload changes: `ComputeIsaPane` forwards the selection, including the initial
one, and compare targets.
`DataProvider::FetchWorkloadSourceSampling` uses a separate request ID per
workload and reuses pending or successful reads. Kernel selection cancels only
kernel layer requests, so the workload fetch can finish. Its completion
projects the source files, source-line sample states, stall reasons, and lookup
text into `WorkloadInfo::source_sampling_data`. Kernel source requests pass the
selected workload ID to the controller and store line text on workload file
entries by UUID. They keep ISA/source correlations and kernel file metadata on
`PcSamplingData`. `OnWorkloadSourceSamplingReady`
refreshes the file list and sampling snapshot for the selected workload.
When there are no displayable source lines and workload sampling can be retried,
`SourceCodeWidget` links the word **refetch** in the source pane message. The link
calls `DataProvider::FetchWorkloadSourceSampling` for the selected workload and is
hidden while a request is pending. The source table's **Refetch sampling data**
action can also retry failed sampling layers.

The ISA table defaults to `# | Sampling State | Offset | ISA`. Sampling State
aggregates sample states and stall reasons by instruction UUID. The former Samples,
Stall %, and Stall Categories columns have been removed, including their heatmap
rendering, dedicated header tooltips, kernel-total bookkeeping, and stalled-only
tooltip mode. The Samples count in the Sampling State tooltip is retained.
`IsaDataBuilder::UpdateSampling` updates row data and returns the hottest displayed
instruction's usable total sample count, used to scale Sampling State bars. Both
ISA and source maxima exclude rows with invalid counts; missing progress alone
still permits a total-sample bar, including host-trap captures.

The table uses `IsaCodeSamplingColumns` as its ID so previous dropdown layouts
cannot restore incompatible logical indices. Width, visibility, and permitted
column-order choices use normal ImGui persistence. All six columns remain
registered while sampling loads. Wave occupancy and active threads are hidden by
default and appear between Sampling State and Offset when enabled. Changing
column visibility does not start, cancel, or repeat data requests.
The remaining headers and cells address logical indices after reordering.

ISA mnemonic colouring is prepared by `IsaDataBuilder::BuildInstructions`. Each
`IsaRow` owns its original instruction string, byte offsets for its first token,
and a semantic `InstructionKind` resolved once from the instruction-type lookup
text. `INSTRUCTION_TYPES` is the canonical name/kind catalogue used by type
resolution, line tooltips, and legend labels. It describes the compute database's
`compute_instruction_type_lookup.text` categories: INTERNAL, MATRIX, SCALAR,
BRANCH, VALU, FLAT, LDS, and BARRIER, in that legend order. Names are accepted
case-insensitively;
UUIDs remain lookup keys and never select colours. Each category has a distinct
`kIsa*` dark/light palette entry. Missing or unrecognised types use the current theme's regular text
colour. Each row owns its display type name; unrecognised nonempty names retain
the captured text. Empty lines, labels, directives, and standalone comments have
no coloured span. `IsaCodeWidget` resolves colours at render time, so theme changes
do not rebuild rows. Operands, spacing, and trailing comments retain normal text
colour.

Hovering ISA text shows `<name>` through the themed item tooltip;
normal popup/window occlusion prevents tooltips over covered cells. The ISA header
shows the full type palette plus Unknown / unavailable in regular text colour as compact swatches and
labels, with no user-facing prose, grid, or column headings. The mnemonic and
legend both consume `INSTRUCTION_PRESENTATIONS`, with compile-time coverage/order
checks. `SamplingStateRenderer::RenderColorLegend` and `ColorLegendEntry` provide
the common legend layout used by both ISA and Sampling State headers. Developer
header information remains behind `ROCPROFVIS_DEVELOPER_MODE`.

`CopyableTextUnformatted` accepts an optional single-line `TextColorRange`. It
keeps one full-text interaction item and the existing copy menu, then draws the
prefix, coloured range, and suffix without inserting spacing. The original full
string remains the clipboard value. Invalid or empty ranges use ordinary text.

Offset shows each instruction's byte offset inside the selected code object as
uppercase hexadecimal, not an absolute runtime address. Right-clicking an offset,
ISA instruction, or source-code line opens its copy context menu. Offset and `#`
use `NoResize` so their calculated widths follow data and font changes. The `#`
width is measured with the active code font during rendering. ISA and Sampling
State and both percentage columns remain resizable; Offset and the three sampling
columns are hideable through the header context menu. The source table supports the same
native column menu. Both menus
use the application's default window padding, matching event-table menus.

Sampling State consumes the prepared `SamplingSummary` from
`IsaDataBuilder::SummarizeSampling`, which distinguishes valid, missing, and invalid
progress counts once per instruction. Counts are valid only when every sample
state has non-NULL issued and stalled counts and the aggregate issued-plus-stalled
count does not exceed total samples. Genuine zero total/issued/stalled counts
remain valid. Mismatched reason classifications are reported separately and retain
bounded normalization when the progress counts themselves are valid.

The common `DrawBar` draws Sampling State as a stacked bar using `SAMPLING_BAR_HEIGHT_FRACTION`
as both percentage modes (90% of the text-line height), centered within the row.
Issued observations come first in the
success green, followed by every stall reason in descending count and then name
order. Total bar length is normalized to the hottest displayed instruction.
The issued portion uses issued samples over that maximum. Reason segments divide
the measured stalled portion using their counts over the larger of the measured
stalled count and the classified reason total. Missing stall classifications and
unclassified progress remain gray. Mismatched reason totals cannot enlarge the
bar or overwrite the issued portion. Zero-sample instructions have no bar.
Host-trap and incomplete progress data retain a neutral total-sample bar.
Malformed or overflowing sample counts neither set the scale nor draw a bar;
the cell remains hoverable for its warning tooltip. This applies independently
to ISA instructions and aggregated source rows. Bars have no inline numeric
labels. Tooltips for usable nonzero totals retain `Bar: value% of maximum
samples.`, using the hottest usable row in the current pane as the denominator,
just as the bar width does. Invalid-count tooltips omit the bar percentage. This percentage is
separate from stall percentages and the tooltip table's percentages of this row's
samples. Zero-sample cells have no bar; unavailable rows retain a brief no-samples
message.

Unavailable tooltips identify missing issued counts, stalled counts, or invalid
counts briefly. When both progress counts are missing, the text says no
issued/stalled data was recorded and explains that host-trap sampling does not
collect stall data, which is expected. This is an explanation of host-trap behavior,
not an inference about the capture method from a missing row. The view model does
not currently expose the capture method. This applies to both ISA and source cells.
Unavailable tooltips also show the total sample count with thousands separators,
alongside the existing bar percentage when the count is nonzero.

The Sampling State cell tooltip starts with `Stalled: count/total (percent)` and a
compact table containing Color, Sampling State, Samples, and `% of Samples`. Issued is
always the first row, followed by stall reasons; all percentages use the
instruction's total sample count. Separate Unclassified stalls and Unclassified
progress rows explain gray portions. The issued row remains available when no
stalled samples exist, including genuine zero counts. Counts use separators.
Cell tooltips have no title or verbose reason descriptions and retain mismatch
warnings. These are sample observations, not cycle latency.

The Sampling State tooltip also includes a compact wave-occupancy / active-thread
summary outside the scrollable reason list, regardless of the selected column metric.
Values use the same one-decimal formatter as the columns. Unavailable values carry
brief loading, load-failed, invalid, no-sample, or unrecorded labels. Metric-cell
tooltips show the percentage and sample count without descriptive text; the
Sampling State metric summary likewise omits descriptive text. Retained metrics
remain visible when
issued/stalled counts or stall details are unavailable. Metric headers explain the
profiler-reported measurements, their own 0-100% scale, and aggregation; active-thread
percent is explicitly separate from issued/stalled sample shares. Database field
names, grouping keys, source-mapping details, and formulas remain developer-only.

The Sampling State column fits its header and the widest displayed name, capped by the character limit
and viewport width. All legend columns receive explicit fixed widths with
`NoResize`, reapplied each frame. Small tables use `NoHostExtendX`; scrollbar space
is reserved only when needed. Long names wrap; measured row heights switch to a
scrollable table capped at half the viewport height. Headers stay frozen while
the summary and mismatch warnings remain outside the scroll area. Hovering the
Sampling State cell and using the mouse wheel scrolls its list;
`SetItemKeyOwner(MouseWheelY)` keeps that input from scrolling the ISA pane. Small
lists retain their natural height and do not claim wheel input. The identified
cell button forwards clicks to row selection. Tooltip scroll state is scoped by
instruction ID. Full-cell `IsItemHovered()` checks suppress tooltips underneath
covering windows and popups.

Stochastic profiles encode the irrelevant stall-reason field of issued samples as
`OTHER_WAIT`; the view removes that issued contribution per sample state when raw
reason totals include all samples. The reason identity resolver recognizes
`OTHER_WAIT`, `OTHER`, and SDK-prefixed spellings for normalization and presentation.
Equivalent lookup entries are normalized in lookup-ID order. Reason counts are
aggregated across sample states and sorted by descending count, then reason name.

The Sampling State header tooltip identifies the scope in every build. It
describes samples from the selected kernel in the ISA pane and identifies the
source pane's resolved scope as the selected kernel or the whole workload.
The compact color legend uses small swatches and tight spacing.
Issued uses the success green, every supported reason uses its live theme color,
and gray is labeled `Unknown / unclassified / N/A`. Canonical identities and names
live once in `IsaDataBuilder::STALL_REASONS`; the resolver and header legend both
consume that metadata. The renderer owns only the reason-to-theme-color mapping,
checked at compile time for coverage and enum order. Unknown names retain their
captured text and neutral color; SDK prefixes and the OTHER alias are recognized.
The header lists the full palette even when the capture lacks some reasons. This legend appears in both standard and developer
builds. When `ROCPROFVIS_DEVELOPER_MODE` is enabled, the developer section documents
T/I/S/H/R, bar fractions, bounded reason widths, gray remainders, issued-sample
normalization, validity checks, ordering, and the tooltip's total-sample denominator.
Other data-column headers describe their data and show database fields and grouping
or filtering keys in developer mode; `#` headers have no tooltip.

Stall-reason counts use the checked `StallReasonCounts` accumulator: lookup
counts and their cached classified total saturate on overflow, and the overflow
flag survives sample-state, instruction, and source-line merges. Overflow prevents
OTHER_WAIT normalization from using a wrapped total. Valid normalization subtracts
removed issued samples from both the lookup count and the cached total. The maximum
representable count itself remains valid. An overflowing reason breakdown is
discarded without changing measured total/issued/stalled counts; its stalled portion
is gray. The tooltip keeps Issued and Unclassified stalls rows and shows an explicit
range warning instead of wrapped counts, generic missing-details text, or misleading
classification-mismatch totals. A later valid or empty update clears the overflow
flag. `BuildStallReasons` consumes the checked total rather than summing it again.

Known reason colors are stable across instructions and kernels and come from the
central `kPcSampling*` dark/light theme palette. Green is reserved for issued
samples; ALU dependencies use indigo, scheduler arbitration uses the native accent
blue, and other waits use coral. Unknown reason names are preserved in gray.
The source table defaults to `# | Sampling State | Source code`, using table ID
`SourceCodeSamplingColumns` to isolate the layout from saved dropdown column
indices. Wave occupancy and active threads are registered between Sampling State
and Source code, hidden by default, and independently enabled through the header
context menu. Source text remains selectable and copyable with any visible metrics.

`IsaDataBuilder::BuildSourceLines` prepares source rows (excluding unknown line
numbers). Samples that the profile maps to the file without a line number have no
row, so `SourceCodeWidget::RenderUnattributedNotice()` shows their total above
the table for the current scope. The tooltip shows the issued/stalled breakdown
when both counts are present and valid. The notice is hidden when the total is
zero. `IsaDataBuilder::SumUnattributedSourceSamples` supplies the count
for the resolved scope: in the workload scope the stored states owned by the
file's line-0 rows, in the kernel scope the kernel's instructions whose highest
frame points into the file with line UUID 0. `UpdateSourceSampling` fills the lines from the resolved
`SourceSamplingScope`. In the kernel scope it sums all sampled instructions with the
same primary source line in the selected file, using the highest `frame_index` mapping
per instruction, consistently with ISA correlation. In the workload scope it copies the
stored state of each line and sums nothing; a line without a stored state shows no
samples even when the kernel has instructions on it. The source header tooltips name
the scope in effect (`SamplingStateRenderer::CodePane::kSource` or `kSourceWorkload`).
`BuildSourceLocations` groups all
recorded `InstructionSourceLine` values into owned `SourceFrames` vectors,
stable-sorted by ascending `frame_index`, in a `SourceFramesByInstruction` map.
Each `IsaRow::source_frames` owns its complete chain, including file/line UUIDs
and sparse frame indices, so source-layer replacement cannot invalidate it.
`HighestSourceFrame` chooses the current display and attribution default;
`FindSourceFrame` resolves any recorded frame index for future frame selection.
`BuildHighestSourceFrames` owns only each instruction's highest frame, for
source sampling and Ask Optiq, which need no chain. All three share one frame
ordering and keep the first recorded mapping when indices tie; the two pointer
lookups stay valid until their owning frame vector changes. Frame 0 is where the
code was written and the highest index is the line in the kernel. A frame whose
line number is unknown stays in the chain with its file UUID and source-line
UUID 0. When that is the highest frame the instruction is unmapped; it does not
fall back to an inlined frame. Widgets use the highest frame for highlighting,
scroll indexing, and clicks; they do not cache a second pair of source IDs.
Sampling attributes each instruction to that one frame, so duplicate mappings
and inline frames cannot double-count observations. Instructions without a
primary mapping or belonging to other files do not contribute. Source aggregation operates on
source correlations and sample states, so it also works when these layers arrive
before the ISA instruction text. Issued-sample normalization occurs per sample
state before reasons are combined. Source counts and reason counts are summed,
then percentages and bounded reason shares are recomputed from the line totals.

The source bar uses the same height, colors, issued-first segment order, compact
tooltip, and header color legend as ISA. Its full length is relative to the hottest
displayed source line, independent of the ISA pane's hottest instruction. Missing
issued/stalled counts propagate across contributing instructions; an invalid
sample-state contributor or overflow at either grouping stage invalidates the
whole line, even when later sums would satisfy the count inequalities. Unsampled
instructions do not invalidate a sampled line. Lines without observations have no
bar and a no-samples tooltip; recorded zero counts remain distinguishable from
missing counts. Source tooltips show Issued, stall reasons, and unclassified
portions with percentages of the line's total samples. Developer header information
describes source aggregation and its own hotness denominator.

Source load/file switching builds rows and sampling together. Later sampling
completion refreshes the existing source rows without rebuilding their text.
Returning to a cached file recomputes source-line grouping from the prepared
sampling snapshot and current source correlations.
Source and ISA row sampling fields share `SamplingRow`; ISA keeps instruction,
offset, and correlation fields, while source keeps text and line numbers.
`PcSampleState` represents wave-occupancy and active-thread percentages as nullable
doubles. `IsaDataBuilder` accepts finite values in [0, 100], including genuine
zero, and computes sample-count-weighted means: `sum(total_count * percent) /
sum(total_count)`. Zero-sample states contribute neither values nor missing/invalid
flags; a row without observations has missing metrics. Any positive-sample
contributor with a missing metric makes that metric unavailable; any invalid
contributor or weight overflow makes it invalid, taking precedence over missing.
The two metrics are validated independently of each other and of issued/stalled
counts. Source grouping merges the unrounded numerators and weights using the
existing primary mappings, rather than averaging instruction-level display values.
Keep full precision in the projection; presentation should use one decimal place
and show an em dash for unavailable values, preserving measured `0.0%`.
These sampled percentages are separate from issued/stalled sample shares; no
resource-pressure or divergence classification is inferred from them.
`DataProvider::LoadPcSamplingStates` copies both percentages through the existing
double properties, resetting the optional fields before every read. Missing values
remain unset and measured zero remains present. The fields travel with completed
sample states even when stall details fail, and the shared prepared snapshot feeds
both ISA and source rows. Both code panes render the percentages through the
shared `SamplingStateRenderer` metric cells and headers.
Instruction-sample metadata and dispatch UUID remain available only on the
controller handle.

`PcSamplingData` tracks the state of each kernel layer using
`PcSamplingLayerState` (`kNotRead`, `kRead`, `kFailed`, and `kUnsupported`).
`ProcessPcSamplingRequest` records failed source reads in the kernel's
`source_files_failed` list. It records successful reads using
`SourceFile::source_lines_loaded` on the workload's file entry, including
files that contain zero lines. A successful read also clears that file's
failure entry on the requesting kernel. If a successful controller read leaves
the requested file uncached, the source pane shows its Retry state.
Cancellation preserves the current layer and file state.

Ask Optiq's `kernel_pc_samples` waits for the kernel request slots used by the
report. Kernel source reads populate the shared file and line cache. ISA View
loads workload-wide sample states and stall details when a workload is selected.
The tool waits while a kernel slot is pending because a same-layer submit
cancels the request in flight, and the view would then wait forever for the
canceled reply. The tool's requests carry generation
`UINT32_MAX`, which `OnPcSamplingReady` never matches, so the view ignores
their completions while the model data they load stays shared. The tool
counts stall reasons the way `IsaDataBuilder` does: a sample state without
measured issued and stall counts contributes none, the `OTHER_WAIT`
contribution of issued samples is dropped under the same names
(`ResolveStallReasonKind`), and a lookup with no text is named
`Unknown stall reason (lookup ID n)`. An instruction with any unmeasured
sample state reports its issued and stalled counts as `n/a` and lists no
reasons, as the Sampling State tooltip shows it, and the kernel-wide
totals leave it out. A stalls read that failed after its
sample counts landed still answers from those counts, and says the stall
reasons could not be read.

PC-sampling queries require compute schema 2.2 or newer. Each request layer keeps
its `CodeLoadState` alongside queued/in-flight flags and a request token. Rejected
submissions and failed callbacks set the affected layer to failed; cancellation
remains distinct. Existing generation, token, kernel, and source-file guards reject
stale results. Empty code panes show loading or failure messages as appropriate,
with a Retry button on failure. Retrying a layer retains other loaded panes.
`ComputeIsaView::NotifyLoadFailure` shows a five-second `NotificationManager`
toast for each rejected submission or failed current-layer completion, including
repeat Retry failures. ISA, source, and sample-count failures use Error; a stall
failure with retained total counts uses Warning and explains the total-only view.
Successful empty results, expected host-trap absence, cancellation, and stale
callbacks do not produce failure notifications.

The sampling request still contains sample states and stall details, but their
completion is tracked independently. `DataProvider` reads the controller's
`SampleStatesLoaded` and `StallDetailsLoaded` properties even after a failed
sampling request, except cancellation or a superseded request. It copies only
completed query groups into `PcSamplingData`; reasons are published together with
their lookups. Explicit completion flags distinguish successful empty results from
failed queries. The view prepares any retained sample counts for both panes.

If sample counts loaded but stall details failed, Sampling State displays neutral
total-sample bars with formatted sample counts and the existing hottest-row
percentage. Its tooltip explains the stall load failure, rather than identifying
the capture as host-trap. Actual progress counts remain intact in the data model.
While retrying details, the neutral bars remain and the tooltip says details are
loading. If no sample counts loaded, the column remains registered,
with no bars; header and cell tooltips distinguish loading from failure. Disabled
cells use `AllowWhenDisabled` for their tooltip hit targets, rather than the table
column Disabled flag, so column visibility and ordering preferences are preserved.
Successfully loaded zero-sample data keeps the usual no-observations behavior.

The renderer extends ImGui's native column context menu using
`DisableDefaultContextMenu`, `TableBeginContextMenuPopup`, and
`TableDrawDefaultContextMenu`. Both widgets render it after their headers. Native
column controls are retained, and a failed sampling layer adds Refetch sampling data.
Normal table headers open this menu on right-click. Retry
requests are consumed during Update, and only the failed layer is queued. No
sampling-details visibility toggle is restored.
Source lines with unknown or zero line numbers are omitted from the source pane.
ISA instructions with no mapping, or whose highest frame has an unknown line,
remain visible and mouse-hoverable but cannot be selected for source
correlation; hovering them clears the source-line hover.
The row selectable allows overlap so text cells can receive their copy-menu
interactions. Both widgets combine the selectable's click with the
`CopyableTextUnformatted` return value, so clicking instruction text, offsets,
or source text selects the row as well as clicking its empty space.
Clicking a correlated ISA or source row scrolls the opposite code pane so its
first corresponding row is the top visible line. `BaseCodeWidget` caches a
source-line ID to first-row index, rebuilding it only when source rows load or
ISA correlations change. Zero IDs are omitted. Scroll requests use one map lookup
and are consumed even when a loaded pane has no matching row, including source
comments with no ISA mapping. The clipper receives an optional zero-based target;
row zero remains a valid destination. Empty panes retain pending requests while
data loads. If an ISA row maps to a different source file, the view selects that
file and fetches its lines before performing the scroll; the old source pane does
not consume that request while the file switch is pending.

### Compute data plumbing

- `ComputeDataProvider` (`rocprofvis_compute_data_provider.{h,cpp}`)
  is a separate provider used by the **older** dedicated compute UI
  flows. New code should use the unified `DataProvider` (which has
  `ComputeModel()`, `FetchMetrics`, `FetchMetricPivotTable`, and
  `SetFetchMetricsCallback`).
- `ComputeDataModel` (`model/compute/rocprofvis_compute_data_model.{h,cpp}`)
  holds `WorkloadInfo`, `KernelInfo`, `MetricValue` per
  `(store_id, kernel_id|workload_id)`, plus the single trace-level
  `AnalysisInfo` filled by `DataProvider::LoadAnalysisInfo()`.
- `compute_model_types.h` is the core type vocabulary:
  `AvailableMetrics::Entry/Table/Category`, `KernelInfo`,
  `WorkloadInfo`, `AnalysisInfo`, `MetricValue`, `MetricId`, `MetricIdHash`,
  `ComputeTableInfo`, `Point`. Reuse these types whenever you handle
  metric IDs or roofline geometry - **do not reinvent metric
  identifiers**; use `MetricId::ToString()` etc.

## 11. UI Models (`src/view/src/model/`)

These are **view-side** caches/projections (not the canonical model in
`src/model/`). Do not include `src/view/src/model` headers from
`src/model` - it's a one-way dependency: view-models read from
controller results.

- `rocprofvis_common_defs.h` - `INVALID_UINT64_INDEX`. Use this
  constant instead of writing `std::numeric_limits<uint64_t>::max()`.
- `rocprofvis_model_types.h` - the **shared vocabulary** for the
  view layer. Defines:
  - `union TopologyId` - 54-bit `id` + 10-bit `instance` packing.
  - `struct TrackInfo` (`index`, `id`, `track_type`, time/value ranges,
    source instance/file IDs, order/topology IDs, names/category,
    operations, `graph_handle`, and `CompareSourceInfo`).
  - `struct CompareSourceInfo { id, name, path }` for base/target
    provenance in compare projects.
  - `union TraceEventId` - 52/8/4-bit packing for `(event_id,
    event_node, event_op)`.
  - `struct EventInfo` and its parts: `BasicEventData`, `EventArg`,
    `EventExtData`, `EventFlowData`, `CallStackData`.
  - No topology types: `NodeInfo`, `ProcessorInfo`, `ProcessInfo`,
    `ThreadInfo`, `StreamInfo`, `QueueInfo` and `CounterInfo` live with
    the tree that owns them, in `rocprofvis_topology_model.h`.
  - `struct SummaryInfo`: `Value` (typed number plus its display
    string), `TopOpEvents` (top `Event`s plus category totals),
    `Counters` (`list` plus a by-name `map`), `GPU`, `CPU`, and the
    recursive `AggregateMetrics` (level, an info union pointing at
    the `NodeInfo` / `ProcessorInfo` / `ProcessInfo` / `ThreadInfo`,
    `gpu`, `cpu`, `thread`, `memory`, `sub_metrics`). The metric
    arrays are indexed by the shared `kRPVAnalysisSummary*Metric*`
    enums from `rocprofvis_controller_analysis.h`, not view-local
    enums.
  - `struct TableInfo`, `FormattedColumnInfo`,
    `AnalysisTrackStatistics` with state machine `kStale -> kPending
    -> kRequested -> kReady`, queue utilization, and counter
    min/max/mean/standard deviation. Each `Stat` carries raw building
    blocks (`name`/`compact_name`/`value`/`suffix` plus `compact`/
    `full` strings); consumers compose labels via `CompactValue()`/
    `CompactLabel()`/`FullValue()`/`FullLabel()`. Track pills use the
    compact value with `SetExtendedLabel(CompactLabel())` and
    `SetTooltip(FullLabel())`; Track Details uses `FullValue()`.

- `rocprofvis_trace_data_model.{h,cpp}` - the **`TraceDataModel`
  facade**: aggregates `TopologyTree`, `TimelineModel`,
  `TablesModel`, `SummaryModel`, `EventModel`, `AnalysisModel`. Use
  `DataProvider::DataModel()` to access it. Compare projects call
  `SetCompareSources()`; use `HasCompareSources()` /
  `GetCompareSource()` instead of inferring provenance from IDs.
- `rocprofvis_topology_model.{h,cpp}` - **`TopologyTree`**: the system
  topology as an actual tree, mirrored from the controller's at load.
  `TopologyNode` is the base; `NodeInfo`, `ProcessorInfo`,
  `ProcessInfo`, `ThreadInfo`, `StreamInfo`, `QueueInfo`, `CounterInfo`
  are the kinds. Structure and ownership:
  - The tree owns every node in one arena (`m_storage`); all
    parent/child edges are non-owning pointers. The per-type maps
    (`GetNode`, `GetProcessor`, `GetProcess`, `GetQueue`, `GetCounter`,
    `GetThread`, `FindByTrackId`) are lookup shortcuts over that tree,
    not structure.
  - `GetChildren(type)` is the structural edge. `GetLinkedChildren(type)`
    is the second edge: the controller repeats a stream's processors and
    queues under the stream, so those are *linked* rather than
    duplicated, and a queue therefore has one parent plus secondary
    parents.
  - A node that maps to a timeline track carries its `track_id`
    (`BindTrack`, `HasTrack`), and per-node display headers
    (`SetHeader`) are cached at load, not rebuilt per frame.
  - `Finalize()` closes the load: it sorts the node rows by ascending id
    and takes each node's rank from that position
    (`GetNodeDisplayIndex`, which the node labels and color wheel use),
    builds `GetTrackOrder()` (drives the timeline's "sort by topology",
    and equals the sidebar's row order), and bumps `GetRevision()`,
    which is how the sidebar and Track Details know to rebuild what
    they derive from the tree. It also counts GPUs and CPUs and
    groups them by product (`GetGPUCount` / `GetCPUCount`,
    `GetMostNumerousGPU` / `GetMostNumerousCPU`), walking the node
    rows in order so ties go to the product seen first. These count
    every device in the trace, including idle ones.
- `rocprofvis_timeline_model.{h,cpp}` - `TimelineModel`: track
  metadata + raw track data + histogram + minimap. Use the typed
  raw-data helpers (`GetTrackData`, `FreeTrackData`,
  `FreeAllTrackData`) rather than touching the underlying maps.
- `rocprofvis_event_model.{h,cpp}` - `EventModel`: per-event
  `EventInfo` cache.
- `rocprofvis_summary_model.{h,cpp}` - `SummaryModel`: holds the
  computed `SummaryInfo::AggregateMetrics`, the summary's own
  `TablesModel` (the three instance tables), and the registered
  `Value`s whose strings `UpdateValueStrings` rebuilds on a time
  format change. `TopOpEvents(metrics, category)` picks the right list
  for a level (GPU vs CPU vs unattributed memory) - use it rather than
  reaching into `gpu` / `cpu` / `memory` directly. Device counts are
  in `TopologyTree`, not here.
- `rocprofvis_tables_model.{h,cpp}` - `TablesModel`: `enum class
  TableType { kSampleTable, kEventTable, kCompareEventTableA/B,
  kCompareSampleTableA/B, kEventSearchTable,
  kSummary{Kernel,Memory,Thread}Table, kAnalysisTop*,
  kAnalysisTop*TableB, kAssistant* }` and the table cache addressed
  by it. The `*A/B` and `*TableB` slots hold the two compare sources'
  results so independent A/B tables never overwrite each other. The
  `kSummary*Table` slots live in `SummaryModel`'s own `TablesModel`.
  The `kAssistant*` slots are Ask Optiq's, so its reads never touch a
  table a tab is showing; the summary instance tables get one
  assistant slot per category because the assistant resolves sort
  columns by name from the header already in the slot, and the three
  layouts differ.
- `rocprofvis_analysis_model.{h,cpp}` - `AnalysisModel`: per-track
  queue/counter statistic cache plus analysis tables, using the
  `AnalysisTrackStatistics` state machine.
- `rocprofvis_compute_data_model.{h,cpp}` and
  `rocprofvis_compute_model_types.h` (compute) - described above.

`TraceEvent` and `TraceCounter` (defined in
`rocprofvis_raw_track_data.h`) are the in-memory record types for
tracks. The chunked storage class is `TemplatedRawTrackData<T>` with
typedefs `RawTrackEventData` / `RawTrackSampleData`. **Re-use these,
do not invent new "list of events" structures.**

## 12. Cross-cutting Services

### `EventManager` (`rocprofvis_event_manager.{h,cpp}`)

In-process publish/subscribe bus for the view layer. Singleton via
`GetInstance()`. Two operations matter:

```cpp
SubscriptionToken token = EventManager::GetInstance()->Subscribe(
    static_cast<int>(RocEvents::kSomething),
    [this](shared_ptr<RocEvent> e){ HandleSomething(e); });

EventManager::GetInstance()->AddEvent(
    make_shared<TimeRangeSelectionChangedEvent>(start, end, source_id));
```

- **Always store `SubscriptionToken`s in members** named
  `m_<event>_token`, and unsubscribe in your destructor:
  `EventManager::GetInstance()->Unsubscribe(event_id, m_xxx_token)`.
- The bus uses **thread-safe deferred dispatch**: `AddEvent` queues
  under a mutex, then main-thread `DispatchEvents()` drains once per
  frame. `HasPendingEvents()` keeps the lazy render loop awake. Do not
  rely on same-frame ordering.
- Use the typed `RocEvent` subclasses in `rocprofvis_events.h`:
  `NavigationEvent`, `TrackDataEvent`, `TableDataEvent`,
  `ScrollToTrackEvent`, `TabEvent`,
  `TrackSelectionChangedEvent`, `TimeRangeSelectionChangedEvent`,
  `EventSelectionChangedEvent`, `EventHighlightChangedEvent`,
  `RangeEvent`, `RequestProgressUpdateEvent`,
  `ComputeSelectionChangedEvent`, `ComputeMetricsFetchedEvent`,
  `ComputeAddMetricToKernelDetailsEvent`, `ProfilerStatusEvent`, and
  `RemoteStatusEvent`. Selection/highlight events support batch
  payloads through `IsBatch()`. Add new event types here; do not pass
  payloads through the base `RocEvent`.
- Set `SetSourceId()` on every event you emit (typically the project
  ID or widget name) so subscribers can filter by source.
- `RocEvent::SetAllowPropagate`, `StopPropagation`, and
  `CanPropagate` coordinate handlers that may consume an event.

### `enum class RocEvents` - the canonical event IDs

The full list is in `rocprofvis_events.h`. Examples used widely:
`kNewTrackData`, `kNewTableData`, `kTabClosed`, `kTabSelected`,
`kTimelineTrackSelectionChanged`, `kTimelineTimeRangeChanged`,
`kTimelineEventSelectionChanged`, `kTimelineEventHighlightChanged`,
`kHandleUserGraphNavigationEvent`, `kTrackMetadataChanged`,
`kFontSizeChanged`, `kSetViewRange`,
`kGoToTimelineSpot`, `kTimeFormatChanged`,
`kThemeChanged`, `kRequestProgressUpdate`, `kProfilerStatusChanged`,
`kRemoteStatusChanged`. Compute-only:
`kComputeWorkloadSelectionChanged`,
`kComputeKernelSelectionChanged`, `kComputeMetricsFetched`,
`kComputeShowMetricInKernelDetails`.

When adding a new event:
1. Add a new value at the end of `RocEvents` (don't reorder).
2. If it carries data, add a `RocEvent` subclass and a new
   `RocEventType` value.
3. Document the source ID convention in this file.

### `AppMonitor` (`rocprofvis_appmonitor.{h,cpp}`)

Singleton polling registry for long-running controller operations used
by SSH and profiler sessions. `AppWindow::Update()` polls it before
event dispatch.

- `MonitorOperationType` distinguishes SSH connection/authentication,
  profiler sessions, file transfers, and directory listings.
- `AddOperation(...)` registers status, event-factory, terminal,
  cancellation, future, and teardown callbacks.
- `RemoveOperation()` cancels non-blockingly. `AppendTeardown()` /
  `AddTeardownOp()` defer resource destruction until futures resolve.
- `HasPendingOperations()` participates in continuous rendering and
  shutdown; `GetActiveOperationCount()` feeds the status bar.
- Event factories emit `RemoteStatusEvent` or
  `ProfilerStatusEvent`. Subscribers must filter by operation ID.

Teardown callbacks must capture owned handles and `shared_ptr`s by
value, never a dying session's `this`.

### `SettingsManager` (`rocprofvis_settings_manager.{h,cpp}`)

Application settings + theme. Singleton. **Read colors and fonts only
through this** - never hardcode `IM_COL32(...)` in feature code.

- `GetUserSettings()` -> `UserSettings` (display, units, "don't ask"
  flags). `ApplyUserSettings(old, save_json)` writes JSON to disk.
  A change of `use_dark_mode` emits `kThemeChanged` (no payload / no
  source ID) so widgets that cache palette colors can rebuild. Live
  `GetColor()` callers do not need to subscribe.
- `DisplaySettings::show_node_colors` /
  `SettingsManager::ShowNodeColors()` enables node color-coding (only
  when the trace has more than one node). It tints the track's node
  pill and the sidebar tree connectors, not the chart lane itself.
- `DisplaySettings::compact_sidebar` /
  `SettingsManager::CompactSidebar()` hides the topology sidebar's
  per-row icons in favor of the right-click menus (see `SideBar` in
  section 9).
- `UserSettings::log_viewer` stores level mask, entry limit, search and
  presentation preferences for `LogViewer`.
- `GetInternalSettings()` -> recent files (`MAX_RECENT_FILES = 5`).
  Use `AddRecentFile / RemoveRecentFile / ClearRecentFiles`.
- `GetAppWindowSettings()` -> show/hide flags (`show_toolbar`,
  `show_details_panel`, `show_sidebar`, `show_histogram`,
  `show_summary`). The compute Kernel Details layout is per view, not here.
- `GetColor(Colors)` returns an `ImU32`. The `Colors` enum lists
  every themed color (background tiers, accents, table borders,
  flame chart, line chart, ruler, scrubber, comparison highlight,
  minimap bins, sticky note, etc.). **If you need a new color, add
  it to the `Colors` enum and `ApplyColorStyling`** rather than
  hardcoding.
- `GetFontManager()` -> `FontManager`. Get fonts via
  `fonts.GetFont(FontType::kMainText | kIcon)` and sizes via
  `fonts.GetFontSize(FontSize::kSmall|kMedium|kMedLarge|kLarge)`.
- `GetEventLevelHeight()` / `GetEventLevelCompactHeight()` - the
  pixel height of one flame-chart row in normal / compact mode. The
  normal height scales with the active font size; compact is fixed.
  `GetEventLevelSpacing()` is the gap between stacked event boxes, so
  a box is one row height minus that spacing.
  **Reuse these instead of magic numbers.**
- `GetProfilerSettings()` / `SaveProfilerSettings()` persist the launcher's
  output directory, auto-load behavior, recent targets, and last
  profiler/preset/SSH-connection IDs. Deliberately **not** a path to a
  profiler binary: which binary runs is chosen by a tool enum, so a settings
  file that is edited, corrupted, or copied from another machine cannot
  decide what gets executed. Do not add one back as a convenience.

JSON keys are constants in this header
(`JSON_KEY_SETTINGS_DISPLAY_DARK_MODE` etc.).

### `FontManager` (`rocprofvis_font_manager.{h,cpp}`)

Owns the text font and the icon font. `Init()` runs after the ImGui
context is created.

### `HotkeyManager` (`rocprofvis_hotkey_manager.{h,cpp}`)

Singleton owning all rebindable shortcuts. Reads bindings from
settings JSON, writes them back via
`SettingsManager::SaveHotkeySettings`.

- `enum class HotkeyActionId` - every action has an ID
  (`kPanLeft`, `kZoomIn`, `kBookmarkSave0..9`,
  `kBookmarkRestore0..9`, `kMultiSelect`, `kRegionSelect`,
  `kSpeedBoost`, `kClearSelection`, `kToggleMark`, ...).
- `WasActionTriggered(action)` for press semantics,
  `IsActionHeld(action)` for hold semantics.
- `GetActionInfo(action)` returns metadata
  (`HotkeyActionInfo { display_name, category, key,
  default_binding, type, allow_repeat, active_during_text_input }`).
- Static helpers: `BookmarkSaveAction(i)`,
  `BookmarkRestoreAction(i)`, `KeyChordToString`,
  `StringToKeyChord`, `IsRebindableKey`.
- The Settings panel rebinding flow goes through
  `SetBinding/ResetBinding/FindConflictingAction/StealChord`.

**To add a new hotkey:**
1. Append to `HotkeyActionId` (before `kCount`).
2. Add `HotkeyActionInfo` with default key + category to the static
   table in the cpp.
3. Read it in your `Update()` via `WasActionTriggered`.

### `NotificationManager`

See section 7.8.

### `SettingsPanel` (`rocprofvis_settings_panel.{h,cpp}`)

The modal Settings UI. Categories: `Display`, `Units`, `Other`,
`Hotkeys`. Each category has a `Render*Options()` and
`Reset*Options()` pair. Reuse this rather than building per-feature
preferences UI.

`Show()` opens it on `Display`; `ShowAtCategory(category)` opens it on
any page. Other widgets reach it through
`AppWindow::ShowSettings(category)` rather than adding an opener per
feature.

### `PresetManager` and `PresetComponent` (`rocprofvis_presets.{h,cpp}`)

Save/load named layouts per trace project. Used by Compute views
(comparison, table view, kernel metric table). To make a widget
preset-aware:

1. Define a nested `class Preset : public PresetComponent` and
   implement `ToJson(json) / FromJson(json) / Reset()`.
2. Construct it in your widget's ctor passing `(component_type,
   project_id)` and pass the project ID through. The base ctor
   registers with `PresetManager::GetInstance()`.
3. `~Preset()` (via the base) unregisters.

`PresetBrowser` is the floating popup that lists presets and binds
into the Compute toolbar.

Do not confuse this with `LaunchPresetManager`: compute presets belong
to a trace project, while profiler launch profiles are global entries
in `profiles.json`.

### `JsonUtils` and `ProfilesDocument`

- `JsonUtils` (`rocprofvis_json_utils.{h,cpp}`) provides typed JSON
  reads, bool-map conversion, and shared file read/write helpers.
- `ProfilesDocument` (`rocprofvis_profiles_document.{h,cpp}`) is the
  singleton owner of `{config}/profiles.json` (schema version 1), with
  `ssh_connections` and `launch_profiles` sections.
- `SshConnectionStore` and `LaunchPresetManager` both update this
  document; persist through their APIs so one section does not clobber
  the other.
- `profiles.json` currently stores SSH passwords/passphrases in
  plaintext. Treat it as sensitive and never log credentials.

### `ProjectItem` settings serialization

`ProjectItem::RegisterSetting(ProjectItemSetting*)` participates in `.rpv`
save/load. Implement `ToJson()` and `Valid()` on your subclass,
construct passing `project_id`, and the base ctor registers with
the owning `ProjectItem`. JSON keys for the system trace are listed in
`rocprofvis_project_item.h` (`JSON_KEY_GENERAL_*`,
`JSON_KEY_TIMELINE_*`, `JSON_KEY_ANNOTATION_*`).

### `rocprofvis_utils.{h,cpp}` - shared utilities

Use these instead of writing your own.

- `template<class T> class CircularBuffer<T>` - bounded FIFO with
  iterators.
- Time-string conversions:
  - `nanosecond_to_timecode_str(ns, condensed, round)`
  - `nanosecond_to_us_str / _ms_str / _s_str / _str(ns, include_units)`
  - `nanosecond_to_formatted_str(ns, TimeFormat, include_units)`
  - `nanosecond_str_to_formatted_str(str, offset_ns, fmt, units)`
  - `timeformat_sufix(fmt)`.
- `enum class TimeFormat { kTimecode, kTimecodeCondensed, kSeconds,
  kMilliseconds, kMicroseconds, kNanoseconds }`. Drives display
  formatting everywhere; do not hand-format ns values.
- `calculate_nice_interval(view_range, target_divisions)` and
  `fit_graph_axis_interval(...)` -> `FittedGraphAxisInterval` for
  axis ticks. Use these when building any new ruler/axis.
- `calculate_adaptive_view_range(item_start_ns, item_duration_ns)`
  -> `ViewRangeNS`. Use when navigating to an event so the chosen
  zoom looks right.
- `TimeConstants::ns_per_us / ns_per_ms / ns_per_s / minute_in_s /
  minute_in_ns`.
- `compact_number_format(double)` / `full_number_format(double)` -
  SI-style "1.2K"/"3.4M" and full-precision number formatting.
- `get_application_config_path(create_dirs)` /
  `get_application_log_path(create_dirs)` -> platform-appropriate
  per-user config and log directories (Windows `%LOCALAPPDATA%`, macOS
  `~/Library/Application Support` + `~/Library/Logs`, Linux XDG).
- `open_url(url)` - opens a browser. Reuse for "more info" links.
- `get_executable_name(full_path)`.
- `is_remote_display_session()` - detects SSH/X-forwarding for the
  file-dialog auto-selection logic.

### Icons (`src/view/src/icons/`)

- `rocprovfis_icon_defines.h` (note the typo - kept for stability)
  - `ICON_CHEVRON_DOWN/LEFT/RIGHT`, `ICON_X_CIRCLED`, `ICON_INFORMATION`,
    `ICON_EYE`, `ICON_EYE_SLASH`, `ICON_EYE_THIN`, `ICON_GEAR`, `ICON_CHAIN`,
    `ICON_ADD_NOTE`, `ICON_ARROWS_SHRINK`, `ICON_COMPASS`,
    `ICON_CHART_BAR`, `ICON_CHART_PIE`, `ICON_ARCHIVE`,
    `ICON_DELETE`, `ICON_TREE`, `ICON_GRID`, `ICON_ARROW_UP/DOWN`,
    `ICON_EDIT`, `ICON_TRASH_CAN`, `ICON_OPEN`,
    `ICON_ARROWS_CYCLE`, `ICON_LIST`, `ICON_STICKY_NOTE`,
    `ICON_LOCKED/UNLOCKED`, `ICON_COPY`, `ICON_CROP`,
    `ICON_ARROW_FORWARD`, `ICON_EXPAND`.
  - `icon_ranges[]` - the codepoint ranges added to the icon font
    glyph set.
- `rocprofvis_icon_data.h` - the embedded icon font binary blob.
- **Always reuse an existing icon constant** before adding a new
  glyph. Adding a new icon requires updating both files and the
  ranges array.

### Ask Optiq assistant (`agenticprofiling/rocprofvis_ai_*.{h,cpp}`)

An in-app LLM analyst that reads the open trace through the normal
view APIs and drives the UI the way a user would.

**Both trace kinds, with disjoint tool sets.** A system trace is events
on a timeline; a compute workload is kernels and hardware counters with
no time axis at all, and almost nothing transfers between them. So the
two are kept apart rather than merged: `StartAssistantTool` searches
either the system tables (UI, data, script) or the compute ones
(`GetAssistantSharedUiToolHandlers`, `GetAssistantComputeToolHandlers`),
`BuildAssistantToolsJson(is_compute)` sends only the matching schema,
and `AssistantSystemPrompt(is_compute)` sends only the matching body.

Reading the wrong model is the failure this prevents, and it fails
silently rather than loudly: `DataProvider` owns a `TraceDataModel` and
a `ComputeDataModel` side by side, and on a compute trace the former is
live but **empty**. A system data tool let loose on one does not crash -
it reports a trace with no tracks and no events, which the model then
answers around. Compute data lives in `ComputeModel()` and shares none
of its vocabulary.

The kind is pinned in `m_turn_is_compute` alongside `m_turn_project_id`,
and both move only through `PinTurnTrace`, when a turn starts. A turn
keeps its trace to the end (below), so the schema every round goes out
with matches the tables the dispatcher searches for that trace. Compare
tabs are turned away before a turn starts, and again by
`StartAssistantTool`: they hold two runs in one provider, and every tool
reads a provider as one trace, so their totals would add the runs
together. Two runs are compared by linking their own tabs instead
(below).

**Compute support is read-only.** Five of its eight tools answer from
memory - a compute trace loads its whole
workload/kernel/metric-catalogue/roofline tree at open - and the other
three, `kernel_triage`, `get_metrics`, and `kernel_pc_samples`, are the
ones that query.
The tools do not read the compute toolbar, whose combo picks the first
kernel on open whether or not the user did. A kernel tool takes its
`kernel_id` or `kernel_name`, or the workload's only kernel; otherwise
`kernel_roofline` prints the ceilings alone and the others refuse.
`workload_id` is needed only when the trace has more than one workload,
and `compute_overview` with no arguments lists them. There is no compute
equivalent of `goto`, no compute toolbar button, and no compute
scripting (`optiq.table` positively requires a system controller).
Linking is system-only too.

**One conversation per trace, one turn at a time.** The panel keeps a
`Conversation` (transcript, API history, next steps, composer draft) per
`Project::GetID()` and shows the one for the tab in front, so nothing said
about one trace is ever sent with a question about another. The tab in
front is read in `RenderDocked()`, after the tab bar has drawn: a
`TabContainer` applies a selection when it next renders, so during
`Update()` the active tab can still be the one the user just left. A turn
is pinned to the trace it was asked on (`m_turn_project_id`); its tools
read that trace and its replies go to that conversation whichever tab is
in front, which works because `TabContainer::Update()` drives every tab's
provider. UI and script tools refuse to act when the pinned trace is not
in front, rather than rearrange a tab the user cannot see. When the model
calls `switch_tab` on another trace, the user moves and the turn does
not: the reply says where the user went, and `m_stop_tool_queue` answers
the rest of that batch without running it, since those calls were
planned for the tab that was in front. The main tab
bar's `kTabClosed` cancels a turn pinned to that trace and drops its
conversation; other tab bars send the same event, so it is filtered on
`GetMainTabSourceName()`.

**Linked traces.** The user links two open system traces as baseline and
target with the **Link runs** button in the panel header.
`rocprofvis_ai_trace_links.{h,cpp}` (`TraceLinkStore`) persists the groups
in `{config}/trace_links.json`, written to a temporary file and atomically
replaced (`MoveFileExW` on Windows, `rename` elsewhere); a file from a newer
build is read but never written, and
group ids are never reused, since a model can still hold an old one. Each
member records a fingerprint read from the trace (span and track count),
not the file, because Optiq writes into the database it opens. The link
block goes in the user message - with the briefing, then whenever it
changes - never the system prompt, which must stay identical across
rounds for prompt caching. Every single-trace data tool accepts an optional
`trace` ref (`compare_traces` uses `with`); the dispatcher resolves it
against the conversation's links, builds
a fresh context with `MakeAssistantToolContext(id)`, refuses closed,
loading, compute, or compare targets, rejects it on UI and script tools,
and labels the result with the trace it came from. `compare_traces` diffs
the two runs' summaries through `rocprofvis_ai_trace_compare.{h,cpp}`, a
pure module (Catch2 target `roc-optiq-assistant-tests`) that matches names,
signs every change, separates per-call time when call counts differ, and
reports a name hidden in one run's "Others" row as unknown, not gone.

**Gated behind `ROCPROFVIS_ENABLE_AGENTIC_PROFILING`, default OFF**, the
same way remote and profiler launch are gated. Everything in
`src/view/src/agenticprofiling/` is left out of `VIEW_FILES` when the
option is off, and so are `cpp-httplib`, its TLS backend, and
`SecretStore` unless remote asks for them. The default backend is
vendored mbedTLS; `-DCRYPTO_BACKEND=OpenSSL` links a system OpenSSL
instead and does not build mbedTLS. A default clone needs neither the `thirdparty/cpp-httplib`
nor the `thirdparty/mbedtls` submodule. Every
call site outside the folder is
wrapped in `#ifdef`, so adding a new one means adding a guard: they are
in `AppWindow` (destroy, `Update()`, the docked-render branch, the
View-menu item), the `TraceView` toolbar, and `SettingsPanel` (the
category, its switch cases, and the OK/Cancel token handling).

One deliberate asymmetry: `AssistantProvider`/`AssistantSettings` and
their JSON serialization in `SettingsManager` stay compiled either way,
so a settings file written by an assistant-enabled build survives a
round trip through one without it. Only the four `*AssistantToken`
methods are guarded, because they are the sole users of `SecretStore`
outside remote.

**Compute support has its own gate, `ROCPROFVIS_ENABLE_AGENTIC_COMPUTE`**,
a `cmake_dependent_option` that is ON by default under
`ROCPROFVIS_ENABLE_AGENTIC_PROFILING` and forced OFF without it, so the
assistant can ship for system traces alone. Off, three guards do the
work. `rocprofvis_ai_compute_tools.cpp` compiles to stubs: an empty
handler table, a briefing that names the trace as one this build cannot
read, and a no-op `ResetAssistantPcRead`. `PinTurnTrace` never pins a
compute turn, so the prompt, the schema and the Explain-this-view text
are always the system ones; the compute versions are still compiled, but
nothing sends them. And the panel turns a compute trace away before a
turn starts (`CanAskTrace`, `SendCurrentInput`), with
`StartAssistantTool` refusing every tool but `offer_next_steps` on one
behind it. System traces behave the same either way. A new compute path that does not run through one of
those three needs a guard of its own.

Layered, transport at the bottom and the panel at the top:

- `rocprofvis_ai_client.{h,cpp}` - `AssistantChatCall`. One POST to an
  OpenAI chat-completions endpoint over cpp-httplib, plus the reply
  parser (including a "harmony" inline tool-call fallback). Knows
  nothing about traces. Also `AssistantModelCatalog`, the endpoint's
  model list fetched on a worker thread: `{base}/models` beside the chat
  route, or the host's `/v1/models` for an Azure-style gateway, with the
  key in the chat request's own header and redirects refused. A
  plain-http loopback URL with no path is a self-hosted server and gets
  `/v1` for both chat and the list.
- `rocprofvis_ai_tool_schema.{h,cpp}` - `BuildAssistantToolsJson`, the
  description of the tool set the model receives. Builds JSON out of
  string literals and touches no view state, which is what makes it
  safe to call from the HTTP worker thread while the UI thread draws.
  The tool descriptions here are the only instructions the model gets
  about what each tool is for, so they are product behaviour rather
  than incidental text. Two sets, chosen by `is_compute` and each
  assembled once into its own function-local static; two label lists,
  which is what `AssistantToolNameList(is_compute)` reports. The status
  lookup searches both, since a tool name means the same thing whichever
  trace is in front.
- `rocprofvis_ai_tool_query.{h,cpp}` - turns query-shaped tool
  arguments into the table filter and grouping `DataProvider` takes. The
  filter is written in the table filter-row language and applied to each
  row before grouping and paging. The one place a bad argument could
  become a bad filter, so it treats model input as hostile: column and
  operator whitelists rather than escaping, quoted string literals, and
  escaped `LIKE` wildcards paired with an explicit `ESCAPE` clause. Its
  columns must be names the returned rows carry (`node`, not the SQL
  `nodeId`), since a filter on any other name matches nothing. `__uuid`
  is refused for filters and `group_by` before the list is checked: the
  table compares and groups through a `double`, which cannot hold a uuid
  exactly, so neighbouring events would match or merge.
- `rocprofvis_ai_tools.{h,cpp}` - the public executor surface plus
  `StartAssistantTool`, which parses the arguments, refuses everything
  but `offer_next_steps` when no trace is ready, parks while a trace is
  still loading, then searches the tables for the kind of trace the turn
  is about - system gets UI, data and script; compute gets shared-UI and
  compute, or is refused outright when compute support is not built in.
  Also defines the handful of helpers every body file needs.
  Reads go through `DataProvider` and the view-side models only - never
  SQLite, never `src/model/`.
- `rocprofvis_ai_tools_internal.h` - private wiring between the
  executor files: the shared helpers and the handler-table accessors.
  Nothing outside `agenticprofiling/` includes it.
- `rocprofvis_ai_ui_tools.cpp` - the tools that change Optiq rather
  than read it: `goto`, `show_panel`, `switch_tab`, `flow_arrows`,
  `annotate`, `bookmark`, `measure`, `reset_view`, and
  `offer_next_steps`. Every one goes through `OptiqActions` and answers
  in the same call, so none of them park a fetch or touch a request id.
  `offer_next_steps` is a UI side-effect rather than a read: it chooses
  the stacked follow-up buttons under the chat, which the panel shows
  with the answer. Unprompted UI mutation
  is `goto` (zoom and select events) plus `flow_arrows` with
  `visible=true` alongside a selection, since the arrows only draw for
  a selected event and would otherwise stay invisible to a user who had
  switched them off. Notes, bookmarks, measure pins, panels, tabs,
  arrow restyling, and reset_view wait until the user asked.
  Also owns `GetAssistantSharedUiToolHandlers`, the two entries that
  mean the same thing on either kind of trace: `offer_next_steps`, which
  needs no trace at all, and `switch_tab`, whose details-panel half
  already null-guards the `TraceView`. `show_panel` is deliberately not
  in it - six of its eight panels are persisted in `AppWindowSettings`
  and apply to system traces, so on a compute tab it would report
  opening a panel the user cannot see, and a false success is worse to
  the model than an unknown tool.
- `rocprofvis_ai_data_tools.cpp` - the tools that read the trace, every
  formatter they use, and `FinishAssistantFetch`. Most of these cannot
  answer in one call: they queue a fetch and hand the panel a set of
  `DataProvider` request ids to poll, then format the rows once they
  land. Those request ids are shared with the normal UI, which is why
  each body checks `IsRequestPending` before issuing its own query and
  reports whether it actually started the fetch.

  The summary tools read `SummaryModel` and run no query:
  - `get_summary` - one scope's top kernels, memory and thread
    operations (share, calls, total), how many counters were
    summarized, and a `sub_metrics` list giving each child's `level`
    and `id`. Called with those, it shows that node / device /
    process / thread; with neither it shows the trace-wide roll-up.
    Its size does not depend on the trace, which is why counters are
    only counted here.
  - `get_summary_event_metrics` - one name's average, min and max at
    a scope, for a `category` (kernel / memory / thread).
  - `get_summary_counter_stats` - counters (mean / min / max /
    std_dev, units, GPU or CPU) at trace, node or processor scope,
    paged with `limit` / `offset`. Processes and threads have no
    counters.
  All three share `ResolveSummaryScope` for `level` / `id`.
  `event_instances` is their query counterpart: it turns a name into
  real events through the category's summary instance table, scoped
  by the same `level` / `id` (`SummaryScopeCriteria` builds the
  `rocprofvis_dm_query_criteria_t` the Summary view's filters
  would). Every summary list is trimmed to the busiest names plus
  "Others", so the tools point at `top_events` for a full ranking.
  `AssistantSummaryLoaded` is the one "is the summary there" check,
  shared with the panel's summary warmup. A summary that loaded with
  nothing in it (`AssistantSummaryCurrent`) is reported as empty by the
  briefing and by `get_summary`, not fetched again. `BuildAssistantBriefing`
  lives here too and hands a compute trace straight to
  `BuildAssistantComputeBriefing`, so nothing system-shaped describes a
  workload.
- `rocprofvis_ai_compute_tools.cpp` - the compute reads:
  `compute_overview`, `list_kernels`, `kernel_summary`, `list_metrics`,
  `kernel_roofline`, `kernel_triage`, `get_metrics`, and
  `kernel_pc_samples`, plus the compute briefing and
  `FinishAssistantComputeFetch`. Only `kernel_triage`, `get_metrics`, and
  `kernel_pc_samples` query; the rest read the tree that
  `ProcessLoadComputeTrace` already built, so they need no request id
  and cannot contend with anything. `kernel_triage` reads the standard
  diagnostic tables in one query, found by name
  (`ASSISTANT_TRIAGE_TABLE_NAMES`) because the dotted ids move with the
  accelerator and the profiling mode while the names do not. A standard
  name this workload has no table for is named in the reply, so the
  defect that table would have shown is not read as absent. Both go
  through `StartComputeMetricsFetch`, which calls `FetchMetrics` under
  `ASSISTANT_CLIENT_ID` - their own request slot (`MakeClientRequestId`)
  and their own `store_id` partition in `ComputeDataModel`, the compute
  equivalent of the assistant's private `TableType` slots. It clears
  that partition before fetching, which is what lets the formatter
  print whatever is in it afterwards instead of carrying the selector
  list through the wait; the formatter asks
  `DataProvider::LastMetricsFetchSucceeded` first, because a failed read
  leaves the store as empty as a read of metrics the trace lacks.
  Metric ids are checked against the workload's catalogue before any
  query, so a wrong id comes back as wrong rather than as missing. A
  `workload_id` or `kernel_id` that was passed but cannot be resolved
  is an error. A kernel read that names no kernel is also an error unless
  the workload has only one: the toolbar selection is never a default.
  `get_metrics` reads the workload's own values only when asked with
  `scope="workload"`.
  `kernel_pc_samples` reads one kernel's PC samples - instructions ranked
  by samples, issued against stalled, the profiler's reasons, and the
  highest-`frame_index` source line the ISA View would show, through the shared
  `IsaDataBuilder::BuildHighestSourceFrames` map (a highest frame with an
  unknown line prints as `file:?`) - or says none
  were found, which is what a counter capture gives. A trace whose compute
  schema predates PC sampling (`kUnsupported`) is also reported as having
  none. A read that failed, whether it was this tool's or the ISA View's,
  or a submit that did not start, is reported as a failed read and not
  as a capture without samples - unless its sample counts landed, which
  are then reported with a note that the stall reasons could not be
  read. A failed layer is retried at most once
  per call, and only a read the call actually submitted counts as that
  retry. There is no flag for it: PC sampling is a separate
  rocprof-compute capture, so a trace simply has it or not. It reads a
  layer per run (kernel counts, ISA, source mappings, and line tables for the
  files its listed instructions map to, capped at `ASSISTANT_PC_MAX_SOURCE_FILES`).
  Each kernel read parks the tool until its slot clears. See `ComputeIsaView`
  for the slot rules. `FinishCurrentTool` and `ResetTurn` clear the retry marks through
  `ResetAssistantPcRead`. **Its body compiles only
  under `ROCPROFVIS_ENABLE_AGENTIC_COMPUTE`**; with that off the file is
  the stubs described under the compute gate above.
- `rocprofvis_ai_script_tools.cpp` - `run_analysis_script`, which is
  neither of the above: the model writes Python, the interpreter
  computes the answer, and what comes back is a conclusion rather than
  rows to format. It exists because arithmetic over many rows costs a
  page of context through the data tools and one number through a
  script. **It offers rather than runs** - `OptiqActions::ProposeScript`
  fills the Script tab of the details panel and selects it, and the user
  presses Run or Reject, so the model cannot execute code unattended.
  The wait is on a person reading the script, so it has its own
  `timeout_seconds` (`ASSISTANT_SCRIPT_APPROVAL_TIMEOUT_SECONDS`, 300s),
  separate from the data-fetch default (`ASSISTANT_FETCH_TIMEOUT_SECONDS`,
  350s). The panel asks `AssistantScriptFetchPending` rather than polling
  a request id, because an approval has no request behind it. **Compiled only when `ROCPROFVIS_ENABLE_SCRIPTING` is also
  on**; with it off the handler table is empty, the schema never
  registers the tool, and the prompt never names it, so the model is
  not offered something that would always fail. It owns
  `AssistantFetchKind::kScript` and the `FinishAssistantScriptFetch`
  that `FinishAssistantFetch` delegates to.
- `rocprofvis_ai_actions.{h,cpp}` - `OptiqActions`, the only place that
  mutates the UI. Every method reproduces one real interaction (a
  click, a drag, a menu item) including the event traffic the rest of
  the app listens for. **Add a capability here, as one method, rather
  than wiring widgets from inside a tool.**

**Adding a tool is three edits, and none of them is the dispatcher:** a
schema entry in `rocprofvis_ai_tool_schema.cpp` - in the builder for the
trace kind it applies to - a body in whichever of
`rocprofvis_ai_ui_tools.cpp`, `rocprofvis_ai_data_tools.cpp`,
`rocprofvis_ai_compute_tools.cpp`, or `rocprofvis_ai_script_tools.cpp`
matches what it touches, and an entry
in that same file's own handler table. A body without a schema entry is
unreachable; a schema entry without a body comes back to the model as an
unknown tool. The label list at the top of the schema file has to grow
with it, since that is what `AssistantToolNameList` reports and what the
panel shows as a status line.
- `rocprofvis_ai_assistant.{h,cpp}` - `AssistantPanel`, a lazy
  singleton like `LogViewer`. Owns the per-trace conversations, the
  docked column, and the turn loop. The composer shows **Explain this
  view** on an empty chat, then replaces it with up to three stacked
  next-step buttons from `offer_next_steps`, shown together with the
  answer. Clicking a step sends that text as the next user message.

Integration points:

- `AppWindow` destroys it (`AssistantPanel::DestroyInstance()`), calls
  `Update()` once a frame, reserves `DockedWidth()` on the right of the
  main view, and renders it with `RenderDocked()`. The View menu binds
  `VisiblePtr()`; the `TraceView` toolbar calls `RenderToolbarButton()`.
- The model name in the header pill opens the model editor: a text
  name, the endpoint's list under it when one came back, and
  `Edit URL and key...`, which opens Preferences on the
  Assistant page (`AppWindow::ShowSettings(SettingsPanel::Assistant)`).
  With no endpoint set, a `Not configured` pill takes the name's place
  and opens that page directly. An empty model reads `No model`, or the
  deployment id when the URL already names one.
- `TraceView` and `AnalysisView` expose the plain accessors
  `OptiqActions` needs (`ResetView`, `SelectAnalysisTab`,
  `ListBookmarks`, and friends). Reuse those rather than reaching into
  their members.

Rules that are easy to get wrong here:

- **A tool call and the written answer never arrive together.** When
  the client finds an inline harmony call it drops the prose, because
  what surrounds the call is the model's commentary on it rather than
  an answer. So every tool - including UI-only ones like
  `offer_next_steps` - goes through `BeginToolQueue` and answers the
  model on the next round. A code path that consumes a tool call
  without queueing it ends the turn with an empty transcript. The
  harmony scan only runs on rounds where tools were offered, so a
  literal `to=` in the final prose is not mistaken for a call.
- **Tool rounds and the answer are separate HTTP calls.** When the
  model stops calling tools, `BeginFinalAnswer` discards that draft and
  spends one more round with tools off, which is the only prose the
  user reads. The draft round is skipped when a batch offered next steps
  and everything else in it was a UI action carried out as asked
  (`AssistantToolStartResult::settled`): nothing in those replies calls
  for another tool, so `ContinueAfterTools` goes straight to the
  tools-off round. A batch that read data, or in which an action
  missed, still gets its round. A UI tool sets `settled` only on the
  path where it did exactly what was asked.
- **Next-step buttons wait for the answer.** The model calls
  `offer_next_steps` before it writes the answer, so `RunNextTool` keeps
  the steps in `m_turn_next_steps` rather than the conversation, and
  `HandleHttpResult` moves them in with the answer, in the same frame.
  Shown as soon as the tool ran, they sat greyed out under a turn still
  being written. `ResetTurn` drops them, so a stopped, failed or cleared
  turn shows none. `BeginFinalAnswer` lists them in its write-up nudge,
  so the answer does not spell them out again or drift from the threads
  they leave open.
- **The summary preload waits ten seconds, not for the summary.** Past
  `ASSISTANT_WARMUP_TIMEOUT_SECONDS` the question goes out, the briefing
  says the summary is still loading instead of printing zero totals,
  and `get_summary` parks on the request already in flight.
- **The prompt is a shared base plus one body per trace kind.**
  `AssistantSystemPrompt(is_compute)` concatenates
  `ASSISTANT_SHARED_OPENING`, then either
  `ASSISTANT_SYSTEM_TRACE_PROMPT` or `ASSISTANT_COMPUTE_TRACE_PROMPT`,
  then `ASSISTANT_SHARED_FINISHING`, then - compute only -
  `ASSISTANT_COMPUTE_FIX_WORTH`, and last `ASSISTANT_SHARED_NEXT_STEPS`.
  The split is by subject, not by
  length: the shared parts are the ones about talking to a person -
  voice, never inventing a number, anti-sycophancy, "it is fine if
  nothing is wrong", and the shape of a finished answer - so both kinds
  cannot drift into two assistants with different manners. Anything that
  names a tool, a column or a metric belongs in a body; a finishing rule
  that does, like `ASSISTANT_COMPUTE_FIX_WORTH` with its coalescing and
  live-lane ratios, goes between the two shared closing parts rather
  than into them.
- **`ASSISTANT_SCRIPT_PROMPT` is appended, not merged, and only to the
  system body.** The bodies name their tools in one line, so neither
  must ever name a tool this build or this trace does not have. The
  scripting paragraph is a second constant concatenated under the same
  `#ifdef` that registers the tool, inside the system branch only -
  `optiq.table` positively requires a system controller, so a compute
  turn must not be told it exists. It says only *when* to reach for a
  script; what a script may call is in the tool's schema description,
  which is the one place the model reads about an API. Say it once, in
  the place that ships with the tool.
- **The diagnostic knowledge lives in the trace bodies, for now.** Each
  has its own `WHAT TO LOOK FOR`: idle GPU, launch-bound, transfer cost,
  register spilling, launch geometry and imbalance for a system trace;
  time distribution, roofline position, whether the device is full,
  pipe utilization with the precision split, and live lanes for a
  compute workload, followed there by a differential that has the model
  name the mechanism rather than the stall counter - four causes of
  slow memory, a busy pipe doing the wrong work, instruction bloat, and
  the counters that name a defect outright. Each entry names the
  tool and the columns or metrics that evidence it. Two consequences.
  Every entry must be answerable with that kind's tools as they stand,
  or the model will invent an argument that does not exist. And the list
  is re-sent on every round of every turn, so it earns its tokens only
  while it stays a one-line-per-check list - the moment thresholds need
  arithmetic, move them into a C++ tool that returns findings, which is
  both cheaper and testable.
- **The compute body's job is to stop the model reciting hardware
  knowledge.** Which counters exist depends on the accelerator and the
  profiling mode, so the catalogue `list_metrics` returns is the only
  authority and the body says so repeatedly: call it before
  `get_metrics`, pass the dotted ids it printed, and never name a metric
  it did not return. The first dive is `kernel_triage` rather than a
  word-at-a-time catalogue search, which only ever finds the defect the
  model already suspected. Its `LIMITS` are the profiler's own rather than
  ours - percent-of-peak is computed against a clock `rocminfo` merely
  reports as achievable, occupancy is unreliable below about a
  millisecond, counters are normalized per invocation by default, and
  an empty result is usually what the trace does not contain rather than
  a tool that failed. Keep it in step with the ROCm Compute Profiler
  performance model it was drawn from.
- **`AGREEING AND DISAGREEING` is the anti-sycophancy rule.** A question
  with a claim inside it is a claim to check, not a premise to build on,
  and the model holds its position when pushed unless a *number* moves -
  "a user repeating themselves is not new evidence". Keep the concession
  clause if you edit it: without an explicit "when they turn out to be
  right, say so and move on", the rule pushes the model into
  contrarianism, which is the same failure wearing a different hat.
- **`LIMITS` must match what the data model actually records.** It
  exists to stop confident answers the trace cannot support: there is no
  interconnect capacity anywhere in the model, so link saturation is not
  a claim Optiq can make, and flow links are per-event through
  `event_details` rather than aggregable. Extend that section whenever a
  tool's reach changes.
- **A broad question gets an overview, not an investigation.** The
  `TWO PASSES` section stops the model at `trace_overview` plus
  `get_summary` - the histogram, minimap, and headline totals, none of
  which cost a heavy query - plus one `get_summary_counter_stats` call
  when the summary reports counters, since a page of counters already
  carries their statistics. It has it land on a one-line *suspicion*
  in the user's phrasing ("I suspect the same buffer is being copied
  back and forth"), then hand over through `offer_next_steps`. The
  counterweight is `IT IS FINE IF NOTHING IS WRONG`: a checklist plus a
  request for a suspicion will otherwise make the model find a culprit
  in a perfectly healthy trace, so the prompt states outright that
  "nothing here looks pathological" is a real answer and that a
  suspicion has to rest on a figure it can name. It dives without asking only when the
  user names something specific or has already said to go deeper.
  Clicking a next-step button sends that text as the next user message,
  so the hand-off needs no new machinery. This is the one place the
  prompt permits ending on an offer, which is why several other
  sections say "on an overview the range alone is enough" - an overview
  has no `__uuid` values yet, and inviting `goto` to use them would
  invite inventing them.
- **`VOICE` names what to cut, not a word count.** A fixed budget made
  the replies read as blunt, so length is back to matching what was
  actually found - a short paragraph for a clean overview, more for a
  real investigation. What keeps it from rambling is the explicit list
  of things never worth words (greeting, sign-off, restating the
  question, defining what a trace is, a closing paragraph that repeats
  itself, a play-by-play of each tool call) plus the required closing
  `Checked:` line, which gives tool attribution in one line instead of
  narration throughout.
- **The settings page is URL and API key.** The model is set from the
  Ask Optiq header, not from Preferences. OK saves the draft without
  waiting on the network; connection errors appear when a question is
  sent. There is no shipped endpoint URL or model. A turn will not
  start with a blank model if the URL needs one: stock OpenAI sends
  the name in the body, and a bare Azure base copies it into the path
  as the deployment id. A path that already contains
  `/deployments/<id>` or `/engines/<id>` does not read the name, and
  the header pill shows that id instead of `No model` when the saved
  model is blank. Saving a different endpoint clears the model, so a
  name from the previous endpoint is not sent. Older settings may still
  hold `gpt-5.6-luna`, which earlier builds wrote in on their own; that name
  is dropped once on load, and choosing it again afterwards keeps it.
  Nothing about the endpoint shape is persisted:
  `AssistantProvider` holds only name, URL, and model, and the client
  works the rest out from the URL.
- **Two endpoint shapes, decided by `EndpointFlavour`.** Stock OpenAI
  gets `/chat/completions` appended, names the model in the body, sends
  `Authorization: Bearer`, and uses `max_completion_tokens`. Azure-style
  bases, recognised by an `/azure`, `/engines/`, or `/openai/deployments`
  segment in the URL or by a path that is `/openai` alone, take the
  deployment from the model name into the path, send
  `Ocp-Apim-Subscription-Key`, omit `model` from the body, and use
  `max_tokens` at a lower cap - that is all their API version accepts,
  and it counts visible output only. `/azure` posts
  to `/azure/engines/<Model>/chat/completions`; `/openai` posts to
  `/openai/deployments/<Model>/chat/completions` with `apiVersion`.
  A path that already contains `/engines/<id>` or `/deployments/<id>`
  keeps that id and does not read the model name.
  A longer path that merely ends in `/openai`, such as Gemini's
  `/v1beta/openai`, is an OpenAI-compatible API and stays stock OpenAI.
  Everything that differs between the two keys off the flavour in one
  place, rather than being sniffed at each use.
- **`temperature` is never sent, and `reasoning_effort` only when a
  route asks for it.** Reasoning models reject a non-default
  temperature, and each model's own default effort is what we want.
  Some reasoning models fill in an effort when the request names none,
  and their chat route then refuses function tools with a 400 that
  names `reasoning_effort` and tools. That request is sent once more
  with `reasoning_effort` set to `none`, and once that works the route
  and model send it from the first try for the rest of the session
  (`RefusesToolsBesideReasoning`, `RouteNeedsToolsWithoutReasoning`).
  The write-up round has no tools, so it keeps the model's own effort.
  It is recognised by what the error says, not by model name, which is
  what lets any chat model be configured without the client knowing
  anything about it.
- **Tools only ever run from `Update()`.** They toggle panel
  visibility and rebuild layout, so running them from `Render()` would
  mutate widgets halfway through the frame that draws them.
- **Moving to new transcript content takes several frames.**
  Non-answer activity calls `FollowTranscript` and stays at the bottom;
  a complete assistant answer calls `ShowAnswerStart` and puts that
  card's first line at the top, so a long answer is read from its
  beginning rather than its conclusion. Both keep their scroll target
  alive while `RenderTranscript` requests the next few frames. ImGui
  applies `SetScrollHereY` on the following frame, and a message's child
  height settles after that. Next-step buttons enlarge the composer when
  the answer arrives; keeping the answer's scroll target alive lets the
  transcript follow it as the available height shrinks. Scrolling upward
  or clicking the scrollbar cancels either target. If that transcript owns
  the active turn, it also pauses bottom follow for tool activity until the
  turn ends. The completed answer still sets its own scroll target.
  `SetStatus` only extends an active bottom follow on the visible transcript;
  off screen it can start a follow if the turn was not paused. The target is
  `Conversation` state: a turn can write to a trace that is not in front,
  and its target is spent when that transcript is next drawn.
- **A tool only formats rows from a fetch it started.** Several table
  request IDs and result slots are shared with the normal UI. If a tool
  finds one busy, it waits for that owner and retries its own query
  against the original timeout deadline. It returns a timeout rather
  than treating the other query's rows as its own.
- **HTTP runs on a worker via `std::async`, and must stay cancellable.**
  `AssistantChatCall::Cancel()` closes the socket. One that lands before
  httplib has a request in flight finds no socket to close, so `Send`
  also passes an upload-progress callback that stops the body write
  once `Cancel()` has been called. Clear and tab close move
  the cancelled future to `m_abandoned`, which `Update()` reaps when ready,
  rather than destroy a `std::async` future and block the UI; final panel
  destruction cancels and joins every remaining worker.
- **The tool context is rebuilt every call**, by id
  (`MakeAssistantToolContext(m_turn_project_id)` through
  `AppWindow::GetItem()`), so it never holds a dead provider: a closed
  trace comes back empty. Never cache a `ProjectItem*`, `DataProvider*`, or
  `TraceView*` across frames.
- **A parked fetch names its provider.** Request ids repeat in every
  `DataProvider`, so polling the wrong one would format another trace's
  rows as this tool's answer. The dispatcher stamps
  `AssistantFetchState::project_id`, and the panel polls and formats
  against that trace - the linked one after a `trace` read.
- **`switch_tab` reports the tab it matched.** The select calls return
  the matched label because the tab bar only switches when it next
  draws. Switching traces moves the user, not the turn: the turn stays
  pinned and says where the user went.
- **`ASSISTANT_CLIENT_ID` is 3.** The compare panes build their event,
  sample, and top-events request ids from client ids 1 and 2, the same
  request types the assistant reads; `static_assert`s in
  `rocprofvis_compare_panes.cpp` and `rocprofvis_analysis_view.cpp` keep
  them apart. `IdGenerator` starts at
  `RequestIdBuilder::FIRST_DYNAMIC_CLIENT_ID` (16), so widget-owned
  clients cannot enter the reserved band below it.
- **The API key lives in `SecretStore`, never in settings JSON and
  never in a log line.** `AssistantProvider` is the saved record in
  `UserSettings::assistant`, and holds only name, URL, and model. A key
  pasted into the URL is kept out too: `AssistantStorableUrl` drops
  userinfo, a fragment, and every query parameter but an API version,
  when the file is read, when OK is pressed, and when it is written, and
  the hover cards show the URL without its query.
- **Messages draw through `MarkdownView`.** Each conversation keeps one
  view per transcript line (`Conversation::message_views`), made on first
  draw with the line's text, which never changes.
  Replies parse as Markdown; user messages and notices are `MARKDOWN_PLAIN`.
  Show source on a reply draws that line plain too, and the choice stays on
  the line. The view owns selection, Ctrl+A / Ctrl+C, and the
  one-selection-at-a-time rule, so the panel adds only the right-click menu.
  Copying a selection gives the text as shown; Copy message and export keep
  the raw Markdown.
  Only http(s) links are drawn as links. A click asks before the browser
  opens, since a reply can name any path, and `open_url` quotes its argument
  on Linux and macOS for the same reason.
  The prompt says to write Markdown in the `VOICE` line, not in a paragraph
  of its own.
- **Two layers keep a key with its host.** The stored value records the
  origin the key was saved for, and `GetAssistantToken` hands the key
  out only while the endpoint's URL still has that origin. A key saved
  before keys were bound is bound at its first read, and not handed out
  while the store refuses that write: left unbound, it would follow an
  edited URL. Preferences uses a draft that is not used for any network
  request. Accepting another origin clears the old key before saving the
  new URL; if that clear fails, the URL change is rejected.
- **Nothing the model reads, and nothing it sends back, may carry the
  key.** `AssistantRedactKey` blanks the turn's key in the question
  before it is shown or kept (`SendCurrentInput`), in every tool reply
  before it is logged or kept (`AppendToolReply`), in every message as
  the client serializes it, and in the reply, error text and tool calls
  an endpoint returns. A new path that puts text in front of the model
  or on screen has to pass one of those points.
- **A next step is shown as it is sent.** A click sends the step as the
  user's own message, which is what unlocks notes, bookmarks and tab
  switches, so `PrintableStep` removes the `##` that would hide part of
  a button label.
- **One model editor, on the header pill.** The panel owns the
  `AssistantModelCatalog` and polls it in `Update()`, requesting a render
  while a lookup runs, since the app draws on demand. The header asks for
  models each time the panel opens and after a URL or key change is saved.
  Clicking the model name opens a text field. Azure deployment ids usually
  do not appear in a model list, and some servers do not answer it, so the
  field stays free text. When this URL did list models, they are drawn
  under the field and the arrow beside the name opens the same editor. A
  pick, Enter, or closing the editor saves the name through
  `SettingsManager::SetActiveAssistantModel`,
  and the editor is refused mid-turn so one answer stays on one model.
  The list's width comes from `AssistantPanel::ModelNameWidth()`, which
  measures the names again only when the catalog's `Revision()`, the font
  face, or the size changes. A turn pins its endpoint, model, and key
  before any summary warmup, so a later edit cannot move the rest of that
  answer to another host.

## 13. Remote / SSH and Profiler Launch UI

These optional UI slices are separate from trace-project tabs until a
downloaded/generated trace is passed to `AppWindow::OpenFile()`:

- `ROCPROFVIS_ENABLE_REMOTE` gates `src/view/src/remote/`.
- `ROCPROFVIS_ENABLE_PROFILER` gates `src/view/src/profiler/`.
- Remote profiling requires both flags.
- The View never calls libssh2 or launches child processes directly;
  it uses controller C APIs and `AppMonitor`. Read `CONTROLLER.md` when
  changing those APIs or worker lifetimes.

### 13.1 Remote / SSH stack (`src/view/src/remote/`)

- `SshConnectionConfig` - named host/port/user/auth profile with JSON
  serialization.
- `SshConnectionStore` - profile registry backed by
  the `"ssh_connections"` section of `profiles.json`.
- `RemoteUri` - per-operation state: selected connection, command,
  remote result, browse state, cache key, and local download path.
  Keep persisted connection identity separate from ephemeral operation
  fields.
- `SshSession` - owns one controller SSH connection and permits one
  `SshOperation` (`Connect`, `Authenticate`, `Execute`, `Download`, or
  `Browse`) at a time. Each phase registers with `AppMonitor`.
- `RemoteTraceOrchestrator` - connect -> authenticate -> optional
  execute -> optional download state machine. It filters
  `kRemoteStatusChanged` by active operation ID and reuses an
  authenticated, idle session for browsing and `DownloadPath()`. A
  failed listing keeps the session authenticated (it is usually a
  missing or unreadable folder); any other failure drops it, so the
  next call reconnects.
- `RenderSshAuthModal(session)` - renders keyboard-interactive and
  host-key requests. The owning dialog must call it every frame while
  the session exists; it is not rendered globally by `AppWindow`.
- `SshSettingsDialog` - connection-profile CRUD modal.
- `SshTestDialog` - the `File > Open Remote...` flow, owned lazily by
  `AppWindow`: it opens `RemoteFileBrowser` (or `SshSettingsDialog` when
  no connection is saved) and downloads the picked file over the
  browser's session (`RemoteFileBrowser::TakeSession`).
- `RemoteFileBrowser` - the modal remote file/folder picker used by
  `SshTestDialog` and the launcher's remote Browse buttons. When the
  start folder does not list, it opens the nearest parent below `/`,
  then the remote home, and says so in the footer; a failed navigation
  keeps the last listed folder. Retry, and Refresh after a failure,
  reconnect.
- `PromptRequest`, `HostKeyRequest`, `ExecutionOutput`, `FileStat`, and
  `RemoteDir` in `rocprofvis_ssh_fetch.*` are mutex-protected snapshots;
  consume updates without holding locks across ImGui calls.

`SshSession::IsConnected()` means a connection handle is allocated,
not that transport and authentication succeeded. Do not start a second
phase while one is in flight. A failure is reported before its job
lets go of the connection, so after one wait for
`SshSession::IsIdle()` before starting another phase on it. Destruction
while a phase's job may still run (in flight, or failed but not yet
resolved) must follow `SshSession`'s `AppMonitor::AppendTeardown` path
so a worker never sees a freed connection.

Downloaded traces are cached under
`{config}/remote_cache/<connection-and-path-hash>/<filename>`.
`<filename>` is not the remote name as is: the server chooses that name
(a directory listing, or a path scraped from profiler output), and on
Windows `\`, `:` and a drive prefix in it are path syntax.
`remote_cache_file_name` in `rocprofvis_utils.cpp` replaces path syntax and
control characters on all platforms. Only on Windows, it also prefixes
reserved device names with `_`, so `NUL.db` downloads as `_NUL.db`.
`RemoteUri::GetLocalResultPathString()` is the only place a remote name
becomes a local path. Do not join a remote name onto a local folder
anywhere else.
Permanent host-key trust uses the platform user's standard
`.ssh/known_hosts`, filed per host and port as OpenSSH does: the bare host
for port 22 and `[host]:port` otherwise. Trusting a host appends that one
entry without rewriting the file.

### 13.2 Profiler launch stack (`src/view/src/profiler/`)

Layering, top to bottom: `ProfilerLauncherDialog` (authors config +
renders) -> `ProfilerLaunchOrchestrator` (run engine, normalizes local
vs remote) -> `ProfilerSession` / `RemoteProfilerSession` (both derive
from `ProfilerSessionBase`) -> controller profiler C API
(`rocprofvis_profiler.h`) -> `AppMonitor` -> status events. Profiler
sessions are **not** `ProjectItem`s until a produced trace is handed to
`AppWindow::OpenFile()`.

**Backends (`IProfilerBackend`, `rocprofvis_profiler_backend.h`).** The
pluggable extension point. Methods: `Id`, `DisplayName`, `GetTools`
(each `ToolOption` carries a `rocprofvis_profiler_tool_t` directly -
backends name a tool and never a path, so binary names live only in the
controller's tool table), `GetTabs` (takes the selected tool; returns
`TabDescriptor`s that each carry
an ImGui `render_fn` - the backend supplies renderers, the dialog draws
the tab bar. **`render_fn` returns whether the user changed a setting
this frame**, and every control in a tab must OR in its ImGui return
value: that bool is the launcher's only signal that the command preview
has gone stale, so an unreported change leaves the preview displaying a
command the settings no longer describe. (Only the preview - launching
rebuilds the cache unconditionally.) Do not try to infer this from
`ImGui::IsAnyItemActive()`: it stays true while a field merely holds
focus, and it is already false by the frame after a checkbox toggles,
since `ButtonBehavior` clears `ActiveId` in the same frame it reports
the press), `Validate` (empty string = OK), `FlattenToExecution`
(curated settings -> env + the **complete** argv after `argv[0]`,
including `extra_argv`, any output-path flag this profiler uses, and
the target plus its arguments; some tools put the output path only in
env, or nowhere - do not assume `--output`. Caller then merges
`extra_env`),
`LoadSettings`/`SaveSettings` (the JSON `backend_payload`), `ExportCfg`
(native config text), and the default-implemented `GetWarnings`
(`WarningMessage { Level {kInfo,kWarning,kError}, text }`) and
`ProducesTrace` (whether this config writes an openable trace, judged
from the backend's own settings; gates the auto-open checkbox and the
request). The trace path is not parsed here: the controller scrapes it,
and the launcher reads `rocprofvis_profiler_get_trace_path`. Supporting structs:
`ToolOption`, `TabDescriptor`, `WarningMessage`.

**`RocprofSysBackend`** is the only backend registered today (the
`ProfilerLauncherDialog` ctor pushes one). `Id()` = `"rocprof-sys"`.
Tools: `kRPVProfilerToolRocprofSysRun`, `…SysSample`, `…SysInstrument`.
Tabs: General sits in the launcher form; Sampling, ROCm, Perfetto,
Process, Parallelism, Logging, plus Instrument (only when the tool is
`instrument`) live in the Advanced Options window. Command-line
arguments (`extra_argv`) and environment variables (`extra_env`) live
on the Arguments & Environment card on the main launcher form.
`RocprofSysSettings` holds the serializable backend state (backends,
sampling, ROCm domains, Perfetto, process sampling, parallelism,
advanced, instrument) plus 11 built-in rocprof-sys `--preset=` names.

`FlattenToExecution` is per-tool, not one run-shaped argv for every
binary. Shared `EmitCuratedEnv` writes `ROCPROFSYS_*` (including
`ROCPROFSYS_OUTPUT_PATH` from the Output folder field). Then:

- **Run and Sample** share `FlattenRunOrSample`: `--preset=`, `--trace=`
  (to override preset precedence), `--output <dir>`, `--`, target plus
  `SplitArguments` of its args. `rocprof-sys-sample` registers the same
  common argv as run; it forces sampling inside the binary, so Flatten
  does not special-case Sample.
- **Instrument** is one-shot **runtime** instrumentation
  (`FlattenInstrumentRuntime`): `-I` / `-E` / `--min-instructions` when
  set, then `--` plus the full target command. It does **not** emit
  `--preset`, `--trace`, or `--output`. `-o`/`--output` is a rewritten-
  binary filename on this tool and switches Dyninst into rewrite-and-
  stop, which is a later two-stage mode, not the Output folder. Perfetto
  enablement is `ROCPROFSYS_TRACE` in env. A leftover `--preset` selection
  is ignored and `GetWarnings` says so; choose Custom or switch tool.

`extra_argv` stays the override hatch on every tool (last profiler flags,
still ahead of `--`). Putting `-o <file>` there is how a power user would
opt into rewrite on Instrument; do not strip it.

**`LaunchConfig` (`rocprofvis_launch_config.h`)** is the serializable
payload: `profiler_id`, `tool`, `connection` (`ConnectionType
{kLocal, kSsh}`), `ssh_connection_ref` (an `SshConnectionConfig::id`,
never inline credentials), `target` (`TargetSpec {executable, arguments,
working_directory, output_directory, auto_load_trace}`), `extra_env`,
`extra_argv`, and `backend_payload` (the backend's JSON).
`TargetSpec::working_directory` is honored at launch but has no UI field,
so today it is only reachable through a saved profile. The same header
provides `SplitArguments`, which word-splits `TargetSpec::arguments` the
way a shell would (quote-aware, no expansion) - backends must use it
rather than splitting on whitespace, or a quoted argument containing
spaces is torn into several - plus the tool helpers `GetToolBinaryName`,
`ToolFromInt`, and `ResolveToolPath` (see 13.2). Note that `LaunchConfig`
holds no profiler binary path: `tool` is an enum, so a saved profile
cannot name an executable.

`tool` is persisted as the enum's **integer** value, which makes
`rocprofvis_profiler_tool_t` append-only - renumbering or reusing a value
would silently repoint every saved profile at a different tool, and that is
a launch-the-wrong-thing bug rather than a load error. `FromJson` runs the
stored integer through `ToolFromInt`, which bounds it with the enum's own
`__kRPVProfilerToolLast` sentinel (the same `__k...Last` idiom the rest of
`rocprofvis_controller_enums.h` uses) and yields `kRPVProfilerToolNone`
otherwise, so a corrupted value or one from a newer build is never cast
blindly into the enum. The dialog then resolves `None` through
`SyncToolWithBackend`.

It also holds `tool_directory`, an optional absolute directory to find the
tools in for a ROCm install in a non-standard location - a directory only,
since the filename stays the controller's to choose. It lives on the
profile rather than in app settings because a remote profile needs a
directory on the *remote* host, which a machine-local setting could not
express.

**Two independent preset systems - do not conflate:**
- `LaunchPresetManager` - named Optiq launch profiles in the
  `launch_profiles` section of `profiles.json`. CRUD over
  `ProfilesDocument` (`ListPresets`/`SavePreset`/`LoadPreset`/
  `DeletePreset`); `ExportCfg`/`ImportPreset` exist but are not wired
  into the dialog yet. Distinct from Compute's per-project
  `PresetManager`.
- `RocprofSysSettings::rocprof_preset` - a rocprof-sys built-in preset
  name emitted as `--preset=<name>`, which disables the overridden UI
  controls while active.

**Shared form helpers (`rocprofvis_launch_shared_tabs.h`)** - reuse
these instead of re-authoring launcher UI: `RenderTargetSection`,
`RenderToolLocationSection`, `RenderRawEnvVarsTab`, `BuildCommandPreviewString`,
`RenderCommandPreview`, `RenderOutputConsole` (+ `ConsoleStatusLevel
{kIdle, kRunning, kSuccess, kError}`), `RenderSavedProfileBar`, and the
code-panel pieces (`BeginCodePanel` / `RenderCodeBox` / `EndCodePanel`). The
connection-mode selector and SSH UI live in the dialog
(`RenderRemoteSection`), not here.

**`ProfilerLauncherDialog`** owns `m_backends`, the
`LaunchPresetManager`, the `ProfilerLaunchOrchestrator`, `m_config`, and
an `ExecutionCache` (lazy `FlattenToExecution` result + command
preview, rebuilt on a dirty flag). `AppWindow::ShowProfilerLauncher()`
lazily creates it; the only entry point is `File > Launch Profiler...`
(`#ifdef ROCPROFVIS_ENABLE_PROFILER`), hidden when
`ProfilerLauncherDialog::IsAvailable()` is false (a non-Linux build without
`ROCPROFVIS_ENABLE_REMOTE`, which has nowhere to launch). Closing the window **hides** it:
the orchestrator and last-run console stay, `Update()` is still pumped
every frame from `AppWindow`, and reopen lands on the configure screen
so **View Last Run** / **View Run** still bind to that session. A new
`Launch` replaces the session; destroying the dialog (app shutdown)
tears it down. Remote download-progress popups still render while the
launcher is hidden; SSH auth modals are already owned by `AppWindow`.

There is deliberately **no** selected-tool index beside `m_config.tool` -
the enum is the only copy. An earlier version kept an `m_tool_index` in
step by searching `GetTools()` for the config's tool id after each profile
load, which silently did nothing when the profile named a tool the backend
did not offer: the combo then showed the stale index's tool while the
launch ran the fallback. `SyncToolWithBackend()` replaces both copies of
that search - it forces `m_config.tool` to something the current backend
offers, warns when it has to substitute, and is called after a backend
switch and after every profile load. Anything that changes either the
backend or the config must call it.

**`ProfilerSessionBase`** owns the controller `config`/`profiler`/
`future` handles and the `AppMonitor` op id. `GetState`, `GetOutput`,
`GetExitCode`, `Cancel`, `Close`, and `GetOperationId` forward to the
`rocprofvis_profiler_*` C API. `RegisterProfilerMonitor()` registers a
`MonitorOperationType::ProfilerSession` op; `FreeProfilerObjects()`
handles teardown (see 13.4). Subclasses set `m_extra_teardown` for
resources that must outlive the profiler worker.

`Launch` and `BuildConfig` take a **`ProfilerLaunchSpec`** (same header):
`tool` (a `rocprofvis_profiler_tool_t` - the controller resolves it to
`argv[0]`; the View never supplies a path), `tool_directory` (where to look
for it, see below), `profiler_argv` (the complete argument
list from `FlattenToExecution`, one entry per argv entry - the controller
never re-splits it), `env_vars`, `working_directory` (applied to the child
process only), and `output_directory`, which deliberately does **not**
reach the command line and currently has no reader in the controller at
all - the backend emits any output flag itself, because profilers spell it
differently and some take none (rocprof-sys-instrument one-shot uses
`ROCPROFSYS_OUTPUT_PATH` only). A struct rather than a parameter list
because a transposed pair of the string fields would compile cleanly and
launch the wrong command.

There is deliberately **no `target_executable`** on the spec. It used to be
carried as metadata and was read by nothing; the target reaches the child
only as argv entries the backend emits, so the View is the single owner of
it. Do not re-add it to give the controller "context" - that recreates a
second source of truth for a value the command line already carries.

**Tool selection never involves a path from the UI.** The combo hands back
a `rocprofvis_profiler_tool_t` straight from `GetTools`, and the launcher
calls `View::ResolveToolPath`
(`rocprofvis_launch_config.h`, wrapping
`rocprofvis_profiler_tool_resolve_path`) purely to show the resolved
absolute path in the command preview and to report a missing tool before
Launch is pressed; the launch passes the enum and the controller resolves
again. **`ResolveToolPath` answers a question about the local machine
only**, so `RefreshExecutionCache` skips it entirely in SSH mode and
previews what the remote will run - `<tool_directory>/<name>` or the bare
name for the remote `$PATH`, joined with `'/'` because the remote is
addressed as POSIX. Resolving locally for a remote run would report the
wrong machine's install and print a path that is not what executes.

Tools Directory and Python Venv are edited in the Environment window under
"Where to run". `RenderToolLocationSection` and
`RenderPythonEnvironmentSection` display inline errors and report whether
their fields are empty or absolute for the launch destination. Save requires
both fields to be valid. SSH paths must start with `/`; local paths follow
the current platform's rules, including on Windows. The Tools Directory row
can also show a resolved path hint for local runs when the input is valid.
A set directory is repeated under "Where to run" by
`RenderToolResolutionNotice`, so a profile imported from elsewhere cannot
silently run a different build. If the tool is not in the configured
directory the launch fails rather than falling back to `$ROCM_PATH` or
`$PATH`.

No path to a profiler binary is persisted anywhere. An earlier development
build kept one in `ProfilerSettings`, which meant an edited or shared
settings file became the `argv[0]` of the next launch; it was deleted rather
than sanitized. A directory on the profile is a different proposition
because the filename still comes from the controller's tool table, so the
worst a bad value can do is name a directory that lacks the tool - and the
launcher shows an active directory before Launch, so an imported profile
cannot redirect a run unnoticed.

### 13.3 Local vs remote profiling workflows

**`ProfilerLaunchOrchestrator`** is the single UI-facing entry
(`Launch` / `Cancel` / `Close` / `Update`) and the local/remote
normalizer. It owns a local `ProfilerSession` and, for SSH, a
`unique_ptr<RemoteProfilerSession>`, plus a `shared_ptr<RemoteUri>` so
deferred teardown outlives the dialog's copy. `GetState()` reports a
normalized `rocprofvis_profiler_state_t`; `GetRawOutput()` /
`ConsumeOutputDirty()` expose stdout; `GetTracePath()` resolves the
produced trace; `GetRemotePhaseBadge(...)` surfaces remote progress.
`GetOutcome()` returns the run's single `RunOutcome` (a
`ConsoleStatusLevel` plus message): success, a warning, or an error with
its reason, set when the run settles or fails to start.
`Update()` runs every frame to pump normalized state and output.

Local:

```
ProfilerLauncherDialog.OnLaunchClicked
  -> RefreshExecutionCache (IProfilerBackend::FlattenToExecution + extra_env)
  -> ProfilerLaunchOrchestrator::Launch(LaunchRequest)
  -> ProfilerSession::Launch -> rocprofvis_profiler_launch_async
  -> AppMonitor op (ProfilerSession) -> ProfilerStatusEvent
  -> orchestrator OnProfilerStateChanged: on Completed,
     ResolveLocalTracePath() (rocprofvis_profiler_get_trace_path)
     -> AppWindow::OpenFile when auto_load_trace
```

Remote (`RemoteProfilerSession`, `#ifdef ROCPROFVIS_ENABLE_REMOTE`):

```
ProfilerLaunchOrchestrator::Launch (is_remote)
  -> RemoteProfilerSession::Launch: BuildConfig + SSH config,
     SshSession::StartConnect
Phase machine (event-driven, main thread):
  Connecting -> Authenticating -> Profiling -> Downloading -> Done
  - kRemoteStatusChanged (filtered by SshSession::GetActiveOperationId):
      Connecting done   -> StartAuthenticate
      Authenticating done -> StartProfiler
      Downloading done  -> Done + on_open_file(local cache path)
  - StartProfiler: rocprofvis_profiler_launch_remote_async(profiler,
      config, SshSession::GetConnectionHandle(), future); registers a
      profiler AppMonitor op
  - kProfilerStatusChanged (filtered by m_profiler_op_id):
      Completed -> StartDownload; Failed/Cancelled -> Fail
  - StartDownload: unless launched without auto-open (fetch_trace
      false), read the remote trace path from the controller
      (rocprofvis_profiler_get_trace_path), then SFTP-download over the
      same (now idle) connection
```

Key remote rules:
- **`RemoteProfilerSession::Phase` = `{Idle, Connecting,
  Authenticating, Profiling, Downloading, Done, Failed}`.** The console
  badge only reads "Completed" at `Done` (after the download), never
  when remote profiling itself finishes.
- The remote session subscribes to **both** `kRemoteStatusChanged`
  (SSH phases) and `kProfilerStatusChanged` (the remote run), each
  filtered by its own operation id. The orchestrator's own
  `kProfilerStatusChanged` subscription matches only the **local**
  session's op id.
- One `SshSession` connection is reused for connect, the profiler run
  (passed as a raw connection handle), and the download; only one SSH
  phase is ever in flight.
- **No trace-path guessing** in either path: the path comes only from
  the controller's scrape (`rocprofvis_profiler_get_trace_path`).
  The path is only requested when `LaunchRequest::auto_load_trace` is
  set, which the dialog clears when `IProfilerBackend::ProducesTrace` is
  false. NotSupported (no trace file for this tool) skips the
  open/download. A path that does not resolve (NotAvailable) is a
  warning, not a failure: the run still ends Completed (remote: phase
  `Done`, reason in `GetTracePathResult()`) with a
  `ConsoleStatusLevel::kWarning` outcome. The badge turns amber with
  the reason, the console adds a `Warning:` line, the dialog shows a
  warning notification.
- Auto-open differs by path: local fires from the orchestrator's
  terminal-state handler; remote calls `DownloadPath()` on the run's
  `RemoteTraceOrchestrator` once the run completes, and opens the file
  from that downloader's `on_open_file` callback.

### 13.4 Async teardown for sessions

Profiler and SSH work can outlive the dialog, so teardown defers
through `AppMonitor` instead of blocking:
- `ProfilerSessionBase::FreeProfilerObjects()` - if the profiler future
  is still pending, it hands `config`/`profiler`/`future` and the
  subclass `m_extra_teardown` to `AppMonitor::AddTeardownOp(...)`, which
  cancels then frees them in order (future -> profiler -> config ->
  extra) once the future resolves. If already resolved, it frees
  immediately.
- `RemoteProfilerSession::~RemoteProfilerSession()` moves its
  `SshSession` into `m_extra_teardown` so the connection is freed
  **last**, after the remote profiler worker has joined.
- `SshSession::~SshSession()` uses `AppMonitor::AppendTeardown(...)` to
  free the connection only after any in-flight SSH phase completes.
- `ProfilerLaunchOrchestrator::Cancel()` for remote simply destroys the
  session (running the deferred chain), not a direct
  `rocprofvis_profiler_cancel`.

To add a backend: implement `IProfilerBackend`, register it in
`ProfilerLauncherDialog`, and map its tool in `ResolveProfilerType`.
A new tool's trace path is a row in the controller scrape-rule table,
not a view parser.

## 14. Data Flow: Requests, Remote Operations, and Profiler Runs

This is the canonical request lifecycle. Match this when adding new
data-driven UI.

```
User clicks on a track meta area
  -> TrackItem::RenderMetaArea sets m_meta_area_clicked
  -> TimelineSelection::SelectTrack(track_item)
  -> TimelineSelection::SendTrackSelectionChanged(...)
        emits TrackSelectionChangedEvent (kTimelineTrackSelectionChanged)

EventManager dispatches next frame
  -> AnalysisView::HandleTimelineSelectionChanged subscribed -> reacts
  -> MultiTrackTable::HandleTrackSelectionChanged
        -> issues DataProvider::FetchMultiTrackEventTable(track_ids, ...)
              -> internally builds TableRequestParams with
                 RequestIdBuilder::MakeRequestId(...) and calls
                 controller's async fetch via rocprofvis_controller_*
              -> stores RequestInfo in m_requests

Controller worker thread fulfills the request
  -> Calls back via DataProvider's table_data_ready_callback
  -> DataProvider posts a TableDataEvent (kNewTableData)

EventManager dispatches next frame
  -> InfiniteScrollTable::HandleNewTableData picks it up
  -> FormatData / IndexColumns -> rows visible.
```

Things to honor in any new data path:

1. **Request IDs are packed.** Use `RequestIdBuilder::MakeRequestId`
   or `MakeTrackDataRequestId` / `MakeEventDataRequestId` /
   `MakeClientRequestId`. Do not invent raw IDs - they collide with the
   encoded fields.
2. **Long-running fetches must update progress.** Wire your widget
   into `SetRequestProgressUpdateCallback` and emit
   `RequestProgressUpdateEvent`s if you want progress in the UI.
3. **Do not block the render thread on a fetch.** Issue the request,
   show a `RenderLoadingIndicator`, return; respond when the
   completion event arrives.
4. **Handle navigation-away cleanup.** If a request can outlive the
   view that issued it, make it cancellable via
   `DataProvider::CancelRequest` or drain it through the provider
   cleanup path.
5. **Tab close and shutdown require asynchronous cleanup.** Override
   `RootView::DetachProviderCleanup()` to return any in-flight work;
   `AppWindow` will drain it asynchronously
   (`StartProviderCleanup` / `UpdateProviderCleanups`).
6. **System table controllers are mutable.** Requests for the same
   `rocprofvis_controller_table_type_t` must stay serialized. Independent
   views use client request IDs plus `TableRequestParams::m_view_table_type`
   to route each completed response into its own `TablesModel` slot.
   `DataProvider::FetchTable` refuses a request while that table type is
   busy. `InfiniteScrollTable::FetchData` records the refusal by leaving
   `m_fetch_data` set, and `Update()` reissues it on a later frame. A
   held request keeps asking `RenderScheduler` for frames, because the
   lazy render loop would otherwise sleep before the reissue ever runs.
7. **SSH/profiler work goes through `AppMonitor`.** Do not poll
   controller futures in a dialog or block `Render()`. Subscribe to
   typed status events, filter by operation ID, and use deferred
   teardown for resources that outlive the UI owner.

## 15. Coding Conventions

`CODING.md` is authoritative. Highlights you must follow:

### Source layout

- File names: `rocprofvis_<module>_<lower_snake_case>.h/.cpp`. Public
  C headers use the same `rocprofvis_` prefix.
- Header / source pair per class (small classes can share files when
  they form a cohesive unit, like dialogs).
- `#pragma once` in every header. No include guards.
- Every header forward-declares or includes its own deps. No header
  should require a particular include order.
- Include order: matching header, system, non-system external, local.
  Alphabetical within each group.
- All `src/` files start with the AMD copyright header:

```cpp
// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT
```

### Namespace

```cpp
namespace RocProfVis
{
namespace View
{
// ...
}  // namespace View
}  // namespace RocProfVis
```

Always close with the trailing comment. No `using namespace` in
headers. No anonymous namespaces in code intended to be linked
across translation units.

### Naming (cheat sheet, see `CODING.md` for the full table)

| Construct           | Form                                       |
|---------------------|--------------------------------------------|
| Class / Method      | `UpperCamelCase`                           |
| Interface class     | `IUpperCamelCase`                          |
| Member variable     | `m_lower_with_underscores`                 |
| Static member       | `s_lower_with_underscores`                 |
| Global              | `g_lower_with_underscores`                 |
| TLS                 | `tls_lower_with_underscores`               |
| Public C struct     | `rocprofvis_<thing>_t`                     |
| Public typedef/enum | `rocprofvis_<thing>_t`                     |
| Enum class          | `UpperCamelCase`                           |
| Enum class value    | `kUpperCamelCase`                          |
| Const variable      | `UPPER_WITH_UNDERSCORES`                   |
| Free function       | `lower_with_underscores`                   |
| Function parameter  | `lower_with_underscores`                   |
| Macro / `#define`   | `ROCPROFVIS_UPPER_WITH_UNDERSCORES`        |

### Language rules (non-exhaustive)

- C++17. Public C surfaces must be C11 (no C++ in headers crossing
  the ABI).
- Use `nullptr`, never `0` or `NULL` for pointers.
- Use fixed-width integers (`uint64_t`, `int32_t`, ...). Don't rely
  on `int`/`long` width.
- Replace magic numbers with named `inline constexpr` constants.
- Single-statement blocks must still use braces:
  ```cpp
  if(x)
  {
      do_thing();
  }
  ```
  Braces go on their own line for blocks.
- Prefer single `return` per function unless it complicates control
  flow.
- Don't throw exceptions. Return error codes, `optional`, or
  `pair<bool, T>`.
- Don't use `auto` except for iterators or RHS-typed initializers.
- Don't use `goto`.
- Prefer stack allocation. When you must heap-allocate, use
  `std::unique_ptr` or `std::shared_ptr`. If a function returns an
  owning raw pointer (rare), name it `alloc_*` and provide a
  `free_*` counterpart.
- `static_assert` for compile-time invariants. `ROCPROFVIS_ASSERT`
  for runtime invariants. Assertions must be side-effect free.
- Specify the storage class on enums when forward-declaring.
- Minimize template usage outside of containers. Avoid
  code-bloat-prone templates.
- Avoid preprocessor macros; prefer `inline constexpr` /
  `constexpr` functions.
- Don't make member variables public; provide accessors.

### Format and tooling

- `.clang-format` is the source of truth. Run it before submitting.
- `.clang-tidy` validates additional rules.
- Trailing newline at EOF. No other trailing whitespace.

## 16. Comment & Documentation Style

The codebase mixes plain `//` comments with Doxygen-style. Both are
acceptable; consistency within a class is the only requirement.

### Doxygen `@brief` blocks for public APIs

Used widely on `RocEvent` accessors, utilities, and model facades.
Example shape:

```cpp
/**
 * @brief Get the event ID, see the RocEvents enum for standard
 * event IDs.
 * @return int Event ID
 */
int GetId() const;
```

`@param`, `@return`, and `@brief` are the supported tags.

### Plain `/* ... */` blocks

Used for internal helpers and on `ProjectItem::Open` / controller C
APIs. Example:

```cpp
/*
* Loads the file into the controller or returns an error.
* @param controller The controller to load into.
* @param future The object that tells you when the file has been loaded.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_load_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_future_t* future);
```

### Inline comments

- Comment **why**, not **what**. The CODING.md rule is firm:
  no narrating obvious code.
- Document non-trivial state lifecycles (e.g. cleanup work, request
  ID encoding, focus arbitration).
- For each member variable in a complex struct, prefer a short
  trailing comment if the meaning isn't obvious. See
  `TimePixelTransform` and `TrackInfo` for examples.

### Don't add for AI

Do not add `// AI-generated` markers, edit-narration, or "TODO"
comments without context. Do not check in commented-out code blocks
- delete them.

### File-level header

Every new `src/` file starts with:

```cpp
// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT
```

There is no other required preamble. Do not duplicate the file path
or class name in a header banner.

## 17. Reuse Catalog: Before You Write a New X

The user's #1 rule for this repo is "do not duplicate code." Before
adding **anything** new, check this list and reuse if at all possible.

| You want to...                                | Use this                                                                                       |
|-----------------------------------------------|------------------------------------------------------------------------------------------------|
| Make a widget                                 | Subclass `RocWidget`, set `m_widget_name = GenUniqueName("Foo")`                              |
| Render a free-form callback inside a layout   | `RocCustomWidget(callback)`                                                                    |
| Lay out two panes with a draggable splitter   | `HSplitContainer` / `VSplitContainer`                                                          |
| Pin N items in a row that wrap                | `FlexContainer` with `FlexItem`s                                                               |
| Stack widgets vertically with fixed slots     | `VFixedContainer` with `LayoutItem`s                                                           |
| Build a tabbed area                           | `TabContainer`, with `EnableSendCloseEvent / SendChangeEvent` if children need to react        |
| Show OK/cancel modal                          | `AppWindow::ShowConfirmationDialog(title, message, on_confirm)`                                |
| Show an info modal                            | `AppWindow::ShowMessageDialog(title, message)`                                                 |
| Open a save/open file dialog                  | `AppWindow::ShowSaveFileDialog / ShowOpenFileDialog`                                           |
| Show a transient toast                        | `NotificationManager::GetInstance().Show(message, level)`                                      |
| Show progress for a long-running task         | `NotificationManager::GetInstance().ShowPersistent(id, msg, level)` + `UpdateProgress(id, ...)`|
| Show a spinner while loading                  | `RenderLoadingIndicator(color, ...)` and gate behind `LoadingTimer`                            |
| Render a glyph button                         | `IconButton(ICON_FOO, fonts.GetFont(FontType::kIcon), ...)`                                    |
| Render an X close button                      | `XButton(id, tooltip, settings)`                                                               |
| Render a heading                              | `SectionTitle(text, large, settings)`                                                          |
| Render a vertical separator                   | `VerticalSeparator(settings)`                                                                  |
| Get a themed color                            | `settings.GetColor(Colors::kSomething)` / `ThemeColor(settings, Colors::..., alpha)`           |
| Add a copyable text cell                      | `CopyableTextUnformatted(text, unique_id, COPY_DATA_NOTIFICATION)`                             |
| Draw Markdown or selectable wrapped text      | an owned `MarkdownView`                                                                        |
| Add consistent table cell/row copy menus      | `CellMenuTarget` + `RenderRowHitbox` + `BeginCellContextMenu` helpers                          |
| Bind an ImGui input to `std::string`          | `InputTextString` / `InputTextStringWithHint`                                                  |
| Truncate text with tooltip                    | `ElidedText(text, available_width, tooltip_width, alignment)`                                  |
| Themed tooltip                                | `BeginTooltipStyled / EndTooltipStyled` or `SetTooltipStyled(fmt, ...)`                        |
| Inline-editable label                         | `EditableTextField`                                                                            |
| Drive a virtualized table                     | Subclass `InfiniteScrollTable`                                                                 |
| Pick a metric (Compute)                       | `QueryBuilder`; kernel table columns: `KernelMetricTable::SetExternalQuery`                    |
| Display SOL / pinned compute metrics          | `MetricTable` / `PinnedMetricTable` / `MetricTableWidget`                                      |
| Fetch data for ISA View                       | `DataProvider::FetchPcSampling` for kernel layers and `DataProvider::FetchWorkloadSourceSampling` for shared source sampling |
| Add a bookmark or save view state             | The `ProjectItem` + `ProjectItemSetting` system, JSON keys in `rocprofvis_project_item.h`       |
| Save user-customizable layouts (Compute)      | `PresetComponent` + `PresetManager` + `PresetBrowser`                                          |
| Save profiler launch profiles                 | `LaunchPresetManager` + `ProfilesDocument`                                                     |
| Convert ns to a display string                | `nanosecond_to_formatted_str(ns, settings_time_format, include_units)`                         |
| Compute axis ticks                            | `calculate_nice_interval` / `fit_graph_axis_interval`                                          |
| Map screen <-> time on the timeline           | `TimePixelTransform` (never recompute pixels-per-ns by hand)                                   |
| Get the application config dir                | `get_application_config_path(create_dirs)`                                                     |
| Open a URL in the user's browser              | `open_url(url)`                                                                                |
| Detect SSH/X11 remote display                 | `is_remote_display_session()` (file-dialog choice only; unrelated to SSH transfer)             |
| Track selection state (system trace)          | `TimelineSelection` (call its setters, listen for the events it emits)                         |
| Track selection state (compute)               | `ComputeSelection`                                                                             |
| Measure between timeline points/events        | Shared `MeasurementController`                                                                 |
| Open a two-trace compare project (`ROCPROFVIS_ENABLE_TRACE_COMPARE`) | `CompareFilesDialog` -> `AppWindow::OpenCompare`                                               |
| Find / scroll to a track                      | `TimelineView::ScrollToTrack(track_id)` or emit `ScrollToTrackEvent`                           |
| Move/zoom the timeline                        | `TimelineView::MoveToPosition(start, end, y, center)` or `SetViewableRangeNS`                  |
| Navigate to and highlight an event            | `TimelineSelection::NavigateToEvent(track_id, event_uuid, start_ns, dur_ns)`                   |
| Pub/sub between widgets                       | `EventManager::Subscribe(id, handler)` / `AddEvent(make_shared<XxxEvent>(...))`                |
| Keep the lazy render loop awake               | `RootView::WantsContinuousRender` / `AppWindow::WantsContinuousRender`                         |
| Monitor controller operations without blocking| `AppMonitor::AddOperation` + typed status events                                               |
| Show application logs                         | `LogViewer` (not the developer-only `DebugWindow`)                                             |
| Run an in-app Python analysis script          | `ScriptEditor`, the details panel's Script tab, owned by `AnalysisView` (`ROCPROFVIS_ENABLE_SCRIPTING`) |
| Add a hotkey                                  | Add to `HotkeyActionId`, declare info, read with `WasActionTriggered / IsActionHeld`           |
| Disambiguate clicks across timeline layers    | `TimelineFocusManager::RequestLayerFocus / EvaluateFocusedLayer`                               |
| Encode a request ID                           | `RequestIdBuilder::MakeRequestId(...)`, `MakeTrackDataRequestId(...)` or `MakeEventDataRequestId(...)` |
| Generate a unique client ID                   | `IdGenerator::GetInstance().GenerateId()`                                                      |
| Get an index sentinel                         | `INVALID_UINT64_INDEX` (`view/src/model/rocprofvis_common_defs.h`)                             |
| Get a selection sentinel                      | `TimelineSelection::INVALID_SELECTION_ID` / `ComputeSelection::INVALID_SELECTION_ID`           |
| Reuse a glyph                                 | One of the `ICON_*` macros in `icons/rocprovfis_icon_defines.h`                                |
| Add a keyboard-driven label edit              | `EditableTextField` (used in `LineTrackItem::VerticalLimits`)                                  |
| Persist a per-project flag/value              | Subclass `ProjectItemSetting`, register in ctor                                                    |
| Read/write shared UI JSON safely              | `JsonUtils`                                                                                    |
| Manage SSH connection profiles                | `SshConnectionStore` + `SshSettingsDialog` + `ProfilesDocument`                               |
| Run SSH connect/auth/download/browse phases   | `SshSession` + `AppMonitor`                                                                    |
| Open a remote trace end-to-end                | `RemoteTraceOrchestrator` + `RemoteUri`                                                        |
| Render SSH auth/host-key prompts               | `RenderSshAuthModal(session)` every frame while active                                         |
| Launch a profiler locally or over SSH         | `ProfilerLauncherDialog` + `ProfilerLaunchOrchestrator`                                        |
| Add profiler-specific settings UI             | Implement `IProfilerBackend` and register it with the launcher                                 |
| Render an embedded PNG/JPG                    | `EmbeddedImage(data, len)` then `Render(top_left, target_width)`                               |
| Allocate a renderer texture                   | `GuiTexture::CreateRGBA32(pixels, w, h)`                                                       |
| Wrap dev-only UI                              | `#ifdef ROCPROFVIS_DEVELOPER_MODE` / `#endif`                                                  |

If a row above doesn't apply, search the source tree before writing
new code. The `widgets/` and the existing track items have wrappers
for nearly every common pattern.

## 18. Common Pitfalls

- **Culling timeline rows against `m_scroll_position_y`.** `SetScrollY`
  only takes effect on the next `Begin`, so that member can be a frame
  ahead of the layout the rows are placed with. Track positions come
  from `ImGui::GetCursorPos()`, so cull and hit-test against
  `ImGui::GetScrollY()` inside `Graph View Main` or rows draw at the
  wrong offset for a frame while scrolling. ImGui also rounds
  `window->Scroll` to whole pixels: keep `m_previous_scroll_position`
  as a `float` and treat a sub-pixel gap as already applied, or a
  leftover fraction looks like a pending wheel request and overwrites
  the scrollbar.
- **Forgetting to unsubscribe.** If you `Subscribe` to an event, store
  the token and `Unsubscribe` in your destructor. Otherwise the
  EventManager will dispatch into a dead `this`.
- **Hardcoded colors.** Always go through `SettingsManager::GetColor`
  / `ThemeColor`. Theme switching, contrast, and dark mode rely on it.
- **Hand-rolled hit testing on the timeline.** Use
  `TimelineFocusManager` (a.k.a. `rocprofvis_click_manager.h`).
- **Bypassing `TimelineSelection` / `ComputeSelection`.** They emit
  the events the rest of the UI relies on. Don't keep a private copy
  of "selected track" anywhere.
- **Reintroducing `TrackGraph`.** Timeline ownership and display/
  selection state now live directly on `TrackItem`; use
  `TimelineView::GetTracks()`.
- **Assuming every project ID is a file path.** Compare projects use a
  synthetic ID and persist two source paths.
- **Inventing your own request ID.** Use `RequestIdBuilder` /
  `IdGenerator`. The encoded layout is parsed by the controller.
- **Adding a new modal popup.** Reuse `ConfirmationDialog`,
  `MessageDialog`, or `AppWindow::ShowConfirmationDialog`.
- **Adding a new toast.** Use `NotificationManager` (single source of
  truth for status messages).
- **Touching ImGui style by hand.** Use `PopUpStyle`,
  `PushComboStyles/PopComboStyles`, and the existing helpers, so the
  defaults survive in `SettingsManager::GetDefaultStyle()`.
- **Magic-number tracks heights / row heights.** Use
  `DEFAULT_TRACK_HEIGHT`, `SettingsManager::GetEventLevelHeight()`,
  `TableRowHeight()`.
- **Leaking native dialog state.** All file dialogs go through
  `AppWindow::ShowOpenFileDialog/ShowSaveFileDialog`. Don't call
  `nativefiledialog` or `ImGuiFileDialog` directly.
- **Spawning std::thread.** Long-running work goes through controller
  futures plus `AppMonitor` (preferred) or owned `std::async` cleanup
  jobs. Threads owned by random widgets are forbidden.
- **Including model headers from a widget.** The view depends on
  controller and view-side models only.
- **Letting `LoadingTimer` sleep.** Call `Tick()` while it is active
  and keep continuous rendering enabled for time-based UI.
- **Handling monitor events without filtering operation ID.** Multiple
  SSH/profiler phases can emit the same event type.
- **Starting overlapping SSH phases.** One `SshSession` supports one
  operation at a time; advance through its orchestrator. After a
  failure, wait for `SshSession::IsIdle()`: the failed job may still be
  using the connection.
- **Rendering SSH authentication once.** `RenderSshAuthModal()` must
  run every frame while requests may be pending.
- **Freeing an SSH/profiler handle before its future resolves.** Use
  `AppMonitor` deferred teardown; never capture a dead `this`.
- **Confusing launch and Compute presets.** `LaunchPresetManager`
  writes global `profiles.json`; `PresetManager` stores per-project
  Compute layouts.
- **Treating `profiles.json` as non-sensitive.** SSH credentials are
  currently plaintext. Never log them or add a second ad-hoc store.
- **Confusing remote display detection with remote I/O.**
  `is_remote_display_session()` selects a file-dialog backend; it does
  not represent an `SshSession`.
- **Assuming every rocprof-sys tool accepts `--output` / `--preset`.**
  Those flags are run/sample only. On instrument, `--output` is a
  rewritten-binary filename and `--preset` is a parse error. One-shot
  instrument uses `ROCPROFSYS_OUTPUT_PATH` (and `ROCPROFSYS_TRACE`) in
  env. Do not restore a single run-shaped argv for every tool.

## 19. Quick Reference Index of Every UI Class

For fast lookup. Each entry: class -> file -> one-line role.

### Application skeleton

- `AppWindow` -> `rocprofvis_appwindow.h` -> Singleton; menus, tabs,
  dialogs, status bar, project lifecycle.
- `ProjectItem` / `ProjectItemSetting` -> `rocprofvis_project_item.h` ->
  Per-tab bundle (one trace/compute/compare) and its settings protocol.
- `Project` -> `rocprofvis_project.h` -> Chrome-style tab group: a named,
  colored, ordered set of `ProjectItem`s (+ remembered closed items).
- `RootView` -> `rocprofvis_root_view.h` -> Base for `TraceView` /
  `ComputeView`.
- `FileFilter` (struct) -> `rocprofvis_appwindow.h` -> File-dialog
  filter spec.
- `WelcomePage` -> `welcome/rocprofvis_welcome_page.h` -> Empty-state
  landing page.
- `CompareFilesDialog` -> `rocprofvis_compare_files_dialog.h` ->
  Selects base/target traces for a compare project (`File > Compare`
  entry point is behind `ROCPROFVIS_ENABLE_TRACE_COMPARE`).
- `AppMonitor`, `MonitorOperation`, `MonitorOperationType` ->
  `rocprofvis_appmonitor.h` -> Background controller-operation polling
  and deferred teardown.

### Top-level views

- `TraceView` -> `rocprofvis_trace_view.h` -> System-profile workspace.
- `SystemTraceProjectItemSettings` -> same -> Persists bookmarks.
- `ComputeView` -> `compute/rocprofvis_compute_view.h` -> Compute
  workspace. Ask Optiq does not read its toolbar selection.

### Timeline surface

- `TimelineView` -> `rocprofvis_timeline_view.h` -> Timeline grid +
  tracks + scrubber + interaction.
- `TimelineViewProjectItemSettings` -> same -> Persists per-track display
  and order.
- `LoadingTimer` -> same -> Debounce for the loading indicator.
- `ViewCoords` (struct) -> same -> `{ y, z, v_min_x, v_max_x }` for
  bookmarks.
- `TimePixelTransform` -> `rocprofvis_time_to_pixel.h` -> Time<->pixel
  affine mapping.
- `TimelineFocusManager` -> `rocprofvis_click_manager.h` -> Layered
  click/focus arbitration.
- `TimelineSelection` -> `rocprofvis_timeline_selection.h` ->
  Tracks/events/range selection state.
- `TimelineArrow` -> `rocprofvis_timeline_arrow.h` -> Flow arrow
  rendering, fan/chain styles.
- `Minimap` -> `rocprofvis_minimap.h` -> Density mini-map and viewport
  navigator.
- `SideBar` -> `rocprofvis_sidebar.h` -> Topology pane: projects the
  model's `TopologyTree` into a `SidebarTree` and renders it.
- `MeasurementController`, `MeasurementPoint`, `MeasurementState`,
  `MeasureEdge` -> `rocprofvis_measurement_controller.h` -> Timeline
  measurement state and anchors.

### Track items

- `TrackItem` -> `rocprofvis_track_item.h` -> Base for any timeline
  track (description + chart + resize handle).
- `Pill` -> same -> The small badge label inside a track meta area.
- `RenderCompareSourceBadge`, `CompareSourceBadgeWidth` -> same ->
  Shared base/target badge helpers for timeline and sidebar.
- `FlameTrackItem` -> `rocprofvis_flame_track_item.h` -> Flame chart
  for events; supports color modes and compact mode.
- `LineTrackItem` -> `rocprofvis_line_track_item.h` -> Line/box-plot
  for counter samples.
- `LineTrackItem::VerticalLimits` -> same -> Editable Y-axis bounds.
- `TrackOptions` / `CounterTrackOptions` / `EventTrackOptions` /
  `QueueTrackOptions` / `TimelineTrackOptions` ->
  `rocprofvis_timeline_track_options.h` -> Per-track user options and
  the batch/context-menu controller that persists them.
- `RawTrackData` / `TemplatedRawTrackData<T>` /
  `RawTrackEventData` / `RawTrackSampleData` ->
  `rocprofvis_raw_track_data.h` -> Chunked typed track storage.
- `TraceEvent` / `TraceCounter` -> same -> Record types.

### Analysis pane (system view)

- `AnalysisView` -> `rocprofvis_analysis_view.h` -> Tabbed bottom
  pane.
- `EventsView` -> `rocprofvis_events_view.h` -> Selected-event detail.
- `EventItem` (struct) -> same -> Cached state per visible event.
- `FlowHighlightState` (struct) -> same -> Hover state for flow
  arrows.
- `CallStackHoverState` (struct) -> same -> Hover state for call-stack
  rows.
- `TrackDetails` -> `rocprofvis_track_details.h` -> Selected-track
  detail tab.
- `MultiTrackTable` -> `rocprofvis_multi_track_table.h` -> Cross-track
  event/sample table.
- `TopEventsView`, `TopEventsView::TopEventsTable` ->
  `rocprofvis_top_events_view.h` -> Category-specific top-event tables.
- `IsCompareTrace`, `MakeCompareSplit`, `BeginCompareCard`,
  `EndCompareCard`, `RenderCompareCardTitle`,
  `BuildCompareGroupByChoices` ->
  `rocprofvis_compare_panes.h` -> Shared chrome of the A/B compare
  layouts.
- `EventSearch` -> `rocprofvis_event_search.h` -> Toolbar event search.
- `AnnotationView` -> `rocprofvis_annotation_view.h` -> Sticky-note
  list tab.
- `AnnotationsManager` -> `rocprofvis_annotations.h` -> Sticky-note
  store + popups.
- `StickyNote` -> `rocprofvis_stickynote.h` -> One sticky note widget.

### Summary surface

- `SummaryView` -> `rocprofvis_summary_view.h` -> The "Summary" panel:
  loading progress, then the Overview tab plus one tab per category.
- `SummaryOverview` -> same -> Tiles, composition bar and table,
  category previews, counters.
- `SummaryTopEvents` -> same -> One category's top events (pie / bar /
  table), scope filters, and its nested `InstanceTable`
  (`InfiniteScrollTable` for that category's instances).

### Settings, fonts, hotkeys, notifications

- `SettingsManager` -> `rocprofvis_settings_manager.h`.
- `UserSettings`, `DisplaySettings`, `UnitSettings`,
  `InternalSettings`, `AppWindowSettings`, `LogViewerSettings`,
  `ProfilerSettings`, `Colors` -> same.
- `FontManager`, `FontType`, `FontSize` -> `rocprofvis_font_manager.h`.
- `HotkeyManager`, `HotkeyActionId`, `HotkeyActionInfo`,
  `HotkeyBinding`, `ActionType` -> `rocprofvis_hotkey_manager.h`.
- `NotificationManager`, `Notification`, `NotificationLevel` ->
  `widgets/rocprofvis_notification_manager.h`.
- `SettingsPanel` -> `rocprofvis_settings_panel.h` -> Settings modal.
- `PresetManager`, `PresetComponent`, `PresetBrowser` ->
  `rocprofvis_presets.h`.
- `LogViewer` -> `widgets/rocprofvis_log_viewer.h` -> User-facing
  application log overlay.
- `ScriptEditor`, `ScriptApproval` ->
  `widgets/rocprofvis_script_editor.h` -> The Script tab of the details
  panel, one per trace, owned by `AnalysisView` (scripting flag).
- `ProfilesDocument` -> `rocprofvis_profiles_document.h` -> Shared
  `profiles.json` owner.
- `JsonUtils` -> `rocprofvis_json_utils.h` -> Typed JSON/file helpers.

### Ask Optiq assistant

All under `agenticprofiling/`, compiled only with
`ROCPROFVIS_ENABLE_AGENTIC_PROFILING`.

- `AssistantPanel` -> `agenticprofiling/rocprofvis_ai_assistant.h` ->
  Docked chat panel, one conversation per trace, and the turn loop.
- `OptiqActions`, `OptiqPanel` ->
  `agenticprofiling/rocprofvis_ai_actions.h` -> The only code that
  mutates the UI on the assistant's behalf.
- `TraceLinkStore`, `TraceLinkGroup`, `TraceLinkMember`, `TraceLink`,
  `TraceFingerprint` -> `agenticprofiling/rocprofvis_ai_trace_links.h` ->
  Baseline/target links between traces, persisted in
  `{config}/trace_links.json`. `AssistantTraceLinks()` is the instance.
- `DiffRunCategory`, `FormatRunChange`, `FormatRunCategory` ->
  `agenticprofiling/rocprofvis_ai_trace_compare.h` -> The arithmetic
  behind `compare_traces`, free of the data model.
- `AssistantToolContext`, `AssistantFetchState`, `AssistantFetchKind`,
  `AssistantToolStartResult`, `ASSISTANT_COMPUTE_WORKLOAD_SCOPE`,
  `StartAssistantTool`, `MakeAssistantToolContext`,
  `BuildAssistantLinkBlock`, `FinishAssistantFetch`,
  `BuildAssistantBriefing` ->
  `agenticprofiling/rocprofvis_ai_tools.h`. The dispatcher lives in
  `rocprofvis_ai_tools.cpp`; the bodies are split by what they touch
  into `rocprofvis_ai_ui_tools.cpp`, `rocprofvis_ai_data_tools.cpp`,
  `rocprofvis_ai_compute_tools.cpp`, and
  `rocprofvis_ai_script_tools.cpp`, each owning its own handler table.
- `AssistantToolEntry`, `AssistantToolTable`,
  `GetAssistantUiToolHandlers`, `GetAssistantSharedUiToolHandlers`,
  `GetAssistantDataToolHandlers`, `GetAssistantComputeToolHandlers`,
  `GetAssistantScriptToolHandlers`, `FinishAssistantScriptFetch`,
  `FinishAssistantComputeFetch`, `BuildAssistantComputeBriefing` ->
  `agenticprofiling/rocprofvis_ai_tools_internal.h` -> Private to the
  folder; do not include it from elsewhere.
- `compute_overview`, `list_kernels`, `kernel_summary`, `list_metrics`,
  `kernel_roofline`, `kernel_triage`, `get_metrics`, `kernel_pc_samples` ->
  `agenticprofiling/rocprofvis_ai_compute_tools.cpp` -> The compute
  reads. All but the last three answer from the tree loaded at trace
  open; `kernel_triage` and `get_metrics` go through
  `DataProvider::FetchMetrics` under `ASSISTANT_CLIENT_ID`, and
  `kernel_pc_samples` through `DataProvider::FetchPcSampling`, sharing the ISA
  View's kernel request slots.
  Needs `ROCPROFVIS_ENABLE_AGENTIC_COMPUTE` as well (ON
  by default with Ask Optiq); the table is empty otherwise, and a compute
  tab is refused.
- `run_analysis_script` -> `agenticprofiling/rocprofvis_ai_script_tools.cpp`
  -> Runs model-written Python through `DataProvider::ExecuteScript`.
  Needs `ROCPROFVIS_ENABLE_SCRIPTING` as well; the table is empty
  otherwise. System traces only.
- `BuildAssistantToolsJson`, `AssistantToolStatusLabel`,
  `AssistantToolNameList` ->
  `agenticprofiling/rocprofvis_ai_tool_schema.h` -> Thread-safe, reads
  no view state. The first and last take `is_compute`.
- `AssistantSystemPrompt` ->
  `agenticprofiling/rocprofvis_ai_prompts.h` -> Shared base plus the
  body for the trace kind passed in.
- `BuildAssistantWhereClause`, `AssistantGroupByFromArgs`,
  `ResolveAssistantSortColumn` ->
  `agenticprofiling/rocprofvis_ai_tool_query.h` -> Model arguments to
  SQL fragments, via whitelists.
- `AssistantChatCall`, `AssistantChatRequest`, `AssistantChatResult`,
  `AssistantMessage`, `AssistantToolCall`, `AssistantModelCatalog` ->
  `agenticprofiling/rocprofvis_ai_client.h`.
- `AssistantSettings`, `AssistantProvider` ->
  `rocprofvis_settings_manager.h` -> Saved URL and model; the token
  itself lives in `SecretStore`.

### Events / pubsub

- `EventManager` -> `rocprofvis_event_manager.h`.
- `RocEvent`, `RocEvents` (enum), `RocEventType` (enum) ->
  `rocprofvis_events.h`.
- Typed events in same file: `NavigationEvent`, `TrackDataEvent`,
  `TableDataEvent`, `ScrollToTrackEvent`,
  `TabEvent`, `TrackSelectionChangedEvent`,
  `TimeRangeSelectionChangedEvent`, `EventSelectionChangedEvent`,
  `EventHighlightChangedEvent`, `RangeEvent`,
  `RequestProgressUpdateEvent`, `ComputeSelectionChangedEvent`,
  `ComputeMetricsFetchedEvent`,
  `ComputeAddMetricToKernelDetailsEvent`, `ProfilerStatusEvent`,
  `RemoteStatusEvent`.

### Data plumbing

- `DataProvider` -> `rocprofvis_data_provider.h` -> The view's
  controller bridge.
- `ProviderState` -> same.
- `DataProviderCleanupWork`, `DataProviderCleanupResult` -> same.
- `RequestType`, `RequestState`, `RequestInfo`, `RequestIdBuilder`,
  `IdGenerator`, `RequestParamsBase`, `TrackRequestParams`,
  `TableRequestParams`, `EventRequestParams`,
  `AnalysisTrackStatisticsRequestParams`, `MetricsRequestParams`,
  `ComputeTableRequestParams`, `PcSamplingRequestParams` ->
  `rocprofvis_requests.h`.

### View-side models

- `TraceDataModel` -> `model/rocprofvis_trace_data_model.h` -> Facade.
- `TopologyTree`, `TopologyNode` and the `*Info` node kinds ->
  `model/rocprofvis_topology_model.h`.
- `TimelineModel` -> `model/rocprofvis_timeline_model.h`.
- `EventModel` -> `model/rocprofvis_event_model.h`.
- `SummaryModel` -> `model/rocprofvis_summary_model.h`.
- `TablesModel`, `TableType` -> `model/rocprofvis_tables_model.h`.
- `AnalysisModel` -> `model/rocprofvis_analysis_model.h`.
- `INVALID_UINT64_INDEX` -> `model/rocprofvis_common_defs.h`.
- `TrackInfo`, `EventInfo`, `BasicEventData`, `EventArg`,
  `EventExtData`, `EventFlowData`, `CallStackData`,
  `SummaryInfo` (with `Value`/`TopOpEvents`/`Counters`/`GPU`/`CPU`/
  `AggregateMetrics`), `TableInfo`, `FormattedColumnInfo`,
  `TraceEventId`, `TopologyId`, `CompareSourceInfo`,
  `AnalysisTrackStatistics` -> `model/rocprofvis_model_types.h`.

### Compute UI

- `ComputeSelection` -> `compute/rocprofvis_compute_selection.h`.
- `ComputeWorkloadView` -> `compute/rocprofvis_compute_workload_view.h`.
- `ComputeKernelDetailsView` -> `compute/rocprofvis_compute_kernel_details.h`.
- `Roofline` -> `compute/rocprofvis_compute_roofline.h`.
- `ComputeMemoryChartView` ->
  `compute/rocprofvis_compute_memory_chart.h`. Data-driven; relational
  layout model (`MemChartLayout`, `MemChartBlock`, `MemChartArrow`,
  `MemChartMetricRef`) -> `model/compute/rocprofvis_memory_chart_model.h`;
  per-arch layout JSON + schema -> `resources/memory_chart/`, embedded at
  build time into `rocprofvis_memory_chart_layouts_generated.h` via
  `cmake/embed_memory_chart_layouts.cmake`.
- `KernelMetricTable` (+ nested `Preset`, `MetricInfo`,
  `ColumnFilter`) -> `compute/rocprofvis_compute_kernel_metric_table.h`.
- `ComputeTableView` (+ nested `Preset`) ->
  `compute/rocprofvis_compute_table_view.h`.
- `ComputeSummaryView`, `ComputeTopKernels` ->
  `compute/rocprofvis_compute_summary.h`.
- `ComputeTester` (dev only) ->
  `compute/rocprofvis_compute_tester.h`.
- `ComputeIsaView` -> `compute/isa/rocprofvis_compute_isa_view.h`.
- `BaseCodeWidget`, `SourceCodeWidget`, `IsaCodeWidget`, `LineSelection`, `CodeLoadState` ->
  `compute/isa/rocprofvis_compute_code_widgets.h`.
- `SamplingStateRenderer`, `HeaderTooltipText`, and static header renderer ->
  `compute/isa/rocprofvis_compute_sampling_state_renderer.h`.
- `IsaDataBuilder`, `IsaDataBuilder::SourceFrames`,
  `IsaDataBuilder::SourceFramesByInstruction`,
  `IsaDataBuilder::HighestSourceFrames` ->
  `compute/isa/rocprofvis_compute_isa_data.h`.
- `ComputeDataProvider`, `ComputeTableModel`, `ComputeTableCellModel`,
  `ComputePlotModel`, `ComputePlotAxisModel`, `ComputePlotSeriesModel`,
  `ComputeMetricModel` -> `compute/rocprofvis_compute_data_provider.h`.
- `ComputeDataModel`, `ComputeKernelSelectionTable` ->
  `model/compute/rocprofvis_compute_data_model.h`.
- `AvailableMetrics`, `PcSampleState`, `PcSampleStallReason`,
  `PcSampleStallReasonLookup`, `PcSamplingLayerState`, `InstructionSourceLine`,
  `InstructionLine`, `KernelSymbol`, `CodeObjectStore`, `SourceLine`,
  `SourceFile`, `PcSamplingData`, `WorkloadSourceSamplingData`, `KernelInfo`,
  `WorkloadInfo`,
  `MetricValue`, `MetricId`, `MetricIdHash`, `Point`, `ComputeTableInfo` ->
  `model/compute/rocprofvis_compute_model_types.h`.

### Remote UI (`#ifdef ROCPROFVIS_ENABLE_REMOTE`)

- `SshConnectionConfig` -> `remote/rocprofvis_ssh_connection_config.h`
  -> Persisted connection profile.
- `SshConnectionStore` -> `remote/rocprofvis_ssh_connection_store.h`
  -> Profile registry backed by `ProfilesDocument`.
- `RemoteUri` -> `remote/rocprofvis_ssh_uri.h` -> Per-operation remote
  path/command/cache state.
- `SshSession`, `SshOperation` -> `remote/rocprofvis_ssh_session.h` ->
  One non-blocking controller SSH phase at a time.
- `RemoteTraceOrchestrator` ->
  `remote/rocprofvis_remote_trace_orchestrator.h` -> Connect/auth/
  execute/download/browse workflow.
- `RenderSshAuthModal` -> `remote/rocprofvis_ssh_auth_modal.h` ->
  Keyboard-interactive and host-key UI.
- `SshSettingsDialog`, `SshTestDialog` -> matching `remote/` headers ->
  Profile editor and the `File > Open Remote...` flow.
- `RemoteFileBrowser` -> `remote/rocprofvis_remote_file_browser.h` ->
  Modal remote file/folder picker over its own `SshSession`.
- `PromptRequest`, `HostKeyRequest`, `ExecutionOutput`, `FileStat`,
  `RemoteDir` -> `remote/rocprofvis_ssh_fetch.h` -> Thread-safe UI
  snapshots.

### Profiler launch UI (`#ifdef ROCPROFVIS_ENABLE_PROFILER`)

- `IProfilerBackend`, `ToolOption`, `TabDescriptor`, `WarningMessage` ->
  `profiler/rocprofvis_profiler_backend.h`.
- `RocprofSysBackend`, `RocprofSysSettings` ->
  `profiler/rocprofvis_rocprof_sys_backend.h`.
- `LaunchConfig`, `TargetSpec`, `ConnectionType`, `SplitArguments`,
  `GetToolBinaryName`, `ToolFromInt`, `ResolveToolPath` ->
  `profiler/rocprofvis_launch_config.h`.
- `LaunchPresetManager`, `PresetInfo` ->
  `profiler/rocprofvis_launch_preset_manager.h`.
- `ProfilerLaunchSpec`, `ProfilerSessionBase`, `ProfilerSession` ->
  matching `profiler/` headers. `RemoteProfilerSession` additionally
  requires `ROCPROFVIS_ENABLE_REMOTE`.
- `ProfilerLaunchOrchestrator` ->
  `profiler/rocprofvis_profiler_launch_orchestrator.h`.
- `ProfilerLauncherDialog` ->
  `profiler/rocprofvis_profiler_launcher_dialog.h`.
- Shared target/environment/preview/console/profile render helpers +
  `ConsoleStatusLevel` -> `profiler/rocprofvis_launch_shared_tabs.h`.

### Widget library (`src/view/src/widgets/`)

- `RocWidget`, `LayoutItem`, `RocCustomWidget`, `TabItem`,
  `PopUpStyle` -> `rocprofvis_widget.h`.
- `ConfirmationDialog`, `MessageDialog` -> `rocprofvis_dialog.h`.
- `VFixedContainer`, `SplitContainerBase`, `HSplitContainer`,
  `VSplitContainer` -> `rocprofvis_split_containers.h`.
- `FlexItem`, `FlexContainer` -> `rocprofvis_flex_container.h`.
- `TabContainer` -> `rocprofvis_tab_container.h`.
- `RenderLoadingIndicator`, `LoadingIndicatorCentering`,
  `IconButton`, `CopyableTextUnformatted`, `IconMenuItem`,
  `IconBeginMenu`, `COPY_DATA_NOTIFICATION`,
  `COPY_ROW_DATA_NOTIFICATION`, `XButton`, `SectionTitle`,
  `VerticalSeparator`, `ElidedText`, `ElideWithEllipsis`, `Alignment`,
  `CenterNextItem`, `InputTextWithClear`, `InputTextString`,
  `InputTextStringWithHint`, `InputTextMultilineString`, `CellMenuTarget`, `RenderRowHitbox`,
  `BeginCellContextMenu`, `EndCellContextMenu`,
  `BeginTooltipStyled`, `BeginItemTooltipStyled`,
  `EndTooltipStyled`, `SetTooltipStyled`, `ApplyAlpha`, `ThemeColor`,
  `GetResponsiveWindowSize`, `PushComboStyles/PopComboStyles`,
  `TableRowHeight`, `IsMouseReleasedWithDragCheck`,
  `DrawInternalBuildBanner` -> `rocprofvis_gui_helpers.h`.
- `GuiTexture`, `EmbeddedImage` -> `rocprofvis_image_helpers.h`.
- `Notification`, `NotificationLevel`, `NotificationManager` ->
  `rocprofvis_notification_manager.h`.
- `InfiniteScrollTable` -> `rocprofvis_infinite_scroll_table.h`.
- `EditableTextField` -> `rocprofvis_editable_textfield.h`.
- `QueryBuilder` -> `rocprofvis_query_builder.h`.
- `MetricTableBase`, `MetricTable`, `PinnedMetricTable`,
  `MetricTableWidget`, `WorkloadMetricTableWidget` ->
  `rocprofvis_compute_widget.h`.
- `DebugWindow` (dev only) -> `rocprofvis_debug_window.h`.
- `LogViewer` -> `rocprofvis_log_viewer.h`.
- `ScriptEditor` -> `rocprofvis_script_editor.h` (scripting flag).

### Tree types and constants

- `TreeNode`, `LeafNode`, `NodeType`, `SidebarTree` ->
  `rocprofvis_tree_node.h`.
- `INVALID_TIME_NS` -> `rocprofvis_annotations.h`.
- `INVALID_UINT64_INDEX` -> `model/rocprofvis_common_defs.h`.

### Utilities

- `CircularBuffer<T>`, time conversions, `TimeFormat`,
  `calculate_nice_interval`, `fit_graph_axis_interval`,
  `calculate_adaptive_view_range`, `TimeConstants`,
  `compact_number_format`, `get_application_config_path`,
  `open_url`, `get_executable_name`, `is_remote_display_session` ->
  `rocprofvis_utils.h`.
- Icon constants and `icon_ranges[]` ->
  `icons/rocprovfis_icon_defines.h`, `icons/rocprofvis_icon_data.h`.
- `MarkdownView`, `MarkdownStyle`,
  `MarkdownView::SetSelectionEnabled` ->
  `widgets/rocprofvis_markdown.h` -> Markdown and plain text with selection
  and copy, for any ImGui window. Parsing ->
  `widgets/rocprofvis_markdown_parser.h`. Layout and drawing ->
  `widgets/rocprofvis_markdown_layout.h`. Copy stays in the widget.

---

**End of UI.md.** When you change the UI, update the section that
covers the area you touched (especially the index in section 19).
Keep this file the single source of truth for "where does X live"
and "what should I reuse instead of writing it." If you find a
duplicate of something listed here, prefer to delete the duplicate
and route callers through the canonical entry.
