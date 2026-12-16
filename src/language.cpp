#include "language.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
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

[[noreturn]] void error(const std::string& path, const Token& token, std::string_view message) {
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
                error(path, {kind, std::string(1, ch), line, column}, "unexpected character");
            }
        }
        tokens.push_back({kind, std::string(source.substr(start, pos - start)), line, column});
        column += pos - start;
    }
    tokens.push_back({TokenKind::End, "", line, column});
    return tokens;
}

bool keyword(std::string_view text) {
    constexpr std::string_view words[] = {
        "fn", "class", "extends", "field", "import", "export", "let", "if", "else", "while", "break",
        "continue", "try", "catch", "throw", "return", "new", "this", "true", "false",
        "interface", "implements", "abstract", "final", "sealed", "permits", "constructor",
        "public", "private", "protected", "static", "super", "is", "instanceof", "as",
    };
    return std::ranges::find(words, text) != std::end(words);
}

Function function(Parser& parser, Token name, bool exported = false, MemberModifiers modifiers = {}) {
    Function result{std::move(name), {}, {}, std::nullopt, exported, modifiers};
    parser.expect("(");
    if (!parser.match(")")) {
        do {
            auto parameter_name = parser.name();
            auto type = parser.type();
            result.parameters.push_back({std::move(parameter_name), std::move(type)});
        } while (parser.match(","));
        parser.expect(")");
    }
    if (parser.match("->")) {
        result.result = parser.type_name().text;
    }
    if (modifiers.is_abstract) {
        parser.expect(";");
        return result;
    }
    result.body = parser.position();
    parser.expect("{");
    std::size_t depth = 1;
    while (depth != 0) {
        const auto token = parser.take();
        if (token.kind == TokenKind::End) {
            parser.error(token, "expected '}' to close function");
        }
        if (token.text == "{") {
            ++depth;
        } else if (token.text == "}") {
            --depth;
        }
    }
    return result;
}

MemberModifiers member_modifiers(Parser& parser) {
    MemberModifiers result;
    bool seen_access = false;
    for (;;) {
        const auto token = parser.peek();
        if (token.text == "public" || token.text == "protected" || token.text == "private") {
            if (seen_access) {
                parser.error(token, "duplicate access modifier");
            }
            seen_access = true;
            result.access = token.text == "private" ? Access::Private
                          : token.text == "protected" ? Access::Protected : Access::Public;
        } else {
            bool* flag = token.text == "static" ? &result.is_static
                       : token.text == "final" ? &result.is_final
                       : token.text == "abstract" ? &result.is_abstract : nullptr;
            if (!flag) {
                return result;
            }
            if (*flag) {
                parser.error(token, "duplicate member modifier");
            }
            *flag = true;
        }
        parser.take();
    }
}

Class class_body(Parser& parser, bool is_interface, bool is_abstract, bool is_final, bool is_sealed) {
    Class result{};
    result.name = parser.name();
    if (parser.match("<")) {
        result.type_parameter = parser.name();
        parser.expect(">");
        const auto& parameter = *result.type_parameter;
        if (parameter.text == "int" || parameter.text == "array" || parameter.text == "any") {
            parser.error(parameter, "reserved type name");
        }
    }
    result.is_interface = is_interface;
    result.is_abstract = is_abstract || is_interface;
    result.is_final = is_final;
    result.is_sealed = is_sealed;
    if (parser.match("extends")) {
        if (is_interface) {
            parser.error(result.name, "interface inheritance is not supported");
        }
        result.base = parser.type_name().text;
    }
    if (parser.match("implements")) {
        if (is_interface) {
            parser.error(result.name, "an interface cannot implement another type");
        }
        do {
            result.interfaces.push_back(parser.type_name());
        } while (parser.match(","));
    }
    if (parser.match("permits")) {
        if (!is_sealed) {
            parser.error(result.name, "permits requires a sealed class");
        }
        do {
            result.permitted.push_back(parser.type_name());
        } while (parser.match(","));
    }
    if (is_sealed && result.permitted.empty()) {
        parser.error(result.name, "sealed class requires permitted subclasses");
    }
    parser.expect("{");
    while (!parser.match("}")) {
        auto modifiers = member_modifiers(parser);
        if (parser.match("field")) {
            auto name = parser.name();
            auto type = parser.type();
            if (is_interface || modifiers.is_abstract) {
                parser.error(name, "invalid field declaration");
            }
            std::optional<std::size_t> initializer;
            if (parser.match("=")) {
                initializer = parser.position();
                while (parser.peek().kind != TokenKind::End && parser.peek().text != ";"
                       && parser.peek().text != "}") {
                    parser.take();
                }
            }
            parser.expect(";");
            const auto key = name.text;
            if (modifiers.is_final && !initializer) {
                parser.error(name, "final field needs an initializer");
            }
            Field field{{name, std::move(type)}, initializer, modifiers};
            if (!result.fields.emplace(key, std::move(field)).second) {
                parser.error(name, "duplicate field '" + key + "'");
            }
        } else if (parser.match("fn")) {
            modifiers.is_abstract = modifiers.is_abstract || is_interface;
            auto method = function(parser, parser.name(), false, modifiers);
            const auto name = method.name;
            if ((modifiers.is_abstract && (!result.is_abstract || modifiers.is_static || modifiers.is_final
                                          || modifiers.access == Access::Private))
                || (is_interface && modifiers.access != Access::Public)) {
                parser.error(name, "invalid abstract method modifiers");
            }
            const auto key = signature(method);
            if (!result.methods.emplace(key, std::move(method)).second) {
                parser.error(name, "duplicate method signature for '" + name.text + "'");
            }
        } else if (parser.peek().text == "constructor") {
            const auto name = parser.take();
            if (is_interface || modifiers.is_abstract || modifiers.is_static || modifiers.is_final) {
                parser.error(name, "invalid constructor modifiers");
            }
            auto constructor = function(parser, name, false, modifiers);
            if (!constructor.result.empty()) {
                parser.error(name, "constructor cannot declare a return type");
            }
            const auto key = signature(constructor);
            if (!result.constructors.emplace(key, std::move(constructor)).second) {
                parser.error(name, "duplicate constructor signature");
            }
        } else {
            parser.error(parser.peek(), "expected 'field', 'fn', 'constructor' or '}'");
        }
    }
    return result;
}

}  // namespace

std::string signature(const Function& function) {
    std::string result = std::to_string(function.name.text.size()) + "_" + function.name.text;
    for (const auto& parameter : function.parameters) {
        const auto type = parameter.type.empty() ? std::string("any") : parameter.type;
        result += "_" + std::to_string(type.size()) + "_";
        for (const char byte : type) {
            constexpr std::string_view hex = "0123456789abcdef";
            const auto ch = static_cast<unsigned char>(byte);
            result += hex[ch >> 4];
            result += hex[ch & 15];
        }
    }
    return result;
}

const Token& Parser::peek(std::size_t offset) const {
    return module_.tokens[std::min(position_ + offset, module_.tokens.size() - 1)];
}

Token Parser::take() {
    auto token = peek();
    if (token.kind != TokenKind::End) {
        ++position_;
    }
    return token;
}

bool Parser::match(std::string_view text) {
    if (peek().kind == TokenKind::End || peek().text != text) {
        return false;
    }
    ++position_;
    return true;
}

Token Parser::expect(std::string_view text) {
    auto token = take();
    if (token.text != text) {
        error(token, "expected '" + std::string(text) + "'");
    }
    return token;
}

Token Parser::name() {
    auto token = take();
    if (token.kind != TokenKind::Name || keyword(token.text)) {
        error(token, "expected an identifier");
    }
    return token;
}

std::string Parser::type() {
    return match(":") ? type_name().text : "";
}

std::string qualified_name(const Module& module, std::string_view name) {
    return name.find('.') == std::string_view::npos ? module.name + "." + std::string(name) : std::string(name);
}

const Class* lookup_class(const Modules& modules, std::string_view name) {
    const auto dot = name.find('.');
    if (dot == std::string_view::npos) {
        return nullptr;
    }
    const auto module = modules.find(std::string(name.substr(0, dot)));
    if (module == modules.end()) {
        return nullptr;
    }
    const auto type = module->second.classes.find(std::string(name.substr(dot + 1)));
    return type == module->second.classes.end() ? nullptr : &type->second;
}

bool is_template(const Class& type) {
    return type.type_parameter && !type.type_argument;
}

bool Parser::is_generic_type(const std::string& name) const {
    if (!modules_) {
        throw std::logic_error("type lookup requires loaded modules");
    }
    const auto* type = lookup_class(*modules_, qualified_name(module_, name));
    return type && is_template(*type);
}

Token Parser::type_name(bool allow_comparison) {
    auto token = name();
    if (match(".")) {
        token.text += "." + name().text;
    }
    // After 'as' or 'is', '<' starts a comparison unless the type takes an argument.
    if (peek().text == "<" && (!allow_comparison || is_generic_type(token.text))) {
        take();
        token.text += "<" + type_name().text;
        expect(">");
        token.text += ">";
    }
    while (peek().text == "[" && peek(1).text == "]") {
        expect("[");
        expect("]");
        token.text += "[]";
    }
    return token;
}

[[noreturn]] void Parser::error(const Token& token, std::string_view message) const {
    language::error(module_.path, token, message);
}

Module read_module(const std::filesystem::path& path) {
    const auto name = path.stem().string();
    const auto filename = path.string();
    if (name.empty() || !name_start(name.front()) || !std::ranges::all_of(name, name_part) || keyword(name)) {
        throw std::runtime_error(filename + ": invalid module name in filename");
    }
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error(filename + ": cannot open source file");
    }
    const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    Module module{name, filename, lex(source, filename), {}, {}, {}, {}};
    Parser parser(module);
    while (parser.peek().kind != TokenKind::End) {
        if (parser.match("import")) {
            const auto imported = parser.name();
            parser.expect(";");
            if (!module.imports.emplace(imported.text, imported).second) {
                parser.error(imported, "duplicate import '" + imported.text + "'");
            }
            continue;
        }
        const bool exported = parser.match("export");
        bool abstract = false;
        bool final = false;
        bool sealed = false;
        while (parser.peek().text == "abstract" || parser.peek().text == "final" || parser.peek().text == "sealed") {
            const auto modifier = parser.take();
            auto& flag = modifier.text == "abstract" ? abstract : modifier.text == "final" ? final : sealed;
            if (flag) {
                parser.error(modifier, "duplicate type modifier");
            }
            flag = true;
        }
        const bool interface = parser.match("interface");
        if (interface || parser.match("class")) {
            if ((final && (sealed || abstract)) || (interface && (final || sealed))) {
                parser.error(parser.peek(), "conflicting type modifiers");
            }
            auto type = class_body(parser, interface, abstract, final, sealed);
            type.module = module.name;
            type.exported = exported;
            const auto key = type.name;
            if (key.text == "int" || key.text == "array" || key.text == "any" || key.text.starts_with("_sl_")) {
                parser.error(key, "reserved type name");
            }
            if (!module.classes.emplace(key.text, std::move(type)).second) {
                parser.error(key, "duplicate class '" + key.text + "'");
            }
            continue;
        }
        if (abstract || final || sealed) {
            parser.error(parser.peek(), "expected a type declaration");
        }
        parser.expect("fn");
        auto declared = function(parser, parser.name(), exported);
        const auto key = declared.name;
        if (!module.functions.emplace(key.text, std::move(declared)).second) {
            parser.error(key, "duplicate function '" + key.text + "'");
        }
    }
    for (const auto& [imported, token] : module.imports) {
        if (const auto type = module.classes.find(imported); type != module.classes.end()) {
            parser.error(type->second.name, "type '" + imported + "' conflicts with imported module at "
                         + std::to_string(token.line) + ":" + std::to_string(token.column));
        }
    }
    return module;
}

}  // namespace svm::language
