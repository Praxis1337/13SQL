/*
 * sql_keywords.h — Authoritative SQL keyword registry for 13SQL.
 *
 * All known SQL keywords are declared here in the `SQL::Keywords` namespace:
 *   - `SQL::Keywords::ALL`   — unordered_set<string> used by the tokenizer
 *                              to classify a word token as KEYWORD vs IDENTIFIER.
 *   - Individual string constants (e.g. SQL::Keywords::SELECT) for use in
 *     parser switch/comparison logic without magic string literals.
 *
 * Add future keywords here even before their parse paths are implemented
 * so that the tokenizer surfaces them correctly from day one.
 *
 * Include: sql_keywords.h
 * Depends on: <string>, <unordered_set>
 */

#ifndef SQL_KEYWORDS_H
#define SQL_KEYWORDS_H

#include <string>
#include <unordered_set>

namespace SQL {
	namespace Keywords {

	/* =========================================================================
	* String constants — use these in parser comparisons instead of literals.
	* ========================================================================= */

	/* --- Data manipulation (DML) --- */
	inline constexpr const char* SELECT   = "SELECT";
	inline constexpr const char* INSERT   = "INSERT";
	inline constexpr const char* UPDATE   = "UPDATE";
	inline constexpr const char* DELETE_  = "DELETE";  /* trailing _ avoids collision with C macro */
	inline constexpr const char* MERGE    = "MERGE";
	inline constexpr const char* REPLACE  = "REPLACE"; /* non-standard but common */

	/* --- Data definition (DDL) --- */
	inline constexpr const char* CREATE   = "CREATE";
	inline constexpr const char* DROP     = "DROP";
	inline constexpr const char* ALTER    = "ALTER";
	inline constexpr const char* ADD      = "ADD";
	inline constexpr const char* COLUMN   = "COLUMN";
	inline constexpr const char* TABLE    = "TABLE";
	inline constexpr const char* VIEW     = "VIEW";
	inline constexpr const char* INDEX    = "INDEX";
	inline constexpr const char* SCHEMA   = "SCHEMA";
	inline constexpr const char* DATABASE = "DATABASE";
	inline constexpr const char* TRIGGER  = "TRIGGER";
	inline constexpr const char* SEQUENCE = "SEQUENCE";

	/* --- Clauses & sub-clauses --- */
	inline constexpr const char* FROM     = "FROM";
	inline constexpr const char* WHERE    = "WHERE";
	inline constexpr const char* SET      = "SET";
	inline constexpr const char* INTO     = "INTO";
	inline constexpr const char* VALUES   = "VALUES";
	inline constexpr const char* ON       = "ON";
	inline constexpr const char* AS       = "AS";
	inline constexpr const char* IN       = "IN";
	inline constexpr const char* EXISTS   = "EXISTS";

	/* --- Joins --- */
	inline constexpr const char* JOIN     = "JOIN";
	inline constexpr const char* INNER    = "INNER";
	inline constexpr const char* LEFT     = "LEFT";
	inline constexpr const char* RIGHT    = "RIGHT";
	inline constexpr const char* FULL     = "FULL";
	inline constexpr const char* OUTER    = "OUTER";
	inline constexpr const char* CROSS    = "CROSS";
	inline constexpr const char* NATURAL  = "NATURAL";
	inline constexpr const char* USING    = "USING";

	/* --- Ordering & grouping --- */
	inline constexpr const char* ORDER    = "ORDER";
	inline constexpr const char* BY       = "BY";
	inline constexpr const char* GROUP    = "GROUP";
	inline constexpr const char* HAVING   = "HAVING";
	inline constexpr const char* ASC      = "ASC";
	inline constexpr const char* DESC     = "DESC";

	/* --- Limits --- */
	inline constexpr const char* LIMIT    = "LIMIT";
	inline constexpr const char* OFFSET   = "OFFSET";
	inline constexpr const char* FETCH    = "FETCH";
	inline constexpr const char* FIRST    = "FIRST";
	inline constexpr const char* NEXT     = "NEXT";
	inline constexpr const char* ROWS     = "ROWS";
	inline constexpr const char* ONLY     = "ONLY";

	/* --- Logical operators --- */
	inline constexpr const char* AND      = "AND";
	inline constexpr const char* OR       = "OR";
	inline constexpr const char* NOT      = "NOT";
	inline constexpr const char* BETWEEN  = "BETWEEN";
	inline constexpr const char* LIKE     = "LIKE";
	inline constexpr const char* ILIKE    = "ILIKE";  /* case-insensitive LIKE (PostgreSQL) */
	inline constexpr const char* IS       = "IS";
	inline constexpr const char* NULL_    = "NULL";   /* trailing _ avoids C macro collision */
	inline constexpr const char* TRUE_    = "TRUE";
	inline constexpr const char* FALSE_   = "FALSE";

	/* --- Set operations --- */
	inline constexpr const char* UNION    = "UNION";
	inline constexpr const char* EXCEPT   = "EXCEPT";
	inline constexpr const char* INTERSECT = "INTERSECT";
	inline constexpr const char* ALL      = "ALL";
	inline constexpr const char* DISTINCT = "DISTINCT";

	/* --- Column / type modifiers --- */
	inline constexpr const char* PRIMARY  = "PRIMARY";
	inline constexpr const char* KEY      = "KEY";
	inline constexpr const char* FOREIGN  = "FOREIGN";
	inline constexpr const char* REFERENCES = "REFERENCES";
	inline constexpr const char* UNIQUE   = "UNIQUE";
	inline constexpr const char* DEFAULT  = "DEFAULT";
	inline constexpr const char* NOT_NULL = "NOT NULL";  /* conceptual; tokenized as NOT + NULL */
	inline constexpr const char* CHECK    = "CHECK";
	inline constexpr const char* CONSTRAINT = "CONSTRAINT";
	inline constexpr const char* IF       = "IF";

	/* --- Transaction control (TCL) --- */
	inline constexpr const char* BEGIN    = "BEGIN";
	inline constexpr const char* COMMIT   = "COMMIT";
	inline constexpr const char* ROLLBACK = "ROLLBACK";
	inline constexpr const char* SAVEPOINT = "SAVEPOINT";
	inline constexpr const char* RELEASE  = "RELEASE";
	inline constexpr const char* TRANSACTION = "TRANSACTION";

	/* --- Utility / admin --- */
	inline constexpr const char* EXPLAIN  = "EXPLAIN";
	inline constexpr const char* ANALYZE  = "ANALYZE";
	inline constexpr const char* VACUUM   = "VACUUM";
	inline constexpr const char* SHOW     = "SHOW";
	inline constexpr const char* USE      = "USE";
	inline constexpr const char* DESCRIBE = "DESCRIBE";

	/* --- Aggregate functions (tokenized as IDENTIFIER unless listed here) --- */
	inline constexpr const char* COUNT    = "COUNT";
	inline constexpr const char* SUM      = "SUM";
	inline constexpr const char* AVG      = "AVG";
	inline constexpr const char* MIN      = "MIN";
	inline constexpr const char* MAX      = "MAX";

	/* --- Data types (common; tokenized as keywords so the parser can classify columns) --- */
	inline constexpr const char* INT      = "INT";
	inline constexpr const char* INTEGER  = "INTEGER";
	inline constexpr const char* BIGINT   = "BIGINT";
	inline constexpr const char* SMALLINT = "SMALLINT";
	inline constexpr const char* TEXT     = "TEXT";
	inline constexpr const char* VARCHAR  = "VARCHAR";
	inline constexpr const char* CHAR_    = "CHAR";    /* trailing _ avoids C++ keyword clash */
	inline constexpr const char* BOOLEAN  = "BOOLEAN";
	inline constexpr const char* BOOL     = "BOOL";
	inline constexpr const char* FLOAT    = "FLOAT";
	inline constexpr const char* DOUBLE   = "DOUBLE";
	inline constexpr const char* REAL     = "REAL";
	inline constexpr const char* NUMERIC  = "NUMERIC";
	inline constexpr const char* DECIMAL  = "DECIMAL";
	inline constexpr const char* DATE     = "DATE";
	inline constexpr const char* TIME     = "TIME";
	inline constexpr const char* TIMESTAMP = "TIMESTAMP";
	inline constexpr const char* BLOB     = "BLOB";

	/* =========================================================================
	* KEYWORD_SET — complete set used by the tokenizer's keyword classifier.
	*
	* Every string listed above should also appear here (or it will be
	* classified as an IDENTIFIER by the tokenizer).
	* ========================================================================= */
	inline const std::unordered_set<std::string> KEYWORD_SET = {
		/* DML */
		"SELECT", "INSERT", "UPDATE", "DELETE", "MERGE", "REPLACE",
		/* DDL */
		"CREATE", "DROP", "ALTER", "ADD", "COLUMN", "TABLE", "VIEW", "INDEX", "SCHEMA",
		"DATABASE", "TRIGGER", "SEQUENCE",
		/* Clauses */
		"FROM", "WHERE", "SET", "INTO", "VALUES", "ON", "AS", "IN", "EXISTS",
		/* Joins */
		"JOIN", "INNER", "LEFT", "RIGHT", "FULL", "OUTER", "CROSS", "NATURAL", "USING",
		/* Ordering & grouping */
		"ORDER", "BY", "GROUP", "HAVING", "ASC", "DESC",
		/* Limits */
		"LIMIT", "OFFSET", "FETCH", "FIRST", "NEXT", "ROWS", "ONLY",
		/* Logical */
		"AND", "OR", "NOT", "BETWEEN", "LIKE", "ILIKE", "IS", "NULL", "TRUE", "FALSE",
		/* Set ops */
		"UNION", "EXCEPT", "INTERSECT", "ALL", "DISTINCT",
		/* Column / type modifiers */
		"PRIMARY", "KEY", "FOREIGN", "REFERENCES", "UNIQUE", "DEFAULT",
		"CHECK", "CONSTRAINT", "IF",
		/* TCL */
		"BEGIN", "COMMIT", "ROLLBACK", "SAVEPOINT", "RELEASE", "TRANSACTION",
		/* Utility */
		"EXPLAIN", "ANALYZE", "VACUUM", "SHOW", "USE", "DESCRIBE",
		/* Aggregates */
		"COUNT", "SUM", "AVG", "MIN", "MAX",
		/* Data types */
		"INT", "INTEGER", "BIGINT", "SMALLINT", "TEXT", "VARCHAR", "CHAR",
		"BOOLEAN", "BOOL", "FLOAT", "DOUBLE", "REAL", "NUMERIC", "DECIMAL",
		"DATE", "TIME", "TIMESTAMP", "BLOB",
	};

	} // namespace Keywords
} // namespace SQL

#endif /* SQL_KEYWORDS_H */
