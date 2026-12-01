# AGENTS.md - src/model (SQLite trace I/O and data model)

Use this when changing `src/model/`. The root `AGENTS.md` still applies; the C API reference is `src/model/README.md`.

## Reuse before writing

| Need | Use |
|---|---|
| Build SQL | `Builder` (`rocprofvis_db_query_builder.h`), `QueryFactory`, `ComputeQueryFactory` |
| Create a table | `CreateSQLTable` (`rocprofvis_db_sqlite.h`) |
| Filter or aggregate rows in memory | `FilterExpression` (`rocprofvis_db_expression_filter.h`), `PackedTable` (`rocprofvis_db_packed_storage.h`) |
| A lock that reports contention | `TimedLock` (`rocprofvis_dm_base.h`) |
| Add a trace string | `Trace::AddString` |

## Rules

- New async entry points go through the model `Future` (`SetWorker`); long SQLite callbacks check `Interrupted()` so cancel works.
- Pair every `GetConnection` with `ReleaseConnection`, including on error paths.
- `EventRecord` and `PmcRecord` belong to slice memory pools; never `delete` them.
- A new derived table needs a `roc_optiq_tables` entry with a trim type and dependency mask (`rocprofvis_db_version.h`). Changing one's schema means bumping its `kRocOptiqTableVersion*` constant, or existing traces keep stale cached data.
- New SQL callbacks register NULL-able columns in the `s_null_data_exception*` maps.
- System and compute databases have separate APIs and assert on each other's calls; branch on `rocprofvis_db_identify_type`.
