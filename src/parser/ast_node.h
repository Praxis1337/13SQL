/*
 * ast_node.h — Full AST node hierarchy for 13SQL.
 *
 * Design principles:
 *   - One base type  : AstNode  (kind tag + source line; no virtual dispatch)
 *   - Many subtypes  : one struct per grammar concept, inherits AstNode
 *   - Owned children : every child node is held by std::unique_ptr<AstNode>
 *   - No allocation  : leaf nodes (literals, identifiers) store their data inline
 *
 * The `kind` field in every node lets the executor/walker switch without RTTI.
 * Cast with ast_cast<T>(node) — it asserts the kind matches in debug builds.
 *
 * Depends on: sql_defs.h (operators, sort order, join type, conflict action)
 *             tokenizer.h (SqlLiteral tag reused)
 */

#ifndef AST_NODE_H
#define AST_NODE_H

#include "sql_defs.h"

#include <cassert>
#include <memory>
#include <string>
#include <vector>

/* ===========================================================================
 * AstNodeKind — discriminator for every node in the tree.
 * Grouped by category so ranges can be tested with simple comparisons.
 * =========================================================================== */
enum class AstNodeKind {
	/* -----------------------------------------------------------------------
	 * Statements  (top-level; always the root of a parse result)
	 * --------------------------------------------------------------------- */
	STMT_SELECT,       /* SELECT … FROM … [WHERE …] [ORDER BY …] [LIMIT …] */
	STMT_INSERT,       /* INSERT INTO … VALUES (…) */
	STMT_CREATE_TABLE, /* CREATE TABLE … (col_def, …) */
	STMT_UPDATE,       /* UPDATE … SET col=expr [WHERE …]          (future) */
	STMT_DELETE,       /* DELETE FROM … [WHERE …]                   (future) */
	STMT_DROP_TABLE,   /* DROP TABLE [IF EXISTS] …                  (future) */
	STMT_ALTER_TABLE,  /* ALTER TABLE … ADD/DROP/RENAME …           (future) */
	STMT_CREATE_INDEX, /* CREATE [UNIQUE] INDEX … ON … (col, …)     (future) */
	STMT_BEGIN,        /* BEGIN [TRANSACTION]                        (future) */
	STMT_COMMIT,       /* COMMIT                                     (future) */
	STMT_ROLLBACK,     /* ROLLBACK [TO SAVEPOINT …]                  (future) */
	STMT_EXPLAIN,      /* EXPLAIN …                                  (future) */
	STMT_SHOW,         /* SHOW TABLES | SHOW TABLE name              */

	/* -----------------------------------------------------------------------
	 * Expressions  (produce a value; appear in SELECT list, WHERE, etc.)
	 * --------------------------------------------------------------------- */
	EXPR_LITERAL,    /* integer or string constant: 42, 'hello'   */
	EXPR_IDENTIFIER, /* bare name: column_name, table_name        */
	EXPR_STAR,       /* the * in SELECT * or COUNT(*)             */
	EXPR_BINARY_OP,  /* left <op> right                           */
	EXPR_UNARY_OP,   /* <op> expr  (NOT x, -x)                   */
	EXPR_FUNC_CALL,  /* func_name( arg, … )                       */
	EXPR_SUBQUERY,   /* ( SELECT … )                              */
	EXPR_IN_LIST,    /* expr IN (v1, v2, …)                       */
	EXPR_BETWEEN,    /* expr BETWEEN lo AND hi                    */
	EXPR_IS_NULL,    /* expr IS [NOT] NULL                        */
	EXPR_CAST,       /* CAST(expr AS type)                        */

	/* -----------------------------------------------------------------------
	 * Structural / clause nodes  (shape a statement but are not expressions)
	 * --------------------------------------------------------------------- */
	NODE_COLUMN_REF,  /* [table.]column — qualified column reference        */
	NODE_TABLE_REF,   /* table_name [AS alias]                              */
	NODE_COLUMN_DEF,  /* name type [NOT NULL] [DEFAULT expr] [PRIMARY KEY]  */
	NODE_VALUE_LIST,  /* (expr, expr, …)  — one row of VALUES               */
	NODE_SELECT_COL,  /* an item in the SELECT list: expr [AS alias]        */
	NODE_JOIN,        /* [type] JOIN table_ref ON condition                  */
	NODE_ORDER_TERM,  /* expr ASC|DESC  — one ORDER BY term                 */
	NODE_LIMIT,       /* LIMIT n [OFFSET m]                                 */
	NODE_ASSIGNMENT,  /* col = expr  — used in UPDATE SET clause            */

	INVALID /* sentinel — must be last */
};

/* ===========================================================================
 * Forward declaration helpers
 * =========================================================================== */
struct AstNode;
using AstNodePtr  = std::unique_ptr<AstNode>;
using AstNodeList = std::vector<AstNodePtr>;

/* ===========================================================================
 * AstNode — base for every node in the tree.
 *
 * Do NOT instantiate AstNode directly — always use a specialized subtype.
 * =========================================================================== */
struct AstNode {
	AstNodeKind kind;
	int         line; /* 1-based source line where this node starts */

	explicit AstNode(AstNodeKind k, int ln = 0) : kind(k), line(ln) {}

	/* Non-copyable; moves are fine (unique_ptr ownership). */
	AstNode(const AstNode&)            = delete;
	AstNode& operator=(const AstNode&) = delete;

	virtual ~AstNode() = default;
};

/* ---------------------------------------------------------------------------
 * ast_cast<T>(node) — safe downcast in debug builds.
 * Usage:  auto& sel = ast_cast<AstSelectStmt>(*node);
 * -------------------------------------------------------------------------*/
template <typename T>
T& ast_cast(AstNode& node) {
	assert(node.kind == T::KIND && "ast_cast: kind mismatch");
	return static_cast<T&>(node);
}
template <typename T>
const T& ast_cast(const AstNode& node) {
	assert(node.kind == T::KIND && "ast_cast: kind mismatch");
	return static_cast<const T&>(node);
}

/* ===========================================================================
 * ── EXPRESSION NODES ──────────────────────────────────────────────────────
 * =========================================================================== */

/* ---------------------------------------------------------------------------
 * AstLiteral — integer or string constant.
 *   42          → tag = LIT_INTEGER, value = "42"
 *   'hello'     → tag = LIT_STRING,  value = "hello"
 * -------------------------------------------------------------------------*/
struct AstLiteral : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::EXPR_LITERAL;

	enum class Tag { INTEGER, FLOAT, BOOL, STRING } tag;
	std::string value; /* raw parsed text */

	AstLiteral(Tag t, std::string v, int ln = 0)
	    : AstNode(KIND, ln), tag(t), value(std::move(v)) {}
};

/* ---------------------------------------------------------------------------
 * AstIdentifier — a bare name (column or table reference without qualification).
 * -------------------------------------------------------------------------*/
struct AstIdentifier : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::EXPR_IDENTIFIER;

	std::string name;

	AstIdentifier(std::string n, int ln = 0)
	    : AstNode(KIND, ln), name(std::move(n)) {}
};

/* ---------------------------------------------------------------------------
 * AstStar — the * wildcard (SELECT *, COUNT(*)).
 * -------------------------------------------------------------------------*/
struct AstStar : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::EXPR_STAR;

	explicit AstStar(int ln = 0) : AstNode(KIND, ln) {}
};

/* ---------------------------------------------------------------------------
 * AstBinaryExpr — left <op> right.
 * -------------------------------------------------------------------------*/
struct AstBinaryExpr : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::EXPR_BINARY_OP;

	SqlBinaryOp op;
	AstNodePtr  left;
	AstNodePtr  right;

	AstBinaryExpr(SqlBinaryOp o, AstNodePtr l, AstNodePtr r, int ln = 0)
	    : AstNode(KIND, ln), op(o), left(std::move(l)), right(std::move(r)) {}
};

/* ---------------------------------------------------------------------------
 * AstUnaryExpr — <op> expr  (e.g. NOT x, -price).
 * -------------------------------------------------------------------------*/
struct AstUnaryExpr : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::EXPR_UNARY_OP;

	SqlUnaryOp op;
	AstNodePtr operand;

	AstUnaryExpr(SqlUnaryOp o, AstNodePtr operand, int ln = 0)
	    : AstNode(KIND, ln), op(o), operand(std::move(operand)) {}
};

/* ---------------------------------------------------------------------------
 * AstFuncCall — func_name(arg1, arg2, …) including aggregate functions.
 * -------------------------------------------------------------------------*/
struct AstFuncCall : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::EXPR_FUNC_CALL;

	std::string  name;        /* upper-cased function name */
	bool         distinct;    /* COUNT(DISTINCT …) */
	AstNodeList  args;        /* argument expressions */

	AstFuncCall(std::string n, bool dist, AstNodeList a, int ln = 0)
	    : AstNode(KIND, ln), name(std::move(n)), distinct(dist), args(std::move(a)) {}
};

/* ---------------------------------------------------------------------------
 * AstInList — expr IN (v1, v2, …).
 * -------------------------------------------------------------------------*/
struct AstInList : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::EXPR_IN_LIST;

	bool        negated; /* NOT IN */
	AstNodePtr  subject; /* left-hand expression */
	AstNodeList items;   /* the list elements */

	AstInList(bool neg, AstNodePtr subj, AstNodeList its, int ln = 0)
	    : AstNode(KIND, ln), negated(neg), subject(std::move(subj)), items(std::move(its)) {}
};

/* ---------------------------------------------------------------------------
 * AstBetween — expr BETWEEN lo AND hi.
 * -------------------------------------------------------------------------*/
struct AstBetween : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::EXPR_BETWEEN;

	bool       negated;
	AstNodePtr subject;
	AstNodePtr lo;
	AstNodePtr hi;

	AstBetween(bool neg, AstNodePtr subj, AstNodePtr lo_, AstNodePtr hi_, int ln = 0)
	    : AstNode(KIND, ln), negated(neg), subject(std::move(subj)),
	      lo(std::move(lo_)), hi(std::move(hi_)) {}
};

/* ---------------------------------------------------------------------------
 * AstIsNull — expr IS [NOT] NULL.
 * -------------------------------------------------------------------------*/
struct AstIsNull : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::EXPR_IS_NULL;

	bool       negated; /* IS NOT NULL */
	AstNodePtr subject;

	AstIsNull(bool neg, AstNodePtr subj, int ln = 0)
	    : AstNode(KIND, ln), negated(neg), subject(std::move(subj)) {}
};

/* ===========================================================================
 * ── STRUCTURAL / CLAUSE NODES ─────────────────────────────────────────────
 * =========================================================================== */

/* ---------------------------------------------------------------------------
 * AstColumnRef — [table_name.]column_name.
 * -------------------------------------------------------------------------*/
struct AstColumnRef : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::NODE_COLUMN_REF;

	std::string table;  /* empty if unqualified */
	std::string column;

	AstColumnRef(std::string tbl, std::string col, int ln = 0)
	    : AstNode(KIND, ln), table(std::move(tbl)), column(std::move(col)) {}
};

/* ---------------------------------------------------------------------------
 * AstTableRef — table_name [AS alias].
 * -------------------------------------------------------------------------*/
struct AstTableRef : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::NODE_TABLE_REF;

	std::string name;
	std::string alias; /* empty if no alias */

	AstTableRef(std::string n, std::string alias = {}, int ln = 0)
	    : AstNode(KIND, ln), name(std::move(n)), alias(std::move(alias)) {}
};

/* ---------------------------------------------------------------------------
 * AstColumnDef — column definition inside CREATE TABLE.
 *   name  type  [NOT NULL]  [DEFAULT expr]  [PRIMARY KEY]  [UNIQUE]
 * -------------------------------------------------------------------------*/
struct AstColumnDef : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::NODE_COLUMN_DEF;

	std::string type_name;
	std::string col_name;
	bool        not_null;
	bool        primary_key;
	bool        unique;
	AstNodePtr  default_expr; /* nullptr if no DEFAULT */

	AstColumnDef(std::string col, std::string type, bool nn, bool pk, bool uniq,
	             AstNodePtr def, int ln = 0)
	    : AstNode(KIND, ln), type_name(std::move(type)), col_name(std::move(col)),
	      not_null(nn), primary_key(pk), unique(uniq), default_expr(std::move(def)) {}
};

/* ---------------------------------------------------------------------------
 * AstSelectCol — one item in the SELECT projection list.
 *   expr [AS alias]    or    *
 * -------------------------------------------------------------------------*/
struct AstSelectCol : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::NODE_SELECT_COL;

	AstNodePtr  expr;  /* the expression (may be AstStar) */
	std::string alias; /* empty if no AS alias */

	AstSelectCol(AstNodePtr e, std::string a = {}, int ln = 0)
	    : AstNode(KIND, ln), expr(std::move(e)), alias(std::move(a)) {}
};

/* ---------------------------------------------------------------------------
 * AstJoin — a single JOIN clause inside a SELECT FROM list.
 * -------------------------------------------------------------------------*/
struct AstJoin : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::NODE_JOIN;

	SqlJoinType join_type;
	AstNodePtr  table;     /* AstTableRef */
	AstNodePtr  condition; /* ON expr — nullptr for CROSS JOIN / NATURAL JOIN */

	AstJoin(SqlJoinType jt, AstNodePtr tbl, AstNodePtr cond, int ln = 0)
	    : AstNode(KIND, ln), join_type(jt), table(std::move(tbl)),
	      condition(std::move(cond)) {}
};

/* ---------------------------------------------------------------------------
 * AstOrderTerm — one term in ORDER BY: expr [ASC|DESC].
 * -------------------------------------------------------------------------*/
struct AstOrderTerm : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::NODE_ORDER_TERM;

	AstNodePtr  expr;
	SqlSortOrder order;

	AstOrderTerm(AstNodePtr e, SqlSortOrder o, int ln = 0)
	    : AstNode(KIND, ln), expr(std::move(e)), order(o) {}
};

/* ---------------------------------------------------------------------------
 * AstLimit — LIMIT count [OFFSET skip].
 * -------------------------------------------------------------------------*/
struct AstLimit : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::NODE_LIMIT;

	AstNodePtr count;  /* expression for the row count */
	AstNodePtr offset; /* expression for OFFSET — nullptr if absent */

	AstLimit(AstNodePtr cnt, AstNodePtr off = nullptr, int ln = 0)
	    : AstNode(KIND, ln), count(std::move(cnt)), offset(std::move(off)) {}
};

/* ---------------------------------------------------------------------------
 * AstAssignment — col = expr used in UPDATE SET.
 * -------------------------------------------------------------------------*/
struct AstAssignment : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::NODE_ASSIGNMENT;

	std::string column;
	AstNodePtr  value;

	AstAssignment(std::string col, AstNodePtr val, int ln = 0)
	    : AstNode(KIND, ln), column(std::move(col)), value(std::move(val)) {}
};

/* ===========================================================================
 * ── STATEMENT NODES ───────────────────────────────────────────────────────
 * =========================================================================== */

/* ---------------------------------------------------------------------------
 * AstSelectStmt — SELECT cols FROM table [JOIN …] [WHERE …]
 *                 [GROUP BY …] [HAVING …] [ORDER BY …] [LIMIT …]
 * -------------------------------------------------------------------------*/
struct AstSelectStmt : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::STMT_SELECT;

	bool        distinct;    /* SELECT DISTINCT */
	bool        select_all;  /* true when projection is * */
	AstNodeList columns;     /* projection list — vector of AstSelectCol */
	AstNodePtr  from;        /* AstTableRef (primary table) */
	AstNodeList joins;       /* vector of AstJoin — empty if no JOINs */
	AstNodePtr  where_clause;  /* nullptr if no WHERE */
	AstNodeList group_by;    /* GROUP BY expressions */
	AstNodePtr  having;      /* nullptr if no HAVING */
	AstNodeList order_by;    /* vector of AstOrderTerm */
	AstNodePtr  limit;       /* AstLimit — nullptr if no LIMIT */

	explicit AstSelectStmt(int ln = 0)
	    : AstNode(KIND, ln), distinct(false), select_all(false) {}
};

/* ---------------------------------------------------------------------------
 * AstInsertStmt — INSERT INTO table VALUES (expr, …)
 * -------------------------------------------------------------------------*/
struct AstInsertStmt : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::STMT_INSERT;

	std::string             table_name;
	std::vector<std::string> columns;    /* explicit column list — empty = all */
	AstNodeList              values;     /* one value expression per column */
	SqlConflictAction        on_conflict; /* CONFLICT_ABORT if not specified */

	explicit AstInsertStmt(int ln = 0)
	    : AstNode(KIND, ln), on_conflict(CONFLICT_ABORT) {}
};

/* ---------------------------------------------------------------------------
 * AstCreateTableStmt — CREATE [IF NOT EXISTS] TABLE name (col_def, …)
 * -------------------------------------------------------------------------*/
struct AstCreateTableStmt : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::STMT_CREATE_TABLE;

	std::string table_name;
	bool        if_not_exists;
	AstNodeList columns; /* vector of AstColumnDef */

	explicit AstCreateTableStmt(int ln = 0)
	    : AstNode(KIND, ln), if_not_exists(false) {}
};

/* ---------------------------------------------------------------------------
 * AstUpdateStmt — UPDATE table SET col=expr [, …] [WHERE …]  (future)
 * -------------------------------------------------------------------------*/
struct AstUpdateStmt : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::STMT_UPDATE;

	std::string table_name;
	AstNodeList assignments; /* vector of AstAssignment */
	AstNodePtr  where_clause;  /* nullptr if no WHERE */

	explicit AstUpdateStmt(int ln = 0) : AstNode(KIND, ln) {}
};

/* ---------------------------------------------------------------------------
 * AstDeleteStmt — DELETE FROM table [WHERE …]  (future)
 * -------------------------------------------------------------------------*/
struct AstDeleteStmt : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::STMT_DELETE;

	std::string table_name;
	AstNodePtr  where_clause; /* nullptr if no WHERE */

	explicit AstDeleteStmt(int ln = 0) : AstNode(KIND, ln) {}
};

/* ---------------------------------------------------------------------------
 * AstAlterTableStmt — ALTER TABLE name ADD|DROP [COLUMN] col [type]
 * -------------------------------------------------------------------------*/
struct AstAlterTableStmt : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::STMT_ALTER_TABLE;

	enum class Operation { ADD_COLUMN, DROP_COLUMN };

	std::string table_name;
	Operation   operation;
	std::string column_name;
	std::string column_type;

	explicit AstAlterTableStmt(int ln = 0)
	    : AstNode(KIND, ln), operation(Operation::ADD_COLUMN) {}
};

/* ---------------------------------------------------------------------------
 * AstDropTableStmt — DROP TABLE [IF EXISTS] name  (future)
 * -------------------------------------------------------------------------*/
struct AstDropTableStmt : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::STMT_DROP_TABLE;

	std::string table_name;
	bool        if_exists;

	explicit AstDropTableStmt(int ln = 0)
	    : AstNode(KIND, ln), if_exists(false) {}
};

/* ---------------------------------------------------------------------------
 * AstExplainStmt — EXPLAIN stmt  (future)
 * -------------------------------------------------------------------------*/
struct AstExplainStmt : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::STMT_EXPLAIN;

	AstNodePtr inner; /* the statement being explained */

	explicit AstExplainStmt(AstNodePtr inner, int ln = 0)
	    : AstNode(KIND, ln), inner(std::move(inner)) {}
};

/* ---------------------------------------------------------------------------
 * AstShowStmt — SHOW TABLES ; or SHOW TABLE name ;
 * -------------------------------------------------------------------------*/
struct AstShowStmt : AstNode {
	static constexpr AstNodeKind KIND = AstNodeKind::STMT_SHOW;

	bool show_tables;       /* true for SHOW TABLES, false for SHOW TABLE <name> */
	std::string table_name; /* empty if show_tables is true */

	explicit AstShowStmt(int ln = 0)
	    : AstNode(KIND, ln), show_tables(true) {}
};

#endif /* AST_NODE_H */
