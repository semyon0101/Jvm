#include "class_linker.hpp"
#include <algorithm>

namespace svm::bytecode {

void build_class_layouts(std::vector<Class>& classes, const std::vector<ClassDeclaration>& declarations,
                         std::map<std::string, ClassIndex>& indices, const std::vector<Function>& functions,
                         const std::set<std::string>& exported_types) {
    for (std::size_t id = 0; id < classes.size(); ++id) {
        const auto& [module, parsed] = declarations[id];
        if (parsed.base) {
            const auto base = indices.find(*parsed.base);
            if (base == indices.end()
                || (declarations[base->second.id].module.name != module.name && !exported_types.contains(*parsed.base))) {
                fail(module.source, parsed.line, "undefined base class '" + *parsed.base + "'");
            }
            if (classes[id].interface_type || classes[base->second.id].interface_type) {
                fail(module.source, parsed.line, "extends requires two classes");
            }
            classes[id].base = base->second.id;
        }
        for (const auto& interface : parsed.interfaces) {
            const auto target = indices.find(interface.name);
            if (target == indices.end() || !classes[target->second.id].interface_type
                || (declarations[target->second.id].module.name != module.name && !exported_types.contains(interface.name))) {
                fail(module.source, interface.line, "undefined interface '" + interface.name + "'");
            }
            classes[id].interfaces.push_back(target->second.id);
        }
    }

    enum class State { Unvisited, Visiting, Complete };
    std::vector<State> states(classes.size(), State::Unvisited);
    std::vector<std::size_t> pending;
    for (std::size_t id = 0; id < classes.size(); ++id) {
        for (auto next = std::optional{id}; next && states[*next] != State::Complete; next = classes[*next].base) {
            if (states[*next] == State::Visiting) {
                const auto& [module, parsed] = declarations[*next];
                fail(module.source, parsed.line, "inheritance cycle involving '" + classes[*next].name + "'");
            }
            states[*next] = State::Visiting;
            pending.push_back(*next);
        }

        while (!pending.empty()) {
            const auto current = pending.back();
            auto& type = classes[current];
            const auto& [module, parsed] = declarations[current];
            auto& members = indices.at(type.name);
            auto own_methods = std::exchange(type.methods, {});
            if (type.base) {
                const auto& base = classes[*type.base];
                const auto& inherited = indices.at(base.name);
                type.fields = base.fields;
                type.methods = base.methods;
                members.fields = inherited.fields;
                members.methods = inherited.methods;
            }

            for (const auto& [field, line] : parsed.fields) {
                if (!members.fields.emplace(field.name, MemberIndex{type.fields.size(), {}}).second) {
                    fail(module.source, line, "field '" + field.name + "' already exists in a base class");
                }
                type.fields.push_back(field);
            }
            for (std::size_t i = 0; i < own_methods.size(); ++i) {
                auto& method = own_methods[i];
                const auto [slot, inserted] =
                    members.methods.try_emplace(method.name, MemberIndex{type.methods.size(), {}});
                if (inserted) {
                    type.methods.push_back(std::move(method));
                    continue;
                }
                auto& inherited = type.methods[slot->second.target];
                if (functions[inherited.function_index].arity != functions[method.function_index].arity) {
                    fail(module.source, parsed.methods[i].line,
                         "argument count mismatch for override '" + type.name + "." + method.name + "'");
                }
                inherited = std::move(method);
            }

            states[current] = State::Complete;
            pending.pop_back();
        }
    }
}

void validate_concrete_classes(const std::vector<Class>& classes, const std::vector<ClassDeclaration>& declarations,
                               const std::map<std::string, ClassIndex>& indices,
                               const std::vector<Function>& functions) {
    for (std::size_t id = 0; id < classes.size(); ++id) {
        const auto& type = classes[id];
        if (type.abstract_type) {
            continue;
        }
        const auto& [module, parsed] = declarations[id];
        for (const auto& method : type.methods) {
            if (method.is_abstract) {
                fail(module.source, parsed.line, "concrete class '" + type.name
                     + "' has an abstract method '" + method.name + "'");
            }
        }

        const auto& method_indices = indices.at(type.name).methods;
        std::set<std::size_t> checked;
        for (auto current = std::optional{id}; current; current = classes[*current].base) {
            for (const auto interface : classes[*current].interfaces) {
                if (!checked.insert(interface).second) {
                    continue;
                }
                for (const auto& contract : classes[interface].methods) {
                    const auto method = method_indices.find(contract.name);
                    if (method == method_indices.end()
                        || functions[type.methods[method->second.target].function_index].arity
                            != functions[contract.function_index].arity) {
                        fail(module.source, parsed.line, "class '" + type.name
                             + "' has no compatible implementation of '"
                             + classes[interface].name + "." + contract.name + "'");
                    }
                }
            }
        }
    }
}

} // namespace svm::bytecode
