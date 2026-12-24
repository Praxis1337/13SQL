/*
 * tokenizer.h — Lexical scanner for 13SQL.
 *
 * Converts a single SQL statement string into a flat sequence of typed tokens.
 * The classifier uses the canonical keyword set from sql_keywords.h, so
 * every future keyword added there is automatically surfaced correctly here.
 *
 * Depends on: sql_keywords.h (for SQL::Keywords::ALL)
 */

#ifndef TOKENIZER_H
#define TOKENIZER_H

#include "sql_keywords.h"

#include <stdexcept>
#include <string>
#include <vector>

/* ---------------------------------------------------------------------------
 * Token types
 * -------------------------------------------------------------------------*/
typedef enum TokenType {
	TOKEN_KEYWORD,        /* SQL reserved word (uppercased), e.g. SELECT, FROM */
	TOKEN_IDENTIFIER,     /* user-defined name, e.g. table / column names */
	TOKEN_LITERAL_INT,    /* integer literal, e.g. 42 */
	TOKEN_LITERAL_FLOAT,  /* floating-point literal, e.g. 19.99 */
	TOKEN_LITERAL_STRING, /* single-quoted string literal, e.g. 'hello' */
	TOKEN_SYMBOL          /* punctuation: ( ) , ; * = < > etc. */
} TokenType;

/* One scanned token. */
struct Token {
	TokenType   type;
	std::string value;
};

/* Returns a short human-readable label for a TokenType (e.g. "KEYWORD"). */
inline const char* token_type_str(TokenType t) {
	switch (t) {
	case TOKEN_KEYWORD:        return "KEYWORD";
	case TOKEN_IDENTIFIER:     return "IDENTIFIER";
	case TOKEN_LITERAL_INT:    return "LITERAL_INT";
	case TOKEN_LITERAL_FLOAT:  return "LITERAL_FLOAT";
	case TOKEN_LITERAL_STRING: return "LITERAL_STRING";
	case TOKEN_SYMBOL:         return "SYMBOL";
	}
	return "UNKNOWN";
}

/* Tokenizes one SQL statement string (e.g. "SELECT * FROM t;").
 * Returns an ordered token sequence.
 * Throws std::runtime_error on unrecognised or malformed input. */
std::vector<Token> tokenize(const std::string& input);

#endif /* TOKENIZER_H */
