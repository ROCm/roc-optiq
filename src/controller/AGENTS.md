# AGENTS.md - src/controller (C ABI, async jobs, caches)

Use this when changing `src/controller/`. The root `AGENTS.md` still applies.

## Reuse before writing

| Need | Use |
|---|---|
| Run work asynchronously | `JobSystem::Get().IssueJob` with a `Future` (`rocprofvis_controller_job_system.h`, `rocprofvis_controller_future.h`) |
| Typed call arguments and results | `Arguments`, `Array`, `Data` |
| Interned strings | `StringTable` |
| Checked handle casts | `Reference<>` (`rocprofvis_controller_reference.h`) |
| Per-type 64-bit IDs | `IdGenerator<T>` (`rocprofvis_controller_id.h`) |
| Pooled events and samples | `MemoryManager` (`system/rocprofvis_controller_mem_mgmt.h`) |
| Walk resident segments, load missing ranges | `SegmentTimeline::FetchSegments`, `Track::FetchSegments` |
| A cross-cutting analysis | `Analysis`, with a `rocprofvis_analysis_*` entry point in `inc/rocprofvis_controller_analysis.h`, not the system or compute modules |
| SQL | The model's builders (`rocprofvis_db_build_table_query`, `rocprofvis_db_build_compute_query`) |

## Rules

- Async work goes only through `JobSystem::Get().IssueJob` and a `Future`; don't add other threads (the existing ones, the `MemoryManager` LRU thread and the SSH profiler executor's worker, each own their shutdown). Never wait on a future inside a job: the pool deadlocks.
- Job lambdas copy scalars and strings (turn a `const char*` into a `std::string`); anything captured by reference, such as an output array, must outlive the future.
- Cancel is best-effort: jobs check `IsCancelled()`, and a cancelled future must still finish before it is freed. Call `RemoveDependentFuture` before freeing a DB future added with `AddDependentFuture`.
- Free model slices, temporary tables, and built query strings on every exit path, including cancel and error.
- `Event`, `Sample`, and `SampleLOD` are pooled: allocate and free them through `MemoryManager`, never `new`/`delete`. Arrays holding them need `EnterArrayOwnership`, or the LRU thread evicts them.
- Cast handles with `Reference<>`, never `reinterpret_cast`.
- The ABI is untyped: values go through `rocprofvis_controller_get_*` / `set_*` by property ID, so a wrong ID or type compiles and only fails at runtime (`kRocProfVisResultInvalidEnum` / `kRocProfVisResultInvalidType`). Check every result, and give each new property a controller test.
- Property IDs live in numeric banks: add new ones between the bank's `__kRPV...First` / `...Last` sentinels. Object-type and persisted enums are append-only.
- `rocprofvis_controller_get_string` neither null-terminates nor reports truncation; copy the length-query pattern in `DataProvider::GetString`.
- Scripts fetch through their own table from `rocprofvis_controller_table_alloc`, never the UI's `kRPVControllerSystemEventTable` / `kRPVControllerSystemSampleTable`. The Python bindings in `src/controller/src/python/` call only this public C ABI, and anything they expose to scripts follows `src/python/AGENTS.md`.
- Profiler launch: the binary comes from `rocprofvis_profiler_tool_t`, never a caller-supplied path.
