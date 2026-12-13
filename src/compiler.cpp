#include "compiler.hpp"
#include "language.hpp"
#include "program.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <sstream>

namespace svm {
namespace {

using namespace language;
using language::Class;
using language::Function;
using Modules = std::map<std::string, Module>;

enum class ExprKind { Literal, Name, Unary, Binary, TypeCheck, New, NewArray, Call, Member, Index };

struct Expr {
    ExprKind kind;
    Token token;
    std::vector<Expr> operands;
};

struct BinaryOperator {
    std::string_view spelling;
    int precedence;
    std::string_view instruction;
};

constexpr BinaryOperator operators[] = {
    {"||", 1, ""}, {"&&", 2, ""},
    {"==", 3, "eq"}, {"!=", 3, "ne"},
    {"<", 4, "lt"}, {"<=", 4, "le"}, {">", 4, "gt"}, {">=", 4, "ge"},
    {"is", 4, "is"}, {"instanceof", 4, "is"}, {"as", 7, "cast"},
    {"+", 5, "add"}, {"-", 5, "sub"},
    {"*", 6, "mul"}, {"/", 6, "div"}, {"%", 6, "mod"},
};

Expr expression(Parser& parser, int minimum = 1);

Expr primary(Parser& parser) {
    auto token = parser.take();
    if (token.kind == TokenKind::Number || token.text == "true" || token.text == "false") {
        return {ExprKind::Literal, std::move(token), {}};
    }
    if (token.text == "(") {
        auto result = expression(parser);
        parser.expect(")");
        return result;
    }
    if (token.text == "new") {
        auto type = parser.type_name();
        if (parser.match("[")) {
            Expr result{ExprKind::NewArray, std::move(type), {}};
            result.operands.push_back(expression(parser));
            parser.expect("]");
            return result;
        }
        parser.expect("(");
        Expr result{ExprKind::New, std::move(type), {}};
        if (!parser.match(")")) {
            do {
                result.operands.push_back(expression(parser));
            } while (parser.match(","));
            parser.expect(")");
        }
        return result;
    }
    if (token.kind == TokenKind::Name) {
        return {ExprKind::Name, std::move(token), {}};
    }
    parser.error(token, "expected an expression");
}

Expr unary(Parser& parser) {
    if (parser.peek().text == "-" || parser.peek().text == "!") {
        auto operation = parser.take();
        if (operation.text == "-" && parser.peek().kind == TokenKind::Number) {
            auto negative = parser.take();
            negative.text.insert(negative.text.begin(), '-');
            return {ExprKind::Literal, std::move(negative), {}};
        }
        Expr result{ExprKind::Unary, std::move(operation), {}};
        result.operands.push_back(unary(parser));
        return result;
    }

    auto result = primary(parser);
    for (;;) {
        auto punctuation = parser.peek();
        if (parser.match(".")) {
            Expr member{ExprKind::Member, parser.name(), {}};
            member.operands.push_back(std::move(result));
            result = std::move(member);
        } else if (parser.match("[")) {
            Expr item{ExprKind::Index, std::move(punctuation), {}};
            item.operands.push_back(std::move(result));
            item.operands.push_back(expression(parser));
            parser.expect("]");
            result = std::move(item);
        } else if (parser.match("(")) {
            Expr call{ExprKind::Call, std::move(punctuation), {}};
            call.operands.push_back(std::move(result));
            if (!parser.match(")")) {
                do {
                    call.operands.push_back(expression(parser));
                } while (parser.match(","));
                parser.expect(")");
            }
            result = std::move(call);
        } else {
            return result;
        }
    }
}

Expr expression(Parser& parser, int minimum) {
    auto left = unary(parser);
    for (;;) {
        const auto binary = std::ranges::find(operators, parser.peek().text, &BinaryOperator::spelling);
        if (binary == std::end(operators) || binary->precedence < minimum) {
            return left;
        }
        Expr combined{ExprKind::Binary, parser.take(), {}};
        combined.operands.push_back(std::move(left));
        if (binary->instruction == "is" || binary->instruction == "cast") {
            combined.kind = ExprKind::TypeCheck;
            combined.operands.push_back({ExprKind::Name, parser.type_name(), {}});
        } else {
            combined.operands.push_back(expression(parser, binary->precedence + 1));
        }
        left = std::move(combined);
    }
}

std::string class_name(const Class& type) {
    return type.module + "." + type.name.text;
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

const Class* visible_class(const Modules& modules, const Module& module, std::string_view name) {
    const auto* type = lookup_class(modules, qualified_name(module, name));
    if (!type || (type->module != module.name && (!type->exported || !module.imports.contains(type->module)))) {
        return nullptr;
    }
    return type;
}

bool is_template(const Class& type) {
    return type.type_parameter && !type.type_argument;
}

void normalize_class(Modules& modules, const Module& module, Class& type);

std::string display_type(const Modules& modules, const std::string& type) {
    if (type.ends_with("[]")) {
        return display_type(modules, type.substr(0, type.size() - 2)) + "[]";
    }
    if (const auto* declared = lookup_class(modules, type); declared && declared->type_argument) {
        return declared->module + "." + declared->template_name + "<"
             + display_type(modules, *declared->type_argument) + ">";
    }
    return type;
}

std::string value_type(Modules& modules, const Module& module, std::string_view type,
                       const Token& where, const Parser& parser, const Class* owner = nullptr) {
    if (type.ends_with("[]")) {
        const auto element = value_type(modules, module, type.substr(0, type.size() - 2), where, parser, owner);
        return element.empty() ? "array" : element + "[]";
    }
    if (owner && owner->type_parameter && owner->type_argument && type == owner->type_parameter->text) {
        return *owner->type_argument == "any" ? "" : *owner->type_argument;
    }
    if (type.empty() || type == "any") {
        return {};
    }
    if (type == "int" || type == "array") {
        return std::string(type);
    }

    const auto angle = type.find('<');
    const auto name = type.substr(0, angle);
    const auto* declared = visible_class(modules, module, name);
    if (!declared) {
        parser.error(where, "unknown or unexported type '" + std::string(name) + "'");
    }
    if (angle == std::string_view::npos) {
        if (is_template(*declared)) {
            parser.error(where, "generic class requires a type argument");
        }
        return class_name(*declared);
    }
    if (!is_template(*declared) || !type.ends_with('>')) {
        parser.error(where, "type '" + std::string(name) + "' does not accept a type argument");
    }

    auto argument = value_type(modules, module, type.substr(angle + 1, type.size() - angle - 2), where, parser, owner);
    if (argument.empty()) {
        argument = "any";
    }
    auto& definition = modules.at(declared->module);
    const auto key = std::pair{declared->name.text, argument};
    if (const auto existing = definition.specializations.find(key); existing != definition.specializations.end()) {
        return class_name(definition.classes.at(existing->second));
    }
    if (definition.specializations.size() >= 256) {
        parser.error(where, "too many generic class specializations in module '" + definition.name + "'");
    }
    const auto symbol = "_sl_type_" + std::to_string(definition.specializations.size());
    auto instance = *declared;
    instance.template_name = instance.name.text;
    instance.name.text = symbol;
    instance.type_argument = std::move(argument);
    auto& specialized = definition.classes.emplace(symbol, std::move(instance)).first->second;
    definition.specializations.emplace(key, symbol);
    normalize_class(modules, definition, specialized);
    return class_name(specialized);
}

const Class* base_of(const Modules& modules, const Class& type) {
    return type.base.empty() ? nullptr : lookup_class(modules, qualified_name(modules.at(type.module), type.base));
}

template <typename Member>
const Member* find_member(const Modules& modules, const Class& type,
                         std::map<std::string, Member> Class::*members, const std::string& name) {
    for (const Class* current = &type; current != nullptr; current = base_of(modules, *current)) {
        const auto& table = current->*members;
        if (const auto found = table.find(name); found != table.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

bool subtype(const Modules& modules, const std::string& actual, const std::string& expected) {
    if (actual == expected || (expected == "array" && actual.ends_with("[]"))) {
        return true;
    }
    for (auto type = lookup_class(modules, actual); type; type = base_of(modules, *type)) {
        const auto& module = modules.at(type->module);
        if (class_name(*type) == expected || std::ranges::any_of(type->interfaces, [&](const Token& name) {
                return qualified_name(module, name.text) == expected;
            })) {
            return true;
        }
    }
    return false;
}

std::string member_symbol(const Class& type, std::string_view kind, std::string_view name = {}) {
    return "_sl_" + std::to_string(type.name.text.size()) + "_" + type.name.text
         + "_" + std::string(kind) + "_" + std::string(name);
}

Function implicit_constructor(const Class& type) {
    auto name = type.name;
    name.text = "constructor";
    return {std::move(name), {}, {}, std::nullopt, false, {}};
}

bool has_instance_initializers(const Class& type) {
    return std::ranges::any_of(type.fields, [](const auto& entry) {
        return entry.second.initializer && !entry.second.modifiers.is_static;
    });
}

void normalize_function(Modules& modules, const Module& module, Function& function, const Class* owner) {
    const Parser parser(module);
    function.result = value_type(modules, module, function.result, function.name, parser, owner);
    for (auto& parameter : function.parameters) {
        parameter.type = value_type(modules, module, parameter.type, parameter.name, parser, owner);
    }
}

void normalize_class(Modules& modules, const Module& module, Class& type) {
    if (type.types_resolved || is_template(type)) {
        return;
    }
    type.types_resolved = true;
    const Parser parser(module);
    for (auto& [field, info] : type.fields) {
        auto& declaration = info.declaration;
        declaration.type = value_type(modules, module, declaration.type, declaration.name, parser, &type);
    }
    const auto update_functions = [&](std::map<std::string, Function>& functions) {
        std::map<std::string, Function> normalized;
        for (auto& [old_key, function] : functions) {
            normalize_function(modules, module, function, &type);
            if (!normalized.try_emplace(signature(function), std::move(function)).second) {
                parser.error(function.name, "duplicate signature");
            }
        }
        functions = std::move(normalized);
    };
    update_functions(type.methods);
    update_functions(type.constructors);
}

void normalize_types(Modules& modules) {
    for (auto& [name, module] : modules) {
        for (auto& [key, function] : module.functions) {
            normalize_function(modules, module, function, nullptr);
        }
        for (auto& [key, type] : module.classes) {
            normalize_class(modules, module, type);
        }
    }
}

void validate(Modules& modules) {
    normalize_types(modules);
    std::map<std::string, Class*> all;
    for (auto& [module_name, module] : modules) {
        Parser parser(module);
        for (auto& [name, type] : module.classes) {
            if (is_template(type)) {
                if (!type.base.empty() || !type.interfaces.empty() || type.is_interface || type.is_abstract
                    || type.is_sealed || std::ranges::any_of(type.fields, [](const auto& entry) {
                        return entry.second.modifiers.is_static;
                    }) || std::ranges::any_of(type.methods, [](const auto& entry) {
                        return entry.second.modifiers.is_static;
                    })) {
                    parser.error(type.name, "generic classes support instance members without inheritance");
                }
                continue;
            }
            all.emplace(class_name(type), &type);
            if (!type.base.empty()) {
                const auto* base = visible_class(modules, module, type.base);
                if (!base || is_template(*base)) {
                    parser.error(type.name, "unknown base class '" + type.base + "'");
                }
                if (base->is_interface || base->is_final) {
                    parser.error(type.name, "cannot extend '" + base->name.text + "'");
                }
                if (base->is_sealed && !std::ranges::any_of(base->permitted, [&](const Token& allowed) {
                        return qualified_name(modules.at(base->module), allowed.text) == class_name(type);
                    })) {
                    parser.error(type.name, "class is not permitted to extend '" + base->name.text + "'");
                }
            }
            std::set<std::string> seen;
            for (const auto& interface : type.interfaces) {
                const auto* target = visible_class(modules, module, interface.text);
                if (!target || !target->is_interface) {
                    parser.error(interface, "unknown interface '" + interface.text + "'");
                }
                if (!seen.insert(class_name(*target)).second) {
                    parser.error(interface, "duplicate interface '" + interface.text + "'");
                }
            }
            seen.clear();
            for (const auto& child : type.permitted) {
                const auto* target = visible_class(modules, module, child.text);
                if (!target || target->base.empty() || base_of(modules, *target) != &type) {
                    parser.error(child, "permitted type must be a direct subclass");
                }
                if (!seen.insert(class_name(*target)).second) {
                    parser.error(child, "duplicate permitted subclass");
                }
            }
        }
        for (const auto& [name, function] : module.functions) {
            if (name.starts_with("_sl_")) {
                parser.error(function.name, "function name uses a reserved compiler prefix");
            }
        }
    }

    std::set<std::string> complete;
    std::vector<Class*> hierarchy;
    for (const auto& [name, type] : all) {
        std::vector<Class*> path;
        std::set<std::string> visiting;
        for (auto* current = type; current && !complete.contains(class_name(*current));) {
            if (!visiting.insert(class_name(*current)).second) {
                Parser(modules.at(type->module)).error(type->name, "inheritance cycle involving '" + name + "'");
            }
            path.push_back(current);
            const auto* base = base_of(modules, *current);
            current = base ? all.at(class_name(*base)) : nullptr;
        }
        for (auto it = path.rbegin(); it != path.rend(); ++it) {
            complete.insert(class_name(**it));
            hierarchy.push_back(*it);
        }
    }

    const auto compatible_result = [&](const Function& actual, const Function& expected) {
        return expected.result.empty() || subtype(modules, actual.result, expected.result);
    };
    for (auto* type : hierarchy) {
        const auto& module = modules.at(type->module);
        const Parser parser(module);
        std::map<std::string, std::vector<const Function*>> contracts;
        std::map<std::string, std::string> contract_names;
        for (const Class* current = type; current; current = base_of(modules, *current)) {
            for (const auto& interface : current->interfaces) {
                const auto* declared = lookup_class(modules, qualified_name(modules.at(current->module), interface.text));
                for (const auto& [key, method] : declared->methods) {
                    contracts[key].push_back(&method);
                    contract_names.try_emplace(key, declared->name.text);
                }
            }
        }
        for (const auto& [key, overloads] : contracts) {
            const auto* implementation = find_member(modules, *type, &Class::methods, key);
            const auto satisfies = [&](const Function* candidate) {
                return std::ranges::all_of(overloads, [&](const Function* contract) {
                    return compatible_result(*candidate, *contract);
                });
            };
            if (type->is_abstract && !type->is_interface && !type->methods.contains(key)
                && (!implementation || (implementation->modifiers.is_abstract && !satisfies(implementation)))) {
                const auto best = std::ranges::find_if(overloads, [&](const Function* candidate) {
                    return satisfies(candidate) && (!implementation || compatible_result(*candidate, *implementation));
                });
                if (best == overloads.end()) {
                    parser.error(type->name, "incompatible interface result types for '" + overloads.front()->name.text
                                 + "'. Declare an explicit compatible override");
                }
                implementation = &type->methods.emplace(key, **best).first->second;
            }
            if (!implementation || implementation->modifiers.is_static
                || implementation->modifiers.access != Access::Public
                || (!type->is_abstract && implementation->modifiers.is_abstract) || !satisfies(implementation)) {
                parser.error(type->name, "missing compatible implementation of '" + contract_names.at(key) + "." + overloads.front()->name.text + "'");
            }
        }

        if (const auto* base = base_of(modules, *type)) {
            for (const auto& [field, info] : type->fields) {
                if (find_member(modules, *base, &Class::fields, field)) {
                    parser.error(info.declaration.name, "field '" + field + "' already exists in a base class");
                }
            }
            for (const auto& [key, method] : type->methods) {
                const auto* inherited = find_member(modules, *base, &Class::methods, key);
                if (inherited && inherited->modifiers.access != Access::Private) {
                    if (inherited->modifiers.is_final) {
                        parser.error(method.name, "cannot override final method '" + method.name.text + "'");
                    }
                    if (method.modifiers.is_static != inherited->modifiers.is_static
                        || method.modifiers.access > inherited->modifiers.access
                        || !compatible_result(method, *inherited)) {
                        parser.error(method.name, "incompatible override of '" + method.name.text + "'");
                    }
                }
            }
        }
        if (!type->is_abstract) {
            for (const Class* current = type; current; current = base_of(modules, *current)) {
                for (const auto& [key, method] : current->methods) {
                    if (method.modifiers.is_abstract
                        && find_member(modules, *type, &Class::methods, key)->modifiers.is_abstract) {
                        parser.error(type->name, "missing implementation of '" + method.name.text + "'");
                    }
                }
            }
        }
    }
}

struct InstructionText {
    std::string text;
    std::size_t line;
};

struct Local {
    std::size_t index;
    std::string type;
    bool check_on_read = false;
};

struct Loop {
    std::size_t head;
    std::vector<std::size_t> exits;
};

class Generator {
public:
    Generator(const Module& module, Modules& modules, const Function& function,
              const Class* owner, std::map<std::string, std::size_t>& imports)
        : module_(module), modules_(modules), function_(function), owner_(owner),
          parser_(module, function.body.value_or(0)), imports_(imports) {
        scopes_.emplace_back();
        if (owner && !function.modifiers.is_static) {
            const Token receiver{TokenKind::Name, "this", function.name.line, function.name.column};
            declare(receiver, module.name + "." + owner->name.text);
        }
        for (const auto& param : function.parameters) {
            declare(param.name, param.type);
        }
        arity_ = local_count_;
    }

    void write(std::ostream& output, const std::string& name);
    void write_initializer(std::ostream& output, const Class& type);
    void write_field_initializer(std::ostream& output, const Class& type);

private:
    std::size_t emit(const Token& token, std::string instruction) {
        code_.push_back({std::move(instruction), token.line});
        return code_.size() - 1;
    }

    void patch(std::size_t instruction, std::size_t target) {
        code_[instruction].text += " " + std::to_string(target);
    }

    void patch_here(std::size_t instruction) {
        patch(instruction, code_.size());
    }

    std::size_t allocate(const Token& token) {
        if (local_count_ == 65'536) {
            parser_.error(token, "too many local variables");
        }
        return local_count_++;
    }

    Local declare(const Token& name, std::string type, bool check_on_read = false) {
        if (scopes_.back().contains(name.text)) {
            parser_.error(name, "duplicate local '" + name.text + "'");
        }
        Local local{allocate(name), std::move(type), check_on_read};
        scopes_.back().emplace(name.text, local);
        return local;
    }

    const Local* find_local(const std::string& name) const {
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
            if (const auto found = scope->find(name); found != scope->end()) {
                return &found->second;
            }
        }
        return nullptr;
    }

    const Local& local(const Token& name) const {
        if (const auto* result = find_local(name.text)) {
            return *result;
        }
        parser_.error(name, "unknown local '" + name.text + "'");
    }

    void require_type(const std::string& expected, const std::string& actual, const Token& where) const {
        if (expected.empty() || actual.empty() || expected == actual) {
            return;
        }
        if (subtype(modules_, actual, expected)) {
            return;
        }
        parser_.error(where, "expected " + display_type(modules_, expected) + ", got " + display_type(modules_, actual));
    }

    void check_value(const std::string& type, const Token& where) {
        if (type == "int") {
            emit(where, "checkint");
        } else if (type == "array") {
            emit(where, "checkarray");
        } else if (type.ends_with("[]")) {
            emit(where, "checktypedarray " + type.substr(0, type.size() - 2));
        } else if (!type.empty()) {
            emit(where, "cast " + type);
        }
    }

    void convert(const std::string& expected, const std::string& actual, const Token& where) {
        require_type(expected, actual, where);
        if (actual.empty()) {
            check_value(expected, where);
        }
    }

    const Class& receiver_type(const Expr& receiver, const Token& member) {
        if (receiver.kind == ExprKind::Name && receiver.token.text == "super") {
            const auto* base = owner_ && find_local("this") ? base_of(modules_, *owner_) : nullptr;
            if (!base) {
                parser_.error(receiver.token, "super requires an instance with a base class");
            }
            emit(receiver.token, "load 0");
            return *base;
        }
        const auto type = generate(receiver);
        const auto* declared = lookup_class(modules_, type);
        if (!declared || (declared->module != module_.name && !declared->exported)) {
            parser_.error(member, "member access needs a known, accessible class type");
        }
        return *declared;
    }

    struct Candidate {
        const Class* owner;
        const Function* function;
    };

    bool can_access(const Class& declaring, Access visibility) const;
    void access(const Class& declaring, Access visibility, const Token& where) const;
    void call_member(const Class& declaring, const std::string& symbol, std::size_t arity, const Token& where);
    const Class* static_owner(const Expr& receiver) const;
    Candidate select(const std::vector<Candidate>& candidates, const std::vector<std::string>& actual,
                     const Token& where) const;
    std::vector<std::string> arguments(const std::vector<Expr>& operands, std::size_t first = 0);
    void constructor(const Class& type, const std::vector<Expr>& actual, const Token& where);
    void constructor_body();
    void check_parameters();
    void initialize_fields(const Class& type, bool is_static);
    void touch_static(const Class& type, const Token& where);
    void discard(const Token& where);
    void write_code(std::ostream& output, const std::string& name);
    std::string field(const Expr& target, std::string_view operation, const Expr* value = nullptr);
    std::string generate(const Expr& expr);
    std::string call(const Expr& expr);
    std::optional<std::string> builtin(const std::string& name, const Expr& expr);
    std::string call_function(const Expr& expr, const Function& function, std::string target);
    bool statement();
    bool block(bool new_scope = true);

    const Module& module_;
    Modules& modules_;
    const Function& function_;
    const Class* owner_;
    Parser parser_;
    std::map<std::string, std::size_t>& imports_;
    std::vector<InstructionText> code_;
    std::vector<std::map<std::string, Local>> scopes_;
    std::vector<Loop> loops_;
    std::optional<std::size_t> discard_;
    std::size_t local_count_ = 0;
    std::size_t arity_ = 0;
};

bool Generator::can_access(const Class& declaring, Access visibility) const {
    return visibility == Access::Public || owner_ == &declaring
        || (visibility == Access::Protected && owner_
            && subtype(modules_, class_name(*owner_), class_name(declaring)));
}

void Generator::access(const Class& declaring, Access visibility, const Token& where) const {
    if (!can_access(declaring, visibility)) {
        parser_.error(where, "member of '" + declaring.name.text + "' is not accessible");
    }
}

const Class* Generator::static_owner(const Expr& receiver) const {
    if (receiver.kind == ExprKind::Name && !find_local(receiver.token.text)) {
        return visible_class(modules_, module_, receiver.token.text);
    }
    if (receiver.kind == ExprKind::Member && receiver.operands.front().kind == ExprKind::Name
        && !find_local(receiver.operands.front().token.text)) {
        return visible_class(modules_, module_, receiver.operands.front().token.text + "." + receiver.token.text);
    }
    return nullptr;
}

void Generator::call_member(const Class& declaring, const std::string& symbol, std::size_t arity, const Token& where) {
    if (declaring.module != module_.name) {
        const auto name = declaring.module + "." + symbol;
        imports_.emplace(name, arity);
        emit(where, "call " + name);
    } else {
        emit(where, "call " + symbol);
    }
}

void Generator::discard(const Token& where) {
    if (!discard_) {
        discard_ = allocate(where);
    }
    emit(where, "store " + std::to_string(*discard_));
    emit(where, "push 0");
    emit(where, "store " + std::to_string(*discard_));
}

void Generator::touch_static(const Class& type, const Token& where) {
    call_member(type, member_symbol(type, "initialize"), 0, where);
    discard(where);
}

std::string Generator::field(const Expr& target, std::string_view operation, const Expr* value) {
    const auto& receiver = target.operands.front();
    const auto* static_type = static_owner(receiver);
    const auto& type = static_type ? *static_type : receiver_type(receiver, target.token);
    const Class* declaring = &type;
    while (declaring && !declaring->fields.contains(target.token.text)) {
        declaring = base_of(modules_, *declaring);
    }
    if (!declaring) {
        parser_.error(target.token, "unknown field '" + target.token.text + "'");
    }
    const auto& member = declaring->fields.at(target.token.text);
    if (member.modifiers.is_static != (static_type != nullptr)) {
        parser_.error(target.token, "field requires the matching class or instance receiver");
    }
    access(*declaring, member.modifiers.access, target.token);
    if (value && member.modifiers.is_final) {
        parser_.error(target.token, "cannot assign to a final field");
    }
    if (static_type) {
        touch_static(*declaring, target.token);
    }
    const auto& declaration = member.declaration;
    const auto result = declaration.type;
    if (value) {
        convert(result, generate(*value), value->token);
    }
    if (static_type) {
        emit(target.token, std::string(value ? "gstore " : "gload ") + declaring->module + "."
            + member_symbol(*declaring, "field", target.token.text));
    } else {
        emit(target.token, std::string(operation) + " " + class_name(type) + "." + target.token.text);
    }
    if (!value && result != "int") {
        check_value(result, target.token);
    }
    return result;
}

std::vector<std::string> Generator::arguments(const std::vector<Expr>& operands, std::size_t first) {
    std::vector<std::string> types;
    for (std::size_t i = first; i < operands.size(); ++i) {
        types.push_back(generate(operands[i]));
    }
    return types;
}

Generator::Candidate Generator::select(const std::vector<Candidate>& candidates,
                                       const std::vector<std::string>& actual, const Token& where) const {
    const auto parameter = [&](const Function& function, std::size_t i) {
        const auto& item = function.parameters[i];
        return item.type;
    };
    const auto accepts = [&](const std::string& given, const std::string& expected) {
        return given.empty() || expected.empty() || subtype(modules_, given, expected);
    };
    std::vector<Candidate> applicable;
    const Candidate* inaccessible = nullptr;
    for (const auto& candidate : candidates) {
        if (candidate.function->parameters.size() != actual.size()) {
            continue;
        }
        bool compatible = true;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            compatible = compatible && accepts(actual[i], parameter(*candidate.function, i));
        }
        if (!compatible) {
            continue;
        }
        if (can_access(*candidate.owner, candidate.function->modifiers.access)) {
            applicable.push_back(candidate);
        } else if (!inaccessible) {
            inaccessible = &candidate;
        }
    }
    if (applicable.empty()) {
        if (inaccessible) {
            access(*inaccessible->owner, inaccessible->function->modifiers.access, where);
        }
        parser_.error(where, "no matching overload for '" + where.text + "'");
    }
    for (const auto& candidate : applicable) {
        bool best = true;
        for (const auto& other : applicable) {
            if (candidate.function == other.function) {
                continue;
            }
            bool narrower = false;
            for (std::size_t i = 0; i < actual.size(); ++i) {
                const auto left = parameter(*candidate.function, i);
                const auto right = parameter(*other.function, i);
                if (actual[i].empty()) {
                    best = best && (left.empty() || left == right);
                } else {
                    best = best && (right.empty() || (!left.empty() && subtype(modules_, left, right)));
                }
                narrower = narrower || left != right;
            }
            best = best && narrower;
        }
        if (best) {
            return candidate;
        }
    }
    parser_.error(where, "ambiguous overload for '" + where.text + "'");
}

void Generator::constructor(const Class& type, const std::vector<Expr>& actual, const Token& where) {
    auto fallback = implicit_constructor(type);
    std::vector<Candidate> candidates;
    for (const auto& [key, function] : type.constructors) {
        candidates.push_back({&type, &function});
    }
    if (candidates.empty()) {
        candidates.push_back({&type, &fallback});
    }

    const auto selected = select(candidates, arguments(actual), where);
    call_member(type, member_symbol(type, "ctor", signature(*selected.function)),
                selected.function->parameters.size() + 1, where);
}

std::string Generator::generate(const Expr& expr) {
    const auto& token = expr.token;
    switch (expr.kind) {
        case ExprKind::Literal: {
            const auto text = token.text == "true" ? "1" : token.text == "false" ? "0" : token.text;
            if (!parse_word(text)) {
                parser_.error(token, "integer literal out of range");
            }
            emit(token, "push " + text);
            return "int";
        }
        case ExprKind::Name: {
            const auto& value = local(token);
            emit(token, "load " + std::to_string(value.index));
            if (value.check_on_read) {
                check_value(value.type, token);
            }
            return value.type;
        }
        case ExprKind::Unary:
            if (token.text == "-") {
                emit(token, "push 0");
            }
            require_type("int", generate(expr.operands.front()), token);
            if (token.text == "-") {
                emit(token, "sub");
            } else {
                emit(token, "push 0");
                emit(token, "eq");
            }
            return "int";
        case ExprKind::Binary: {
            const auto& left = expr.operands[0];
            const auto& right = expr.operands[1];
            if (token.text == "&&" || token.text == "||") {
                require_type("int", generate(left), token);
                const auto alternative = emit(token, "jz");
                if (token.text == "||") {
                    emit(token, "push 1");
                    const auto end = emit(token, "jmp");
                    patch_here(alternative);
                    require_type("int", generate(right), token);
                    emit(token, "push 0");
                    emit(token, "ne");
                    patch_here(end);
                } else {
                    require_type("int", generate(right), token);
                    emit(token, "push 0");
                    emit(token, "ne");
                    const auto end = emit(token, "jmp");
                    patch_here(alternative);
                    emit(token, "push 0");
                    patch_here(end);
                }
            } else {
                const auto lhs = generate(left);
                const auto rhs = generate(right);
                if (token.text != "==" && token.text != "!=") {
                    require_type("int", lhs, left.token);
                    require_type("int", rhs, right.token);
                }
                const auto operation = std::ranges::find(operators, token.text, &BinaryOperator::spelling);
                emit(token, std::string(operation->instruction));
            }
            return "int";
        }
        case ExprKind::TypeCheck: {
            const auto& target = expr.operands[1].token;
            const auto type = value_type(modules_, module_, target.text, target, parser_, owner_);
            generate(expr.operands[0]);
            const bool cast = token.text == "as";
            if (cast) {
                if (type.empty()) {
                    parser_.error(target, "cast requires a concrete type");
                }
                check_value(type, token);
                return type;
            }
            if (type == "array") {
                emit(token, "isarray");
            } else if (type.ends_with("[]")) {
                emit(token, "istypedarray " + type.substr(0, type.size() - 2));
            } else if (lookup_class(modules_, type)) {
                emit(token, "is " + type);
            } else {
                parser_.error(target, "type test requires a class, interface or array");
            }
            return "int";
        }
        case ExprKind::New: {
            const auto concrete = value_type(modules_, module_, token.text, token, parser_, owner_);
            const auto* type = lookup_class(modules_, concrete);
            if (!type) {
                parser_.error(token, "unknown or unexported class '" + token.text + "'");
            }
            if (type->is_abstract) {
                parser_.error(token, "cannot instantiate abstract type '" + token.text + "'");
            }
            touch_static(*type, token);
            emit(token, "new " + class_name(*type));
            constructor(*type, expr.operands, token);
            return class_name(*type);
        }
        case ExprKind::NewArray: {
            const auto element = value_type(modules_, module_, token.text, token, parser_, owner_);
            require_type("int", generate(expr.operands.front()), token);
            emit(token, element.empty() ? "alloc" : "allocarray " + element);
            return element.empty() ? "array" : element + "[]";
        }
        case ExprKind::Call:
            return call(expr);
        case ExprKind::Member:
            return field(expr, "getfield");
        case ExprKind::Index: {
            const auto array = generate(expr.operands[0]);
            require_type("array", array, token);
            require_type("int", generate(expr.operands[1]), token);
            emit(token, "hload");
            return array.ends_with("[]") ? array.substr(0, array.size() - 2) : "";
        }
    }
    throw std::logic_error("unhandled expression");
}

std::optional<std::string> Generator::builtin(const std::string& name, const Expr& expr) {
    const auto arity = expr.operands.size() - 1;
    if (name == "halt") {
        if (arity != 0) {
            parser_.error(expr.token, "halt expects no arguments");
        }
        emit(expr.token, "halt");
        emit(expr.token, "push 0");
        return "int";
    }
    if (name != "read" && name != "print" && name != "array" && name != "len" && name != "free") {
        return std::nullopt;
    }
    if (arity != 1) {
        parser_.error(expr.token, name + " expects one argument");
    }

    const auto& value = expr.operands[1];
    if (name == "read") {
        if (value.kind != ExprKind::Name || value.token.text == "this") {
            parser_.error(value.token, "read expects a writable local variable");
        }
        const auto& target = local(value.token);
        require_type(target.type, "int", value.token);
        const auto eof = emit(expr.token, "read");
        emit(expr.token, "store " + std::to_string(target.index));
        emit(expr.token, "push 1");
        const auto end = emit(expr.token, "jmp");
        patch_here(eof);
        emit(expr.token, "push 0");
        patch_here(end);
        return "int";
    }

    const auto type = generate(value);
    if (name == "print") {
        require_type("int", type, value.token);
        emit(expr.token, "write");
        emit(expr.token, "push 0");
    } else if (name == "array") {
        require_type("int", type, value.token);
        emit(expr.token, "alloc");
        return "array";
    } else if (name == "len") {
        require_type("array", type, value.token);
        emit(expr.token, "hlen");
    } else {
        emit(expr.token, "free");
        emit(expr.token, "push 0");
    }
    return "int";
}

std::string Generator::call_function(const Expr& expr, const Function& function,
                                     std::string target) {
    if (function.parameters.size() != expr.operands.size() - 1) {
        parser_.error(expr.token, "wrong number of arguments for '" + function.name.text + "'");
    }
    for (std::size_t i = 0; i < function.parameters.size(); ++i) {
        const auto& param = function.parameters[i];
        require_type(param.type,
                     generate(expr.operands[i + 1]), expr.operands[i + 1].token);
    }
    emit(expr.token, std::move(target));
    return function.result;
}

std::string Generator::call(const Expr& expr) {
    const auto& callee = expr.operands.front();
    if (callee.kind == ExprKind::Name) {
        const auto& name = callee.token.text;
        if (const auto function = module_.functions.find(name); function != module_.functions.end()) {
            return call_function(expr, function->second, "call " + name);
        }
        if (const auto result = builtin(name, expr)) {
            return *result;
        }
        parser_.error(callee.token, "unknown function '" + name + "'");
    }
    if (callee.kind != ExprKind::Member) {
        parser_.error(callee.token, "expected a function or method name");
    }

    const auto& receiver = callee.operands.front();
    const auto& name = callee.token.text;
    if (receiver.kind == ExprKind::Name && !find_local(receiver.token.text)
        && module_.imports.contains(receiver.token.text)) {
        const auto& imported = modules_.at(receiver.token.text);
        const auto function = imported.functions.find(name);
        if (function == imported.functions.end() || !function->second.exported) {
            parser_.error(callee.token, "module '" + imported.name + "' does not export '" + name + "'");
        }
        const auto qualified = imported.name + "." + name;
        imports_.emplace(qualified, function->second.parameters.size());
        return call_function(expr, function->second, "call " + qualified);
    }
    const auto* static_type = static_owner(receiver);
    const auto& type = static_type ? *static_type : receiver_type(receiver, callee.token);
    std::set<std::string> seen;
    std::vector<Candidate> candidates;
    for (auto declaring = &type; declaring; declaring = base_of(modules_, *declaring)) {
        for (const auto& [key, function] : declaring->methods) {
            if (function.name.text == name && function.modifiers.is_static == (static_type != nullptr)
                && seen.insert(key).second) {
                candidates.push_back({declaring, &function});
            }
        }
    }
    const auto selected = select(candidates, arguments(expr.operands, 1), callee.token);
    const bool direct = static_type || selected.function->modifiers.access == Access::Private
                     || (receiver.kind == ExprKind::Name && receiver.token.text == "super");
    const auto key = signature(*selected.function);
    if (static_type) {
        touch_static(*selected.owner, callee.token);
    }
    if (direct) {
        if (selected.function->modifiers.is_abstract) {
            parser_.error(callee.token, "cannot directly call an abstract method");
        }
        call_member(*selected.owner, member_symbol(*selected.owner, "method", key),
                    selected.function->parameters.size() + (static_type ? 0u : 1u), callee.token);
    } else {
        emit(callee.token, "invoke " + class_name(type) + ".m_" + key);
    }
    return selected.function->result;
}

bool Generator::block(bool new_scope) {
    parser_.expect("{");
    if (new_scope) {
        scopes_.emplace_back();
    }
    bool returns = false;
    while (!parser_.match("}")) {
        const bool statement_returns = statement();
        returns = returns || statement_returns;
    }
    if (new_scope) {
        scopes_.pop_back();
    }
    return returns;
}

bool Generator::statement() {
    const auto first = parser_.peek();
    if (first.text == "{") {
        return block();
    } else if (parser_.match("let")) {
        const auto name = parser_.name();
        const auto annotation = parser_.type();
        auto type = value_type(modules_, module_, annotation, name, parser_, owner_);
        const bool initialized = parser_.match("=");
        if (initialized) {
            const auto value = expression(parser_);
            const auto initial = generate(value);
            convert(type, initial, value.token);
            if (annotation.empty()) {
                type = initial;
            }
        } else {
            emit(name, "push 0");
        }
        const bool check_on_read = !initialized && !type.empty() && type != "int";
        const auto value = declare(name, std::move(type), check_on_read);
        emit(name, "store " + std::to_string(value.index));
        parser_.expect(";");
    } else if (parser_.match("if")) {
        parser_.expect("(");
        require_type("int", generate(expression(parser_)), first);
        parser_.expect(")");
        const auto otherwise = emit(first, "jz");
        const bool then_returns = block();
        if (parser_.match("else")) {
            const auto end = emit(first, "jmp");
            patch_here(otherwise);
            const bool else_returns = block();
            patch_here(end);
            return then_returns && else_returns;
        } else {
            patch_here(otherwise);
        }
    } else if (parser_.match("while")) {
        const auto head = code_.size();
        parser_.expect("(");
        require_type("int", generate(expression(parser_)), first);
        parser_.expect(")");
        const auto exit = emit(first, "jz");
        loops_.push_back({head, {}});
        block();
        patch(emit(first, "jmp"), head);
        patch_here(exit);
        for (const auto branch : loops_.back().exits) {
            patch_here(branch);
        }
        loops_.pop_back();
    } else if (parser_.match("break") || parser_.match("continue")) {
        if (loops_.empty()) {
            parser_.error(first, first.text + " outside a loop");
        }
        const auto branch = emit(first, "jmp");
        if (first.text == "break") {
            loops_.back().exits.push_back(branch);
        } else {
            patch(branch, loops_.back().head);
        }
        parser_.expect(";");
    } else if (parser_.match("try")) {
        const auto handler = emit(first, "try");
        const bool try_returns = block();
        emit(first, "endtry");
        const auto end = emit(first, "jmp");
        patch_here(handler);
        parser_.expect("catch");
        parser_.expect("(");
        const auto name = parser_.name();
        parser_.expect(")");
        scopes_.emplace_back();
        const auto error = declare(name, "int");
        emit(name, "store " + std::to_string(error.index));
        const bool catch_returns = block(false);
        scopes_.pop_back();
        patch_here(end);
        return try_returns && catch_returns;
    } else if (parser_.match("throw")) {
        require_type("int", generate(expression(parser_)), first);
        parser_.expect(";");
        emit(first, "throw");
        return true;
    } else if (parser_.match("return")) {
        if (function_.name.text == "constructor") {
            parser_.expect(";");
            emit(first, "load 0");
            emit(first, "ret");
            return true;
        }
        const auto expected = function_.result;
        if (parser_.match(";")) {
            require_type(expected, "int", first);
            emit(first, "push 0");
        } else {
            const auto value = expression(parser_);
            convert(expected, generate(value), value.token);
            parser_.expect(";");
        }
        emit(first, "ret");
        return true;
    } else {
        const auto target = expression(parser_);
        if (parser_.match("=")) {
            const auto value = expression(parser_);
            if (target.kind == ExprKind::Name && target.token.text != "this") {
                const auto& variable = local(target.token);
                convert(variable.type, generate(value), value.token);
                emit(target.token, "store " + std::to_string(variable.index));
            } else if (target.kind == ExprKind::Member) {
                field(target, "putfield", &value);
            } else if (target.kind == ExprKind::Index) {
                const auto array = generate(target.operands[0]);
                require_type("array", array, target.token);
                require_type("int", generate(target.operands[1]), target.token);
                const auto actual = generate(value);
                if (array.ends_with("[]")) {
                    require_type(array.substr(0, array.size() - 2), actual, value.token);
                }
                emit(target.token, "hstore");
            } else {
                parser_.error(target.token, "expected a writable local, field or array element");
            }
        } else {
            generate(target);
            discard(first);
        }
        parser_.expect(";");
    }
    return false;
}

void Generator::initialize_fields(const Class& type, bool is_static) {
    std::vector<const language::Field*> fields;
    for (const auto& [name, field] : type.fields) {
        if (field.initializer && field.modifiers.is_static == is_static) {
            fields.push_back(&field);
        }
    }
    std::ranges::sort(fields, [](const auto* left, const auto* right) {
        const auto& a = left->declaration.name;
        const auto& b = right->declaration.name;
        return std::pair(a.line, a.column) < std::pair(b.line, b.column);
    });
    for (const auto* field : fields) {
        const auto& declaration = field->declaration;
        Parser source(module_, *field->initializer);
        if (!is_static) {
            emit(declaration.name, "load 0");
        }
        const auto value = expression(source);
        source.expect(";");
        convert(declaration.type, generate(value), value.token);
        if (is_static) {
            emit(declaration.name, "gstore " + member_symbol(type, "field", declaration.name.text));
        } else {
            emit(declaration.name, "putfield " + type.name.text + "." + declaration.name.text);
        }
    }
}

void Generator::constructor_body() {
    const auto& token = function_.name;
    if (function_.body) {
        parser_.expect("{");
    }
    std::vector<Expr> base_arguments;
    const bool explicit_base = function_.body && parser_.peek().text == "super" && parser_.peek(1).text == "(";
    if (explicit_base) {
        parser_.expect("super");
        parser_.expect("(");
        if (!parser_.match(")")) {
            do {
                base_arguments.push_back(expression(parser_));
            } while (parser_.match(","));
            parser_.expect(")");
        }
        parser_.expect(";");
    }
    if (const auto* base = base_of(modules_, *owner_)) {
        emit(token, "load 0");
        constructor(*base, base_arguments, token);
        discard(token);
    } else if (explicit_base) {
        parser_.error(token, "super constructor requires a base class");
    }
    if (has_instance_initializers(*owner_)) {
        emit(token, "load 0");
        emit(token, "call " + member_symbol(*owner_, "initialize_fields"));
        discard(token);
    }
    if (function_.body) {
        while (!parser_.match("}")) {
            statement();
        }
    }
    emit(token, "load 0");
    emit(token, "ret");
}

void Generator::write_field_initializer(std::ostream& output, const Class& type) {
    initialize_fields(type, false);
    emit(type.name, "push 0");
    emit(type.name, "ret");
    write_code(output, member_symbol(type, "initialize_fields"));
}

void Generator::write_initializer(std::ostream& output, const Class& type) {
    const auto& token = type.name;
    const auto state = member_symbol(type, "init_state");
    const auto error = member_symbol(type, "init_error");
    emit(token, "gload " + state);
    emit(token, "push -1");
    emit(token, "eq");
    const auto not_failed = emit(token, "jz");
    emit(token, "gload " + error);
    emit(token, "throw");
    patch_here(not_failed);
    emit(token, "gload " + state);
    const auto initialize = emit(token, "jz");
    emit(token, "push 0");
    emit(token, "ret");
    patch_here(initialize);
    emit(token, "push 1");
    emit(token, "gstore " + state);
    const auto failed = emit(token, "try");
    if (const auto* base = base_of(modules_, type)) {
        touch_static(*base, token);
    }
    initialize_fields(type, true);
    emit(token, "endtry");
    emit(token, "push 0");
    emit(token, "ret");
    patch_here(failed);
    emit(token, "gstore " + error);
    emit(token, "push -1");
    emit(token, "gstore " + state);
    emit(token, "gload " + error);
    emit(token, "throw");
    write_code(output, member_symbol(type, "initialize"));
}

void Generator::check_parameters() {
    for (const auto& parameter : function_.parameters) {
        const auto& argument = local(parameter.name);
        if (!argument.type.empty()) {
            emit(parameter.name, "load " + std::to_string(argument.index));
            check_value(argument.type, parameter.name);
            emit(parameter.name, "store " + std::to_string(argument.index));
        }
    }
}

void Generator::write(std::ostream& output, const std::string& name) {
    if (!function_.modifiers.is_abstract) {
        check_parameters();
    }
    if (function_.name.text == "constructor") {
        constructor_body();
    } else if (function_.modifiers.is_abstract) {
        emit(function_.name, "push -4");
        emit(function_.name, "throw");
    } else {
        const bool returns = block(false);
        const auto type = function_.result;
        if (type.empty() || type == "int") {
            emit(function_.name, "push 0");
            emit(function_.name, "ret");
        } else {
            if (!returns) {
                parser_.error(function_.name, "function returning a reference needs an explicit return or throw on every path");
            }
            // Keep branch targets valid even on unreachable paths.
            emit(function_.name, "push -4");
            emit(function_.name, "throw");
        }
    }
    write_code(output, name);
}

void Generator::write_code(std::ostream& output, const std::string& name) {
    output << "func " << name << ' ' << arity_ << ' ' << local_count_ << '\n';
    std::size_t previous_line = 0;
    for (const auto& instruction : code_) {
        if (instruction.line != previous_line) {
            output << ".line " << instruction.line << '\n';
            previous_line = instruction.line;
        }
        output << instruction.text << '\n';
    }
    output << "end\n";
}

std::set<const Class*> exported_implementations(const Modules& modules) {
    std::set<const Class*> visible;
    for (const auto& [module_name, module] : modules) {
        for (const auto& [name, type] : module.classes) {
            if (type.exported && !is_template(type)) {
                for (auto current = &type; current && visible.insert(current).second;
                     current = base_of(modules, *current)) {
                }
            }
        }
    }
    return visible;
}

std::string compile(const Module& module, Modules& modules, const std::set<const Class*>& visible) {
    std::ostringstream declarations;
    std::ostringstream globals;
    std::ostringstream code;
    std::map<std::string, std::size_t> imports;
    declarations << "svm 1\nmodule " << module.name << '\n';

    for (const auto& [name, function] : module.functions) {
        if (function.exported) {
            declarations << "export " << name << '\n';
        }
        Generator(module, modules, function, nullptr, imports).write(code, name);
    }
    for (const auto& [name, type] : module.classes) {
        if (is_template(type)) {
            continue;
        }
        // A public descendant can refer to an ancestor's implementation across modules.
        const bool export_members = visible.contains(&type);
        if (type.exported) {
            declarations << "exporttype " << name << '\n';
        }
        declarations << (type.is_interface ? "interface " : "class ") << name;
        if (!type.base.empty()) {
            declarations << " extends " << type.base;
        }
        declarations << '\n';
        if (type.is_abstract && !type.is_interface) {
            declarations << "abstract\n";
        }
        for (const auto& interface : type.interfaces) {
            declarations << "implements " << interface.text << '\n';
        }
        for (const auto& [field_name, field] : type.fields) {
            if (field.modifiers.is_static) {
                const auto symbol = member_symbol(type, "field", field_name);
                globals << "global " << symbol << '\n';
                if (export_members && field.modifiers.access != Access::Private) {
                    globals << "exportglobal " << symbol << '\n';
                }
            } else {
                declarations << "field " << field_name << '\n';
            }
        }
        for (const auto& [key, function] : type.methods) {
            const auto symbol = member_symbol(type, "method", key);
            if (export_members && function.modifiers.access != Access::Private) {
                globals << "export " << symbol << '\n';
            }
            if (!function.modifiers.is_static && function.modifiers.access != Access::Private) {
                declarations << "method m_" << key << ' ' << symbol;
                if (function.modifiers.is_abstract) {
                    declarations << " abstract";
                }
                declarations << '\n';
            }
            Generator(module, modules, function, &type, imports).write(code, symbol);
        }
        declarations << "end\n";
        if (type.is_interface) {
            continue;
        }
        globals << "global " << member_symbol(type, "init_state")
                << "\nglobal " << member_symbol(type, "init_error") << '\n';
        if (export_members) {
            globals << "export " << member_symbol(type, "initialize") << '\n';
        }
        const Function initializer{type.name, {}, {}, std::nullopt, false, {Access::Private, true, false, false}};
        Generator(module, modules, initializer, &type, imports).write_initializer(code, type);
        if (has_instance_initializers(type)) {
            const Function fields{type.name, {}, {}, std::nullopt, false, {}};
            Generator(module, modules, fields, &type, imports).write_field_initializer(code, type);
        }
        if (type.constructors.empty()) {
            const auto fallback = implicit_constructor(type);
            const auto symbol = member_symbol(type, "ctor", signature(fallback));
            if (type.exported) {
                globals << "export " << symbol << '\n';
            }
            Generator(module, modules, fallback, &type, imports).write(code, symbol);
        }
        for (const auto& [key, function] : type.constructors) {
            const auto symbol = member_symbol(type, "ctor", key);
            if (type.exported && function.modifiers.access != Access::Private) {
                globals << "export " << symbol << '\n';
            }
            Generator(module, modules, function, &type, imports).write(code, symbol);
        }
    }
    for (const auto& [name, arity] : imports) {
        declarations << "import " << name << ' ' << arity << '\n';
    }
    return declarations.str() + globals.str() + code.str();
}

}  // namespace

int run_source_file(const std::filesystem::path& entry, std::istream& input, std::ostream& output,
                    HeapStatistics* heap_statistics) {
    auto first = read_module(entry);
    const auto entry_name = first.name;
    Modules modules;
    modules.emplace(entry_name, std::move(first));
    std::vector<std::string> pending{entry_name};
    for (std::size_t index = 0; index < pending.size(); ++index) {
        const auto& module = modules.at(pending[index]);
        for (const auto& [name, token] : module.imports) {
            if (modules.contains(name)) {
                continue;
            }
            const auto dependency = entry.parent_path() / (name + ".sl");
            if (!std::filesystem::exists(dependency)) {
                Parser(module).error(token, "module source not found: '" + dependency.string() + "'");
            }
            modules.emplace(name, read_module(dependency));
            pending.push_back(name);
        }
    }
    validate(modules);
    const auto& entry_module = modules.at(entry_name);
    const auto entry_function = entry_module.functions.find("main");
    if (entry_function == entry_module.functions.end()) {
        Parser(entry_module).error(entry_module.tokens.front(), "entry module must define fn main()");
    }
    if (!entry_function->second.parameters.empty()) {
        Parser(entry_module).error(entry_function->second.name, "main must take no arguments");
    }
    const auto& return_type = entry_function->second.result;
    if (!return_type.empty() && return_type != "int") {
        Parser(entry_module).error(entry_function->second.name, "main must return an integer exit code");
    }

    const auto class_count = [&] {
        std::size_t count = 0;
        for (const auto& [name, module] : modules) {
            count += module.classes.size();
        }
        return count;
    };
    std::vector<std::istringstream> streams;
    streams.reserve(pending.size());
    // A type application in a body can add a specialization to an already generated module.
    for (;;) {
        const auto count = class_count();
        const auto visible = exported_implementations(modules);
        streams.clear();
        for (const auto& name : pending) {
            streams.emplace_back(compile(modules.at(name), modules, visible));
        }
        if (class_count() == count) {
            break;
        }
    }
    std::vector<ModuleSource> sources;
    sources.reserve(pending.size());
    for (std::size_t i = 0; i < pending.size(); ++i) {
        sources.push_back({modules.at(pending[i]).path, streams[i]});
    }
    return run(load_program(sources), input, output, heap_statistics);
}

}  // namespace svm
