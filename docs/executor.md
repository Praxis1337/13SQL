# Executor

Author: Zakariae Tafjouti (`x86byte`)

This document describes the execution layer as implemented in 13SQL.

## Scope

The execution layer runs beneath the `db::Database` facade and sits between the planner and the pager:

`parser -> planner -> portal -> executor -> query_renderer`

It owns:

- Executing physical plan nodes produced by `planner::QueryPlanner`
- Translating catalog schemas and string literals into storage-engine types
- Reading and writing 4 KB slotted pages through `pager::Pager`
- Evaluating `WHERE` predicates and applying column projection
- Rewriting table pages during `ALTER TABLE` schema evolution
- Managing query lifecycle through `portal::Portal`
- Printing `QueryResult` values to stdout via `QueryRenderer`

It does not handle parsing, planning, optimization, buffer pool caching, transactions, locking, WAL, or index scans.

## Source files

- `src/include/database.hpp` and `src/backend/database.cpp`: `db::Database` public API and `db::executor` alias for `::executar`
- `src/include/executor/executor.hpp` and `src/backend/executor/executor.cpp`: `executar::QueryResult` and `executar::Executor`
- `src/backend/executor/page_ops.hpp`: raw-buffer slotted-page helpers and row size/free helpers
- `src/include/executor/portal.hpp` and `src/backend/executor/portal.cpp`: `portal::Portal` lifecycle wrapper
- `src/include/executor/query_renderer.hpp` and `src/backend/executor/query_renderer.cpp`: stdout formatter

Note: the underlying namespace is `executar` and is also exposed as `db::executor` through `src/include/database.hpp`.

## Core types

### `executar::QueryResult`

Holds the output of a single execution:

- `column_names`: `std::vector<std::string>`
- `rows`: `std::vector<std::vector<ColumnValue>>`

`QueryResult` is move-only (copy constructor and copy assignment are deleted). Its destructor iterates over every cell in `rows` and calls `delete[]` on any non-null `DATA_TYPE::VARCHAR` buffer.

### `executar::Executor`

Constructed with `catalog::Catalog* catalog` and `const std::string& data_dir`.

Internal state:

- `catalog_`: non-owning pointer used for schema lookups, `CREATE TABLE`, and `UpdateTableSchema`
- `data_dir_`: directory containing table data files
- `pagers_`: `std::map<std::string, std::unique_ptr<pager::Pager>>`, lazily opened on first access per table at `<data_dir>/<table_name>.db` and kept open for the lifetime of the executor

`Execute(planner::AbstractPlanNode* plan)` dispatches on `plan->GetType()`:

- `PlanNodeType::PROJECT` -> `ExecuteProject`
- `PlanNodeType::INSERT` -> `ExecuteInsert`
- `PlanNodeType::CREATE_TABLE` -> `ExecuteCreateTable`
- `PlanNodeType::SHOW` -> `ExecuteShow`
- `PlanNodeType::DELETE` -> `ExecuteDelete`
- `PlanNodeType::UPDATE` -> `ExecuteUpdate`
- `PlanNodeType::ALTER_TABLE` -> `ExecuteAlterTable`

Any other node type throws `std::runtime_error`. `SEQ_SCAN` is only executed as the child of a `PROJECT` node.

### `portal::Portal`

Wraps execution in three states (`PortalState::READY`, `PortalState::RUNNING`, `PortalState::DONE`):

- `Start(std::unique_ptr<planner::AbstractPlanNode> plan)`: takes ownership of the plan and sets state to `READY`
- `Run(executar::Executor& executor, executar::QueryResult& result)`: throws if no plan is set, calls `executor.Execute(plan_.get())`, sets state to `RUNNING`, immediately calls `Close()`, and returns `false`
- `Close()`: releases the plan via `reset()` and sets state to `DONE`

Cursor pagination is not implemented yet; `Run()` materializes the full result in one call.

### `QueryRenderer`

Static helper `QueryRenderer::render(const executar::QueryResult& result)`:

- Prints `(empty set)` if `column_names` is empty
- Converts each cell to a string (`INT32` via `std::to_string`, `FLOAT64` via `std::to_string`, `BOOL` as `"true"` or `"false"`, `VARCHAR` from `(str, size)` or `""` if null, fallback `"NULL"`)
- Computes column widths across headers and valid rows, then prints header row, `-+-` divider, and data rows separated by ` | `
- Prints `(0 rows in set)` if `rows` is empty
- Logs `[Runtime Error] Mismatched column count.` to `stderr` and skips any row whose size differs from `column_names.size()`

## Operators

### `ExecuteProject` and `ExecuteSeqScan`

1. `ExecuteProject` reads `plan->GetChildAt(0)` and throws if null or not `PlanNodeType::SEQ_SCAN`.
2. `ExecuteSeqScan` copies projected column names into `result.column_names`.
3. It loads the table schema, builds the storage schema, opens the table pager, and resolves all projected column indices before scanning (so an unknown column fails immediately with no partial allocations).
4. For each `page_id` from `0` to `pager.page_count() - 1`:
   - Reads the 4 KB page into a stack buffer and skips pages where `magic != PAGE_MAGIC` (`0x13514C`).
   - Iterates over live slots (`slot.offsetAndFlag & FLAG_MASK`).
   - Deserializes the row with `deserializeRow`.
   - Evaluates `WHERE` predicates if present; on mismatch or exception, calls `FreeValues` before moving on or rethrowing.
   - Deep-copies each projected column via `CloneColumnValue`, frees the full deserialized row, and appends `projected_row` to `result.rows`.

### `ExecuteInsert`

1. Loads the catalog schema, builds the storage schema, and opens the table pager.
2. For each row in `plan->GetRawValues()`:
   - Checks column count against the schema.
   - Validates `VARCHAR` length against `col.size` and converts each literal via `StringToColumnValue` (freeing already-allocated `VARCHAR` buffers on error).
   - Computes serialized byte size via `GetRowSerializedSize` and checks it fits inside one 4 KB page (`size + sizeof(Slot) + sizeof(PageHeader) <= PAGE_SIZE`).
   - Serializes into a `PAGE_SIZE` buffer via `serializeRow` and frees the temporary `ColumnValue` vector.
   - Calls `AppendSerializedRow`, which appends to the last page if initialized and large enough, or allocates and initializes a new page.
3. Returns `rows_inserted` (`INT32`).

### `ExecuteCreateTable`

1. Calls `catalog_->CreateTable(table_name, columns)`. With `DiskCatalog`, writes `<data_dir>/<table_name>.schema` and caches it; throws if the table already exists.
2. Returns a single-column (`success`), single-row `VARCHAR` result with `"table '<name>' created"`, heap-allocated to the exact message length.

### `ExecuteShow`

- `IsShowTables() == true`: returns one column (`Table Name`) populated from `catalog_->GetTableNames()`.
- Otherwise: loads the table schema and returns three `VARCHAR` columns (`Column Name`, `Type`, `Size`).

### `ExecuteDelete`

1. Iterates all pages with `PAGE_MAGIC`.
2. Deserializes each live slot, evaluates predicates (or deletes every live row when no predicates exist), and frees the deserialized values.
3. Clears `FLAG_MASK` (`slot.offsetAndFlag &= ~FLAG_MASK`) for matching slots (logical/lazy delete), marks the page dirty, and writes each modified page once.
4. Returns `rows_deleted` (`INT32`).

### `ExecuteUpdate`

1. Resolves every `SET` assignment column against the schema and validates/converts every literal upfront before modifying any page. Rejects unknown columns, non-string literals assigned to `VARCHAR`, oversized `VARCHAR` values, and invalid numeric/boolean literals.
2. Scans all pages with `PAGE_MAGIC`. For each matching live row:
   - Replaces assigned columns (freeing overwritten `VARCHAR` buffers) while leaving all other columns unchanged.
   - Serializes the updated row and frees the temporary values.
   - If `new_size <= slot.size`, overwrites the payload in place and updates `slot.size`.
   - If the row grew (`new_size > slot.size`), clears `FLAG_MASK` on the old slot and queues the serialized row in `relocated_rows` so the scan never revisits a newly appended row.
3. Writes dirty pages back during the scan, then inserts all queued rows via `AppendSerializedRow`.
4. Returns `rows_updated` (`INT32`).

### `ExecuteAlterTable`

1. Validates the operation against the current catalog schema (`ADD_COLUMN` rejects duplicates; `DROP_COLUMN` rejects missing columns and dropping the last remaining column).
2. Builds `new_cat_schema` and `new_storage`.
3. Reads every live row across all existing pages using `old_storage`:
   - `ADD_COLUMN`: appends `DefaultColumnValue(type)` (`0`, `0.0`, `false`, or `""`).
   - `DROP_COLUMN`: omits the dropped column (freeing its buffer if `VARCHAR`).
   - Re-serializes into fresh 4 KB page buffers (`InitPageHeader` + `InsertRowIntoPage`).
4. Writes all new pages starting at page 0 and zeroes any trailing stale pages above `new_pages.size() - 1` so future scans skip them cleanly.
5. Calls `catalog_->UpdateTableSchema(table_name, new_cols)`. `DiskCatalog` writes `<table_name>.schema.tmp` and renames it over `<table_name>.schema`.
6. Returns `success` (`"table '<name>' altered"`).

## Type conversion and schema mapping

`BuildStorageSchema` maps catalog types to storage types:

- `catalog::DataType::INT32` -> `DATA_TYPE::INT32`
- `catalog::DataType::FLOAT64` -> `DATA_TYPE::FLOAT64`
- `catalog::DataType::VARCHAR` -> `DATA_TYPE::VARCHAR` (`max_size = static_cast<uint16_t>(col.size)`)
- `catalog::DataType::BOOLEAN` -> `DATA_TYPE::BOOL`

`StringToColumnValue` parses insert and update literals:

- `INT32`: `std::stoi` with full-string consumption check (`pos == str.size()`)
- `FLOAT64`: `std::stod` with full-string check and `std::isfinite`
- `VARCHAR`: heap-allocates `len + 1` bytes, copies `str`, and null-terminates
- `BOOLEAN`: case-insensitive `"true"`/`"1"` and `"false"`/`"0"`

## Predicate evaluation

`EvaluatePredicate` evaluates a conjunction (`AND`) of `planner::PredicateInfo` entries and short-circuits on the first `false`.

- `INT32`: `std::stoi` with full-string check; supports `=`, `!=`, `<`, `<=`, `>`, `>=`
- `FLOAT64`: `std::stod` with full-string and `std::isfinite` checks; supports `=`, `!=`, `<`, `<=`, `>`, `>=`
- `BOOL`: case-insensitive `"true"`/`"1"` and `"false"`/`"0"`; supports `=` and `!=`
- `VARCHAR`: requires `is_string_literal == true`; `std::string::compare`; supports `=`, `!=`, `<`, `<=`, `>`, `>=`

`ExtractPredicates` in `src/planner/query_planner.cpp` flips comparison operators when a literal appears on the left-hand side (`10 < id` becomes `id > 10`) and throws if a `WHERE` clause cannot be parsed as `column OP literal` (or `AND` conjunctions of those).

## Page layout and `page_ops.hpp`

Pages are 4096 bytes (`PAGE_SIZE = 0x1000`). Valid executor pages begin with `PAGE_MAGIC = 0x13514C`.

`PageHeader` at offset 0 stores `magic`, `header_version` (`1`), `flags` (`0`), `page_id`, `table_id` (`0`), `slot_end_offset`, and `data_free_start_offset`. Slots grow forward from `sizeof(PageHeader)`; each `Slot` holds `offsetAndFlag` (bit 15 = `FLAG_MASK = 0x8000`, bits 0..14 = `OFFSET_MASK = 0x7FFF`) and `size` (`uint16_t`). Row payloads grow backward from `PAGE_SIZE`.

Rows are packed sequentially by `serializeRow` (`src/storage_engine/row_storage.cpp`) in native endianness with no padding or null bitmap. `INT32` is 4 bytes, `FLOAT64` is 8 bytes, `BOOL` is 1 byte, and `VARCHAR` is a `uint16_t` byte length followed by raw bytes.

`page_ops.hpp` provides `GetRowSerializedSize`, `FreeValues`, `InitPageHeader`, `IsPageInitialized`, `GetPageFreeSpace`, `InsertRowIntoPage`, and `GetValidRows`.

## Memory ownership

- `deserializeRow` heap-allocates `char[len + 1]` for every `VARCHAR` column.
- `ExecuteSeqScan`, `ExecuteInsert`, `ExecuteUpdate`, `ExecuteDelete`, and `ExecuteAlterTable` call `FreeValues` (or per-value `delete[]`) on both normal and exception paths.
- `QueryResult::~QueryResult` releases all remaining `VARCHAR` buffers returned to callers.

## Known limitations

- `BufferPool` is not wired into `Executor`; page I/O goes directly through `pager::Pager`.
- `page_ops.hpp` duplicates slotted-page logic alongside the `Page` class in `src/storage_engine/row_storage_format.cpp`.
- `AppendSerializedRow` only inspects the last page (`page_count - 1`). Free space from deleted or relocated slots on earlier pages is not reclaimed until an `ALTER TABLE` rewrite occurs; there is no standalone `VACUUM`.
- `ExecuteAlterTable` buffers rewritten pages in memory before writing them back and does not truncate the underlying `.db` file (trailing stale pages are zeroed).
- `WHERE` supports flat `AND` conjunctions of `column OP literal` only (no `OR`, `NOT`, parentheses, arithmetic expressions, or column-to-column comparisons).
- `ExecuteUpdate` and `ExecuteDelete` are not wrapped in transactions; if an error occurs mid-statement after earlier pages were written, prior page writes remain on disk.
- No `DROP TABLE`, `EXPLAIN`, `JOIN`, `ORDER BY`, `LIMIT`, aggregation, concurrency control, WAL, or indexes.
