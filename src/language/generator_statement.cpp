#include "generator.hpp"
#include "format.hpp"
#include "fault.hpp"

#include <algorithm>
#include <ostream>

namespace svm::language::detail {
namespace {

bool is_super_call(const Expr& expr) {
    return expr.kind == ExprKind::Call && expr.operands.front().kind == ExprKind::Name
        && expr.operands.front().token.text == "super";
}

void check_super(const Parser& parser, const Expr& expr, const Expr* allowed) {
    if (&expr != allowed && is_super_call(expr)) {
        parser.error(expr.operands.front().token, "super(...) must be the first statement of a constructor");
    }
    for (const auto& operand : expr.operands) {
        check_super(parser, operand, allowed);
    }
}

void check_super(const Parser& parser, const Statement& statement, const Expr* allowed) {
    for (const auto& expr : statement.expressions) {
        check_super(parser, expr, allowed);
    }
    for (const auto& child : statement.blocks) {
        check_super(parser, child, allowed);
    }
}

}  // namespace

bool Generator::block(const Statement& body, bool new_scope, std::size_t start) {
    if (new_scope) {
        scopes_.open();
    }
    const bool was_emitting = emitting_;
    bool terminated = false;
    for (std::size_t i = start; i < body.blocks.size(); ++i) {
        if (statement(body.blocks[i])) {
            // Keep checking unreachable statements in their original lexical scope.
            terminated = true;
            emitting_ = false;
        }
    }
    if (new_scope) {
        scopes_.close();
    }
    emitting_ = was_emitting;
    return terminated;
}

bool Generator::statement(const Statement& syntax) {
    const auto& first = syntax.token;
    const auto& expressions = syntax.expressions;
    switch (syntax.kind) {
        case StatementKind::Block:
            return block(syntax);
        case StatementKind::Let: {
            const auto& name = syntax.name;
            auto type = value_type(modules_, module_, syntax.annotation, name, parser_, owner_);
            const bool initialized = !expressions.empty();
            if (initialized) {
                const auto& value = expressions.front();
                const auto initial = generate(value);
                convert(type, initial, value.token);
                if (syntax.annotation.empty()) {
                    type = initial;
                }
            } else {
                emit(name, Opcode::Push, 0);
            }
            const bool check_on_read = !initialized && !type.empty() && type != "int";
            const auto value = declare(name, std::move(type), check_on_read);
            emit(name, Opcode::Store, static_cast<Word>(value.index));
            break;
        }
        case StatementKind::If: {
            require_type("int", generate(expressions.front()), first);
            const auto otherwise = emit(first, Opcode::Jz);
            const bool then_terminated = block(syntax.blocks.front());
            if (syntax.blocks.size() == 2) {
                std::optional<std::size_t> end;
                if (!then_terminated) {
                    end = emit(first, Opcode::Jmp);
                }
                patch_here(otherwise);
                const bool else_terminated = block(syntax.blocks[1]);
                if (end) {
                    patch_here(*end);
                }
                return then_terminated && else_terminated;
            }
            patch_here(otherwise);
            break;
        }
        case StatementKind::While: {
            const auto head = code_.size();
            require_type("int", generate(expressions.front()), first);
            const auto exit = emit(first, Opcode::Jz);
            loops_.push_back({head, {}});
            if (!block(syntax.blocks.front())) {
                patch(emit(first, Opcode::Jmp), head);
            }
            patch_here(exit);
            for (const auto branch : loops_.back().exits) {
                patch_here(branch);
            }
            loops_.pop_back();
            break;
        }
        case StatementKind::Break:
        case StatementKind::Continue: {
            if (loops_.empty()) {
                parser_.error(first, first.text + " outside a loop");
            }
            if (!emitting_) {
                return true;
            }
            const auto branch = emit(first, Opcode::Jmp);
            if (syntax.kind == StatementKind::Break) {
                loops_.back().exits.push_back(branch);
            } else {
                patch(branch, loops_.back().head);
            }
            return true;
        }
        case StatementKind::Try: {
            return try_statement(syntax);
        }
        case StatementKind::Throw:
            generate(expressions.front());
            emit(first, Opcode::Throw);
            return true;
        case StatementKind::Return: {
            if (function_.name.text == "constructor") {
                if (!expressions.empty()) {
                    parser_.error(first, "constructor cannot return a value");
                }
                emit(first, Opcode::Load, 0);
            } else if (expressions.empty()) {
                require_type(function_.result, "int", first);
                emit(first, Opcode::Push, 0);
            } else {
                const auto& value = expressions.front();
                convert(function_.result, generate(value), value.token);
            }
            emit(first, Opcode::Ret);
            return true;
        }
        case StatementKind::Assign: {
            const auto& target = expressions[0];
            const auto& value = expressions[1];
            if (target.kind == ExprKind::Name && target.token.text != "this") {
                const auto& variable = local(target.token);
                convert(variable.type, generate(value), value.token);
                emit(target.token, Opcode::Store, static_cast<Word>(variable.index));
            } else if (target.kind == ExprKind::Member) {
                field(target, Opcode::PutField, &value);
            } else if (target.kind == ExprKind::Index) {
                const auto array = generate(target.operands[0]);
                require_type("array", array, target.token);
                require_type("int", generate(target.operands[1]), target.token);
                const auto actual = generate(value);
                if (array.ends_with("[]")) {
                    require_type(array.substr(0, array.size() - 2), actual, value.token);
                }
                emit(target.token, Opcode::Hstore);
            } else {
                parser_.error(target.token, "expected a writable local, field or array element");
            }
            break;
        }
        case StatementKind::Expression:
            generate(expressions.front());
            discard(first);
            break;
    }
    return false;
}

bool Generator::try_statement(const Statement& syntax) {
    const auto& token = syntax.token;
    const auto count = syntax.blocks.size() - 1;
    std::vector<std::string> types;
    for (std::size_t i = 1; i <= count; ++i) {
        const auto& clause = syntax.blocks[i];
        auto type = clause.annotation.empty() ? std::string("int")
            : value_type(modules_, module_, clause.annotation, clause.name, parser_, owner_);
        for (const auto& earlier : types) {
            if (earlier.empty() || subtype(modules_, type, earlier)) {
                parser_.error(clause.name, "unreachable catch: an earlier handler covers this type");
            }
        }
        types.push_back(std::move(type));
    }

    // The first source handler is innermost and is therefore tested first.
    std::vector<std::size_t> handlers(count);
    for (std::size_t i = count; i-- > 0;) {
        handlers[i] = emit(token, Opcode::Try);
        if (emitting_) {
            references_.emplace(handlers[i], types[i].empty() ? "any" : types[i]);
        }
    }
    const bool try_terminated = block(syntax.blocks.front());
    std::vector<std::size_t> exits;
    std::vector<std::size_t> entries(count);
    for (std::size_t i = 0; i < count; ++i) {
        emit(token, Opcode::Endtry);
        if (i == 0 && !try_terminated) {
            exits.push_back(emit(token, Opcode::Jmp));
        }
        patch_here(handlers[i]);
        if (count > 1) {
            // Exit the remaining sibling handlers before executing the catch body.
            entries[i] = emit(token, Opcode::Jmp);
        }
    }

    bool terminated = try_terminated;
    for (std::size_t i = 0; i < count; ++i) {
        if (count > 1) {
            patch_here(entries[i]);
        }
        const auto& clause = syntax.blocks[i + 1];
        scopes_.open();
        const auto error = declare(clause.name, types[i]);
        emit(clause.name, Opcode::Store, static_cast<Word>(error.index));
        const bool catch_terminated = block(clause, false);
        scopes_.close();
        terminated = terminated && catch_terminated;
        if (!catch_terminated && i + 1 < count) {
            exits.push_back(emit(token, Opcode::Jmp));
        }
    }
    for (const auto exit : exits) {
        patch_here(exit);
    }
    return terminated;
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
        if (!is_static) {
            emit(declaration.name, Opcode::Load, 0);
        }
        const auto& value = *field->syntax;
        convert(declaration.type, generate(value), value.token);
        if (is_static) {
            emit_symbol(declaration.name, Opcode::Gstore, member_symbol(type, "field", declaration.name.text));
        } else {
            emit_symbol(declaration.name, Opcode::PutField, type.name.text + "." + declaration.name.text);
        }
    }
}

void Generator::constructor_body() {
    const auto& token = function_.name;
    std::vector<Expr> base_arguments;
    const Expr* explicit_base = nullptr;
    if (function_.syntax && !function_.syntax->blocks.empty()) {
        const auto& first = function_.syntax->blocks.front();
        if (first.kind == StatementKind::Expression && is_super_call(first.expressions.front())) {
            explicit_base = &first.expressions.front();
            base_arguments.assign(explicit_base->operands.begin() + 1, explicit_base->operands.end());
        }
        check_super(parser_, *function_.syntax, explicit_base);
    }
    if (const auto* base = base_of(modules_, *owner_)) {
        emit(token, Opcode::Load, 0);
        constructor(*base, base_arguments, token);
        discard(token);
    } else if (explicit_base) {
        parser_.error(token, "super constructor requires a base class");
    }
    if (has_instance_initializers(*owner_)) {
        emit(token, Opcode::Load, 0);
        emit_symbol(token, Opcode::Call, member_symbol(*owner_, "initialize_fields"));
        discard(token);
    }
    if (function_.syntax && block(*function_.syntax, false, explicit_base ? 1 : 0)) {
        return;
    }
    emit(token, Opcode::Load, 0);
    emit(token, Opcode::Ret);
}

void Generator::write_field_initializer(std::ostream& output, const Class& type) {
    initialize_fields(type, false);
    emit(type.name, Opcode::Push, 0);
    emit(type.name, Opcode::Ret);
    write_code(output, member_symbol(type, "initialize_fields"));
}

void Generator::write_initializer(std::ostream& output, const Class& type) {
    const auto& token = type.name;
    const auto state = member_symbol(type, "init_state");
    const auto error = member_symbol(type, "init_error");
    emit_symbol(token, Opcode::Gload, state);
    emit(token, Opcode::Push, -1);
    emit(token, Opcode::Eq);
    const auto not_failed = emit(token, Opcode::Jz);
    emit_symbol(token, Opcode::Gload, error);
    emit(token, Opcode::Throw);
    patch_here(not_failed);
    emit_symbol(token, Opcode::Gload, state);
    const auto initialize = emit(token, Opcode::Jz);
    emit(token, Opcode::Push, 0);
    emit(token, Opcode::Ret);
    patch_here(initialize);
    emit(token, Opcode::Push, 1);
    emit_symbol(token, Opcode::Gstore, state);
    const auto failed = emit(token, Opcode::Try);
    if (const auto* base = base_of(modules_, type)) {
        touch_static(*base, token);
    }
    initialize_fields(type, true);
    emit(token, Opcode::Endtry);
    emit(token, Opcode::Push, 0);
    emit(token, Opcode::Ret);
    patch_here(failed);
    emit_symbol(token, Opcode::Gstore, error);
    emit(token, Opcode::Push, -1);
    emit_symbol(token, Opcode::Gstore, state);
    emit_symbol(token, Opcode::Gload, error);
    emit(token, Opcode::Throw);
    write_code(output, member_symbol(type, "initialize"));
}

void Generator::check_parameters() {
    const auto check = [&](const Local& argument, const Token& where) {
        if (!argument.type.empty()) {
            emit(where, Opcode::Load, static_cast<Word>(argument.index));
            check_value(argument.type, where);
            emit(where, Opcode::Store, static_cast<Word>(argument.index));
        }
    };
    // Private and super calls bypass invoke. An argument can even free the receiver.
    if (const auto* receiver = find_local("this")) {
        check(*receiver, function_.name);
    }
    for (const auto& parameter : function_.parameters) {
        check(local(parameter.name), parameter.name);
    }
}

void Generator::write(std::ostream& output, const std::string& name) {
    if (!function_.modifiers.is_abstract) {
        check_parameters();
    }
    if (function_.name.text == "constructor") {
        constructor_body();
    } else if (function_.modifiers.is_abstract) {
        emit(function_.name, Opcode::Push, static_cast<Word>(FaultCode::InvalidType));
        emit(function_.name, Opcode::Throw);
    } else if (!block(*function_.syntax, false)) {
        if (!function_.result.empty() && function_.result != "int") {
            parser_.error(function_.name, "function returning a reference needs an explicit return or throw on every path");
        }
        emit(function_.name, Opcode::Push, 0);
        emit(function_.name, Opcode::Ret);
    }
    write_code(output, name);
}

void Generator::write_code(std::ostream& output, const std::string& name) {
    output << "func " << name << ' ' << arity_ << ' ' << scopes_.local_count() << '\n';
    std::size_t source_line = 0;
    for (std::size_t i = 0; i < code_.size(); ++i) {
        const auto& instruction = code_[i];
        const auto spec = std::ranges::find(bytecode::instructions, instruction.opcode,
                                            &bytecode::InstructionSpec::opcode);
        if (spec == std::end(bytecode::instructions)) {
            throw std::logic_error("cannot emit unknown opcode");
        }
        if (instruction.line != source_line) {
            output << "    .line " << instruction.line << '\n';
            source_line = instruction.line;
        }
        output << "    " << spec->name;
        switch (spec->operand) {
        case bytecode::Operand::None:
            break;
        case bytecode::Operand::Value:
        case bytecode::Operand::Local:
        case bytecode::Operand::Target:
            output << ' ' << instruction.operand;
            if (instruction.opcode == Opcode::Try) {
                if (const auto filter = references_.find(i); filter != references_.end()) {
                    output << ' ' << filter->second;
                }
            }
            break;
        case bytecode::Operand::Symbol:
        case bytecode::Operand::MemberName:
        case bytecode::Operand::ArrayElement:
            output << ' ' << references_.at(i);
            break;
        }
        output << '\n';
    }
    output << "end\n\n";
}

}  // namespace svm::language::detail
