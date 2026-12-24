/*
 * parser.cpp — Statement splitting, tokenization, AST construction, and SqlCommand assembly.
 * Respects line and block comments outside string literals; requires semicolon-terminated statements.
 */

#include "parser.h"
#include "ast_parser.h"

#include <cctype>
#include <fstream>
#include <sstream>
#include <utility>

/* Defined below; referenced by parse_statement. */
SqlCommand parse_command(const std::string& stmt, int line);

namespace {

/* Trims leading and trailing ASCII whitespace from a substring view. */
static std::string trim_stmt(std::string s) {
	std::size_t a = 0;
	while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a])))
		++a;
	std::size_t b = s.size();
	while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
		--b;
	return s.substr(a, b - a);
}

/* Reads an entire input stream into a single string (for multi-line comments and splitting). */
static std::string read_stream_all(std::istream& in) {
	std::ostringstream oss;
	oss << in.rdbuf();
	return oss.str();
}

/*
 * Splits SQL input into semicolon-terminated statements with 1-based start line numbers.
 * Skips comments outside single-quoted strings; throws SqlError on unterminated block comment
 * or missing final semicolon when non-whitespace remains.
 */
static std::vector<std::pair<std::string, int>> split_statements(const std::string& input) {
	std::vector<std::pair<std::string, int>> out;
	std::string cur;
	int         line            = 1;
	int         stmt_start_line = 1;
	bool        in_string       = false;

	for (std::size_t i = 0; i < input.size();) {
		const unsigned char uc = static_cast<unsigned char>(input[i]);

		if (in_string) {
			cur.push_back(input[i]);
			if (input[i] == '\\' && i + 1 < input.size()) {
				cur.push_back(input[i + 1]);
				i += 2;
				continue;
			}
			if (input[i] == '\'')
				in_string = false;
			++i;
			continue;
		}

		if (uc == '\r') {
			++i;
			continue;
		}
		if (uc == '\n') {
			++line;
			if (!cur.empty())
				cur.push_back('\n');
			++i;
			continue;
		}
		if (std::isspace(uc)) {
			if (!cur.empty())
				cur.push_back(input[i]);
			++i;
			continue;
		}

		if (i + 1 < input.size() && input[i] == '-' && input[i + 1] == '-') {
			i += 2;
			while (i < input.size() && input[i] != '\n')
				++i;
			continue;
		}

		if (i + 1 < input.size() && input[i] == '/' && input[i + 1] == '*') {
			i += 2;
			bool closed = false;
			while (i + 1 < input.size()) {
				if (input[i] == '\n')
					++line;
				if (input[i] == '*' && input[i + 1] == '/') {
					i += 2;
					closed = true;
					break;
				}
				++i;
			}
			if (!closed)
				throw SqlError(SQL_ERROR_SYNTAX, line, "Unterminated block comment.");
			continue;
		}

		if (input[i] == ';') {
			std::string t = trim_stmt(std::move(cur));
			if (!t.empty())
				out.emplace_back(std::move(t), stmt_start_line);
			cur.clear();
			++i;
			continue;
		}

		if (input[i] == '\'') {
			if (cur.empty())
				stmt_start_line = line;
			in_string = true;
			cur.push_back(input[i]);
			++i;
			continue;
		}

		if (cur.empty())
			stmt_start_line = line;
		cur.push_back(input[i]);
		++i;
	}

	std::string tail = trim_stmt(std::move(cur));
	if (!tail.empty())
		throw SqlError(SQL_ERROR_SYNTAX, stmt_start_line, "Missing semicolon at end of statement.");

	return out;
}

/*
 * Maps a validated AST root into the executor-facing SqlCommand variant and kind.
 * Assumes MVP shapes produced by build_ast (CREATE TABLE, INSERT literals, SELECT *).
 */
static SqlCommand ast_to_command(AstNodePtr ast, std::vector<Token> tokens, int line,
                                 std::string source) {
	if (!ast)
		throw SqlError(SQL_ERROR_SYNTAX, line, "Empty statement.");

	SqlCommand cmd;
	cmd.tokens = std::move(tokens);
	cmd.ast    = std::move(ast);
	cmd.line   = line;
	cmd.source = std::move(source);

	switch (cmd.ast->kind) {
	case AstNodeKind::STMT_CREATE_TABLE: {
		const auto& n = ast_cast<AstCreateTableStmt>(*cmd.ast);
		cmd.kind = SQL_CREATE_TABLE;
		cmd.data = CreateTableCmd{n.table_name};
		break;
	}
	case AstNodeKind::STMT_INSERT: {
		const auto& n = ast_cast<AstInsertStmt>(*cmd.ast);
		InsertCmd ic;
		ic.table_name = n.table_name;
		for (const auto& vp : n.values) {
			if (!vp || vp->kind != AstNodeKind::EXPR_LITERAL)
				throw SqlError(SQL_ERROR_UNSUPPORTED, line,
				               "MVP INSERT only supports literal values.");
			const auto& L = ast_cast<AstLiteral>(*vp);
			SqlLiteral lit;
			switch (L.tag) {
			case AstLiteral::Tag::INTEGER:
				lit.tag = SqlLiteral::LIT_INTEGER;
				break;
			case AstLiteral::Tag::FLOAT:
				lit.tag = SqlLiteral::LIT_FLOAT;
				break;
			case AstLiteral::Tag::BOOL:
				lit.tag = SqlLiteral::LIT_BOOL;
				break;
			case AstLiteral::Tag::STRING:
				lit.tag = SqlLiteral::LIT_STRING;
				break;
			}
			lit.value = L.value;
			ic.values.push_back(std::move(lit));
		}
		cmd.kind = SQL_INSERT;
		cmd.data = std::move(ic);
		break;
	}
	case AstNodeKind::STMT_SELECT: {
		const auto& n = ast_cast<AstSelectStmt>(*cmd.ast);
		if (!n.from || n.from->kind != AstNodeKind::NODE_TABLE_REF)
			throw SqlError(SQL_ERROR_INTERNAL, line, "SELECT without table reference.");
		const auto& tr = ast_cast<AstTableRef>(*n.from);
		SelectCmd sc;
		sc.table_name = tr.name;
		sc.select_all = n.select_all;
		cmd.kind      = SQL_SELECT;
		cmd.data      = std::move(sc);
		break;
	}
	case AstNodeKind::STMT_SHOW: {
		const auto& n = ast_cast<AstShowStmt>(*cmd.ast);
		ShowCmd sc;
		sc.show_tables = n.show_tables;
		sc.table_name  = n.table_name;
		cmd.kind       = SQL_SHOW;
		cmd.data       = std::move(sc);
		break;
	}
	case AstNodeKind::STMT_DELETE: {
		const auto& n = ast_cast<AstDeleteStmt>(*cmd.ast);
		cmd.kind      = SQL_DELETE;
		cmd.data      = DeleteCmd{n.table_name};
		break;
	}
	case AstNodeKind::STMT_UPDATE: {
		const auto& n = ast_cast<AstUpdateStmt>(*cmd.ast);
		cmd.kind      = SQL_UPDATE;
		cmd.data      = UpdateCmd{n.table_name};
		break;
	}
	case AstNodeKind::STMT_ALTER_TABLE: {
		const auto& n = ast_cast<AstAlterTableStmt>(*cmd.ast);
		cmd.kind      = SQL_ALTER_TABLE;
		cmd.data      = AlterTableCmd{
            n.table_name, n.operation == AstAlterTableStmt::Operation::ADD_COLUMN,
            n.column_name, n.column_type};
		break;
	}
	default:
		throw SqlError(SQL_ERROR_INTERNAL, line, "Unexpected AST root kind.");
	}

	return cmd;
}

} // namespace

std::vector<std::string> parse_sql_stream(std::istream& in) {
	std::vector<std::pair<std::string, int>> chunks = split_statements(read_stream_all(in));
	std::vector<std::string>                out;
	out.reserve(chunks.size());
	for (auto& p : chunks)
		out.push_back(std::move(p.first));
	return out;
}

std::vector<std::string> parse_sql_file(const std::string& path) {
	std::ifstream f(path);
	if (!f)
		throw SqlError(SQL_ERROR_IO, 0, "Could not open file: " + path);
	return parse_sql_stream(f);
}

std::vector<std::string> parse_sql_stdin() {
	return parse_sql_stream(std::cin);
}

ParsedCommand parse_statement(const std::string& stmt, int line) {
	SqlCommand cmd = parse_command(stmt, line);
	ParsedCommand out;
	out.tokens = cmd.tokens;
	switch (cmd.kind) {
	case SQL_CREATE_TABLE:
		out.type       = CMD_CREATE_TABLE;
		out.table_name = std::get<CreateTableCmd>(cmd.data).table_name;
		break;
	case SQL_INSERT:
		out.type = CMD_INSERT_INTO;
	{
		const auto& ic = std::get<InsertCmd>(cmd.data);
		out.table_name = ic.table_name;
		for (const auto& lit : ic.values)
			out.values.push_back(lit.value);
		break;
	}
	case SQL_SELECT:
		out.type       = CMD_SELECT_FROM;
		out.table_name = std::get<SelectCmd>(cmd.data).table_name;
		break;
	default:
		throw SqlError(SQL_ERROR_INTERNAL, line, "Unexpected statement kind.");
	}
	return out;
}

std::vector<ParsedCommand> parse_sql_stream_commands(std::istream& in) {
	std::vector<ParsedCommand> out;
	for (const auto& chunk : split_statements(read_stream_all(in)))
		out.push_back(parse_statement(chunk.first, chunk.second));
	return out;
}

std::vector<ParsedCommand> parse_sql_file_commands(const std::string& path) {
	std::ifstream f(path);
	if (!f)
		throw SqlError(SQL_ERROR_IO, 0, "Could not open file: " + path);
	return parse_sql_stream_commands(f);
}

std::vector<ParsedCommand> parse_sql_stdin_commands() {
	return parse_sql_stream_commands(std::cin);
}

SqlCommand parse_command(const std::string& stmt, int line) {
	std::string cleaned = trim_stmt(stmt);
	if (cleaned.empty())
		throw SqlError(SQL_ERROR_SYNTAX, line, "Empty statement.");

	/* split_statements strips the delimiter; the grammar still expects a trailing ';'. */
	const std::string for_tokenize = cleaned + ";";

	std::vector<Token> tokens;
	try {
		tokens = tokenize(for_tokenize);
	} catch (const std::runtime_error& ex) {
		throw SqlError(SQL_ERROR_SYNTAX, line, ex.what());
	}

	if (tokens.empty())
		throw SqlError(SQL_ERROR_SYNTAX, line, "Empty statement.");

	AstNodePtr ast = build_ast(tokens, line);
	return ast_to_command(std::move(ast), std::move(tokens), line, std::move(cleaned));
}

std::vector<SqlCommand> parse_commands(std::istream& in) {
	std::vector<SqlCommand> out;
	for (const auto& chunk : split_statements(read_stream_all(in)))
		out.push_back(parse_command(chunk.first, chunk.second));
	return out;
}

std::vector<SqlCommand> parse_commands_file(const std::string& path) {
	std::ifstream f(path);
	if (!f)
		throw SqlError(SQL_ERROR_IO, 0, "Could not open file: " + path);
	return parse_commands(f);
}

std::vector<SqlCommand> parse_commands_stdin() {
	return parse_commands(std::cin);
}
