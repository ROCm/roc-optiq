# Controller (`src/controller/`)

## Public C API

- Validate handles with [`Reference<>`](src/rocprofvis_controller_reference.h) and `IsValid()`. Where both system and compute traces are legal, check `rocprofvis_controller_get_object_type` before choosing a typed reference.
- Add property IDs inside the correct `First`/`Last` range in [rocprofvis_controller_enums.h](inc/rocprofvis_controller_enums.h). Preserve existing IDs; append to persisted and object-type enums.
- Property IDs and accessor types are checked at runtime. Check every `rocprofvis_controller_get_*`/`set_*` result and return `UnhandledProperty(property)` for unknown properties. Use typed methods inside the controller.
- Query `rocprofvis_controller_get_string` with a null buffer for the length first. A short buffer can truncate silently and the copy doesn't append a terminator.
- Put cross-cutting analysis in `Analysis` with a [`rocprofvis_analysis_*` entry point](inc/rocprofvis_controller_analysis.h). Use `rocprofvis_db_build_table_query` or `rocprofvis_db_build_compute_query` for SQL.
- [Python bindings](../python/AGENTS.md) call only the public ABI. Allocate private script tables with `rocprofvis_controller_table_alloc` so fetches can't overwrite the UI's rows.
- For profiler launches, select the binary by `rocprofvis_profiler_tool_t`, never by a caller-supplied path.

## Jobs and ownership

- Submit work through `JobSystem::Get().IssueJob` with a [controller `Future`](src/rocprofvis_controller_future.h). Waiting on another job in the same pool can deadlock it.
- Capture scalars and strings by value, converting `const char*` to `std::string`. Referenced outputs must outlive the job.
- A successful `rocprofvis_controller_future_wait` means the job finished. Read `kRPVControllerFutureResult` to find out whether it succeeded.
- Check `IsCancelled()` in jobs. Don't free resources until the job finishes. Pair `AddDependentFuture` with `RemoveDependentFuture` before freeing the database future.
- Release slices, temporary tables and built query strings on every exit path, including errors and cancellation.
- Allocate and free `Event`, `Sample` and `SampleLOD` through `MemoryManager`. Register arrays with `EnterArrayOwnership` to prevent eviction while their contents are in use.
- `SegmentTimeline::FetchSegments` only visits resident segments. Use `Track::FetchSegments` to load missing ranges.

## Tests

Cover new properties through the public API in [tests/](tests/). Run the controller suites with CTest `-R '^roc-optiq-controller-'`. Tests that modify a trace should use [TemporaryDatabase](tests/rocprofvis_controller_test_database.h), as in this single Catch2 case:

```sh
build/macos-debug/src/controller/roc-optiq-controller-system-tests "Summary accepts populated and empty time ranges"
```
