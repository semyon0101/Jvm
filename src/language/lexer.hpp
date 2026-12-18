#pragma once

#include "language.hpp"

namespace svm::language {

// Identifier syntax is shared by the lexer and module filename validation.
bool valid_identifier(std::string_view text);
bool is_keyword(std::string_view text);
std::vector<Token> lex(std::string_view source, const std::string& path);
[[noreturn]] void source_error(const std::string& path, const Token& token, std::string_view message);

}  // namespace svm::language
