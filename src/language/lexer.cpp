#include "lexer.hpp"

#include <algorithm>
#include <stdexcept>

namespace svm::language {
namespace {

bool name_start(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

bool digit(char ch) {
    return ch >= '0' && ch <= '9';
}

bool name_part(char ch) {
    return name_start(ch) || digit(ch);
}

}  // namespace

bool valid_identifier(std::string_view text) {
    return !text.empty() && name_start(text.front()) && std::ranges::all_of(text, name_part);
}

[[noreturn]] void source_error(const std::string& path, const Token& token, std::string_view message) {
    throw std::runtime_error(path + ":" + std::to_string(token.line) + ":" + std::to_string(token.column)
                             + ": " + std::string(message));
}

std::vector<Token> lex(std::string_view source, const std::string& path) {
    std::vector<Token> tokens;
    std::size_t line = 1;
    std::size_t column = 1;
    for (std::size_t pos = 0; pos < source.size();) {
        const auto start = pos;
        const char ch = source[pos];
        if (ch == '\n') {
            ++line;
            column = 1;
            ++pos;
            continue;
        }
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\f' || ch == '\v') {
            ++pos;
            ++column;
            continue;
        }
        if (ch == '/' && source.substr(pos, 2) == "//") {
            const auto end = source.find('\n', pos);
            pos = end == std::string_view::npos ? source.size() : end;
            column += pos - start;
            continue;
        }

        TokenKind kind = TokenKind::Punctuation;
        if (name_start(ch)) {
            kind = TokenKind::Name;
            while (pos < source.size() && name_part(source[pos])) {
                ++pos;
            }
        } else if (digit(ch)) {
            kind = TokenKind::Number;
            while (pos < source.size() && digit(source[pos])) {
                ++pos;
            }
        } else {
            const auto pair = source.substr(pos, 2);
            // Leave '>' separate: Box<int>=value closes a type before assignment.
            if (pair == "==" || pair == "!=" || pair == "<="
                || pair == "->" || pair == "&&" || pair == "||") {
                pos += 2;
            } else if (std::string_view("(){}[],;:.=+-*/%!<>").find(ch) != std::string_view::npos) {
                ++pos;
            } else {
                source_error(path, {kind, std::string(1, ch), line, column}, "unexpected character");
            }
        }
        tokens.push_back({kind, std::string(source.substr(start, pos - start)), line, column});
        column += pos - start;
    }
    tokens.push_back({TokenKind::End, "", line, column});
    return tokens;
}

bool is_keyword(std::string_view text) {
    constexpr std::string_view words[] = {
        "fn", "extern", "class", "extends", "field", "import", "export", "let", "if", "else", "while", "break",
        "continue", "try", "catch", "throw", "return", "new", "this", "true", "false",
        "interface", "implements", "abstract", "final", "sealed", "permits", "constructor",
        "public", "private", "protected", "static", "super", "is", "instanceof", "as", "Fault",
    };
    return std::ranges::find(words, text) != std::end(words);
}

}  // namespace svm::language
