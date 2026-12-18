#pragma once

#include "semantic.hpp"
#include "statement.hpp"
#include "scope.hpp"
#include "program.hpp"

#include <algorithm>

namespace svm::language::detail {

struct Loop {
    std::size_t head;
    std::size_t scope_depth;
    std::vector<std::size_t> exits;
};

class Generator {
public:
    Generator(const Module& module, Modules& modules, const Function& function,
              const Class* owner, std::map<std::string, std::size_t>& imports)
        : module_(module), modules_(modules), function_(function), owner_(owner),
          parser_(module), imports_(imports), scopes_(parser_) {
        if (owner && !function.modifiers.is_static) {
            const Token receiver{TokenKind::Name, "this", function.name.line, function.name.column};
            declare(receiver, module.name + "." + owner->name.text);
        }
        for (const auto& param : function.parameters) {
            declare(param.name, param.type);
        }
        arity_ = scopes_.local_count();
    }

    void write(std::ostream& output, const std::string& name);
    void write_initializer(std::ostream& output, const Class& type);
    void write_field_initializer(std::ostream& output, const Class& type);

private:
    std::size_t emit(const Token& token, Opcode opcode, Word operand = 0) {
        const auto index = code_.size();
        if (emitting_) {
            code_.push_back({opcode, operand, token.line});
        }
        return index;
    }

    void emit_symbol(const Token& token, Opcode opcode, std::string symbol) {
        if (emitting_) {
            references_.emplace(emit(token, opcode), std::move(symbol));
        }
    }

    void patch(std::size_t instruction, std::size_t target) {
        if (emitting_) {
            code_[instruction].operand = static_cast<Word>(target);
        }
    }

    void patch_here(std::size_t instruction) {
        patch(instruction, code_.size());
    }

    Local declare(const Token& name, std::string type, bool check_on_read = false) {
        return scopes_.declare(name, std::move(type), check_on_read, emitting_);
    }

    const Local* find_local(const std::string& name) const {
        return scopes_.find(name);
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
            emit(where, Opcode::CheckInt);
        } else if (type == "array") {
            emit(where, Opcode::CheckArray);
        } else if (type.ends_with("[]")) {
            emit_symbol(where, Opcode::CheckTypedArray, type.substr(0, type.size() - 2));
        } else if (!type.empty()) {
            emit_symbol(where, Opcode::Cast, type);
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
            emit(receiver.token, Opcode::Load, 0);
            return *base;
        }
        const auto type = generate(receiver);
        const auto* declared = lookup_class(modules_, type);
        const bool type_argument = owner_ && std::ranges::any_of(owner_->type_arguments, [&](std::string_view argument) {
            while (argument.ends_with("[]")) {
                argument.remove_suffix(2);
            }
            return argument == type;
        });
        if (!declared || (declared->module != module_.name && !declared->exported && !type_argument)) {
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
    std::string field(const Expr& target, Opcode operation, const Expr* value = nullptr);
    std::string generate(const Expr& expr);
    std::string call(const Expr& expr);
    std::optional<std::string> builtin(const std::string& name, const Expr& expr);
    std::string call_function(const Expr& expr, const Function& function, std::string target, bool external = false);
    bool statement(const Statement& statement);
    void clear_slot(const Token& where, std::size_t index) {
        emit(where, Opcode::ClearLocal, static_cast<Word>(index));
    }

    void clear_scopes(const Token& where, std::size_t depth) {
        for (const auto slot : scopes_.leaving(depth)) {
            clear_slot(where, slot);
        }
    }

    bool block(const Statement& body, bool new_scope = true, std::size_t start = 0);

    const Module& module_;
    Modules& modules_;
    const Function& function_;
    const Class* owner_;
    Parser parser_;
    std::map<std::string, std::size_t>& imports_;
    bool emitting_ = true;
    std::vector<Instruction> code_;
    std::map<std::size_t, std::string> references_;
    Scopes scopes_;
    std::vector<Loop> loops_;
    std::size_t arity_ = 0;
};

}  // namespace svm::language::detail
