#include "module.hpp"
#include "format.hpp"
#include "fault.hpp"

#include <algorithm>
#include <set>

namespace svm::bytecode {

namespace {
bool is_branch(Opcode opcode) {
    return opcode == Opcode::Jmp || opcode == Opcode::Jz || opcode == Opcode::Read;
}

bool symbolic(Operand operand) {
    return operand == Operand::Symbol || operand == Operand::MemberName || operand == Operand::ArrayElement;
}
}  // namespace

void validate_body(Function& function, std::string_view module_source, std::size_t end_line) {
    if (function.code.empty()) {
        fail(module_source, end_line, "program has no instructions");
    }
    std::optional<std::size_t> scope;
    std::size_t depth = 0;
    for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
        auto& instruction = function.code[pc];
        instruction.scope = scope;
        if (instruction.opcode == Opcode::Try) {
            if (++depth > maximum_handler_depth) fail(function.source, instruction.line, "handler nesting limit exceeded");
            scope = pc;
        } else if (instruction.opcode == Opcode::Endtry) {
            if (!scope) {
                fail(function.source, instruction.line, "endtry without a matching try");
            }
            --depth;
            scope = function.code[*scope].scope;
        }
    }
    if (scope) {
        fail(function.source, function.code[*scope].line, "try without a matching endtry");
    }

    for (const auto& instruction : function.code) {
        if (!is_branch(instruction.opcode) && instruction.opcode != Opcode::Try) {
            continue;
        }
        if (instruction.operand < 0 || std::cmp_greater_equal(instruction.operand, function.code.size())) {
            fail(function.source, instruction.line, "jump target out of range: " + std::to_string(instruction.operand));
        }
        const auto target_scope = function.code[static_cast<std::size_t>(instruction.operand)].scope;
        if (instruction.opcode == Opcode::Try) {
            if (target_scope != instruction.scope) {
                fail(function.source, instruction.line, "handler must target the enclosing scope");
            }
            continue;
        }
        auto enclosing = instruction.scope;
        while (enclosing && enclosing != target_scope) {
            enclosing = function.code[*enclosing].scope;
        }
        if (enclosing != target_scope) {
            fail(function.source, instruction.line, "jump into a protected block");
        }
    }
}

void validate_module(Module& module) {
    if (!identifier(module.name)) {
        fail(module.source, module.name_line, "invalid module name");
    }
    const auto owns = [&](std::string_view name) {
        return qualified(name) && name.starts_with(module.name + ".");
    };
    std::set<std::string> function_names;
    for (auto& parsed : module.functions) {
        auto& function = parsed.body;
        if (!owns(function.name) || function.local_count > 65'536 || function.arity > function.local_count) {
            fail(module.source, function.line, "invalid function declaration '" + function.name + "'");
        }
        if (!function_names.insert(function.name).second) {
            fail(module.source, function.line, "duplicate function '" + function.name + "'");
        }
        validate_body(function, module.source, function.line);
        std::vector<bool> referenced(function.code.size());
        for (const auto& reference : parsed.references) {
            if (reference.instruction >= function.code.size() || referenced[reference.instruction]) {
                fail(function.source, function.line, "invalid or duplicate symbol reference");
            }
            const auto& instruction = function.code[reference.instruction];
            const auto spec = instruction_spec(instruction.opcode);
            if (!spec) {
                fail(function.source, instruction.line, "unknown opcode");
            }
            const auto& name = reference.symbol;
            const bool valid = instruction.opcode == Opcode::Try ? array_element_name(name)
                : spec->operand == Operand::Symbol ? type_name(name)
                : spec->operand == Operand::MemberName ? member_name(name)
                : spec->operand == Operand::ArrayElement && array_element_name(name);
            if (!valid) {
                fail(function.source, instruction.line, "invalid symbol reference '" + name + "'");
            }
            referenced[reference.instruction] = true;
        }
        for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
            auto& instruction = function.code[pc];
            const auto spec = instruction_spec(instruction.opcode);
            if (!spec) {
                fail(function.source, instruction.line, "unknown opcode");
            }
            if (spec->operand == Operand::Local && (instruction.operand < 0
                || std::cmp_greater_equal(instruction.operand, function.local_count))) {
                fail(function.source, instruction.line, "local index out of range: " + std::to_string(instruction.operand));
            }
            if (symbolic(spec->operand) && !referenced[pc]) {
                fail(function.source, instruction.line, "missing symbol reference");
            }
            if (instruction.opcode == Opcode::PushFault && fault_name(instruction.operand).empty()) {
                fail(function.source, instruction.line, "invalid system fault code");
            }
            instruction.exception_filter = {};
        }
    }
    std::set<std::string> classes;
    for (const auto& type : module.classes) {
        if (!owns(type.name) || !classes.insert(type.name).second) {
            fail(module.source, type.line, "invalid or duplicate class '" + type.name + "'");
        }
        if ((type.base && !qualified(*type.base)) || (type.interface_type &&
            (!type.fields.empty() || !type.interfaces.empty() || !type.abstract_type || type.base))) {
            fail(module.source, type.line, "invalid class declaration '" + type.name + "'");
        }
        std::set<std::string> fields, methods, interfaces;
        for (const auto& field : type.fields) {
            if (!identifier(field.field.name) || !fields.insert(field.field.name).second) {
                fail(module.source, field.line, "invalid or duplicate field '" + field.field.name + "'");
            }
        }
        for (const auto& method : type.methods) {
            if (!identifier(method.name) || !identifier(method.function) || !methods.insert(method.name).second
                || (type.interface_type && !method.is_abstract)) {
                fail(module.source, method.line, "invalid or duplicate method '" + method.name + "'");
            }
        }
        for (const auto& interface : type.interfaces) {
            if (!qualified(interface.name) || !interfaces.insert(interface.name).second) {
                fail(module.source, interface.line, "invalid or duplicate interface '" + interface.name + "'");
            }
        }
    }
    for (const auto& item : module.imports) {
        if (!qualified(item.name) || item.arity > 65'536) {
            fail(module.source, item.line, "invalid import '" + item.name + "'");
        }
    }
    for (const auto* declarations : {&module.exports, &module.globals, &module.exported_types, &module.exported_globals}) {
        for (const auto& item : *declarations) {
            if (!identifier(item.name)) fail(module.source, item.line, "invalid declaration '" + item.name + "'");
        }
    }
}

} // namespace svm::bytecode
