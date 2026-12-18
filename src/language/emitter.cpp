#include "emitter.hpp"
#include "generator.hpp"

namespace svm::language {

std::set<const Class*> linked_types(const Modules& modules) {
    std::set<const Class*> types;
    for (const auto& [module_name, module] : modules) {
        for (const auto& [name, type] : module.classes) {
            if (type.exported && !is_template(type)) {
                types.insert(&type);
            }
            if (type.type_argument) {
                auto argument = *type.type_argument;
                while (argument.ends_with("[]")) {
                    argument.resize(argument.size() - 2);
                }
                if (const auto* concrete = lookup_class(modules, argument)) {
                    types.insert(concrete);
                }
            }
        }
    }
    return types;
}

std::set<const Class*> exported_implementations(const Modules& modules,
                                               const std::set<const Class*>& linked) {
    std::set<const Class*> visible;
    for (const auto* type : linked) {
        for (auto current = type; current && visible.insert(current).second;
             current = base_of(modules, *current)) {
        }
    }
    return visible;
}

bytecode::Module emit_module(const Module& module, Modules& modules, const std::set<const Class*>& visible,
                             const std::set<const Class*>& linked) {
    bytecode::Module output{module.path, module.name, 1, {}, {}, {}, {}, {}, {}, {}};
    std::map<std::string, bytecode::Declaration> imports;
    for (const auto& [name, function] : module.functions) {
        if (function.exported) {
            output.exports.push_back({name, function.name.line});
        }
        detail::Generator(module, modules, function, nullptr, imports).write(output, name);
    }
    for (const auto& [name, type] : module.classes) {
        if (is_template(type)) {
            continue;
        }
        const bool export_members = visible.contains(&type);
        const auto line = type.name.line;
        if (linked.contains(&type)) {
            output.exported_types.push_back({name, line});
        }
        bytecode::ParsedClass declaration{class_name(type), std::nullopt, line, {}, {},
                                           type.is_interface, type.is_abstract, {}};
        if (!type.base.empty()) {
            declaration.base = qualified_name(module, type.base);
        }
        for (const auto& interface : type.interfaces) {
            declaration.interfaces.push_back({qualified_name(module, interface.text), interface.line});
        }
        for (const auto& [field_name, field] : type.fields) {
            const auto field_line = field.declaration.name.line;
            if (field.modifiers.is_static) {
                const auto symbol = member_symbol(type, "field", field_name);
                output.globals.push_back({symbol, field_line});
                if (export_members && field.modifiers.access != Access::Private) {
                    output.exported_globals.push_back({symbol, field_line});
                }
            } else {
                declaration.fields.push_back({{field_name}, field_line});
            }
        }
        for (const auto& [key, function] : type.methods) {
            const auto symbol = member_symbol(type, "method", key);
            if (export_members && function.modifiers.access != Access::Private) {
                output.exports.push_back({symbol, function.name.line});
            }
            if (!function.modifiers.is_static && function.modifiers.access != Access::Private) {
                declaration.methods.push_back({"m_" + key, symbol, function.name.line, function.modifiers.is_abstract});
            }
            detail::Generator(module, modules, function, &type, imports).write(output, symbol);
        }
        for (const auto& [key, requirement] : type.requirements) {
            const auto symbol = member_symbol(type, "requirement", key);
            declaration.methods.push_back({"m_" + key, symbol, line, true});
            detail::Generator(module, modules, requirement, &type, imports).write(output, symbol);
        }
        output.classes.push_back(std::move(declaration));
        if (type.is_interface) {
            continue;
        }
        output.globals.push_back({member_symbol(type, "init_state"), line});
        output.globals.push_back({member_symbol(type, "init_error"), line});
        if (export_members) {
            output.exports.push_back({member_symbol(type, "initialize"), line});
        }
        const Function initializer{type.name, {}, {}, std::nullopt, false, {Access::Private, true, false, false}};
        detail::Generator(module, modules, initializer, &type, imports).write_initializer(output, type);
        if (has_instance_initializers(type)) {
            const Function fields{type.name, {}, {}, std::nullopt, false, {}};
            detail::Generator(module, modules, fields, &type, imports).write_field_initializer(output, type);
        }
        if (type.constructors.empty()) {
            const auto fallback = implicit_constructor(type);
            const auto symbol = member_symbol(type, "ctor", signature(fallback));
            if (linked.contains(&type)) {
                output.exports.push_back({symbol, line});
            }
            detail::Generator(module, modules, fallback, &type, imports).write(output, symbol);
        }
        for (const auto& [key, function] : type.constructors) {
            const auto symbol = member_symbol(type, "ctor", key);
            if (linked.contains(&type) && function.modifiers.access != Access::Private) {
                output.exports.push_back({symbol, function.name.line});
            }
            detail::Generator(module, modules, function, &type, imports).write(output, symbol);
        }
    }
    for (auto& [name, declaration] : imports) {
        output.imports.push_back(std::move(declaration));
    }
    return output;
}

}  // namespace svm::language
