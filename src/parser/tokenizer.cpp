/*
 * Tokenizer implementation: one-pass scan producing keywords, identifiers, literals, symbols.
 * Keyword classification is driven by SQL::Keywords::ALL from sql_keywords.h.
 */

#include "tokenizer.h"

#include <cctype>

namespace {

static std::string to_upper(const std::string& s) {
	std::string out;
	out.reserve(s.size());
	for (unsigned char c : s)
		out.push_back(static_cast<char>(std::toupper(c)));
	return out;
}

} // namespace

std::vector<Token> tokenize(const std::string& input) {
	std::vector<Token> tokens;
	std::size_t        i = 0;

	while (i < input.size()) {
		while (i < input.size() && std::isspace(static_cast<unsigned char>(input[i])))
			++i;

		if (i >= input.size())
			break;

		const char c = input[i];

		/* --- Word: keyword or identifier --- */
		if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
			std::size_t start = i;
			while (i < input.size() &&
			       (std::isalnum(static_cast<unsigned char>(input[i])) || input[i] == '_'))
				++i;
			std::string raw = input.substr(start, i - start);
			std::string up  = to_upper(raw);
			if (SQL::Keywords::KEYWORD_SET.count(up))
				tokens.push_back({TOKEN_KEYWORD, up});
			else
				tokens.push_back({TOKEN_IDENTIFIER, raw});
			continue;
		}

		/* --- Integer or float literal --- */
		if (std::isdigit(static_cast<unsigned char>(c))) {
			std::size_t start    = i;
			bool        is_float = false;
			while (i < input.size() && std::isdigit(static_cast<unsigned char>(input[i])))
				++i;
			if (i + 1 < input.size() && input[i] == '.' &&
			    std::isdigit(static_cast<unsigned char>(input[i + 1]))) {
				is_float = true;
				++i;
				while (i < input.size() && std::isdigit(static_cast<unsigned char>(input[i])))
					++i;
			}
			tokens.push_back(
			    {is_float ? TOKEN_LITERAL_FLOAT : TOKEN_LITERAL_INT, input.substr(start, i - start)});
			continue;
		}

		/* --- String literal (single-quoted) --- */
		if (c == '\'') {
			++i;
			std::string value;
			while (i < input.size() && input[i] != '\'') {
				if (input[i] == '\\' && i + 1 < input.size()) {
					++i;
					value.push_back(input[i]);
				} else {
					value.push_back(input[i]);
				}
				++i;
			}
			if (i >= input.size())
				throw std::runtime_error("Unterminated string literal");
			++i;
			tokens.push_back({TOKEN_LITERAL_STRING, value});
			continue;
		}

		/* --- Symbols / punctuation --- */
		if (c == '(' || c == ')' || c == ',' || c == ';' || c == '*' ||
		    c == '=' || c == '<' || c == '>' || c == '!' || c == '+' ||
		    c == '-' || c == '/' || c == '%' || c == '.' || c == '_') {
			tokens.push_back({TOKEN_SYMBOL, std::string(1, c)});
			++i;
			continue;
		}

		throw std::runtime_error("Unrecognized token starting with '" + std::string(1, c) + "'");
	}

	return tokens;
}
