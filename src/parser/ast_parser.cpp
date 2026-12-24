/*
 * ast_parser.cpp — Token-stream to AST conversion.
 *
 * MVP supports: CREATE TABLE, SELECT * FROM, INSERT INTO … VALUES.
 * Future stubs (UPDATE, DELETE, DROP, EXPLAIN) remain empty.
 *
 * Structure:
 *   TokenCursor           — thin wrapper over token list + position
 *   build_ast()           — public entry point; dispatches on first keyword
 *   parse_literal()       — int / string literal → AstLiteral
 *   parse_select_stmt()   — SELECT * FROM name ;
 *   parse_insert_stmt()   — INSERT INTO name VALUES ( … ) ;
 *   parse_create_table()  — CREATE TABLE name ;
 *   parse_update_stmt()   — stub (future)
 *   parse_delete_stmt()   — stub (future)
 *   parse_drop_table()    — stub (future)
 *   parse_explain_stmt()  — stub (future)
 */

#include "ast_parser.h"
#include "sql_keywords.h"
#include "parser.h"

#include <iostream>
#include <string>
#include <vector>
#include <stdexcept>

/* ===========================================================================
 * TokenCursor — thin, non-owning view over the token list.
 * =========================================================================== */
struct TokenCursor {
	const std::vector<Token>& tokens;
	std::size_t               pos;
	int                       line;

	TokenCursor(const std::vector<Token>& toks, int ln)
	    : tokens(toks), pos(0), line(ln) {}

	bool at_end() const { return pos >= tokens.size(); }

	const Token& peek() const {
		if (at_end())
			throw SqlError(SQL_ERROR_SYNTAX, line, "Unexpected end of input.");
		return tokens[pos];
	}

	TokenType peek_type() const {
		return at_end() ? TOKEN_SYMBOL : tokens[pos].type;
	}

	const std::string& peek_value() const {
		static const std::string empty;
		return at_end() ? empty : tokens[pos].value;
	}

	bool is_keyword(const char* kw) const {
		return !at_end() && tokens[pos].type == TOKEN_KEYWORD &&
		       tokens[pos].value == kw;
	}

	bool is_symbol(char sym) const {
		return !at_end() && tokens[pos].type == TOKEN_SYMBOL &&
		       tokens[pos].value.size() == 1 && tokens[pos].value[0] == sym;
	}

	bool is_literal() const {
		if (at_end()) return false;
		const TokenType t = tokens[pos].type;
		if (t == TOKEN_LITERAL_INT || t == TOKEN_LITERAL_FLOAT || t == TOKEN_LITERAL_STRING)
			return true;
		if (is_keyword(SQL::Keywords::TRUE_) || is_keyword(SQL::Keywords::FALSE_))
			return true;
		if (is_symbol('-') && pos + 1 < tokens.size() &&
		    (tokens[pos + 1].type == TOKEN_LITERAL_INT ||
		     tokens[pos + 1].type == TOKEN_LITERAL_FLOAT))
			return true;
		return false;
	}

	Token consume() {
		Token t = peek();
		++pos;
		return t;
	}

	void expect_keyword(const char* kw) {
		if (!is_keyword(kw))
			throw SqlError(SQL_ERROR_SYNTAX, line,
			               std::string("Expected keyword '") + kw + "'.");
		++pos;
	}

	void expect_symbol(char sym) {
		if (!is_symbol(sym))
			throw SqlError(SQL_ERROR_SYNTAX, line,
			               std::string("Expected '") + sym + "'.");
		++pos;
	}

	std::string expect_identifier() {
		if (at_end() || tokens[pos].type != TOKEN_IDENTIFIER)
			throw SqlError(SQL_ERROR_SYNTAX, line, "Expected an identifier.");
		return tokens[pos++].value;
	}

	bool try_keyword(const char* kw) {
		if (is_keyword(kw)) { ++pos; return true; }
		return false;
	}

	bool try_symbol(char sym) {
		if (is_symbol(sym)) { ++pos; return true; }
		return false;
	}

	void expect_end() {
		if (!at_end())
			throw SqlError(SQL_ERROR_SYNTAX, line,
			               "Unexpected tokens after statement end.");
	}
};

/* ===========================================================================
 * Forward declarations
 * =========================================================================== */
static AstNodePtr parse_literal(TokenCursor& cur);
static AstNodePtr parse_select_stmt(TokenCursor& cur);
static AstNodePtr parse_insert_stmt(TokenCursor& cur);
static AstNodePtr parse_create_table(TokenCursor& cur);
static AstNodePtr parse_update_stmt(TokenCursor& cur);
static AstNodePtr parse_delete_stmt(TokenCursor& cur);
static AstNodePtr parse_alter_table(TokenCursor& cur);
static AstNodePtr parse_drop_table(TokenCursor& cur);
static AstNodePtr parse_explain_stmt(TokenCursor& cur);
static AstNodePtr parse_show_stmt(TokenCursor& cur);

/* ===========================================================================
 * build_ast — public entry point.
 * =========================================================================== */
AstNodePtr build_ast(const std::vector<Token>& tokens, int line) {
	if (tokens.empty())
		return nullptr;

	TokenCursor cur(tokens, line);

	if (cur.peek_type() != TOKEN_KEYWORD)
		throw SqlError(SQL_ERROR_SYNTAX, line,
		               "Statement must begin with a SQL keyword.");

	const std::string& kw = cur.peek_value();

	if (kw == SQL::Keywords::SELECT)  return parse_select_stmt(cur);
	if (kw == SQL::Keywords::INSERT)  return parse_insert_stmt(cur);
	if (kw == SQL::Keywords::CREATE)  return parse_create_table(cur);
	if (kw == SQL::Keywords::UPDATE)  return parse_update_stmt(cur);
	if (kw == SQL::Keywords::DELETE_) return parse_delete_stmt(cur);
	if (kw == SQL::Keywords::ALTER)   return parse_alter_table(cur);
	if (kw == SQL::Keywords::DROP)    return parse_drop_table(cur);
	if (kw == SQL::Keywords::EXPLAIN) return parse_explain_stmt(cur);
	if (kw == SQL::Keywords::SHOW)    return parse_show_stmt(cur);

	throw SqlError(SQL_ERROR_UNSUPPORTED, line,
	               "Unsupported statement type: '" + kw + "'.");
}

/* ===========================================================================
 * Leaf helpers
 * =========================================================================== */

/* Consumes the current token(s) as a literal (int, float, bool, or string). */
static AstNodePtr parse_literal(TokenCursor& cur) {
	if (cur.at_end() || !cur.is_literal())
		throw SqlError(SQL_ERROR_SYNTAX, cur.line, "Expected a literal value.");

	if (cur.is_keyword(SQL::Keywords::TRUE_)) {
		cur.consume();
		return std::make_unique<AstLiteral>(AstLiteral::Tag::BOOL, "true", cur.line);
	}
	if (cur.is_keyword(SQL::Keywords::FALSE_)) {
		cur.consume();
		return std::make_unique<AstLiteral>(AstLiteral::Tag::BOOL, "false", cur.line);
	}

	bool negative = false;
	if (cur.is_symbol('-')) {
		negative = true;
		cur.consume();
	}

	const Token& tok = cur.peek();
	AstLiteral::Tag tag = AstLiteral::Tag::STRING;
	if (tok.type == TOKEN_LITERAL_INT)
		tag = AstLiteral::Tag::INTEGER;
	else if (tok.type == TOKEN_LITERAL_FLOAT)
		tag = AstLiteral::Tag::FLOAT;
	else if (tok.type == TOKEN_LITERAL_STRING)
		tag = AstLiteral::Tag::STRING;
	else
		throw SqlError(SQL_ERROR_SYNTAX, cur.line, "Expected a literal value.");

	std::string val = negative ? ("-" + tok.value) : tok.value;
	cur.consume();
	return std::make_unique<AstLiteral>(tag, std::move(val), cur.line);
}

/* ===========================================================================
 * Expression parser
 * =========================================================================== */

static AstNodePtr parse_primary_expr(TokenCursor& cur) {
	int line = cur.line;
	if (cur.is_literal()) {
		return parse_literal(cur);
	}
	if (cur.peek_type() == TOKEN_IDENTIFIER) {
		std::string name = cur.expect_identifier();
		return std::make_unique<AstIdentifier>(name, line);
	}
	throw SqlError(SQL_ERROR_SYNTAX, line, "Expected an identifier or literal in expression.");
}

static bool try_parse_comparison_op(TokenCursor& cur, SqlBinaryOp& out_op) {
	if (cur.peek_type() != TOKEN_SYMBOL)
		return false;

	const std::string& first = cur.peek_value();
	if (first.size() != 1)
		return false;

	char c1 = first[0];
	char c2 = '\0';
	if (cur.pos + 1 < cur.tokens.size() && cur.tokens[cur.pos + 1].type == TOKEN_SYMBOL &&
	    cur.tokens[cur.pos + 1].value.size() == 1) {
		c2 = cur.tokens[cur.pos + 1].value[0];
	}

	if (c1 == '=' && c2 != '=') {
		out_op = OP_EQ;
		cur.consume();
		return true;
	}
	if (c1 == '!' && c2 == '=') {
		out_op = OP_NE;
		cur.consume();
		cur.consume();
		return true;
	}
	if (c1 == '<' && c2 == '>') {
		out_op = OP_NE;
		cur.consume();
		cur.consume();
		return true;
	}
	if (c1 == '<' && c2 == '=') {
		out_op = OP_LE;
		cur.consume();
		cur.consume();
		return true;
	}
	if (c1 == '>' && c2 == '=') {
		out_op = OP_GE;
		cur.consume();
		cur.consume();
		return true;
	}
	if (c1 == '<') {
		out_op = OP_LT;
		cur.consume();
		return true;
	}
	if (c1 == '>') {
		out_op = OP_GT;
		cur.consume();
		return true;
	}
	return false;
}

static AstNodePtr parse_expr(TokenCursor& cur) {
	int         line = cur.line;
	auto        left = parse_primary_expr(cur);
	SqlBinaryOp op   = OP_INVALID;

	if (try_parse_comparison_op(cur, op)) {
		auto right = parse_primary_expr(cur);
		auto bin   = std::make_unique<AstBinaryExpr>(op, std::move(left), std::move(right), line);

		if (cur.is_keyword(SQL::Keywords::AND)) {
			cur.consume();
			auto rest = parse_expr(cur);
			return std::make_unique<AstBinaryExpr>(OP_AND, std::move(bin), std::move(rest), line);
		}
		return bin;
	}
	return left;
}

/* ---------------------------------------------------------------------------
 * SELECT * FROM name [WHERE …] ;
 *
 * MVP: only SELECT * (no column list, JOIN, no ORDER BY).
 * -------------------------------------------------------------------------*/
static AstNodePtr parse_select_stmt(TokenCursor& cur) {
	int line = cur.line;
	auto node = std::make_unique<AstSelectStmt>(line);

	/* SELECT */
	cur.expect_keyword(SQL::Keywords::SELECT);

	if (cur.is_symbol('*')) {
		cur.consume();
		node->select_all = true;
		node->columns.push_back(
		    std::make_unique<AstSelectCol>(std::make_unique<AstStar>(line), "", line));
	} else {
		node->select_all = false;
		while (true) {
			int col_line = cur.line;
			std::string col_name = cur.expect_identifier();
			node->columns.push_back(
			    std::make_unique<AstSelectCol>(std::make_unique<AstIdentifier>(col_name, col_line), "", col_line));
			if (!cur.try_symbol(',')) {
				break;
			}
		}
	}

	/* FROM table_name */
	cur.expect_keyword(SQL::Keywords::FROM);
	std::string table = cur.expect_identifier();
	node->from = std::make_unique<AstTableRef>(table, "", line);

	/* WHERE ... (optional) */
	if (cur.try_keyword(SQL::Keywords::WHERE)) {
		node->where_clause = parse_expr(cur);
	}

	/* ; */
	cur.expect_symbol(';');
	cur.expect_end();

	return node;
}

/* ---------------------------------------------------------------------------
 * INSERT INTO name VALUES ( literal [, literal …] ) ;
 *
 * MVP: no explicit column list; values must be integer or string literals.
 * -------------------------------------------------------------------------*/
static AstNodePtr parse_insert_stmt(TokenCursor& cur) {
	int line = cur.line;
	auto node = std::make_unique<AstInsertStmt>(line);

	/* INSERT INTO name */
	cur.expect_keyword(SQL::Keywords::INSERT);
	cur.expect_keyword(SQL::Keywords::INTO);
	node->table_name = cur.expect_identifier();

	/* VALUES ( literal , … ) */
	cur.expect_keyword(SQL::Keywords::VALUES);
	cur.expect_symbol('(');

	node->values.push_back(parse_literal(cur));
	while (cur.try_symbol(','))
		node->values.push_back(parse_literal(cur));

	cur.expect_symbol(')');
	cur.expect_symbol(';');
	cur.expect_end();

	return node;
}

/* ---------------------------------------------------------------------------
 * CREATE TABLE name (col_name col_type, ...);
 * -------------------------------------------------------------------------*/
static AstNodePtr parse_create_table(TokenCursor& cur) {
	int line = cur.line;
	auto node = std::make_unique<AstCreateTableStmt>(line);

	/* CREATE TABLE name */
	cur.expect_keyword(SQL::Keywords::CREATE);
	cur.expect_keyword(SQL::Keywords::TABLE);
	node->table_name = cur.expect_identifier();

	if (cur.try_symbol('(')) {
		while (true) {
			auto col_line = cur.line;
			std::string col_name = cur.expect_identifier();
			
			// Try to get type (either identifier or keyword depending on parser)
			std::string col_type;
			if (cur.peek_type() == TOKEN_IDENTIFIER || cur.peek_type() == TOKEN_KEYWORD) {
				col_type = cur.peek_value();
				cur.consume();
			} else {
				throw SqlError(SQL_ERROR_SYNTAX, col_line, "Expected column type.");
			}

			node->columns.push_back(std::make_unique<AstColumnDef>(col_name, col_type, false, false, false, nullptr, col_line));
			if (!cur.try_symbol(',')) break;
		}
		cur.expect_symbol(')');
	}

	/* ; */
	cur.expect_symbol(';');
	cur.expect_end();

	return node;
}

/* ---------------------------------------------------------------------------
 * SHOW TABLES ; or SHOW TABLE name ;
 * -------------------------------------------------------------------------*/
static AstNodePtr parse_show_stmt(TokenCursor& cur) {
	int line = cur.line;
	auto node = std::make_unique<AstShowStmt>(line);

	cur.expect_keyword(SQL::Keywords::SHOW);
	
	std::string next_word = cur.peek_value();
	for (auto& c : next_word) c = std::toupper(c);

	if (next_word == "TABLES") {
		cur.consume();
		node->show_tables = true;
	} else if (next_word == "TABLE") {
		cur.consume();
		node->show_tables = false;
		node->table_name = cur.expect_identifier();
	} else {
		throw SqlError(SQL_ERROR_SYNTAX, line, "Expected TABLES or TABLE after SHOW.");
	}

	cur.expect_symbol(';');
	cur.expect_end();

	return node;
}

/* ---------------------------------------------------------------------------
 * UPDATE name SET col = literal [, col = literal ...] [WHERE expr];
 * -------------------------------------------------------------------------*/
static AstNodePtr parse_update_stmt(TokenCursor& cur) {
	int  line = cur.line;
	auto node = std::make_unique<AstUpdateStmt>(line);

	cur.expect_keyword(SQL::Keywords::UPDATE);
	node->table_name = cur.expect_identifier();
	cur.expect_keyword(SQL::Keywords::SET);

	while (true) {
		int         assign_line = cur.line;
		std::string col_name    = cur.expect_identifier();
		cur.expect_symbol('=');
		auto value = parse_literal(cur);
		node->assignments.push_back(
		    std::make_unique<AstAssignment>(std::move(col_name), std::move(value), assign_line));
		if (!cur.try_symbol(','))
			break;
	}

	if (cur.try_keyword(SQL::Keywords::WHERE)) {
		node->where_clause = parse_expr(cur);
	}

	cur.expect_symbol(';');
	cur.expect_end();
	return node;
}

/* ---------------------------------------------------------------------------
 * DELETE FROM name [WHERE expr];
 * -------------------------------------------------------------------------*/
static AstNodePtr parse_delete_stmt(TokenCursor& cur) {
	int  line = cur.line;
	auto node = std::make_unique<AstDeleteStmt>(line);

	cur.expect_keyword(SQL::Keywords::DELETE_);
	cur.expect_keyword(SQL::Keywords::FROM);
	node->table_name = cur.expect_identifier();

	if (cur.try_keyword(SQL::Keywords::WHERE)) {
		node->where_clause = parse_expr(cur);
	}

	cur.expect_symbol(';');
	cur.expect_end();
	return node;
}

/* ---------------------------------------------------------------------------
 * ALTER TABLE name ADD [COLUMN] col type;
 * ALTER TABLE name DROP [COLUMN] col;
 * -------------------------------------------------------------------------*/
static AstNodePtr parse_alter_table(TokenCursor& cur) {
	int  line = cur.line;
	auto node = std::make_unique<AstAlterTableStmt>(line);

	cur.expect_keyword(SQL::Keywords::ALTER);
	cur.expect_keyword(SQL::Keywords::TABLE);
	node->table_name = cur.expect_identifier();

	if (cur.try_keyword(SQL::Keywords::ADD)) {
		node->operation = AstAlterTableStmt::Operation::ADD_COLUMN;
		cur.try_keyword(SQL::Keywords::COLUMN);
		node->column_name = cur.expect_identifier();
		if (cur.peek_type() == TOKEN_IDENTIFIER || cur.peek_type() == TOKEN_KEYWORD) {
			node->column_type = cur.consume().value;
		} else {
			throw SqlError(SQL_ERROR_SYNTAX, line, "Expected column type after column name.");
		}
	} else if (cur.try_keyword(SQL::Keywords::DROP)) {
		node->operation = AstAlterTableStmt::Operation::DROP_COLUMN;
		cur.try_keyword(SQL::Keywords::COLUMN);
		node->column_name = cur.expect_identifier();
	} else {
		throw SqlError(SQL_ERROR_SYNTAX, line, "Expected ADD or DROP after ALTER TABLE.");
	}

	cur.expect_symbol(';');
	cur.expect_end();
	return node;
}

/* ===========================================================================
 * Future statement stubs
 * =========================================================================== */

static AstNodePtr parse_drop_table(TokenCursor& cur) {
	throw SqlError(SQL_ERROR_UNSUPPORTED, cur.line, "DROP TABLE is not yet implemented.");
}

static AstNodePtr parse_explain_stmt(TokenCursor& cur) {
	throw SqlError(SQL_ERROR_UNSUPPORTED, cur.line, "EXPLAIN is not yet implemented.");
}

/* ===========================================================================
 * print_ast — recursive pretty-printer for the AST.
 *
 * Uses a `path` vector of booleans that records, for each ancestor level,
 * whether that ancestor still has more siblings below (true = open branch,
 * false = last child). This drives the correct ├─ / └─ / │ rendering.
 *
 * Example output:
 *   SelectStmt  (line 3)
 *   ├─ distinct: false
 *   ├─ columns:
 *   │  └─ SelectCol
 *   │     └─ Star  (*)
 *   └─ from:
 *      └─ TableRef  "Test"
 * =========================================================================== */

/*
 * Build the indentation prefix for a node at a given depth.
 *   path[i] == true  → level i still has siblings below → draw │
 *   path[i] == false → level i is the last child         → draw space
 * The last entry in `path` is for this node itself.
 */
static std::string make_prefix(const std::vector<bool>& path) {
	std::string s;
	/* For every level except the last, draw a vertical bar or blank. */
	for (std::size_t i = 0; i + 1 < path.size(); ++i)
		s += path[i] ? "\xE2\x94\x82  " : "   "; /* │   or    */
	/* For this node itself, draw the branch connector. */
	if (!path.empty())
		s += path.back() ? "\xE2\x94\x9C\xE2\x94\x80 " : "\xE2\x94\x94\xE2\x94\x80 "; /* ├─  or  └─ */
	return s;
}

/* Forward declaration. */
static void print_node(const AstNode* node, std::vector<bool> path);

/* Print a leaf attribute line (no further children). */
static void print_attr(const std::string& label, std::vector<bool> path) {
	std::cout << make_prefix(path) << label << "\n";
}

/* Iterate a list of child AstNodePtr and recurse with updated path. */
static void print_children(const AstNodeList& list, std::vector<bool> path) {
	for (std::size_t i = 0; i < list.size(); ++i) {
		path.push_back(i + 1 < list.size()); /* true = more siblings remain */
		print_node(list[i].get(), path);
		path.pop_back();
	}
}

static void print_node(const AstNode* node, std::vector<bool> path) {
	if (!node) {
		print_attr("<null>", path);
		return;
	}

	/* Helper: emit one attribute as a child of the current node.
	 * `more` = true when there are sibling attributes/children after this one. */
	auto attr = [&](bool more, const std::string& text) {
		path.push_back(more);
		print_attr(text, path);
		path.pop_back();
	};

	switch (node->kind) {

	/* ---- Statements ---- */

	case AstNodeKind::STMT_CREATE_TABLE: {
		const auto& n = ast_cast<AstCreateTableStmt>(*node);
		std::cout << make_prefix(path)
		          << "CreateTableStmt  (line " << n.line << ")\n";
		attr(false, "table: \"" + n.table_name + "\"");
		break;
	}

	case AstNodeKind::STMT_INSERT: {
		const auto& n = ast_cast<AstInsertStmt>(*node);
		std::cout << make_prefix(path)
		          << "InsertStmt  (line " << n.line << ")\n";
		attr(true, "table: \"" + n.table_name + "\"");
		/* "values:" label then children */
		path.push_back(false);
		print_attr("values:", path);
		print_children(n.values, path);
		path.pop_back();
		break;
	}

	case AstNodeKind::STMT_SELECT: {
		const auto& n = ast_cast<AstSelectStmt>(*node);
		std::cout << make_prefix(path)
		          << "SelectStmt  (line " << n.line << ")\n";
		bool has_from = static_cast<bool>(n.from);
		attr(true,     "distinct: " + std::string(n.distinct ? "true" : "false"));
		/* "columns:" label then children */
		path.push_back(has_from);
		print_attr("columns:", path);
		print_children(n.columns, path);
		path.pop_back();
		/* "from:" label then child */
		if (has_from) {
			path.push_back(false);
			print_attr("from:", path);
			path.push_back(false);
			print_node(n.from.get(), path);
			path.pop_back();
			path.pop_back();
		}
		break;
	}

	case AstNodeKind::STMT_SHOW: {
		const auto& n = ast_cast<AstShowStmt>(*node);
		std::cout << make_prefix(path)
		          << "ShowStmt  (line " << n.line << ")\n";
		if (n.show_tables) {
			attr(false, "target: TABLES");
		} else {
			attr(false, "target: TABLE \"" + n.table_name + "\"");
		}
		break;
	}

	case AstNodeKind::STMT_DELETE: {
		const auto& n = ast_cast<AstDeleteStmt>(*node);
		std::cout << make_prefix(path)
		          << "DeleteStmt  (line " << n.line << ")\n";
		attr(static_cast<bool>(n.where_clause), "table: \"" + n.table_name + "\"");
		if (n.where_clause) {
			path.push_back(false);
			print_attr("where:", path);
			path.push_back(false);
			print_node(n.where_clause.get(), path);
			path.pop_back();
			path.pop_back();
		}
		break;
	}

	case AstNodeKind::STMT_UPDATE: {
		const auto& n = ast_cast<AstUpdateStmt>(*node);
		std::cout << make_prefix(path)
		          << "UpdateStmt  (line " << n.line << ")\n";
		attr(true, "table: \"" + n.table_name + "\"");
		path.push_back(static_cast<bool>(n.where_clause));
		print_attr("set:", path);
		print_children(n.assignments, path);
		path.pop_back();
		if (n.where_clause) {
			path.push_back(false);
			print_attr("where:", path);
			path.push_back(false);
			print_node(n.where_clause.get(), path);
			path.pop_back();
			path.pop_back();
		}
		break;
	}

	case AstNodeKind::STMT_ALTER_TABLE: {
		const auto& n = ast_cast<AstAlterTableStmt>(*node);
		std::cout << make_prefix(path)
		          << "AlterTableStmt  (line " << n.line << ")\n";
		attr(true, "table: \"" + n.table_name + "\"");
		if (n.operation == AstAlterTableStmt::Operation::ADD_COLUMN) {
			attr(true, "op: ADD COLUMN");
			attr(true, "column: \"" + n.column_name + "\"");
			attr(false, "type: \"" + n.column_type + "\"");
		} else {
			attr(true, "op: DROP COLUMN");
			attr(false, "column: \"" + n.column_name + "\"");
		}
		break;
	}

	/* ---- Structural nodes ---- */

	case AstNodeKind::NODE_ASSIGNMENT: {
		const auto& n = ast_cast<AstAssignment>(*node);
		std::cout << make_prefix(path) << "Assignment  \"" << n.column << "\"\n";
		path.push_back(false);
		print_node(n.value.get(), path);
		path.pop_back();
		break;
	}

	case AstNodeKind::NODE_SELECT_COL: {
		const auto& n = ast_cast<AstSelectCol>(*node);
		std::string label = "SelectCol";
		if (!n.alias.empty()) label += "  AS \"" + n.alias + "\"";
		std::cout << make_prefix(path) << label << "\n";
		path.push_back(false);
		print_node(n.expr.get(), path);
		path.pop_back();
		break;
	}

	case AstNodeKind::NODE_TABLE_REF: {
		const auto& n = ast_cast<AstTableRef>(*node);
		std::string label = "TableRef  \"" + n.name + "\"";
		if (!n.alias.empty()) label += "  AS \"" + n.alias + "\"";
		std::cout << make_prefix(path) << label << "\n";
		break;
	}

	/* ---- Expressions ---- */

	case AstNodeKind::EXPR_STAR:
		std::cout << make_prefix(path) << "Star  (*)\n";
		break;

	case AstNodeKind::EXPR_LITERAL: {
		const auto& n = ast_cast<AstLiteral>(*node);
		const char* tag_str = "STR";
		if (n.tag == AstLiteral::Tag::INTEGER) tag_str = "INT";
		else if (n.tag == AstLiteral::Tag::FLOAT) tag_str = "FLOAT";
		else if (n.tag == AstLiteral::Tag::BOOL) tag_str = "BOOL";
		std::cout << make_prefix(path) << "Literal  " << tag_str << "  \"" << n.value << "\"\n";
		break;
	}

	case AstNodeKind::EXPR_IDENTIFIER: {
		const auto& n = ast_cast<AstIdentifier>(*node);
		std::cout << make_prefix(path) << "Identifier  \"" << n.name << "\"\n";
		break;
	}

	default:
		std::cout << make_prefix(path)
		          << "<node kind=" << static_cast<int>(node->kind) << ">\n";
		break;
	}
}

void print_ast(const AstNode* node, int indent) {
	std::vector<bool> path;
	/* Pre-fill path for the caller-requested indent depth (all false = no open
	 * siblings above; they are just spacing). */
	for (int i = 0; i < indent; ++i)
		path.push_back(false);
	print_node(node, path);
}
