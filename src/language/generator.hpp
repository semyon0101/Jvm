#pragma once

#include "semantic.hpp"
#include "statement.hpp"
#include "scope.hpp"
#include "lowered.hpp"
#include "resolution.hpp"

#include <algorithm>

namespace svm::language::detail {

struct Loop {
    std::size_t head;
    std::vector<std::size_t> exits;
};

class Generator {
public:
    Generator(const Module& module, Modules& modules, const Function& function,
              const Class* owner, std::map<std::string, std::size_t>& imports)
        : module_(module), modules_(modules), function_(function), owner_(owner),
          parser_(module), resolver_(modules, owner, parser_), imports_(imports), scopes_(parser_) {
        if (owner && !function.modifiers.is_static) {
            const Token receiver{TokenKind::Name, "this", function.name.line, function.name.column};
            declare(receiver, module.name + "." + owner->name.text);
        }
        for (const auto& param : function.parameters) {
            declare(param.name, param.type);
        }
        arity_ = scopes_.local_count();
    }

    LoweredFunction lower(const std::string& name);
    LoweredFunction lower_initializer(const Class& type);
    LoweredFunction lower_field_initializer(const Class& type);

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
            const auto pc = emit(token, opcode);
            code_[pc].symbol = std::move(symbol);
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

    Local declare(const Token& name, TypeId type, bool check_on_read = false) {
        return scopes_.declare(name, std::move(type), check_on_read);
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

    void require_type(const TypeId& expected, const TypeId& actual, const Token& where) const {
        resolver_.require_type(expected, actual, where);
    }

    void check_value(const TypeId& type, const Token& where) {
        switch (type.kind()) {
            case TypeKind::Any: break;
            case TypeKind::Integer: emit(where, Opcode::CheckInt); break;
            case TypeKind::Fault: emit(where, Opcode::CheckFault); break;
            case TypeKind::Array: emit(where, Opcode::CheckArray); break;
            case TypeKind::TypedArray: emit_symbol(where, Opcode::CheckTypedArray, type.element().spelling()); break;
            case TypeKind::Named: emit_symbol(where, Opcode::Cast, type.spelling()); break;
        }
    }

    void convert(const TypeId& expected, const TypeId& actual, const Token& where) {
        require_type(expected, actual, where);
        if (actual.is_any()) {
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
        const auto* declared = lookup_class(modules_, type.spelling());
        const bool type_argument = owner_ && std::ranges::any_of(owner_->type_arguments, [&](std::string_view argument) {
            while (argument.ends_with("[]")) {
                argument.remove_suffix(2);
            }
            return argument == type.spelling();
        });
        if (!declared || (declared->module != module_.name && !declared->exported && !type_argument)) {
            parser_.error(member, "member access needs a known, accessible class type");
        }
        if (!declared->has_sl_api) {
            parser_.error(member, "precompiled type has no SL member declarations");
        }
        return *declared;
    }

    using Candidate = MemberCandidate;

    void call_member(const Class& declaring, const std::string& symbol, std::size_t arity, const Token& where);
    const Class* static_owner(const Expr& receiver) const;
    std::vector<TypeId> arguments(const std::vector<Expr>& operands, std::size_t first = 0);
    void check_arguments(const Function& function, const Token& where);
    void constructor(const Class& type, const std::vector<Expr>& actual, const Token& where);
    void constructor_body();
    void check_parameters();
    void initialize_fields(const Class& type, bool is_static);
    void touch_static(const Class& type, const Token& where);
    void discard(const Token& where);
    LoweredFunction finish(std::string name) {
        return {std::move(name), arity_, scopes_.local_count(), std::move(code_)};
    }
    TypeId field(const Expr& target, Opcode operation, const Expr* value = nullptr);
    TypeId generate(const Expr& expr);
    TypeId call(const Expr& expr);
    std::optional<TypeId> builtin(const std::string& name, const Expr& expr);
    TypeId call_function(const Expr& expr, const Function& function, std::string target, bool external = false);
    bool statement(const Statement& statement);
    bool try_statement(const Statement& statement);
    bool block(const Statement& body, bool new_scope = true, std::size_t start = 0);

    const Module& module_;
    Modules& modules_;
    const Function& function_;
    const Class* owner_;
    Parser parser_;
    Resolver resolver_;
    std::map<std::string, std::size_t>& imports_;
    bool emitting_ = true;
    std::vector<UnlinkedInstruction> code_;
    Scopes scopes_;
    std::vector<Loop> loops_;
    std::size_t arity_ = 0;
};

}  // namespace svm::language::detail
