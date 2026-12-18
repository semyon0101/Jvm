#include "types.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>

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
    return !type.type_parameters.empty() && type.type_arguments.empty();
}

std::string class_name(const Class& type) {
    return type.module + "." + type.name.text;
}

const Class* visible_class(const Modules& modules, const Module& module, std::string_view name) {
    const auto* type = lookup_class(modules, qualified_name(module, name));
    if (!type || (type->module != module.name && (!type->exported || (!module.imports.contains(type->module) && !modules.at(type->module).precompiled)))) {
        return nullptr;
    }
    return type;
}

void normalize_class(Modules& modules, const Module& module, Class& type, std::size_t depth = 0);

// A specialization's symbol depends only on the canonical template and argument
// identities. Length delimiters prevent ambiguous concatenation; collisions are rejected.
std::string specialization_symbol(std::string_view name, const std::vector<std::string>& arguments) {
    std::uint64_t hash = 14695981039346656037ull;
    const auto append = [&](std::string_view part) {
        const auto encoded = std::to_string(part.size()) + ":" + std::string(part);
        for (char byte : encoded) {
            hash ^= static_cast<unsigned char>(byte);
            hash *= 1099511628211ull;
        }
    };
    append(name);
    for (const auto& argument : arguments) append(argument);
    char digits[16];
    const auto [end, error] = std::to_chars(std::begin(digits), std::end(digits), hash, 16);
    if (error != std::errc{}) throw std::logic_error("cannot encode specialization symbol");
    return "_sl_type_" + std::string(digits, end);
}

namespace {

void append_display_type(const Modules& modules, const std::string& type, std::string& result) {
    constexpr std::size_t limit = 4096;
    if (result.size() >= limit) {
        return;
    }
    if (type.ends_with("[]")) {
        append_display_type(modules, type.substr(0, type.size() - 2), result);
        result += "[]";
    } else if (const auto* declared = lookup_class(modules, type); declared && !declared->type_arguments.empty()) {
        result += declared->module + "." + declared->template_name + "<";
        for (std::size_t i = 0; i < declared->type_arguments.size() && result.size() < limit; ++i) {
            if (i != 0) {
                result += ", ";
            }
            append_display_type(modules, declared->type_arguments[i], result);
        }
        result += ">";
    } else {
        result += type;
    }
}

std::vector<std::string_view> split_type_arguments(std::string_view text) {
    std::vector<std::string_view> arguments;
    std::size_t start = 0;
    std::size_t depth = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '<') {
            ++depth;
        } else if (text[i] == '>') {
            --depth;
        } else if (text[i] == ',' && depth == 0) {
            arguments.push_back(text.substr(start, i - start));
            start = i + 1;
        }
    }
    arguments.push_back(text.substr(start));
    return arguments;
}

}  // namespace

std::string display_type(const Modules& modules, const std::string& type) {
    std::string result;
    append_display_type(modules, type, result);
    if (result.size() >= 4096) {
        result.resize(4096);
        result += "...";
    }
    return result;
}

TypeId value_type(Modules& modules, const Module& module, std::string_view type,
                       const Token& where, const Parser& parser, const Class* owner, std::size_t depth) {
    if (depth >= Parser::nesting_limit) {
        parser.error(where, "type resolution nesting limit exceeded");
    }
    if (type.ends_with("[]")) {
        const auto element = value_type(modules, module, type.substr(0, type.size() - 2), where, parser, owner, depth + 1);
        if (std::ranges::count(element.spelling(), '[') >= static_cast<std::ptrdiff_t>(Parser::nesting_limit)) {
            parser.error(where, "type nesting limit exceeded");
        }
        return element.array_of();
    }
    const auto angle = type.find('<');
    const auto name = type.substr(0, angle);
    if (owner) {
        for (std::size_t i = 0; i < owner->type_parameters.size(); ++i) {
            if (name == owner->type_parameters[i].text) {
                if (angle != std::string_view::npos) {
                    parser.error(where, "type parameter does not accept type arguments");
                }
                if (is_template(*owner)) {
                    return std::string(name);
                }
                const auto& argument = owner->type_arguments.at(i);
                return argument == "any" ? "" : argument;
            }
        }
    }
    if (type.empty() || type == "any") {
        return {};
    }
    if (type == "int" || type == "fault" || type == "array") {
        return std::string(type);
    }

    const auto* declared = visible_class(modules, module, name);
    if (!declared) {
        parser.error(where, "unknown or unexported type '" + std::string(name) + "'");
    }
    if (angle == std::string_view::npos) {
        if (is_template(*declared)) {
            parser.error(where, "generic class requires a type argument list");
        }
        return class_name(*declared);
    }
    if (!is_template(*declared) || !type.ends_with('>')) {
        parser.error(where, "type '" + std::string(name) + "' does not accept type arguments");
    }

    const auto spellings = split_type_arguments(type.substr(angle + 1, type.size() - angle - 2));
    if (spellings.size() != declared->type_parameters.size()) {
        parser.error(where, "wrong number of type arguments for '" + std::string(name) + "': expected "
                     + std::to_string(declared->type_parameters.size()) + ", got " + std::to_string(spellings.size()));
    }
    std::vector<std::string> arguments;
    arguments.reserve(spellings.size());
    for (const auto spelling : spellings) {
        auto argument = value_type(modules, module, spelling, where, parser, owner, depth + 1);
        arguments.push_back(argument.spelling());
    }
    // Validate declarations of an uninstantiated template without creating concrete classes.
    if (owner && is_template(*owner)) {
        return class_name(*declared);
    }
    auto& definition = modules.at(declared->module);
    const auto key = std::pair{declared->name.text, arguments};
    if (const auto existing = definition.specializations.find(key); existing != definition.specializations.end()) {
        return class_name(definition.classes.at(existing->second));
    }
    if (definition.precompiled) {
        parser.error(where, "generic specialization is not present in the precompiled module");
    }
    if (definition.specializations.size() >= 256) {
        parser.error(where, "too many generic class specializations in module '" + definition.name + "'");
    }
    const auto symbol = specialization_symbol(declared->name.text, arguments);
    if (definition.classes.contains(symbol)) {
        parser.error(where, "generic specialization symbol collision");
    }
    auto instance = *declared;
    instance.template_name = instance.name.text;
    instance.name.text = symbol;
    instance.type_arguments = std::move(arguments);
    auto& specialized = definition.classes.emplace(symbol, std::move(instance)).first->second;
    definition.specializations.emplace(key, symbol);
    normalize_class(modules, definition, specialized, depth + 1);
    return class_name(specialized);
}

const Class* base_of(const Modules& modules, const Class& type) {
    return type.base.empty() ? nullptr : lookup_class(modules, qualified_name(modules.at(type.module), type.base));
}

bool subtype(const Modules& modules, const TypeId& actual, const TypeId& expected) {
    if (actual == expected || (actual == "fault" && expected == "int") || (expected == "array" && actual.is_typed_array())) {
        return true;
    }
    for (auto type = lookup_class(modules, actual.spelling()); type; type = base_of(modules, *type)) {
        const auto& module = modules.at(type->module);
        if (class_name(*type) == expected.spelling() || std::ranges::any_of(type->interfaces, [&](const Token& name) {
                return qualified_name(module, name.text) == expected.spelling();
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

void normalize_function(Modules& modules, const Module& module, Function& function, const Class* owner, std::size_t depth = 0) {
    const Parser parser(module);
    function.result = value_type(modules, module, function.result.spelling(), function.name, parser, owner, depth);
    for (auto& parameter : function.parameters) {
        parameter.type = value_type(modules, module, parameter.type.spelling(), parameter.name, parser, owner, depth);
    }
}

void normalize_class(Modules& modules, const Module& module, Class& type, std::size_t depth) {
    if (type.types_resolved || is_template(type)) {
        return;
    }
    type.types_resolved = true;
    const Parser parser(module);
    for (auto& [field, info] : type.fields) {
        auto& declaration = info.declaration;
        declaration.type = value_type(modules, module, declaration.type.spelling(), declaration.name, parser, &type, depth);
    }
    const auto update_functions = [&](std::map<std::string, Function>& functions) {
        std::map<std::string, Function> normalized;
        for (auto& [old_key, function] : functions) {
            normalize_function(modules, module, function, &type, depth);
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
    for (const auto& [name, module] : modules) {
        if (module.precompiled) continue;
        const Parser parser(module);
        for (const auto& [key, type] : module.classes) {
            if (!is_template(type)) {
                continue;
            }
            for (const auto& [field, info] : type.fields) {
                const auto& declaration = info.declaration;
                value_type(modules, module, declaration.type.spelling(), declaration.name, parser, &type);
            }
            const auto validate_functions = [&](const auto& functions) {
                for (const auto& [signature, function] : functions) {
                    value_type(modules, module, function.result.spelling(), function.name, parser, &type);
                    for (const auto& parameter : function.parameters) {
                        value_type(modules, module, parameter.type.spelling(), parameter.name, parser, &type);
                    }
                }
            };
            validate_functions(type.methods);
            validate_functions(type.constructors);
        }
    }
    for (auto& [name, module] : modules) {
        if (module.precompiled) continue;
        for (auto& [key, function] : module.functions) {
            normalize_function(modules, module, function, nullptr);
        }
        for (auto& [key, function] : module.external_functions) {
            normalize_function(modules, module, function, nullptr);
        }
        for (auto& [key, type] : module.classes) {
            normalize_class(modules, module, type);
        }
    }
}

}  // namespace svm::language
