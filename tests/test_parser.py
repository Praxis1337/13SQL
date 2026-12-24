"""
Integration tests for the 13SQL parser and AST.
Runs the compiled binary with SQL input via stdin or temp files,
asserts on stdout (parsed commands) and stderr (errors).
"""

import os
import subprocess
import tempfile
import unittest

BIN = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "bin", "13sql"))


def run_sql(sql: str, *, via_file: bool = False) -> subprocess.CompletedProcess:
    """Feed SQL to the 13sql binary inside an isolated temp dir."""
    with tempfile.TemporaryDirectory() as workdir:
        if via_file:
            with tempfile.NamedTemporaryFile(
                mode="w", suffix=".sql", dir=workdir, delete=False
            ) as f:
                f.write(sql)
                f.flush()
                return subprocess.run(
                    [BIN, f.name],
                    capture_output=True,
                    text=True,
                    timeout=5,
                    cwd=workdir,
                )
        return subprocess.run(
            [BIN],
            input=sql,
            capture_output=True,
            text=True,
            timeout=5,
            cwd=workdir,
        )


def output_lines(result: subprocess.CompletedProcess) -> list[str]:
    """Return parsed command summary lines from stdout."""
    prefixes = (
        "CREATE_TABLE ",
        "INSERT_INTO ",
        "SELECT ",
        "SHOW ",
        "DELETE FROM ",
        "UPDATE ",
        "ALTER_TABLE ",
        "UNKNOWN_COMMAND",
    )
    return [
        l
        for l in result.stdout.strip().splitlines()
        if l.startswith(prefixes)
    ]


# ---------------------------------------------------------------------------
# CREATE TABLE
# ---------------------------------------------------------------------------
class TestCreateTable(unittest.TestCase):
    def test_basic(self):
        r = run_sql("CREATE TABLE users;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["CREATE_TABLE users"])

    def test_case_insensitive(self):
        r = run_sql("create table Foo;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["CREATE_TABLE Foo"])

    def test_mixed_case(self):
        r = run_sql("CrEaTe TaBlE bar;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["CREATE_TABLE bar"])

    def test_preserves_table_name_case(self):
        r = run_sql("CREATE TABLE MyTable;")
        self.assertEqual(r.returncode, 0)
        self.assertIn("MyTable", r.stdout)

    def test_extra_whitespace(self):
        r = run_sql("  CREATE   TABLE   t  ;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["CREATE_TABLE t"])


# ---------------------------------------------------------------------------
# INSERT INTO
# ---------------------------------------------------------------------------
class TestInsert(unittest.TestCase):
    def test_single_int(self):
        r = run_sql("INSERT INTO t VALUES (42);")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["INSERT_INTO t (int:42)"])

    def test_single_string(self):
        r = run_sql("INSERT INTO t VALUES ('hello');")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["INSERT_INTO t (str:hello)"])

    def test_mixed_values(self):
        r = run_sql("INSERT INTO t VALUES (1, 'two', 3);")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(
            output_lines(r), ["INSERT_INTO t (int:1, str:two, int:3)"]
        )

    def test_multiple_strings(self):
        r = run_sql("INSERT INTO t VALUES ('a', 'b', 'c');")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(
            output_lines(r), ["INSERT_INTO t (str:a, str:b, str:c)"]
        )

    def test_multiple_ints(self):
        r = run_sql("INSERT INTO t VALUES (10, 20, 30);")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(
            output_lines(r), ["INSERT_INTO t (int:10, int:20, int:30)"]
        )

    def test_case_insensitive(self):
        r = run_sql("insert into tbl values (7);")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["INSERT_INTO tbl (int:7)"])

    def test_preserves_table_name(self):
        r = run_sql("INSERT INTO Orders VALUES (1);")
        self.assertEqual(r.returncode, 0)
        self.assertIn("Orders", r.stdout)


# ---------------------------------------------------------------------------
# SELECT
# ---------------------------------------------------------------------------
class TestSelect(unittest.TestCase):
    def test_basic(self):
        r = run_sql("SELECT * FROM users;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["SELECT * FROM users"])

    def test_case_insensitive(self):
        r = run_sql("select * from tbl;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["SELECT * FROM tbl"])

    def test_preserves_table_name(self):
        r = run_sql("SELECT * FROM MyData;")
        self.assertEqual(r.returncode, 0)
        self.assertIn("MyData", r.stdout)

    def test_extra_whitespace(self):
        r = run_sql("  SELECT  *  FROM  t  ;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["SELECT * FROM t"])


# ---------------------------------------------------------------------------
# Multi-statement
# ---------------------------------------------------------------------------
class TestMultiStatement(unittest.TestCase):
    def test_three_commands(self):
        sql = "CREATE TABLE t;\nINSERT INTO t VALUES (1);\nSELECT * FROM t;"
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        lines = output_lines(r)
        self.assertEqual(len(lines), 3)
        self.assertEqual(lines[0], "CREATE_TABLE t")
        self.assertEqual(lines[1], "INSERT_INTO t (int:1)")
        self.assertEqual(lines[2], "SELECT * FROM t")

    def test_all_on_one_line(self):
        sql = "CREATE TABLE a; INSERT INTO a VALUES (1); SELECT * FROM a;"
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(len(output_lines(r)), 3)

    def test_repeated_selects(self):
        sql = "SELECT * FROM x;\nSELECT * FROM y;\nSELECT * FROM z;"
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        lines = output_lines(r)
        self.assertEqual(lines, [
            "SELECT * FROM x",
            "SELECT * FROM y",
            "SELECT * FROM z",
        ])

    def test_order_preserved(self):
        sql = (
            "INSERT INTO t VALUES (1);\n"
            "CREATE TABLE t;\n"
            "SELECT * FROM t;\n"
            "INSERT INTO t VALUES (2);"
        )
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        lines = output_lines(r)
        self.assertEqual(len(lines), 4)
        self.assertTrue(lines[0].startswith("INSERT_INTO"))
        self.assertTrue(lines[1].startswith("CREATE_TABLE"))
        self.assertTrue(lines[2].startswith("SELECT"))
        self.assertTrue(lines[3].startswith("INSERT_INTO"))


# ---------------------------------------------------------------------------
# Comments
# ---------------------------------------------------------------------------
class TestComments(unittest.TestCase):
    def test_line_comment_before(self):
        sql = "-- this is a comment\nCREATE TABLE t;"
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["CREATE_TABLE t"])

    def test_line_comment_after(self):
        sql = "CREATE TABLE t; -- trailing comment"
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["CREATE_TABLE t"])

    def test_line_comment_between(self):
        sql = "CREATE TABLE a;\n-- skip this\nSELECT * FROM b;"
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(len(output_lines(r)), 2)

    def test_block_comment_inline(self):
        sql = "CREATE /* ignored */ TABLE t;"
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["CREATE_TABLE t"])

    def test_block_comment_multiline(self):
        sql = "/* this\nis\na\ncomment */\nSELECT * FROM t;"
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["SELECT * FROM t"])

    def test_only_comments(self):
        sql = "-- nothing here\n/* also nothing */"
        r = run_sql(sql)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), [])


# ---------------------------------------------------------------------------
# File-based input
# ---------------------------------------------------------------------------
class TestFileInput(unittest.TestCase):
    def test_from_file(self):
        sql = "CREATE TABLE f;\nINSERT INTO f VALUES (99);\nSELECT * FROM f;"
        r = run_sql(sql, via_file=True)
        self.assertEqual(r.returncode, 0)
        lines = output_lines(r)
        self.assertEqual(len(lines), 3)
        self.assertEqual(lines[0], "CREATE_TABLE f")
        self.assertEqual(lines[1], "INSERT_INTO f (int:99)")
        self.assertEqual(lines[2], "SELECT * FROM f")

    def test_nonexistent_file(self):
        r = subprocess.run(
            [BIN, "/tmp/no_such_file_13sql.sql"],
            capture_output=True, text=True, timeout=5,
        )
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("error", r.stderr.lower())


# ---------------------------------------------------------------------------
# Empty / whitespace input
# ---------------------------------------------------------------------------
class TestEmptyInput(unittest.TestCase):
    def test_empty_string(self):
        r = run_sql("")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), [])

    def test_whitespace_only(self):
        r = run_sql("   \n\n\t  \n")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), [])

    def test_stray_semicolons(self):
        r = run_sql(";;;\n;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), [])


# ---------------------------------------------------------------------------
# Error cases
# ---------------------------------------------------------------------------
class TestErrors(unittest.TestCase):
    def test_missing_semicolon(self):
        r = run_sql("CREATE TABLE t")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("error", r.stderr.lower())

    def test_unsupported_command(self):
        r = run_sql("EXPLAIN SELECT * FROM t;")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("error", r.stderr.lower())

    def test_delete_parsed(self):
        r = run_sql("DELETE FROM t WHERE id = 1;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["DELETE FROM t"])

    def test_update_parsed(self):
        r = run_sql("UPDATE t SET x = 2 WHERE id = 1;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["UPDATE t"])

    def test_alter_add_parsed(self):
        r = run_sql("ALTER TABLE t ADD COLUMN age INT32;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["ALTER_TABLE t ADD age"])

    def test_alter_drop_parsed(self):
        r = run_sql("ALTER TABLE t DROP COLUMN age;")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["ALTER_TABLE t DROP age"])

    def test_float_and_bool_literals(self):
        r = run_sql("INSERT INTO t VALUES (19.99, true, false, -3.5);")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(
            output_lines(r),
            ["INSERT_INTO t (float:19.99, bool:true, bool:false, float:-3.5)"],
        )

    def test_drop_unsupported(self):
        r = run_sql("DROP TABLE t;")
        self.assertNotEqual(r.returncode, 0)

    def test_missing_table_name_create(self):
        r = run_sql("CREATE TABLE;")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("error", r.stderr.lower())

    def test_missing_table_name_select(self):
        r = run_sql("SELECT * FROM;")
        self.assertNotEqual(r.returncode, 0)

    def test_missing_values_keyword(self):
        r = run_sql("INSERT INTO t (1, 2);")
        self.assertNotEqual(r.returncode, 0)

    def test_missing_parens(self):
        r = run_sql("INSERT INTO t VALUES 1, 2;")
        self.assertNotEqual(r.returncode, 0)

    def test_missing_closing_paren(self):
        r = run_sql("INSERT INTO t VALUES (1, 2;")
        self.assertNotEqual(r.returncode, 0)

    def test_extra_tokens_after_create(self):
        r = run_sql("CREATE TABLE t extra;")
        self.assertNotEqual(r.returncode, 0)

    def test_extra_tokens_after_select(self):
        r = run_sql("SELECT * FROM t extra;")
        self.assertNotEqual(r.returncode, 0)

    def test_unterminated_block_comment(self):
        r = run_sql("/* never closed\nSELECT * FROM t;")
        self.assertNotEqual(r.returncode, 0)

    def test_empty_values(self):
        r = run_sql("INSERT INTO t VALUES ();")
        self.assertNotEqual(r.returncode, 0)

    def test_select_without_star(self):
        r = run_sql("SELECT FROM t;")
        self.assertNotEqual(r.returncode, 0)

    def test_insert_missing_into(self):
        r = run_sql("INSERT t VALUES (1);")
        self.assertNotEqual(r.returncode, 0)

    def test_error_reports_line_number(self):
        sql = "CREATE TABLE a;\nCREATE TABLE;"
        r = run_sql(sql)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("line 2", r.stderr)

    def test_error_on_second_statement(self):
        sql = "SELECT * FROM ok;\nGARBAGE;"
        r = run_sql(sql)
        self.assertNotEqual(r.returncode, 0)

    def test_valid_then_unterminated(self):
        sql = "CREATE TABLE ok;\nSELECT * FROM"
        r = run_sql(sql)
        self.assertNotEqual(r.returncode, 0)


# ---------------------------------------------------------------------------
# Literal edge cases
# ---------------------------------------------------------------------------
class TestLiterals(unittest.TestCase):
    def test_zero(self):
        r = run_sql("INSERT INTO t VALUES (0);")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["INSERT_INTO t (int:0)"])

    def test_large_int(self):
        r = run_sql("INSERT INTO t VALUES (999999999);")
        self.assertEqual(r.returncode, 0)
        self.assertIn("int:999999999", r.stdout)

    def test_empty_string_literal(self):
        r = run_sql("INSERT INTO t VALUES ('');")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(output_lines(r), ["INSERT_INTO t (str:)"])

    def test_string_with_spaces(self):
        r = run_sql("INSERT INTO t VALUES ('hello world');")
        self.assertEqual(r.returncode, 0)
        self.assertIn("str:hello world", r.stdout)

    def test_escaped_quote_in_string(self):
        r = run_sql(r"INSERT INTO t VALUES ('it\'s');")
        self.assertEqual(r.returncode, 0)
        self.assertIn("str:it's", r.stdout)

    def test_many_values(self):
        vals = ", ".join(str(i) for i in range(10))
        r = run_sql(f"INSERT INTO t VALUES ({vals});")
        self.assertEqual(r.returncode, 0)
        for i in range(10):
            self.assertIn(f"int:{i}", r.stdout)


if __name__ == "__main__":
    unittest.main()
