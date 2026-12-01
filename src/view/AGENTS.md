# AGENTS.md - src/view (ImGui UI)

Use this when changing anything under `src/view/` or the UI tests in `src/app/test/`. The root `AGENTS.md` still applies.

## Reuse before writing

Search these before writing a helper or widget:

| Need | Use |
|---|---|
| A widget with its own ImGui ID scope | Subclass `RocWidget` and set `m_widget_name = GenUniqueName(...)` (`widgets/rocprofvis_widget.h`) |
| Split panes, wrapping rows, tabs | `HSplitContainer` / `VSplitContainer`, `FlexContainer`, `TabContainer` (`widgets/`) |
| Confirm, message, open, and save dialogs | `AppWindow::ShowConfirmationDialog`, `ShowMessageDialog`, `ShowOpenFileDialog`, `ShowSaveFileDialog` |
| Toasts and progress notices | `NotificationManager` |
| Icon and close buttons, headings, separators, elided or copyable text, string inputs, styled tooltips, spinners | `widgets/rocprofvis_gui_helpers.h` |
| Theme colors | `SettingsManager::GetColor` / `ThemeColor`; rebuild cached colors on `kThemeChanged` |
| A virtualized table | Subclass `InfiniteScrollTable` |
| An inline-editable label | `EditableTextField` |
| Embedded images, GPU textures | `EmbeddedImage`, `GuiTexture` (`widgets/rocprofvis_image_helpers.h`) |
| Time strings, axis ticks, the config dir, opening a URL | `nanosecond_to_formatted_str` (rebuild on `kTimeFormatChanged`), `calculate_nice_interval`, `get_application_config_path`, `open_url` (`rocprofvis_utils.h`) |
| JSON read/write | `rocprofvis_json_utils.h` |
| Request and client IDs | `RequestIdBuilder`, `IdGenerator` (`rocprofvis_requests.h`) |
| Icons and fonts | `ICON_*` constants in `icons/rocprovfis_icon_defines.h`, `FontManager` |
| Hotkeys | A `HotkeyActionId` entry plus a `HotkeyActionInfo` row, read with `WasActionTriggered` |
| Selection, time-to-pixel, timeline click arbitration | `TimelineSelection` / `ComputeSelection`, `TimePixelTransform`, `TimelineFocusManager` |
| Saved per-project state | Subclass `ProjectSetting` |

## Rules

- `Render()` runs every frame on one thread and must not block. Issue requests through `DataProvider`, show a loading state, and act on the completion event. Poll futures with a `0` timeout; only shutdown paths wait. Don't create threads in widgets: long work goes through controller futures and `AppMonitor`, or an owned `std::async` future (see below).
- Latch anything `Render()` triggers (dialog, toast, request) so it fires once, not every frame.
- The frame loop sleeps when idle; animation and polling must keep it awake through `WantsContinuousRender`.
- Async work outlives the UI that started it. Never capture `this`, a `Project*`, or a `DataProvider*` in a callback or teardown that can run after its tab closes; capture by value and look the project up again with `AppWindow::GetProject(id)`. Hand in-flight work to `AppMonitor` (`AddTeardownOp` / `AppendTeardown`, contracts in `rocprofvis_appmonitor.h`) or `RootView::DetachProviderCleanup`, and close tabs only through `AppWindow::CloseProjectTab`.
- A pending `std::async` future blocks in its destructor; never let one be destroyed on the UI thread (park it until it is ready, as the assistant's `m_abandoned` does).
- `EventManager::AddEvent` dispatches next frame, not immediately. All open traces share one bus: set `SetSourceId` on per-trace events and filter handlers on `GetSourceId()` (global events such as `kThemeChanged` carry none). Keep subscription tokens and unsubscribe in the destructor. A new event is an ID in `RocEvents` plus a `RocEvent` subclass in `rocprofvis_events.h`.
- Each table consumer gets its own `TableType` slot (`model/rocprofvis_tables_model.h`); a shared slot overwrites another view's rows. Requests for one controller table type are serialized: `DataProvider::FetchTable` refuses while that type is busy, so retry on a later frame.
- Build ImGui IDs from stable IDs, not labels. When a table's columns change, rename its table ID, or the layout saved in `imgui.ini` is applied to the new columns.
- Hold tracks by `track_id`, never a pointer or row index across frames. Project IDs are not always file paths (compare projects use a synthetic ID).
- Pass runtime strings to `ImGui::TextUnformatted`, never as a format string.
- `rocprofvis_data_provider.cpp` and `rocprofvis_timeline_view.cpp` are already the largest files; don't grow them. Put a new domain's `DataProvider` methods in their own `rocprofvis_data_provider_<domain>.cpp` (as `rocprofvis_data_provider_script.cpp` does) and its cached results in the models under `src/view/src/model/`.
- Keep view logic out of `Render()`, in a file that needs no ImGui, trace, or GPU, and test it with a standalone Catch2 executable in the `BUILD_TESTING` block of the root `CMakeLists.txt` (see `roc-optiq-isa-data-tests`). UI flows go in `src/app/test/app_tests.cpp`, which reaches private state through a `friend struct <Class>TestPeer` defined in `src/view/test/rocprofvis_view_test_access.h`, never through test-only accessors.

Ask Optiq, profiler launch, and remote/SSH each have their own `AGENTS.md` in `src/view/src/agenticprofiling/`, `profiler/`, and `remote/`.
