/*
 * Top-level CLI entry point for 13SQL.
 * Reads SQL from a file path, from piped stdin (non-TTY), or interactively.
 * Use `-v`/`--verbose` to dump line, tokens, and AST; `-h`/`--help` for usage;
 * `-V`/`--version` for the version string. Returns non-zero on parse or I/O errors.
 */

#ifndef THIRTEEN_SQL_VERSION
#define THIRTEEN_SQL_VERSION "0.1.0"
#endif

#include "13sql.hpp"
#include "executor/query_renderer.hpp"
#include "cli/linenoise.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

/*
 * Writes usage, run modes, flags, and examples to os (stdout for --help, stderr on errors).
 * prog should be argv[0] (how the binary was invoked); falls back to "13sql" if null/empty.
 */
static void print_help(std::ostream& os, const char* prog) {
	const char* p = (prog && prog[0]) ? prog : "13sql";
	os << "13sql " << THIRTEEN_SQL_VERSION << " - embedded SQL database engine\n\n"
	   << "Usage:\n  " << p << " [options] [FILE.sql]\n\n"
	   << "Options:\n"
	   << "  -h, --help          Show this help and exit.\n"
	   << "  -V, --version       Show version and exit.\n"
	   << "  -v, --verbose       For each statement: source line, token stream, summary line, "
	      "AST.\n"
	   << "                      Requires FILE or piped stdin.\n\n"
	   << "Interactive REPL commands:\n"
	   << "  .tables             List tables in ./data.\n"
	   << "  .schema <table>     Show column definitions for a table.\n"
	   << "  .clear              Clear the terminal.\n"
	   << "  .help               Print this help.\n"
	   << "  .exit               Exit the REPL.\n\n"
	   << "Examples:\n"
	   << "  " << p << " script.sql\n"
	   << "  " << p << " -v script.sql\n";
}

static bool arg_is_help(const char* a) {
	return a && (std::string(a) == "-h" || std::string(a) == "--help");
}

static bool arg_is_version(const char* a) {
	return a && (std::string(a) == "-V" || std::string(a) == "--version");
}

static bool arg_is_verbose(const char* a) {
	return a && (std::string(a) == "-v" || std::string(a) == "--verbose");
}

/*
 * Returns true if trimmed input is a REPL help request (case-insensitive "help", or -h/--help).
 */
static bool repl_line_requests_help(const std::string& trimmed) {
	if (trimmed.empty())
		return false;
	if (trimmed == "-h" || trimmed == "--help")
		return true;
	std::string low;
	low.reserve(trimmed.size());
	for (unsigned char c : trimmed)
		low.push_back(static_cast<char>(std::tolower(c)));
	return low == "help";
}

/*
 * Prints the token stream as TYPE:value pairs (lexer output for one statement).
 * Emits a single line prefixed with "Tokens: ".
 */
static void print_tokens_line(const SqlCommand& cmd) {
	std::cout << "Tokens:";
	for (std::size_t i = 0; i < cmd.tokens.size(); ++i) {
		std::cout << (i == 0 ? ' ' : ' ');
		const Token& t = cmd.tokens[i];
		std::cout << "[" << token_type_str(t.type) << ": " << t.value << " ]";
	}
	std::cout << '\n';
}

static const char* sql_error_type_string(SqlErrorType type) {
	switch (type) {
	case SQL_ERROR_SYNTAX:
		return "syntax";
	case SQL_ERROR_UNSUPPORTED:
		return "unsupported";
	case SQL_ERROR_IO:
		return "io";
	default:
		return "internal";
	}
}

static const char* literal_tag_str(SqlLiteral::Tag tag) {
	switch (tag) {
	case SqlLiteral::LIT_INTEGER:
		return "int";
	case SqlLiteral::LIT_FLOAT:
		return "float";
	case SqlLiteral::LIT_BOOL:
		return "bool";
	case SqlLiteral::LIT_STRING:
		return "str";
	}
	return "str";
}

static void print_command(const SqlCommand& cmd) {
	switch (cmd.kind) {
	case SQL_CREATE_TABLE: {
		const auto& c = std::get<CreateTableCmd>(cmd.data);
		std::cout << "CREATE_TABLE " << c.table_name << "\n";
		break;
	}
	case SQL_INSERT: {
		const auto& c = std::get<InsertCmd>(cmd.data);
		std::cout << "INSERT_INTO " << c.table_name << " (";
		for (std::size_t i = 0; i < c.values.size(); ++i) {
			if (i > 0)
				std::cout << ", ";
			std::cout << literal_tag_str(c.values[i].tag) << ":" << c.values[i].value;
		}
		std::cout << ")\n";
		break;
	}
	case SQL_SELECT: {
		const auto& c = std::get<SelectCmd>(cmd.data);
		std::cout << "SELECT" << (c.select_all ? " *" : "") << " FROM " << c.table_name << "\n";
		break;
	}
	case SQL_SHOW: {
		const auto& c = std::get<ShowCmd>(cmd.data);
		if (c.show_tables) {
			std::cout << "SHOW TABLES\n";
		} else {
			std::cout << "SHOW TABLE " << c.table_name << "\n";
		}
		break;
	}
	case SQL_DELETE: {
		const auto& c = std::get<DeleteCmd>(cmd.data);
		std::cout << "DELETE FROM " << c.table_name << "\n";
		break;
	}
	case SQL_UPDATE: {
		const auto& c = std::get<UpdateCmd>(cmd.data);
		std::cout << "UPDATE " << c.table_name << "\n";
		break;
	}
	case SQL_ALTER_TABLE: {
		const auto& c = std::get<AlterTableCmd>(cmd.data);
		std::cout << "ALTER_TABLE " << c.table_name << (c.is_add ? " ADD " : " DROP ")
		          << c.column_name << "\n";
		break;
	}
	default:
		std::cout << "UNKNOWN_COMMAND\n";
		break;
	}
}

static void PrintTable(const std::vector<std::string>&              headers,
                       const std::vector<std::vector<std::string>>& rows) {
	if (headers.empty())
		return;
	
	std::vector<size_t> widths(headers.size());
	for (size_t i = 0; i < headers.size(); ++i)
		widths[i] = headers[i].size();

	for (const auto& row : rows) {
		for (size_t i = 0; i < row.size() && i < widths.size(); ++i) {
			widths[i] = std::max(widths[i], row[i].size());
		}
	}

	auto print_separator = [&]() {
		std::cout << "+";
		for (auto w : widths) {
			std::cout << std::string(w + 2, '-') << "+";
		}
		std::cout << "\n";
	};

	print_separator();
	std::cout << "|";
	for (size_t i = 0; i < headers.size(); ++i) {
		std::cout << " " << std::left << std::setw(widths[i]) << headers[i] << " |";
	}
	std::cout << "\n";
	print_separator();

	for (const auto& row : rows) {
		std::cout << "|";
		for (size_t i = 0; i < widths.size(); ++i) {
			std::string val = (i < row.size()) ? row[i] : "";
			std::cout << " " << std::left << std::setw(widths[i]) << val << " |";
		}
		std::cout << "\n";
	}
	if (!rows.empty())
		print_separator();
}

/*
 * Interactive read-eval-print loop: parses one line per input as SQL; handles exit, help, and
 * errors. prog is argv[0] for help text (invocation name).
 */
static std::string history_path() {
	const char* home = std::getenv("HOME");

	if (home == nullptr)
		return ".13sql_history";

	return std::string(home) + "/.13sql_history";
}

static void clear_screen() {
	std::cout << "\033[2J\033[H";
	std::cout.flush();
}

static std::string strip(const std::string& str) {
	std::size_t start = 0;
	std::size_t end   = str.size();

	while (start < str.size() && std::isspace(static_cast<unsigned char>(str[start]))) {
		++start;
	}

	while (end > start && std::isspace(static_cast<unsigned char>(str[end - 1]))) {
		--end;
	}

	return str.substr(start, end - start);
}

static std::string to_lower(std::string str) {
	for (char& c : str) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return str;
}

static std::string history_entry(std::string query) {
	for (char& c : query) {
		if (c == '\n' || c == '\r')
			c = ' ';
	}

	return strip(query);
}

static void save_history_command(const std::string& hist_file, const std::string& command) {
	std::string entry = strip(command);

	if (!entry.empty()) {
		linenoiseHistoryAdd(entry.c_str());
		linenoiseHistorySave(hist_file.c_str());
	}
}

int command_loop(const char* prog, db::Database& database) {
	std::cout << "13SQL " << THIRTEEN_SQL_VERSION << "\n"
	          << "Type \".help\" for usage, \".exit\" to quit.\n\n";

	std::vector<SqlCommand> commands;
	std::string             sql_buffer;
	std::string             hist_file = history_path();

	linenoiseHistorySetMaxLen(1000);
	linenoiseHistoryLoad(hist_file.c_str());

	while (true) {
		const std::string prompt = sql_buffer.empty() ? "13SQL > " : "       > ";

		char* raw = linenoise(prompt.c_str());

		if (raw == nullptr)
			break;

		std::string line(raw);
		linenoiseFree(raw);

		std::string trimmed = strip(line);
		std::string command = to_lower(trimmed);

		if (trimmed.empty())
			continue;

		if (sql_buffer.empty()) {
			if (command == "exit" || command == "quit" || command == "exit;" ||
			    command == "quit;" || command == ".exit" || command == ".quit") {
				break;
			}

			if (command == "help" || command == ".help" || repl_line_requests_help(command)) {
				save_history_command(hist_file, trimmed);
				print_help(std::cout, prog);
				continue;
			}

			if (command == "clear" || command == "clear;" || command == ".clear") {
				save_history_command(hist_file, trimmed);
				clear_screen();
				continue;
			}

			if (command == ".tables") {
				save_history_command(hist_file, trimmed);

				auto                                  tables  = database.GetTableNames();
				std::vector<std::string>              headers = {"Table Name"};
				std::vector<std::vector<std::string>> rows;

				for (const auto& table : tables) {
					rows.push_back({table});
				}

				PrintTable(headers, rows);
				continue;
			}

			if (command.rfind(".schema", 0) == 0) {
				save_history_command(hist_file, trimmed);

				std::istringstream schema_stream(trimmed);
				std::string        dot_command;
				std::string        table_name;

				schema_stream >> dot_command >> table_name;

				if (table_name.empty()) {
					std::cerr << "Error: usage is .schema <table_name>\n";
					continue;
				}

				try {
					auto schema = database.GetTableSchema(table_name);

					std::vector<std::string>              headers = {"Column Name", "Type", "Size"};
					std::vector<std::vector<std::string>> rows;

					for (const auto& col : schema->GetColumns()) {
						rows.push_back({col.name, db::catalog::DataTypeToString(col.type),
						                std::to_string(col.size)});
					}

					PrintTable(headers, rows);
				} catch (const std::exception& e) {
					std::cerr << "Catalog Error: " << e.what() << "\n";
				}

				continue;
			}
		}

		sql_buffer += line;
		sql_buffer += '\n';

		if (sql_buffer.find(';') == std::string::npos)
			continue;

		std::string full_query = history_entry(sql_buffer);

		if (!full_query.empty()) {
			linenoiseHistoryAdd(full_query.c_str());
			linenoiseHistorySave(hist_file.c_str());
		}

		try {
			std::istringstream iss(sql_buffer);
			commands = parse_commands(iss);
			for (const auto& cmd : commands) {
				print_command(cmd);

				if (cmd.ast) {
					try {
						auto result = database.ExecuteAst(*cmd.ast);
						QueryRenderer::render(result);
					} catch (const std::exception& e) {
						std::cerr << "Error: " << e.what() << "\n";
					}
				}
			}
		} catch (const SqlError& ex) {
			std::cerr << sql_error_type_string(ex.type) << " error";

			if (ex.line > 0)
				std::cerr << " (line " << ex.line << ")";

			std::cerr << ": " << ex.what() << '\n';
		}

		sql_buffer.clear();
	}

	return 0;
}
int main(int argc, char** argv) {
	try {
		std::vector<SqlCommand> commands;

		bool        verbose      = false;
		bool        want_help    = false;
		bool        want_version = false;
		const char* path         = nullptr;

		for (int i = 1; i < argc; ++i) {
			if (arg_is_help(argv[i])) {
				want_help = true;
				continue;
			}
			if (arg_is_version(argv[i])) {
				want_version = true;
				continue;
			}
			if (arg_is_verbose(argv[i])) {
				verbose = true;
				continue;
			}
			if (argv[i][0] == '-') {
				std::cerr << "Unknown option: " << argv[i] << '\n';
				print_help(std::cerr, argv[0]);
				return 1;
			}
			if (path) {
				std::cerr << "Unexpected argument: " << argv[i] << '\n';
				print_help(std::cerr, argv[0]);
				return 1;
			}
			path = argv[i];
		}

		if (want_help) {
			print_help(std::cout, argv[0]);
			return 0;
		}

		if (want_version) {
			std::cout << "13sql " << THIRTEEN_SQL_VERSION << '\n';
			return 0;
		}

		if (verbose && !path && isatty(STDIN_FILENO)) {
			std::cerr << "13sql: --verbose requires a FILE or piped stdin.\n";
			print_help(std::cerr, argv[0]);
			return 1;
		}

		db::Database database("./data");

		auto dump_commands = [&]() {
			for (const auto& cmd : commands) {
				if (verbose) {
					std::cout << "Line " << cmd.line << ": " << cmd.source << ";\n";
					print_tokens_line(cmd);
				}
				print_command(cmd);
				if (verbose) {
					std::cout << "AST:\n";
					print_ast(cmd.ast.get());
					std::cout << '\n';
				}
				if (cmd.ast) {
					try {
						auto result = database.ExecuteAst(*cmd.ast);
						QueryRenderer::render(result);
					} catch (const std::exception& e) {
						std::cerr << "Error: " << e.what() << "\n";
					}
				}
			}
		};

		if (path) {
			commands = parse_commands_file(path);
			dump_commands();
		} else if (!isatty(STDIN_FILENO)) {
			commands = parse_commands(std::cin);
			dump_commands();
		} else {
			command_loop(argv[0], database);
		}

		return 0;
	} catch (const SqlError& ex) {
		std::cerr << sql_error_type_string(ex.type) << " error";
		if (ex.line > 0)
			std::cerr << " (line " << ex.line << ")";

		std::cerr << ": " << ex.what() << std::endl;
		return 1;
	} catch (const std::exception& ex) {
		std::cerr << "13sql error: " << ex.what() << std::endl;
		return 1;
	}
}
