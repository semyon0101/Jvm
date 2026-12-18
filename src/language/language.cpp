#include "language.hpp"
#include "lexer.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace svm::language {
namespace {

Function function(Parser& parser, Token name, bool exported = false, MemberModifiers modifiers = {}, bool external = false) {
    Function result{std::move(name), {}, {}, std::nullopt, exported, modifiers};
    parser.expect("(");
    std::set<std::string> parameter_names;
    if (!parser.match(")")) {
        do {
            auto parameter_name = parser.name();
            if (!parameter_names.insert(parameter_name.text).second) {
                parser.error(parameter_name, "duplicate parameter name");
            }
            if (result.parameters.size() >= 65'536) {
                parser.error(parameter_name, "too many function parameters");
            }
            auto type = parser.type();
            result.parameters.push_back({std::move(parameter_name), std::move(type)});
        } while (parser.match(","));
        parser.expect(")");
    }
    if (parser.match("->")) {
        result.result = parser.type_name().text;
        result.explicit_result = true;
    }
    if (modifiers.is_abstract || external) {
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
        std::set<std::string> names;
        do {
            auto parameter = parser.name();
            if (parameter.text == "int" || parameter.text == "fault" || parameter.text == "array" || parameter.text == "any"
                || parameter.text.starts_with("_sl_")) {
                parser.error(parameter, "reserved type name");
            }
            if (!names.insert(parameter.text).second) {
                parser.error(parameter, "duplicate type parameter '" + parameter.text + "'");
            }
            if (result.type_parameters.size() >= Parser::nesting_limit) {
                parser.error(parameter, "too many type parameters");
            }
            result.type_parameters.push_back(std::move(parameter));
        } while (parser.match(","));
        parser.expect(">");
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
            if (constructor.explicit_result) {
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
        const auto& type = parameter.type.spelling();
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
    if (token.kind != TokenKind::Name || is_keyword(token.text)) {
        error(token, "expected an identifier");
    }
    return token;
}

std::string Parser::type() {
    return match(":") ? type_name().text : "";
}

Parser::Nesting::Nesting(Parser& parser) : parser_(parser) {
    if (parser_.depth_ >= nesting_limit) {
        parser_.error(parser_.peek(), "syntax nesting limit exceeded");
    }
    ++parser_.depth_;
}

bool Parser::is_generic_type(const std::string& name) const {
    return generic_names_ && generic_names_->contains(name)
        && (!owner_ || std::ranges::none_of(owner_->type_parameters, [&](const Token& parameter) {
            return parameter.text == name;
        }));
}

Token Parser::type_name(bool allow_comparison) {
    const Nesting nesting(*this);
    auto token = name();
    if (match(".")) {
        const auto member = name();
        if (member.text.starts_with("_sl_")) {
            error(member, "reserved compiler type name");
        }
        token.text += "." + member.text;
    } else if (token.text.starts_with("_sl_")) {
        error(token, "reserved compiler type name");
    }
    // After 'as' or 'is', '<' starts a comparison unless the type takes an argument.
    if (peek().text == "<" && (!allow_comparison || is_generic_type(token.text))) {
        take();
        token.text += "<";
        std::size_t arguments = 0;
        do {
            if (++arguments > nesting_limit) {
                error(token, "too many type arguments");
            }
            if (arguments > 1) {
                token.text += ',';
            }
            token.text += type_name().text;
        } while (match(","));
        expect(">");
        token.text += ">";
    }
    std::size_t dimensions = 0;
    while (peek().text == "[" && peek(1).text == "]") {
        if (++dimensions > nesting_limit) {
            error(token, "type nesting limit exceeded");
        }
        expect("[");
        expect("]");
        token.text += "[]";
    }
    return token;
}

[[noreturn]] void Parser::error(const Token& token, std::string_view message) const {
    source_error(module_.path, token, message);
}

Module read_module(const std::filesystem::path& path) {
    const auto name = path.stem().string();
    const auto filename = path.string();
    if (!valid_identifier(name) || is_keyword(name)) {
        throw std::runtime_error(filename + ": invalid module name in filename");
    }
    std::error_code error;
    if (std::filesystem::is_directory(path, error) || error) {
        throw std::runtime_error(filename + ": cannot open source file");
    }
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error(filename + ": cannot open source file");
    }
    const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    Module module{name, filename, lex(source, filename), {}, {}, {}, {}, {}};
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
        if (parser.match("extern")) {
            parser.expect("fn");
            const auto imported = parser.name();
            parser.expect(".");
            auto name = parser.name();
            const auto target = imported.text + "." + name.text;
            auto declared = function(parser, name, false, {}, true);
            if (imported.text == module.name || name.text.starts_with("_sl_")) {
                parser.error(name, "invalid external function name");
            }
            if (!module.external_functions.emplace(target, std::move(declared)).second) {
                parser.error(name, "duplicate external function '" + target + "'");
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
            if (key.text == "int" || key.text == "fault" || key.text == "array" || key.text == "any" || key.text.starts_with("_sl_")) {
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
    for (const auto& [target, function] : module.external_functions) {
        const auto imported = target.substr(0, target.find('.'));
        if (module.imports.contains(imported) || module.classes.contains(imported)) {
            parser.error(function.name, "external module '" + imported + "' conflicts with a source declaration");
        }
    }
    return module;
}

}  // namespace svm::language
