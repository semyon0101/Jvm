#pragma once

#include "type_id.hpp"
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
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

struct Expr;
struct Statement;

struct Parameter {
    Token name;
    TypeId type;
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
    TypeId result;
    std::optional<std::size_t> body;
    bool exported = false;
    MemberModifiers modifiers;
    std::shared_ptr<const Statement> syntax = {};
    bool explicit_result = false;
};

struct Field {
    Parameter declaration;
    std::optional<std::size_t> initializer;
    MemberModifiers modifiers;
    std::shared_ptr<const Expr> syntax = {};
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
    std::vector<Token> type_parameters;
    std::vector<std::string> type_arguments;
    std::string template_name;
    bool types_resolved = false;
    std::map<std::string, Function> requirements = {};
    bool has_sl_api = true;
};

struct Module {
    std::string name;
    std::string path;
    std::vector<Token> tokens;
    std::map<std::string, Token> imports;
    std::map<std::string, Function> functions;
    std::map<std::string, Class> classes;
    std::map<std::pair<std::string, std::vector<std::string>>, std::string> specializations;
    std::map<std::string, Function> external_functions;
    bool precompiled = false;
};

using Modules = std::map<std::string, Module>;
std::string qualified_name(const Module& module, std::string_view name);
const Class* lookup_class(const Modules& modules, std::string_view name);
bool is_template(const Class& type);

class Parser {
public:
    explicit Parser(const Module& module) : module_(module) {}
    Parser(const Module& module, std::size_t position, const std::set<std::string>& generic_names,
           const Class* owner = nullptr)
        : module_(module), position_(position), generic_names_(&generic_names), owner_(owner) {}

    static constexpr std::size_t nesting_limit = 128;
    class Nesting {
    public:
        explicit Nesting(Parser& parser);
        ~Nesting() { --parser_.depth_; }
        Nesting(const Nesting&) = delete;
        Nesting& operator=(const Nesting&) = delete;
    private:
        Parser& parser_;
    };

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
    const std::set<std::string>* generic_names_ = nullptr;
    const Class* owner_ = nullptr;
    std::size_t depth_ = 0;
};

Module read_module(const std::filesystem::path& path);
std::string signature(const Function& function);

}  // namespace svm::language
