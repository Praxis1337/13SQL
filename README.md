# 13SQL

An embedded relational database engine written in C and C++17.

13SQL builds both a CLI executable (`bin/13sql`) and a static engine library (`build/lib13sql.a`) exposing the `db::Database` API (`src/include/database.hpp`). Tables are stored as 4 KB slotted-page `.db` files inside `./data`, with plain-text `.schema` files for catalog metadata.

## Supported SQL

- `CREATE TABLE name (col type, ...);` with `INT` (`INT32`, `INTEGER`), `FLOAT` (`FLOAT64`, `DOUBLE`, `REAL`), `VARCHAR` (`TEXT`), and `BOOL` (`BOOLEAN`)
- `INSERT INTO name VALUES (...);` with integer, float, boolean (`true`/`false`), and single-quoted string literals
- `SELECT * FROM name [WHERE ...];` and column projection `SELECT c1, c2 FROM name [WHERE ...];`
- `UPDATE name SET col = literal [, ...] [WHERE ...];`
- `DELETE FROM name [WHERE ...];`
- `ALTER TABLE name ADD [COLUMN] col type;` and `ALTER TABLE name DROP [COLUMN] col;`
- `SHOW TABLES;` and `SHOW TABLE name;`
- `WHERE` predicates with `AND` and `=`, `!=`, `<>`, `<`, `<=`, `>`, `>=` (either `column OP literal` or `literal OP column`)
- Interactive REPL with history and dot commands (`.tables`, `.schema <table>`, `.clear`, `.help`, `.exit`)

Not implemented yet:

- `DROP TABLE`, `EXPLAIN`
- `OR`, `NOT`, joins, ordering, limits, and aggregation
- B+ tree indexing, buffer pool integration in the executor, transactions, and WAL

## Requirements

- C++17 compiler (`g++` or `clang++`)
- C17 compiler (`gcc` or `clang`)
- GNU `make`
- `python3` (for `tests/test_parser.py` and `tests/generate_big_table.py`)

## Build and test

```sh
make            # build release binary at bin/13sql
make lib        # build static library at build/lib13sql.a
make debug      # build ASan + UBSan binary at bin/13sql-debug
make test       # build and run unit tests, SQL integration test, and parser tests
make clean      # remove build artifacts
```

To build with Clang:

```sh
make CC=clang CXX=clang++
```

To install the binary, static library, and headers (defaults to `PREFIX=/usr/local`):

```sh
make install PREFIX=/usr/local
make uninstall PREFIX=/usr/local
```

Formatting and static analysis:

```sh
make format
make format-check
make tidy
```

## Usage

Run a SQL file:

```sh
./bin/13sql script.sql
```

Pipe SQL over stdin:

```sh
printf "CREATE TABLE t (id INT);\nINSERT INTO t VALUES (1);\nSELECT * FROM t;\n" | ./bin/13sql
```

Start the interactive REPL:

```sh
./bin/13sql
```

Flags:

- `-h`, `--help`: print usage and exit
- `-V`, `--version`: print version and exit
- `-v`, `--verbose`: print source line, tokens, and AST for each statement (requires a file or piped stdin)

## Example

```sql
CREATE TABLE users (id INT, name VARCHAR, score FLOAT64, active BOOL);
SHOW TABLES;
SHOW TABLE users;
INSERT INTO users VALUES (1, 'Alice', 95.5, true);
INSERT INTO users VALUES (2, 'Bob', 80.0, false);
UPDATE users SET score = 88.25, active = true WHERE id = 2;
SELECT id, name, score FROM users WHERE active = true AND id >= 1;
ALTER TABLE users ADD COLUMN age INT32;
ALTER TABLE users DROP COLUMN score;
DELETE FROM users WHERE id = 2;
SELECT * FROM users;
```

## Repository layout

- `src/main.cpp`: CLI flags, file/stdin runner, and interactive REPL (calls `db::Database` and `QueryRenderer`)
- `src/include/database.hpp` and `src/backend/database.cpp`: `db::Database` facade and `db::` namespace aliases (`db::catalog`, `db::planner`, `db::executor`, `db::storage::pager`)
- `src/cli/`: line editing and history (`linenoise.c`)
- `src/parser/`: splitter, tokenizer, AST definitions, and parser
- `src/planner/`: AST-to-plan translation, type parsing, and predicate extraction
- `src/backend/executor/`: executor operators, `page_ops.hpp`, portal, and result renderer
- `src/backend/storage/pager/`: 4 KB page file I/O
- `src/storage_engine/`: row binary serialization, slotted-page class, and buffer pool
- `src/include/`: public headers for catalog, planner, executor, pager, database, and `13sql.hpp`
- `src/index/`: placeholder for indexing
- `tests/`: unit tests (`test_engine.cpp`, `test_buffer_pool.cpp`, `test_query_renderer.cpp`, `PAGER_TEST/test_pager.cpp`), parser tests (`test_parser.py`), SQL scripts, and stress-test generator
- `docs/`: design and module documentation
- `.github/workflows/`: CI and release workflows

## Documentation

- [Executor](docs/executor.md)
- [Parser pipeline](src/parser/README.md)
- [Parsing notes](docs/parsing.md)
- [Storage engine](docs/storage_engine.md)
- [Indexing (B, B+ Trees)](<docs/indexing(B, B+ Trees).md>)
- [Transaction manager](docs/transaction_manager.md)
- [Write-ahead log](docs/write_ahead_log.md)

## License

MIT. See [LICENSE](LICENSE).
