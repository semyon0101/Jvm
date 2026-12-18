#include "generator.hpp"
#include "fault.hpp"

#include <algorithm>
#include <set>

namespace svm::language::detail {
namespace {

Opcode binary_opcode(BinaryKind kind) {
    switch (kind) {
        case BinaryKind::Equal: return Opcode::Eq;
        case BinaryKind::NotEqual: return Opcode::Ne;
        case BinaryKind::Less: return Opcode::Lt;
        case BinaryKind::LessEqual: return Opcode::Le;
        case BinaryKind::Greater: return Opcode::Gt;
        case BinaryKind::GreaterEqual: return Opcode::Ge;
        case BinaryKind::Add: return Opcode::Add;
        case BinaryKind::Subtract: return Opcode::Sub;
        case BinaryKind::Multiply: return Opcode::Mul;
        case BinaryKind::Divide: return Opcode::Div;
        case BinaryKind::Modulo: return Opcode::Mod;
        default: throw std::logic_error("operator requires specialized generation");
    }
}

}  // namespace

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
        if (emitting_) imports_.try_emplace(name, arity);
        emit_symbol(where, Opcode::Call, name);
    } else {
        emit_symbol(where, Opcode::Call, symbol);
    }
}

void Generator::discard(const Token& where) {
    emit(where, Opcode::Drop);
}

void Generator::touch_static(const Class& type, const Token& where) {
    call_member(type, member_symbol(type, "initialize"), 0, where);
    discard(where);
}

TypeId Generator::field(const Expr& target, Opcode operation, const Expr* value) {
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
    resolver_.access(*declaring, member.modifiers.access, target.token);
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
        emit_symbol(target.token, value ? Opcode::Gstore : Opcode::Gload, declaring->module + "."
            + member_symbol(*declaring, "field", target.token.text));
    } else {
        emit_symbol(target.token, operation, class_name(type) + "." + target.token.text);
    }
    if (!value) {
        check_value(result, target.token);
    }
    return result;
}

std::vector<TypeId> Generator::arguments(const std::vector<Expr>& operands, std::size_t first) {
    std::vector<TypeId> types;
    for (std::size_t i = first; i < operands.size(); ++i) {
        types.push_back(generate(operands[i]));
    }
    return types;
}

void Generator::check_arguments(const Function& function, const Token& where) {
    if (!emitting_ || std::ranges::all_of(function.parameters, [](const auto& parameter) {
            return parameter.type.is_any();
        })) {
        return;
    }
    // All arguments have been evaluated. Temporaries preserve their order and
    // ensure a later argument cannot invalidate an earlier checked reference.
    std::vector<std::size_t> slots(function.parameters.size());
    for (std::size_t i = slots.size(); i-- > 0;) {
        slots[i] = scopes_.temporary(where);
        emit(where, Opcode::Store, static_cast<Word>(slots[i]));
    }
    for (std::size_t i = 0; i < slots.size(); ++i) {
        emit(where, Opcode::Load, static_cast<Word>(slots[i]));
        check_value(function.parameters[i].type, where);
    }
}

void Generator::constructor(const Class& type, const std::vector<Expr>& actual, const Token& where) {
    if (!type.has_sl_api) {
        parser_.error(where, "precompiled type has no SL constructor declaration");
    }
    auto fallback = implicit_constructor(type);
    std::vector<Candidate> candidates;
    for (const auto& [key, function] : type.constructors) {
        candidates.push_back({&type, &function});
    }
    if (candidates.empty()) {
        candidates.push_back({&type, &fallback});
    }

    const auto selected = resolver_.select(candidates, arguments(actual), where);
    if (modules_.at(type.module).precompiled) check_arguments(*selected.function, where);
    call_member(type, member_symbol(type, "ctor", signature(*selected.function)),
                selected.function->parameters.size() + 1, where);
}

TypeId Generator::generate(const Expr& expr) {
    const auto& token = expr.token;
    switch (expr.kind) {
        case ExprKind::Literal: {
            const auto text = token.text == "true" ? "1" : token.text == "false" ? "0" : token.text;
            if (!parse_word(text)) {
                parser_.error(token, "integer literal out of range");
            }
            emit(token, Opcode::Push, *parse_word(text));
            return "int";
        }
        case ExprKind::FaultConstant:
            emit(token, Opcode::PushFault, *parse_fault_constant(token.text));
            return "fault";
        case ExprKind::Name: {
            const auto& value = local(token);
            emit(token, Opcode::Load, static_cast<Word>(value.index));
            if (value.check_on_read) {
                check_value(value.type, token);
            }
            return value.type;
        }
        case ExprKind::Unary:
            if (token.text == "-") {
                emit(token, Opcode::Push, 0);
            }
            convert("int", generate(expr.operands.front()), token);
            if (token.text == "-") {
                emit(token, Opcode::Sub);
            } else {
                emit(token, Opcode::Push, 0);
                emit(token, Opcode::Eq);
            }
            return "int";
        case ExprKind::Binary: {
            const auto& left = expr.operands[0];
            const auto& right = expr.operands[1];
            if (token.text == "&&" || token.text == "||") {
                require_type("int", generate(left), token);
                const auto alternative = emit(token, Opcode::Jz);
                if (token.text == "||") {
                    emit(token, Opcode::Push, 1);
                    const auto end = emit(token, Opcode::Jmp);
                    patch_here(alternative);
                    convert("int", generate(right), token);
                    emit(token, Opcode::Push, 0);
                    emit(token, Opcode::Ne);
                    patch_here(end);
                } else {
                    convert("int", generate(right), token);
                    emit(token, Opcode::Push, 0);
                    emit(token, Opcode::Ne);
                    const auto end = emit(token, Opcode::Jmp);
                    patch_here(alternative);
                    emit(token, Opcode::Push, 0);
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
                emit(token, binary_opcode(operation->kind));
            }
            return "int";
        }
        case ExprKind::TypeCheck: {
            const auto& target = expr.operands[1].token;
            const auto type = value_type(modules_, module_, target.text, target, parser_, owner_);
            generate(expr.operands[0]);
            const bool cast = token.text == "as";
            if (cast) {
                if (type.is_any()) {
                    parser_.error(target, "cast requires a concrete type");
                }
                check_value(type, token);
                return type;
            }
            if (type == "int") {
                emit(token, Opcode::IsInt);
            } else if (type == "fault") {
                emit(token, Opcode::IsFault);
            } else if (type == "array") {
                emit(token, Opcode::IsArray);
            } else if (type.is_typed_array()) {
                emit_symbol(token, Opcode::IsTypedArray, type.element().spelling());
            } else if (lookup_class(modules_, type.spelling())) {
                emit_symbol(token, Opcode::Is, type.spelling());
            } else {
                parser_.error(target, "type test requires int, fault, a class, interface or array");
            }
            return "int";
        }
        case ExprKind::New: {
            const auto concrete = value_type(modules_, module_, token.text, token, parser_, owner_);
            const auto* type = lookup_class(modules_, concrete.spelling());
            if (!type) {
                parser_.error(token, "unknown or unexported class '" + token.text + "'");
            }
            if (type->is_abstract) {
                parser_.error(token, "cannot instantiate abstract type '" + token.text + "'");
            }
            touch_static(*type, token);
            emit_symbol(token, Opcode::New, class_name(*type));
            constructor(*type, expr.operands, token);
            return class_name(*type);
        }
        case ExprKind::NewArray: {
            const auto element = value_type(modules_, module_, token.text, token, parser_, owner_);
            require_type("int", generate(expr.operands.front()), token);
            if (element.is_any()) {
                emit(token, Opcode::Alloc);
            } else {
                emit_symbol(token, Opcode::AllocTypedArray, element.spelling());
            }
            return element.array_of();
        }
        case ExprKind::Call:
            return call(expr);
        case ExprKind::Member:
            return field(expr, Opcode::GetField);
        case ExprKind::Index: {
            const auto array = generate(expr.operands[0]);
            require_type("array", array, token);
            require_type("int", generate(expr.operands[1]), token);
            emit(token, Opcode::Hload);
            return array.is_typed_array() ? array.element() : TypeId{};
        }
    }
    throw std::logic_error("unhandled expression");
}

std::optional<TypeId> Generator::builtin(const std::string& name, const Expr& expr) {
    const auto arity = expr.operands.size() - 1;
    if (name == "halt") {
        if (arity != 0) {
            parser_.error(expr.token, "halt expects no arguments");
        }
        emit(expr.token, Opcode::Halt);
        emit(expr.token, Opcode::Push, 0);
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
        const auto eof = emit(expr.token, Opcode::Read);
        emit(expr.token, Opcode::Store, static_cast<Word>(target.index));
        emit(expr.token, Opcode::Push, 1);
        const auto end = emit(expr.token, Opcode::Jmp);
        patch_here(eof);
        emit(expr.token, Opcode::Push, 0);
        patch_here(end);
        return "int";
    }

    const auto type = generate(value);
    if (name == "print") {
        require_type("int", type, value.token);
        emit(expr.token, Opcode::Write);
        emit(expr.token, Opcode::Push, 0);
    } else if (name == "array") {
        require_type("int", type, value.token);
        emit(expr.token, Opcode::Alloc);
        return "array";
    } else if (name == "len") {
        require_type("array", type, value.token);
        emit(expr.token, Opcode::Hlen);
    } else {
        if (subtype(modules_, type, "int")) {
            parser_.error(value.token, "free expects a reference or any");
        }
        emit(expr.token, Opcode::Free);
        emit(expr.token, Opcode::Push, 0);
    }
    return "int";
}

TypeId Generator::call_function(const Expr& expr, const Function& function,
                                     std::string target, bool external) {
    if (function.parameters.size() != expr.operands.size() - 1) {
        parser_.error(expr.token, "wrong number of arguments for '" + function.name.text + "'");
    }
    for (std::size_t i = 0; i < function.parameters.size(); ++i) {
        const auto& param = function.parameters[i];
        require_type(param.type, generate(expr.operands[i + 1]), expr.operands[i + 1].token);
    }
    if (external) check_arguments(function, expr.token);
    emit_symbol(expr.token, Opcode::Call, std::move(target));
    if (external) {
        check_value(function.result, expr.token);
    }
    return function.result;
}

TypeId Generator::call(const Expr& expr) {
    const auto& callee = expr.operands.front();
    if (callee.kind == ExprKind::Name) {
        const auto& name = callee.token.text;
        if (name == "super") {
            parser_.error(callee.token, "super(...) is only allowed in a constructor");
        }
        if (const auto function = module_.functions.find(name); function != module_.functions.end()) {
            return call_function(expr, function->second, name);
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
    if (receiver.kind == ExprKind::Name && !find_local(receiver.token.text)) {
        const auto qualified = receiver.token.text + "." + name;
        if (const auto external = module_.external_functions.find(qualified);
            external != module_.external_functions.end()) {
            if (emitting_) imports_.try_emplace(qualified, external->second.parameters.size());
            return call_function(expr, external->second, qualified, true);
        }
    }
    if (receiver.kind == ExprKind::Name && !find_local(receiver.token.text)
        && module_.imports.contains(receiver.token.text)) {
        const auto& imported = modules_.at(receiver.token.text);
        const auto function = imported.functions.find(name);
        if (function == imported.functions.end() || !function->second.exported) {
            parser_.error(callee.token, "module '" + imported.name + "' does not export '" + name + "'");
        }
        const auto qualified = imported.name + "." + name;
        if (emitting_) imports_.try_emplace(qualified, function->second.parameters.size());
        return call_function(expr, function->second, qualified, imported.precompiled);
    }
    const auto* static_type = static_owner(receiver);
    const auto& type = static_type ? *static_type : receiver_type(receiver, callee.token);
    std::set<std::string> seen;
    std::vector<Candidate> candidates;
    const bool super_call = receiver.kind == ExprKind::Name && receiver.token.text == "super";
    for (auto declaring = &type; declaring; declaring = base_of(modules_, *declaring)) {
        const auto add_candidates = [&](const auto& methods) {
            for (const auto& [key, function] : methods) {
                if (function.name.text == name && function.modifiers.is_static == (static_type != nullptr)
                    && seen.insert(key).second) {
                    candidates.push_back({declaring, &function});
                }
            }
        };
        add_candidates(declaring->methods);
        if (!super_call && !static_type) {
            add_candidates(declaring->requirements);
        }
    }
    const auto selected = resolver_.select(candidates, arguments(expr.operands, 1), callee.token);
    const bool direct = static_type || selected.function->modifiers.access == Access::Private
                     || (receiver.kind == ExprKind::Name && receiver.token.text == "super");
    const auto key = signature(*selected.function);
    if (static_type) {
        touch_static(*selected.owner, callee.token);
    }
    // Dynamic dispatch can select handwritten SVM. Static initialization can
    // also invalidate arguments, so check only after it has completed.
    if (!direct || modules_.at(selected.owner->module).precompiled) {
        check_arguments(*selected.function, callee.token);
    }
    if (direct) {
        if (selected.function->modifiers.is_abstract) {
            parser_.error(callee.token, "cannot directly call an abstract method");
        }
        call_member(*selected.owner, member_symbol(*selected.owner, "method", key),
                    selected.function->parameters.size() + (static_type ? 0u : 1u), callee.token);
    } else {
        emit_symbol(callee.token, Opcode::Invoke, class_name(type) + ".m_" + key);
    }
    check_value(selected.function->result, callee.token);
    return selected.function->result;
}

}  // namespace svm::language::detail
