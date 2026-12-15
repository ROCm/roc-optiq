# View and UI tests (`src/view/`, `src/app/test/`)

Feature guides: [Ask Optiq](src/agenticprofiling/AGENTS.md), [profiler launch](src/profiler/AGENTS.md), [remote/SSH](src/remote/AGENTS.md) and [script execution](../python/AGENTS.md).

## Frame loop and lifetimes

- `Render()` must not block. Start each request once through `DataProvider`, show a loading state and handle the completion event. Poll futures with zero timeout. Keep animation and polling active through `WantsContinuousRender` or the idle loop sleeps.
- Callbacks can outlive their tab. Capture the project ID by value, look it up with `AppWindow::GetProject(id)` and handle a closed tab. Don't capture `this`, `Project*` or `DataProvider*` across teardown. Compare project IDs aren't paths.
- Close tabs through `AppWindow::CloseProjectTab`. Transfer in-flight cleanup to `RootView::DetachProviderCleanup` or [AppMonitor](src/rocprofvis_appmonitor.h). If `AppendTeardown` returns false, the caller still owns cleanup.
- Destroying a pending `std::async` future can block the UI. Retain it until ready, as the assistant does with `m_abandoned`.
- `EventManager::AddEvent` queues events for later dispatch. All tabs share the bus: call `SetSourceId` on per-trace events and filter on `GetSourceId()`. Save subscription tokens and unsubscribe in the destructor.
- Give each table consumer its own [`TableType`](src/model/rocprofvis_tables_model.h) slot so it can't overwrite another view's rows. If the controller table type is busy, retry the fetch on a later frame.
- Use `RequestIdBuilder` and `IdGenerator` for request and client IDs. Put new provider domains in separate files like [rocprofvis_data_provider_script.cpp](src/rocprofvis_data_provider_script.cpp) and cache results in [view models](src/model/).

## ImGui and timeline

- Check [widgets](src/widgets/) and [GUI helpers](src/widgets/rocprofvis_gui_helpers.h) before adding controls. Use `InfiniteScrollTable` for virtualized tables and `EditableTextField` for inline editing.
- Use `AppWindow::Show*Dialog` for dialogs and `NotificationManager` for toasts. Trigger them once, not every frame.
- Give a `RocWidget` its own scope with `m_widget_name = GenUniqueName(...)`. Use stable IDs, not display labels. Change a table's ID when its columns change so `imgui.ini` won't restore an incompatible layout.
- Use `ImGui::TextUnformatted` for runtime strings. Get theme colors from `SettingsManager::GetColor`. Refresh cached colors on `kThemeChanged` and formatted times on `kTimeFormatChanged`.
- Register hotkeys with `HotkeyActionId` and `HotkeyActionInfo`, then use `WasActionTriggered`. Store per-project settings through `ProjectSetting`.
- Retain `track_id` across frames, not pointers or row indices. Change selection through `TimelineSelection` or `ComputeSelection` so other views receive events.
- Timeline times are nanoseconds from trace start. Use `TimePixelTransform` for conversion and `TimelineFocusManager` for clicks. Cull against `ImGui::GetScrollY()` inside the scrolling child: `SetScrollY()` takes effect on the next `Begin`.

## Tests

- Register new view sources in `VIEW_FILES` in the [root CMakeLists.txt](../../CMakeLists.txt), under the relevant feature guard. Separate logic from `Render()` so Catch2 can test it without a GPU or trace, as in `roc-optiq-isa-data-tests`.
- Add UI flows to [app_tests.cpp](../app/test/app_tests.cpp). Use [friend test peers](test/rocprofvis_view_test_access.h) instead of test-only accessors.
- Configure with `-DROCPROFVIS_ENABLE_UI_TESTS=ON`, build `roc-optiq-tests` and use CTest `-R '^roc-optiq-ui-tests-'`.
