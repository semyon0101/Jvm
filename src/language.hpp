#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace svm::language {

enum class TokenKind { Name, Number, Punctuation, End };

struct Token {
    TokenKind kind;
    std::string text;
    std::size_t line;
    std::size_t column;
};

struct Parameter {
    Token name;
    std::string type;
};

enum class Access { Public, Protected, Private };

struct MemberModifiers {
    Access access = Access::Public;
    bool is_static = false;
    bool is_final = false;
    bool is_abstract = false;
};

struct Function {
    Token name;
    std::vector<Parameter> parameters;
    std::string result;
    std::optional<std::size_t> body;
    bool exported = false;
    MemberModifiers modifiers;
};

struct Field {
    Parameter declaration;
    std::optional<std::size_t> initializer;
    MemberModifiers modifiers;
};

struct Class {
    Token name;
    std::string module;
    std::string base;
    std::map<std::string, Field> fields;
    std::map<std::string, Function> methods;
    std::map<std::string, Function> constructors;
    std::vector<Token> interfaces;
    std::vector<Token> permitted;
    bool is_interface = false;
    bool is_abstract = false;
    bool is_final = false;
    bool is_sealed = false;
    bool exported = false;
    std::optional<Token> type_parameter;
    std::optional<std::string> type_argument;
    std::string template_name;
    bool types_resolved = false;
};

struct Module {
    std::string name;
    std::string path;
    std::vector<Token> tokens;
    std::map<std::string, Token> imports;
    std::map<std::string, Function> functions;
    std::map<std::string, Class> classes;
    std::map<std::pair<std::string, std::string>, std::string> specializations;
};

using Modules = std::map<std::string, Module>;
std::string qualified_name(const Module& module, std::string_view name);
const Class* lookup_class(const Modules& modules, std::string_view name);
bool is_template(const Class& type);

class Parser {
public:
    explicit Parser(const Module& module) : module_(module) {}
    Parser(const Module& module, std::size_t position, const Modules& modules)
        : module_(module), position_(position), modules_(&modules) {}

    const Token& peek(std::size_t offset = 0) const;
    Token take();
    bool match(std::string_view text);
    Token expect(std::string_view text);
    Token name();
    Token type_name(bool allow_comparison = false);
    std::string type();
    std::size_t position() const { return position_; }
    [[noreturn]] void error(const Token& token, std::string_view message) const;

private:
    bool is_generic_type(const std::string& name) const;

    const Module& module_;
    std::size_t position_ = 0;
    const Modules* modules_ = nullptr;
};

Module read_module(const std::filesystem::path& path);
std::string signature(const Function& function);

}  // namespace svm::language
