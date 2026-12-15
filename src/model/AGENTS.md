# Model (`src/model/`)

## API and lifetimes

- Use [rocprofvis_c_interface.h](inc/rocprofvis_c_interface.h) from C/C++. Keep preprocessor conditions out of `rocprofvis_interface.h` and `rocprofvis_interface_types.h`: [CFFI](python/rocprofvis_cffi_build.py) reads them directly.
- Use the `rocprofvis_dm_get_property_as_*` overloads with an output pointer and check their status. The value-only overloads return zero or null on failure.
- Select the system or compute API with `rocprofvis_db_identify_type`. Calling the wrong one can assert.
- Register workers with the model's [`Future::SetWorker`](src/database/rocprofvis_db_future.h). Check `Interrupted()` in long SQLite callbacks and pair every successful `GetConnection` with `ReleaseConnection`, including on cancellation.
- `Database::BindTrace` retains a pointer to the callback table. Keep it alive and don't change callbacks after binding.
- The slice pool owns `EventRecord` and `PmcRecord`; never `delete` them. Add strings through `Trace::AddString` to keep the lookup index in sync.

## Queries and cached tables

- Build SQL with `Builder`, `QueryFactory` or `ComputeQueryFactory`. Use `CreateSQLTable` for table creation and `FilterExpression` / `PackedTable` for in-memory filtering and aggregation.
- Register nullable callback columns in the adapter's `s_null_data_exception*` maps.
- For a new cached table, add a `roc_optiq_tables` entry in [rocprofvis_db_version.h](src/database/rocprofvis_db_version.h) and its trim policy, dependencies and version in [rocprofvis_db_version.cpp](src/database/rocprofvis_db_version.cpp).
- On schema changes, bump the matching `kRocOptiqTableVersion*` and test reopening a previously cached trace as well as opening a fresh one.

## Tests

- Use CTest `-R '^datamodel-'` for [model tests](src/tests/). `datamodel-system-tests` runs against both `.rpd` and `.db` fixtures; `datamodel-compute-tests` uses a compute trace.
- Profiler Hub requires `-DROCPROFVIS_ENABLE_PROFILER_HUB=ON` and network access at configure time, even in experimental builds.
