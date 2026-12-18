#include "emitter.hpp"
#include "generator.hpp"

namespace svm::language {

detail::LoweredModule lower_module(const Module& module, Modules& modules) {
    detail::LoweredModule result;
    const auto lower = [&](const Function& function, const Class* owner, const std::string& name) {
        result.functions.push_back(detail::Generator(module, modules, function, owner, result.imports).lower(name));
    };
    for (const auto& [name, function] : module.functions) lower(function, nullptr, name);
    for (const auto& [name, type] : module.classes) {
        if (is_template(type)) continue;
        for (const auto& [key, function] : type.methods) lower(function, &type, member_symbol(type, "method", key));
        for (const auto& [key, requirement] : type.requirements) lower(requirement, &type, member_symbol(type, "requirement", key));
        if (type.is_interface) continue;
        const Function initializer{type.name, {}, {}, std::nullopt, false, {Access::Private, true, false, false}};
        result.functions.push_back(detail::Generator(module, modules, initializer, &type, result.imports).lower_initializer(type));
        if (has_instance_initializers(type)) {
            const Function fields{type.name, {}, {}, std::nullopt, false, {}};
            result.functions.push_back(detail::Generator(module, modules, fields, &type, result.imports).lower_field_initializer(type));
        }
        if (type.constructors.empty()) {
            const auto fallback = implicit_constructor(type);
            lower(fallback, &type, member_symbol(type, "ctor", signature(fallback)));
        }
        for (const auto& [key, function] : type.constructors) lower(function, &type, member_symbol(type, "ctor", key));
    }
    return result;
}

} // namespace svm::language
