#include "semantic.hpp"

#include <algorithm>
#include <set>

namespace svm::language {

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

void validate(Modules& modules) {
    for (const auto& [module_name, module] : modules) {
        if (module.precompiled) continue;
        const Parser parser(module);
        for (const auto& [name, type] : module.classes) {
            if (is_template(type)) {
                if (!type.base.empty() || !type.interfaces.empty() || type.is_interface || type.is_abstract
                    || type.is_sealed || std::ranges::any_of(type.fields, [](const auto& entry) {
                        return entry.second.modifiers.is_static;
                    }) || std::ranges::any_of(type.methods, [](const auto& entry) {
                        return entry.second.modifiers.is_static;
                    })) {
                    parser.error(type.name, "generic classes support instance members without inheritance");
                }
            }
        }
    }
    normalize_types(modules);
    std::map<std::string, const Function*> external_signatures;
    for (const auto& [module_name, module] : modules) {
        const Parser parser(module);
        for (const auto& [target, function] : module.external_functions) {
            const auto imported = modules.find(target.substr(0, target.find('.')));
            if (imported != modules.end() && !imported->second.precompiled) {
                parser.error(function.name, "external declaration refers to a source module; use import");
            }
            if (imported != modules.end()) {
                const auto declaration = imported->second.functions.find(function.name.text);
                if (declaration != imported->second.functions.end() && (signature(declaration->second) != signature(function)
                    || declaration->second.result != function.result)) {
                    parser.error(function.name, "external declaration disagrees with precompiled SL signature");
                }
            }
            const auto [existing, inserted] = external_signatures.emplace(target, &function);
            if (!inserted && (signature(*existing->second) != signature(function)
                              || existing->second->result != function.result)) {
                parser.error(function.name, "conflicting external declaration for '" + target + "'");
            }
        }
    }
    std::map<std::string, Class*> all;
    for (auto& [module_name, module] : modules) {
        Parser parser(module);
        for (auto& [name, type] : module.classes) {
            if (is_template(type)) {
                continue;
            }
            all.emplace(class_name(type), &type);
            if (module.precompiled) continue;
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
        return expected.result.is_any() || subtype(modules, actual.result, expected.result);
    };
    for (auto* type : hierarchy) {
        const auto& module = modules.at(type->module);
        if (module.precompiled) continue;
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
            const auto* inherited = implementation && implementation->modifiers.access != Access::Private
                ? implementation : nullptr;
            if (type->is_abstract && !type->is_interface && !type->methods.contains(key)
                && (!inherited || inherited->modifiers.access == Access::Protected || !satisfies(inherited))) {
                if (inherited && inherited->modifiers.is_final) {
                    parser.error(type->name, "cannot override final method '" + inherited->name.text + "'");
                }
                if (inherited && inherited->modifiers.is_static) {
                    parser.error(type->name, "incompatible override of '" + inherited->name.text + "'");
                }
                // A deferred obligation is separate from the actual inherited implementation.
                auto requirement = *overloads.front();
                requirement.name.line = type->name.line;
                requirement.name.column = type->name.column;
                if (inherited && satisfies(inherited)) {
                    requirement.result = inherited->result;
                } else {
                    const auto best = std::ranges::find_if(overloads, [&](const Function* candidate) {
                        return satisfies(candidate) && (!inherited || compatible_result(*candidate, *inherited));
                    });
                    if (best == overloads.end()) {
                        parser.error(type->name, "incompatible interface result types for '" + requirement.name.text
                                     + "'. Declare an explicit compatible override");
                    }
                    requirement.result = (*best)->result;
                }
                type->requirements.emplace(key, std::move(requirement));
                continue;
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

}  // namespace svm::language
