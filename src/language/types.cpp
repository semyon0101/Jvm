#include "types.hpp"

#include <algorithm>

namespace svm::language {

std::string qualified_name(const Module& module, std::string_view name) {
    return name.find('.') == std::string_view::npos ? module.name + "." + std::string(name) : std::string(name);
}

const Class* lookup_class(const Modules& modules, std::string_view name) {
    const auto dot = name.find('.');
    if (dot == std::string_view::npos) {
        return nullptr;
    }
    const auto module = modules.find(std::string(name.substr(0, dot)));
    if (module == modules.end()) {
        return nullptr;
    }
    const auto type = module->second.classes.find(std::string(name.substr(dot + 1)));
    return type == module->second.classes.end() ? nullptr : &type->second;
}

bool is_template(const Class& type) {
    return type.type_parameter && !type.type_argument;
}

std::string class_name(const Class& type) {
    return type.module + "." + type.name.text;
}

const Class* visible_class(const Modules& modules, const Module& module, std::string_view name) {
    const auto* type = lookup_class(modules, qualified_name(module, name));
    if (!type || (type->module != module.name && (!type->exported || !module.imports.contains(type->module)))) {
        return nullptr;
    }
    return type;
}

void normalize_class(Modules& modules, const Module& module, Class& type);

std::string display_type(const Modules& modules, const std::string& type) {
    if (type.ends_with("[]")) {
        return display_type(modules, type.substr(0, type.size() - 2)) + "[]";
    }
    if (const auto* declared = lookup_class(modules, type); declared && declared->type_argument) {
        return declared->module + "." + declared->template_name + "<"
             + display_type(modules, *declared->type_argument) + ">";
    }
    return type;
}

std::string value_type(Modules& modules, const Module& module, std::string_view type,
                       const Token& where, const Parser& parser, const Class* owner) {
    if (type.ends_with("[]")) {
        const auto element = value_type(modules, module, type.substr(0, type.size() - 2), where, parser, owner);
        if (std::ranges::count(element, '[') >= static_cast<std::ptrdiff_t>(Parser::nesting_limit)) {
            parser.error(where, "type nesting limit exceeded");
        }
        return element.empty() ? "array" : element + "[]";
    }
    if (owner && owner->type_parameter && owner->type_argument && type == owner->type_parameter->text) {
        return *owner->type_argument == "any" ? "" : *owner->type_argument;
    }
    if (type.empty() || type == "any") {
        return {};
    }
    if (type == "int" || type == "array") {
        return std::string(type);
    }

    const auto angle = type.find('<');
    const auto name = type.substr(0, angle);
    const auto* declared = visible_class(modules, module, name);
    if (!declared) {
        parser.error(where, "unknown or unexported type '" + std::string(name) + "'");
    }
    if (angle == std::string_view::npos) {
        if (is_template(*declared)) {
            parser.error(where, "generic class requires a type argument");
        }
        return class_name(*declared);
    }
    if (!is_template(*declared) || !type.ends_with('>')) {
        parser.error(where, "type '" + std::string(name) + "' does not accept a type argument");
    }

    auto argument = value_type(modules, module, type.substr(angle + 1, type.size() - angle - 2), where, parser, owner);
    if (argument.empty()) {
        argument = "any";
    }
    auto& definition = modules.at(declared->module);
    const auto key = std::pair{declared->name.text, argument};
    if (const auto existing = definition.specializations.find(key); existing != definition.specializations.end()) {
        return class_name(definition.classes.at(existing->second));
    }
    if (definition.specializations.size() >= 256) {
        parser.error(where, "too many generic class specializations in module '" + definition.name + "'");
    }
    const auto symbol = "_sl_type_" + std::to_string(definition.specializations.size());
    auto instance = *declared;
    instance.template_name = instance.name.text;
    instance.name.text = symbol;
    instance.type_argument = std::move(argument);
    auto& specialized = definition.classes.emplace(symbol, std::move(instance)).first->second;
    definition.specializations.emplace(key, symbol);
    normalize_class(modules, definition, specialized);
    return class_name(specialized);
}

const Class* base_of(const Modules& modules, const Class& type) {
    return type.base.empty() ? nullptr : lookup_class(modules, qualified_name(modules.at(type.module), type.base));
}

bool subtype(const Modules& modules, const std::string& actual, const std::string& expected) {
    if (actual == expected || (expected == "array" && actual.ends_with("[]"))) {
        return true;
    }
    for (auto type = lookup_class(modules, actual); type; type = base_of(modules, *type)) {
        const auto& module = modules.at(type->module);
        if (class_name(*type) == expected || std::ranges::any_of(type->interfaces, [&](const Token& name) {
                return qualified_name(module, name.text) == expected;
            })) {
            return true;
        }
    }
    return false;
}

std::string member_symbol(const Class& type, std::string_view kind, std::string_view name) {
    return "_sl_" + std::to_string(type.name.text.size()) + "_" + type.name.text
         + "_" + std::string(kind) + "_" + std::string(name);
}

Function implicit_constructor(const Class& type) {
    auto name = type.name;
    name.text = "constructor";
    return {std::move(name), {}, {}, std::nullopt, false, {}};
}

bool has_instance_initializers(const Class& type) {
    return std::ranges::any_of(type.fields, [](const auto& entry) {
        return entry.second.initializer && !entry.second.modifiers.is_static;
    });
}

void normalize_function(Modules& modules, const Module& module, Function& function, const Class* owner) {
    const Parser parser(module);
    function.result = value_type(modules, module, function.result, function.name, parser, owner);
    for (auto& parameter : function.parameters) {
        parameter.type = value_type(modules, module, parameter.type, parameter.name, parser, owner);
    }
}

void normalize_class(Modules& modules, const Module& module, Class& type) {
    if (type.types_resolved || is_template(type)) {
        return;
    }
    type.types_resolved = true;
    const Parser parser(module);
    for (auto& [field, info] : type.fields) {
        auto& declaration = info.declaration;
        declaration.type = value_type(modules, module, declaration.type, declaration.name, parser, &type);
    }
    const auto update_functions = [&](std::map<std::string, Function>& functions) {
        std::map<std::string, Function> normalized;
        for (auto& [old_key, function] : functions) {
            normalize_function(modules, module, function, &type);
            if (!normalized.try_emplace(signature(function), std::move(function)).second) {
                parser.error(function.name, "duplicate signature");
            }
        }
        functions = std::move(normalized);
    };
    update_functions(type.methods);
    update_functions(type.constructors);
}

void normalize_types(Modules& modules) {
    for (auto& [name, module] : modules) {
        for (auto& [key, function] : module.functions) {
            normalize_function(modules, module, function, nullptr);
        }
        for (auto& [key, type] : module.classes) {
            normalize_class(modules, module, type);
        }
    }
}

}  // namespace svm::language
