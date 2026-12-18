#include "module.hpp"
#include "liveness.hpp"
#include "class_linker.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace svm::bytecode {

using FunctionIndex = std::map<std::string, std::size_t>;
struct ExportedFunction {
    std::size_t index;
    std::size_t arity;
};

std::size_t link_array_element(const Module& module, std::string_view source, const Instruction& instruction, std::string spelling,
                               const std::map<std::string, ClassIndex>& classes, FunctionIndex& indices,
                               std::vector<ArrayElement>& elements, const std::set<std::string>& exported_types) {
    std::size_t dimensions = 0;
    while (spelling.ends_with("[]")) {
        spelling.resize(spelling.size() - 2);
        ++dimensions;
    }

    ArrayElement base{ElementKind::Integer};
    if (spelling == "fault") {
        base.kind = ElementKind::Fault;
    } else if (spelling == "array") {
        base.kind = ElementKind::Array;
    } else if (spelling != "int") {
        spelling = qualified_name(module, spelling);
        const auto element_class = classes.find(spelling);
        if (element_class == classes.end()
            || (instruction.opcode == Opcode::AllocTypedArray && !spelling.starts_with(module.name + ".")
                && !exported_types.contains(spelling))) {
            fail(source, instruction.line, "undefined or unexported array element type '" + spelling + "'");
        }
        base = {ElementKind::Object, element_class->second.id};
    }

    const auto intern = [&](const std::string& name, ArrayElement element) {
        const auto [entry, inserted] = indices.try_emplace(name, elements.size());
        if (inserted) {
            elements.push_back(element);
        }
        return entry->second;
    };
    auto index = intern(spelling, base);
    for (std::size_t depth = 0; depth < dimensions; ++depth) {
        spelling += "[]";
        index = intern(spelling, {ElementKind::TypedArray, index});
    }
    return index;
}

LinkedProgram link(std::vector<Module> modules) {
    if (modules.empty()) {
        throw std::invalid_argument("expected at least one program file");
    }
    std::set<std::string> module_names;
    std::vector<FunctionIndex> local_indices;
    std::map<std::string, ExportedFunction> exports;
    std::vector<Function> functions;

    std::vector<Class> classes;
    std::vector<ClassDeclaration> class_declarations;
    std::vector<FieldRef> field_refs;
    std::vector<MethodRef> method_refs;
    std::vector<ArrayElement> array_elements;
    FunctionIndex array_indices;
    std::map<std::string, ClassIndex> class_indices;
    FunctionIndex globals;
    std::set<std::string> exported_types;
    std::set<std::string> exported_globals;
    for (auto& module : modules) {
        if (!module_names.insert(module.name).second) {
            fail(module.source, module.name_line, "duplicate module '" + module.name + "'");
        }
        validate_module(module);
        FunctionIndex locals;
        for (auto& function : module.functions) {
            const auto& qualified_name = function.body.name;
            const auto name = qualified_name.substr(module.name.size() + 1);
            if (!locals.emplace(name, functions.size()).second) {
                fail(module.source, function.body.line, "duplicate function '" + qualified_name + "'");
            }
            functions.push_back(std::move(function.body));
        }
        for (const auto& parsed : module.classes) {
            Class type{parsed.name, std::nullopt, {}, {}, parsed.interface_type, parsed.abstract_type, {}, parsed.display_name};
            for (const auto& method : parsed.methods) {
                const auto target = locals.find(method.function);
                if (target == locals.end()) {
                    fail(module.source, method.line, "undefined local function '" + method.function
                         + "' for method '" + method.name + "'");
                }
                if (functions[target->second].arity == 0) {
                    fail(module.source, method.line, "method function '" + method.function
                         + "' must take an object as its first argument");
                }
                type.methods.push_back({method.name, target->second, method.is_abstract});
            }
            class_indices.emplace(type.name, ClassIndex{classes.size(), {}, {}});
            class_declarations.push_back({module, parsed});
            classes.push_back(std::move(type));
        }
        for (const auto& global : module.globals) {
            if (!globals.emplace(module.name + "." + global.name, globals.size()).second) {
                fail(module.source, global.line, "duplicate global '" + global.name + "'");
            }
        }
        for (const auto& declaration : module.exported_types) {
            const auto name = qualified_name(module, declaration.name);
            if (!class_indices.contains(name) || !exported_types.insert(name).second) {
                fail(module.source, declaration.line, "invalid type export '" + name + "'");
            }
        }
        for (const auto& declaration : module.exported_globals) {
            const auto name = qualified_name(module, declaration.name);
            if (!globals.contains(name) || !exported_globals.insert(name).second) {
                fail(module.source, declaration.line, "invalid global export '" + name + "'");
            }
        }
        for (const auto& symbol : module.exports) {
            const auto local = locals.find(symbol.name);
            if (local == locals.end()) {
                fail(module.source, symbol.line, "cannot export undefined function '" + symbol.name + "'");
            }
            const auto& body = functions[local->second];
            if (!exports.emplace(body.name, ExportedFunction{local->second, body.arity}).second) {
                fail(module.source, symbol.line, "duplicate export '" + symbol.name + "'");
            }
        }
        local_indices.push_back(std::move(locals));
    }
    build_class_layouts(classes, class_declarations, class_indices, functions, exported_types);
    validate_concrete_classes(classes, class_declarations, class_indices, functions);

    const auto entry = local_indices.front().find("main");
    if (entry == local_indices.front().end()) {
        fail(modules.front().source, modules.front().name_line, "entry module must define 'main'");
    }
    if (functions[entry->second].arity != 0) {
        const auto& main = functions[entry->second];
        fail(main.source, main.line, "entry function 'main' must take no arguments");
    }

    std::size_t index = 0;
    for (std::size_t module_id = 0; module_id < modules.size(); ++module_id) {
        const auto& module = modules[module_id];
        FunctionIndex imports;
        const auto import_error = [&](const Declaration& symbol, std::string message) {
            for (std::size_t f = 0; f < module.functions.size(); ++f) {
                const auto& body = functions[index + f];
                for (const auto& ref : module.functions[f].references) {
                    if (ref.symbol == symbol.name && body.code[ref.instruction].opcode == Opcode::Call
                        && body.source != module.source) {
                        fail(body.source, body.code[ref.instruction].line, message);
                    }
                }
            }
            fail(module.source, symbol.line, message);
        };
        for (const auto& symbol : module.imports) {
            const auto exported = exports.find(symbol.name);
            if (exported == exports.end()) {
                import_error(symbol, "unresolved import '" + symbol.name + "'");
            }
            if (exported->second.arity != symbol.arity) {
                import_error(symbol, "argument count mismatch for import '" + symbol.name + "'");
            }
            if (!imports.emplace(symbol.name, exported->second.index).second) {
                fail(module.source, symbol.line, "duplicate import '" + symbol.name + "'");
            }
        }
        for (const auto& function : module.functions) {
            for (const auto& ref : function.references) {
                auto& instruction = functions[index].code[ref.instruction];
                if (instruction.opcode == Opcode::Try) {
                    const auto& spelling = ref.symbol;
                    if (spelling == "int") {
                        instruction.exception_filter.kind = ExceptionKind::Integer;
                    } else if (spelling == "fault") {
                        instruction.exception_filter.kind = ExceptionKind::Fault;
                    } else if (spelling == "array") {
                        instruction.exception_filter.kind = ExceptionKind::Array;
                    } else if (spelling.ends_with("[]")) {
                        instruction.exception_filter = {ExceptionKind::TypedArray,
                            link_array_element(module, functions[index].source, instruction, spelling.substr(0, spelling.size() - 2),
                                               class_indices, array_indices, array_elements, exported_types)};
                    } else if (spelling != "any") {
                        const auto type = class_indices.find(qualified_name(module, spelling));
                        if (type == class_indices.end()) {
                            fail(functions[index].source, instruction.line, "undefined exception type '" + spelling + "'");
                        }
                        instruction.exception_filter = {ExceptionKind::Object, type->second.id};
                    }
                    continue;
                }
                if (instruction.opcode == Opcode::Call) {
                    const auto& table = qualified(ref.symbol) ? imports : local_indices[module_id];
                    const auto target = table.find(ref.symbol);
                    if (target == table.end()) {
                        fail(functions[index].source, instruction.line, "undefined function '" + ref.symbol + "'");
                    }
                    instruction.operand = static_cast<Word>(target->second);
                    continue;
                }
                if (instruction.opcode == Opcode::Gload || instruction.opcode == Opcode::Gstore) {
                    const auto name = qualified_name(module, ref.symbol);
                    const auto global = globals.find(name);
                    if (global == globals.end()
                        || (!name.starts_with(module.name + ".") && !exported_globals.contains(name))) {
                        fail(functions[index].source, instruction.line, "undefined global '" + ref.symbol + "'");
                    }
                    instruction.operand = static_cast<Word>(global->second);
                    continue;
                }
                if (instruction.opcode == Opcode::AllocTypedArray || instruction.opcode == Opcode::CheckTypedArray
                    || instruction.opcode == Opcode::IsTypedArray) {
                    instruction.operand = static_cast<Word>(link_array_element(module, functions[index].source, instruction, ref.symbol,
                                                                             class_indices, array_indices, array_elements, exported_types));
                    continue;
                }

                const auto dot = ref.symbol.rfind('.');
                const bool type_check = instruction.opcode == Opcode::Is || instruction.opcode == Opcode::Cast;
                const bool type_operand = type_check || instruction.opcode == Opcode::New;
                const auto class_name = type_operand ? ref.symbol : ref.symbol.substr(0, dot);
                const auto name = qualified_name(module, class_name);
                const auto type = class_indices.find(name);
                if (type == class_indices.end()
                    || (!type_check && class_declarations[type->second.id].module.name != module.name
                        && !exported_types.contains(name))) {
                    fail(functions[index].source, instruction.line, "undefined class '" + class_name + "'");
                }
                auto& members = type->second;
                if (instruction.opcode == Opcode::New || instruction.opcode == Opcode::Is
                    || instruction.opcode == Opcode::Cast) {
                    if (instruction.opcode == Opcode::New && classes[members.id].interface_type) {
                        fail(functions[index].source, instruction.line, "cannot instantiate an interface");
                    }
                    if (instruction.opcode == Opcode::New && classes[members.id].abstract_type) {
                        fail(functions[index].source, instruction.line, "cannot instantiate an abstract class");
                    }
                    instruction.operand = static_cast<Word>(members.id);
                    continue;
                }

                const bool invoke = instruction.opcode == Opcode::Invoke;
                auto& names = invoke ? members.methods : members.fields;
                const auto member = names.find(ref.symbol.substr(dot + 1));
                if (member == names.end()) {
                    const auto kind = invoke ? "method" : "field";
                    fail(functions[index].source, instruction.line, std::string("undefined ") + kind + " '" + ref.symbol + "'");
                }
                auto& resolved = member->second;
                if (!resolved.reference) {
                    if (invoke) {
                        resolved.reference = method_refs.size();
                        method_refs.push_back({members.id, resolved.target});
                    } else {
                        resolved.reference = field_refs.size();
                        field_refs.push_back({members.id, resolved.target});
                    }
                }
                instruction.operand = static_cast<Word>(*resolved.reference);
            }
            ++index;
        }
    }

    analyze_local_liveness(functions);
    return {std::move(functions), std::move(classes), std::move(field_refs), std::move(method_refs), std::move(array_elements),
            entry->second, globals.size()};
}

}  // namespace svm::bytecode


namespace svm {

Program link_program(std::vector<bytecode::Module> modules) {
    auto linked = bytecode::link(std::move(modules));
    return Program(std::move(linked.functions), std::move(linked.classes),
                   std::move(linked.field_refs), std::move(linked.method_refs), std::move(linked.array_elements),
                   linked.entry, linked.global_count);
}

}  // namespace svm
