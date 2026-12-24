#include "database.hpp"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

static int g_passed = 0;
static int g_failed = 0;

static void check(bool cond, const std::string& msg) {
	if (!cond)
		throw std::runtime_error(msg);
}

static std::string make_temp_dir(const std::string& label) {
	fs::path p = fs::temp_directory_path() /
	             ("13sql_test_" + label + "_" + std::to_string(static_cast<long>(getpid())));
	fs::remove_all(p);
	fs::create_directories(p);
	return p.string();
}

struct TempDbGuard {
	std::string path;
	explicit TempDbGuard(const std::string& label) : path(make_temp_dir(label)) {}
	~TempDbGuard() {
		std::error_code ec;
		fs::remove_all(path, ec);
	}
};

static std::string cell_to_string(const ColumnValue& v) {
	switch (v.type) {
	case DATA_TYPE::INT32:
		return std::to_string(v.value.INT32);
	case DATA_TYPE::FLOAT64:
		return std::to_string(v.value.FLOAT64);
	case DATA_TYPE::BOOL:
		return v.value.BOOL ? "true" : "false";
	case DATA_TYPE::VARCHAR:
		if (!v.value.VARCHAR.str)
			return "";
		return std::string(v.value.VARCHAR.str, v.value.VARCHAR.size);
	}
	return "";
}

static bool throws_error(const std::function<void()>& fn) {
	try {
		fn();
	} catch (const std::exception&) {
		return true;
	}
	return false;
}

static void run_test(void (*fn)(), const std::string& name) {
	try {
		fn();
		std::cout << "[PASS] " << name << "\n";
		++g_passed;
	} catch (const std::exception& e) {
		std::cout << "[FAIL] " << name << " -> " << e.what() << "\n";
		++g_failed;
	}
}

static void test_create_show_and_errors() {
	TempDbGuard tmp("create_show");
	db::Database database(tmp.path);

	auto r1 = database.Execute(
	    "CREATE TABLE users (id INT32, name VARCHAR, score FLOAT64, active BOOL);");
	check(r1.size() == 1 && r1[0].rows.size() == 1, "create should return 1 row");
	check(cell_to_string(r1[0].rows[0][0]) == "table 'users' created", "unexpected create msg");

	check(throws_error([&]() { database.Execute("CREATE TABLE users (id INT);"); }),
	      "duplicate CREATE TABLE should throw");
	check(throws_error([&]() { database.Execute("CREATE TABLE bad (id BOGUS);"); }),
	      "invalid column type should throw");

	auto show_tables = database.Execute("SHOW TABLES;");
	check(show_tables[0].rows.size() == 1 && cell_to_string(show_tables[0].rows[0][0]) == "users",
	      "SHOW TABLES should list users");

	auto show_table = database.Execute("SHOW TABLE users;");
	check(show_table[0].rows.size() == 4, "SHOW TABLE should return 4 columns");
	check(cell_to_string(show_table[0].rows[2][1]) == "FLOAT64", "third column should be FLOAT64");

	check(throws_error([&]() { database.Execute("SHOW TABLE missing;"); }),
	      "SHOW TABLE on missing table should throw");

	// Long table name should not truncate or overflow
	std::string long_name(70, 'a');
	auto        long_res = database.Execute("CREATE TABLE " + long_name + " (id INT);");
	check(cell_to_string(long_res[0].rows[0][0]) == "table '" + long_name + "' created",
	      "long table name message mismatch");
}

static void test_insert_select_and_filters() {
	TempDbGuard tmp("insert_select");
	db::Database database(tmp.path);

	database.Execute("CREATE TABLE items (id INT, name VARCHAR, price FLOAT64, available BOOL);");
	database.Execute("INSERT INTO items VALUES (1, 'alpha', 9.5, true);");
	database.Execute("INSERT INTO items VALUES (2, 'beta', 20.25, false);");
	database.Execute("INSERT INTO items VALUES (3, 'gamma', -5.0, true);");

	auto all = database.Execute("SELECT * FROM items;");
	check(all[0].column_names.size() == 4, "expected 4 columns");
	check(all[0].rows.size() == 3, "expected 3 rows");
	check(std::fabs(all[0].rows[1][2].value.FLOAT64 - 20.25) < 1e-9, "FLOAT64 round-trip failed");
	check(all[0].rows[2][2].value.FLOAT64 == -5.0, "negative FLOAT64 failed");
	check(all[0].rows[0][3].value.BOOL == true, "BOOL true failed");
	check(all[0].rows[1][3].value.BOOL == false, "BOOL false failed");

	// Projection ordering
	auto proj = database.Execute("SELECT name, id FROM items WHERE available = true AND id >= 2;");
	check(proj[0].column_names.size() == 2 && proj[0].column_names[0] == "name" &&
	          proj[0].column_names[1] == "id",
	      "projection order mismatch");
	check(proj[0].rows.size() == 1 && cell_to_string(proj[0].rows[0][0]) == "gamma",
	      "filtered projection mismatch");

	// Comparison operators: !=, <>, <, <=, >, >=, flipped literal
	check(database.Execute("SELECT id FROM items WHERE id != 2;")[0].rows.size() == 2, "!= failed");
	check(database.Execute("SELECT id FROM items WHERE id <> 1;")[0].rows.size() == 2, "<> failed");
	check(database.Execute("SELECT id FROM items WHERE price < 10.0;")[0].rows.size() == 2,
	      "float < failed");
	check(database.Execute("SELECT id FROM items WHERE 10.0 < price;")[0].rows.size() == 1,
	      "flipped float < failed");
	check(database.Execute("SELECT id FROM items WHERE name <= 'beta';")[0].rows.size() == 2,
	      "varchar <= failed");
	check(database.Execute("SELECT id FROM items WHERE id > 10;")[0].rows.empty(),
	      "empty result expected");

	// Error cases
	check(throws_error([&]() { database.Execute("INSERT INTO items VALUES (4, 'x');"); }),
	      "wrong column count should throw");
	check(throws_error([&]() { database.Execute("INSERT INTO items VALUES ('bad', 'x', 1.0, true);"); }),
	      "invalid INT should throw");
	check(throws_error([&]() { database.Execute("INSERT INTO items VALUES (4, 'x', 'nope', true);"); }),
	      "invalid FLOAT64 should throw");
	check(throws_error([&]() { database.Execute("INSERT INTO items VALUES (4, 'x', 1.0, 'maybe');"); }),
	      "invalid BOOL should throw");
	std::string oversized(256, 'z');
	check(throws_error([&]() {
		      database.Execute("INSERT INTO items VALUES (4, '" + oversized + "', 1.0, true);");
	      }),
	      "oversized VARCHAR should throw");
	check(throws_error([&]() { database.Execute("SELECT nope FROM items;"); }),
	      "unknown projection column should throw");
	check(throws_error([&]() { database.Execute("SELECT * FROM items WHERE nope = 1;"); }),
	      "unknown WHERE column should throw");
	check(throws_error([&]() { database.Execute("SELECT * FROM items WHERE id = '12abc';"); }),
	      "trailing chars in INT predicate should throw");
	check(throws_error([&]() { database.Execute("SELECT * FROM items WHERE name = 5;"); }),
	      "VARCHAR vs int predicate should throw");
	check(throws_error([&]() { database.Execute("SELECT * FROM items WHERE id = name;"); }),
	      "column-to-column WHERE should throw");
}

static void test_update_operator() {
	TempDbGuard tmp("update");
	db::Database database(tmp.path);

	database.Execute("CREATE TABLE products (id INT, name VARCHAR, price FLOAT64, active BOOL);");
	database.Execute("INSERT INTO products VALUES (1, 'pen', 1.5, true);");
	database.Execute("INSERT INTO products VALUES (2, 'book', 12.0, true);");
	database.Execute("INSERT INTO products VALUES (3, 'lamp', 45.0, false);");

	// Multi-column update with WHERE; preserves id
	auto u1 = database.Execute(
	    "UPDATE products SET name = 'mechanical_keyboard_pro', price = 129.99, active = false "
	    "WHERE id = 1;");
	check(u1[0].rows[0][0].value.INT32 == 1, "expected 1 updated row");

	auto r1 = database.Execute("SELECT * FROM products WHERE id = 1;");
	check(r1[0].rows.size() == 1, "updated row missing after relocation");
	check(cell_to_string(r1[0].rows[0][1]) == "mechanical_keyboard_pro", "VARCHAR update failed");
	check(std::fabs(r1[0].rows[0][2].value.FLOAT64 - 129.99) < 1e-9, "FLOAT64 update failed");
	check(r1[0].rows[0][3].value.BOOL == false, "BOOL update failed");

	// Non-matching rows preserved
	auto r2 = database.Execute("SELECT name, price FROM products WHERE id = 2;");
	check(cell_to_string(r2[0].rows[0][0]) == "book", "other row modified");

	// In-place shrink
	database.Execute("UPDATE products SET name = 'kb' WHERE id = 1;");
	auto r1b = database.Execute("SELECT name FROM products WHERE id = 1;");
	check(cell_to_string(r1b[0].rows[0][0]) == "kb", "shrink update failed");

	// Update without WHERE
	auto u_all = database.Execute("UPDATE products SET active = true;");
	check(u_all[0].rows[0][0].value.INT32 == 3, "expected 3 updated rows");
	check(database.Execute("SELECT id FROM products WHERE active = true;")[0].rows.size() == 3,
	      "all rows should be active");

	// Error cases
	check(throws_error([&]() { database.Execute("UPDATE missing SET id = 1;"); }),
	      "update missing table should throw");
	check(throws_error([&]() { database.Execute("UPDATE products SET nope = 1;"); }),
	      "update unknown column should throw");
	check(throws_error([&]() { database.Execute("UPDATE products SET price = 'bad';"); }),
	      "update invalid FLOAT64 should throw");
	check(throws_error([&]() { database.Execute("UPDATE products SET name = 42;"); }),
	      "update VARCHAR with non-string should throw");
}

static void test_delete_operator() {
	TempDbGuard tmp("delete");
	db::Database database(tmp.path);

	database.Execute("CREATE TABLE logs (id INT, msg VARCHAR, sev INT);");
	// Delete from empty table
	auto d0 = database.Execute("DELETE FROM logs;");
	check(d0[0].rows[0][0].value.INT32 == 0, "empty delete should report 0");

	database.Execute("INSERT INTO logs VALUES (1, 'a', 1);");
	database.Execute("INSERT INTO logs VALUES (2, 'b', 5);");
	database.Execute("INSERT INTO logs VALUES (3, 'c', 5);");
	database.Execute("INSERT INTO logs VALUES (4, 'd', 2);");

	auto d1 = database.Execute("DELETE FROM logs WHERE sev >= 5;");
	check(d1[0].rows[0][0].value.INT32 == 2, "expected 2 deleted rows");
	check(database.Execute("SELECT * FROM logs;")[0].rows.size() == 2, "expected 2 remaining rows");

	auto d2 = database.Execute("DELETE FROM logs WHERE id = 1;");
	check(d2[0].rows[0][0].value.INT32 == 1, "expected 1 deleted row");

	auto d3 = database.Execute("DELETE FROM logs;");
	check(d3[0].rows[0][0].value.INT32 == 1, "expected final row deleted");
	check(database.Execute("SELECT * FROM logs;")[0].rows.empty(), "table should be empty");

	check(throws_error([&]() { database.Execute("DELETE FROM missing;"); }),
	      "delete missing table should throw");
	check(throws_error([&]() { database.Execute("DELETE FROM logs WHERE nope = 1;"); }),
	      "delete unknown column should throw");
}

static void test_alter_table_and_persistence() {
	TempDbGuard tmp("alter");
	{
		db::Database database(tmp.path);
		database.Execute("CREATE TABLE users (id INT, name VARCHAR);");
		database.Execute("INSERT INTO users VALUES (1, 'Alice');");
		database.Execute("INSERT INTO users VALUES (2, 'Bob');");

		database.Execute("ALTER TABLE users ADD COLUMN age INT32;");
		database.Execute("ALTER TABLE users ADD COLUMN score FLOAT64;");
		database.Execute("ALTER TABLE users ADD COLUMN active BOOL;");

		auto after_add = database.Execute("SELECT * FROM users;");
		check(after_add[0].column_names.size() == 5, "expected 5 columns after ADD COLUMN");
		check(after_add[0].rows.size() == 2, "expected 2 existing rows preserved");
		check(after_add[0].rows[0][2].value.INT32 == 0, "default INT32 should be 0");
		check(after_add[0].rows[0][3].value.FLOAT64 == 0.0, "default FLOAT64 should be 0.0");
		check(after_add[0].rows[0][4].value.BOOL == false, "default BOOL should be false");

		database.Execute("INSERT INTO users VALUES (3, 'Charlie', 30, 88.5, true);");
		database.Execute("ALTER TABLE users DROP COLUMN score;");

		auto after_drop = database.Execute("SELECT * FROM users;");
		check(after_drop[0].column_names.size() == 4, "expected 4 columns after DROP COLUMN");
		check(after_drop[0].rows.size() == 3, "expected 3 rows after DROP COLUMN");
		check(cell_to_string(after_drop[0].rows[2][1]) == "Charlie", "name corrupted after drop");
		check(after_drop[0].rows[2][2].value.INT32 == 30, "age corrupted after drop");
		check(after_drop[0].rows[2][3].value.BOOL == true, "active corrupted after drop");

		// Error cases
		check(throws_error([&]() { database.Execute("ALTER TABLE missing ADD COLUMN x INT;"); }),
		      "alter missing table should throw");
		check(throws_error([&]() { database.Execute("ALTER TABLE users ADD COLUMN age INT;"); }),
		      "duplicate ADD COLUMN should throw");
		check(throws_error([&]() { database.Execute("ALTER TABLE users ADD COLUMN x NOPE;"); }),
		      "invalid type ADD COLUMN should throw");
		check(throws_error([&]() { database.Execute("ALTER TABLE users DROP COLUMN ghost;"); }),
		      "DROP missing column should throw");

		database.Execute("CREATE TABLE single (val INT);");
		check(throws_error([&]() { database.Execute("ALTER TABLE single DROP COLUMN val;"); }),
		      "dropping last remaining column should throw");
	}

	// Reopen database and verify persistence
	db::Database reopened(tmp.path);
	auto         res = reopened.Execute("SELECT id, name, age, active FROM users WHERE id = 3;");
	check(res[0].rows.size() == 1, "persisted row missing after reopen");
	check(cell_to_string(res[0].rows[0][1]) == "Charlie", "persisted name mismatch");
	check(res[0].rows[0][2].value.INT32 == 30, "persisted age mismatch");
	check(res[0].rows[0][3].value.BOOL == true, "persisted active mismatch");
}

static void test_multi_page_storage() {
	TempDbGuard tmp("multipage");
	db::Database database(tmp.path);

	database.Execute("CREATE TABLE big (id INT, payload VARCHAR);");
	std::string chunk(200, 'x');
	for (int i = 0; i < 40; ++i) {
		database.Execute("INSERT INTO big VALUES (" + std::to_string(i) + ", '" + chunk + "');");
	}
	auto res = database.Execute("SELECT id FROM big;");
	check(res[0].rows.size() == 40, "expected 40 rows across multiple pages");

	auto del = database.Execute("DELETE FROM big WHERE id < 10;");
	check(del[0].rows[0][0].value.INT32 == 10, "expected 10 rows deleted across pages");
	check(database.Execute("SELECT id FROM big;")[0].rows.size() == 30,
	      "expected 30 rows after multi-page delete");

	// Alter forces compaction/rewrite across pages
	database.Execute("ALTER TABLE big ADD COLUMN tag INT;");
	check(database.Execute("SELECT id, tag FROM big;")[0].rows.size() == 30,
	      "expected 30 rows after multi-page alter");
}

int main() {
	run_test(test_create_show_and_errors, "CREATE TABLE / SHOW / errors");
	run_test(test_insert_select_and_filters, "INSERT / SELECT / WHERE / errors");
	run_test(test_update_operator, "UPDATE / multi-assign / relocation / errors");
	run_test(test_delete_operator, "DELETE / empty / WHERE / errors");
	run_test(test_alter_table_and_persistence, "ALTER TABLE / migration / persistence");
	run_test(test_multi_page_storage, "Multi-page insert / delete / alter");

	std::cout << "========================\n";
	std::cout << "Passed: " << g_passed << '\n';
	std::cout << "Failed: " << g_failed << '\n';
	std::cout << "========================\n";
	return g_failed == 0 ? 0 : 1;
}
