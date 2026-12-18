#include "emitter.hpp"
#include "generator.hpp"
#include "format.hpp"

#include <ostream>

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

void emit_module(std::ostream& output, const Module& module, Modules& modules,
                 const std::set<const Class*>& visible, const std::set<const Class*>& linked) {
    output << "svm 1\nmodule " << module.name << "\n.source "
           << bytecode::encode_source_path(module.path) << "\n\n";
    std::map<std::string, std::size_t> imports;
    for (const auto& [name, function] : module.functions) {
        if (function.exported) {
            output << "export " << name << '\n';
        }
        detail::Generator(module, modules, function, nullptr, imports).write(output, name);
    }
    for (const auto& [name, type] : module.classes) {
        if (is_template(type)) {
            continue;
        }
        const bool export_members = visible.contains(&type);
        if (linked.contains(&type)) {
            output << "exporttype " << name << '\n';
        }
        output << (type.is_interface ? "interface " : "class ") << name;
        if (!type.base.empty()) {
            output << " extends " << qualified_name(module, type.base);
        }
        output << '\n';
        if (type.is_abstract && !type.is_interface) {
            output << "    abstract\n";
        }
        for (const auto& interface : type.interfaces) {
            output << "    implements " << qualified_name(module, interface.text) << '\n';
        }
        for (const auto& [field_name, field] : type.fields) {
            if (!field.modifiers.is_static) {
                output << "    field " << field_name << '\n';
            }
        }
        for (const auto& [key, function] : type.methods) {
            if (!function.modifiers.is_static && function.modifiers.access != Access::Private) {
                output << "    method m_" << key << ' ' << member_symbol(type, "method", key);
                if (function.modifiers.is_abstract) {
                    output << " abstract";
                }
                output << '\n';
            }
        }
        for (const auto& [key, requirement] : type.requirements) {
            output << "    method m_" << key << ' ' << member_symbol(type, "requirement", key)
                   << " abstract\n";
        }
        output << "end\n\n";
        for (const auto& [field_name, field] : type.fields) {
            if (field.modifiers.is_static) {
                const auto symbol = member_symbol(type, "field", field_name);
                output << "global " << symbol << '\n';
                if (export_members && field.modifiers.access != Access::Private) {
                    output << "exportglobal " << symbol << '\n';
                }
            }
        }
        for (const auto& [key, function] : type.methods) {
            const auto symbol = member_symbol(type, "method", key);
            if (export_members && function.modifiers.access != Access::Private) {
                output << "export " << symbol << '\n';
            }
            detail::Generator(module, modules, function, &type, imports).write(output, symbol);
        }
        for (const auto& [key, requirement] : type.requirements) {
            const auto symbol = member_symbol(type, "requirement", key);
            detail::Generator(module, modules, requirement, &type, imports).write(output, symbol);
        }
        if (type.is_interface) {
            continue;
        }
        output << "global " << member_symbol(type, "init_state") << '\n';
        output << "global " << member_symbol(type, "init_error") << '\n';
        if (export_members) {
            output << "export " << member_symbol(type, "initialize") << '\n';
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
                output << "export " << symbol << '\n';
            }
            detail::Generator(module, modules, fallback, &type, imports).write(output, symbol);
        }
        for (const auto& [key, function] : type.constructors) {
            const auto symbol = member_symbol(type, "ctor", key);
            if (linked.contains(&type) && function.modifiers.access != Access::Private) {
                output << "export " << symbol << '\n';
            }
            detail::Generator(module, modules, function, &type, imports).write(output, symbol);
        }
    }
    for (const auto& [name, arity] : imports) {
        output << "import " << name << ' ' << arity << '\n';
    }
}

}  // namespace svm::language
