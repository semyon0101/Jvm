#include "external_api.hpp"
#include "module.hpp"
#include "format.hpp"
#include "types.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace svm::language {
namespace {

const std::string& api_type(const TypeId& type) { return type.spelling(); }
TypeId internal_type(std::string type) { return TypeId(type); }
std::string local_name(std::string_view qualified) { return std::string(qualified.substr(qualified.find('.') + 1)); }
Token api_token(std::string name) { return {TokenKind::Name, std::move(name), 1, 1}; }

void record(std::ostream& output, const std::string& text) {
    output << ".slapi " << bytecode::encode_source_path(text) << '\n';
}
void write_modifiers(std::ostream& out, const MemberModifiers& flags) {
    out << ' ' << static_cast<int>(flags.access) << ' ' << flags.is_static << ' '
        << flags.is_final << ' ' << flags.is_abstract;
}
void write_function(std::ostream& out, const Function& function) {
    out << ' ' << function.name.text << ' ' << api_type(function.result);
    write_modifiers(out, function.modifiers);
    for (const auto& parameter : function.parameters) out << ' ' << api_type(parameter.type);
}

class RecordReader {
public:
    RecordReader(const Module& module, const std::string& record) : module_(module), stream_(record) {}
    [[noreturn]] void error(std::string_view message) const {
        throw std::runtime_error(module_.path + ": invalid SL API: " + std::string(message));
    }
    std::string take() {
        std::string value;
        if (!(stream_ >> value)) error("missing record operand");
        return value;
    }
    bool more() { return (stream_ >> std::ws).peek() != std::char_traits<char>::eof(); }
    bool flag() {
        const auto value = take();
        if (value != "0" && value != "1") error("invalid flag");
        return value == "1";
    }
    MemberModifiers modifiers() {
        const auto access = take();
        if (access != "0" && access != "1" && access != "2") error("invalid access");
        return {static_cast<Access>(access[0] - '0'), flag(), flag(), flag()};
    }
    Function function() {
        Function result{api_token(take()), {}, internal_type(take()), std::nullopt, false, modifiers()};
        if (!bytecode::identifier(result.name.text)) error("invalid method name");
        while (more()) {
            if (result.parameters.size() >= 65'536) error("too many parameters");
            result.parameters.push_back({api_token("arg" + std::to_string(result.parameters.size())), internal_type(take())});
        }
        return result;
    }
private:
    const Module& module_;
    std::istringstream stream_;
};

} // namespace

void write_external_api(std::ostream& output, const Module& module) {
    for (const auto& [name, function] : module.functions) {
        if (!function.exported) continue;
        std::ostringstream line;
        line << "function";
        write_function(line, function);
        record(output, line.str());
    }
    for (const auto& [name, type] : module.classes) {
        if (is_template(type)) {
            std::ostringstream line;
            line << "template " << name << ' ' << type.exported;
            for (const auto& parameter : type.type_parameters) line << ' ' << parameter.text;
            record(output, line.str());
            continue;
        }
        std::ostringstream line;
        line << "class " << name << ' ' << type.is_final << ' ' << type.is_sealed;
        for (const auto& child : type.permitted) line << ' ' << qualified_name(module, child.text);
        record(output, line.str());
        if (!type.type_arguments.empty()) {
            std::ostringstream specialization;
            specialization << "specialization " << name << ' ' << type.template_name;
            for (const auto& argument : type.type_arguments) specialization << ' ' << argument;
            record(output, specialization.str());
        }
        for (const auto& [field_name, field] : type.fields) {
            std::ostringstream field_record;
            field_record << "field " << name << ' ' << field_name << ' ' << api_type(field.declaration.type);
            write_modifiers(field_record, field.modifiers);
            record(output, field_record.str());
        }
        const auto write_members = [&](std::string_view kind, const auto& members) {
            for (const auto& [key, function] : members) {
                std::ostringstream member;
                member << kind << ' ' << name;
                write_function(member, function);
                record(output, member.str());
            }
        };
        write_members("method", type.methods);
        write_members("constructor", type.constructors);
        write_members("requirement", type.requirements);
    }
}

Module read_external_api(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error(path.string() + ": cannot open external module");
    auto binary = bytecode::read_module({path.string(), input});
    bytecode::validate_module(binary);
    Module module{};
    module.name = binary.name;
    module.path = path.string();
    module.precompiled = true;
    module.tokens.push_back({TokenKind::End, "", 1, 1});
    std::set<std::string> exported;
    for (const auto& type : binary.exported_types) exported.insert(type.name);
    for (const auto& declaration : binary.classes) {
        Class type{};
        const auto name = local_name(declaration.name);
        type.name = api_token(name);
        type.module = module.name;
        type.exported = exported.contains(name);
        type.base = declaration.base.value_or("");
        type.is_abstract = declaration.abstract_type;
        type.is_interface = declaration.interface_type;
        type.types_resolved = true;
        type.has_sl_api = false;
        for (const auto& interface : declaration.interfaces) type.interfaces.push_back(api_token(interface.name));
        module.classes.emplace(name, std::move(type));
    }
    std::map<std::string, std::size_t> arities;
    for (const auto& function : binary.functions) arities.emplace(local_name(function.body.name), function.body.arity);
    std::set<std::string> exports;
    for (const auto& symbol : binary.exports) exports.insert(symbol.name);
    std::set<std::string> globals;
    for (const auto& global : binary.globals) globals.insert(global.name);
    std::map<std::string, const bytecode::ParsedClass*> declarations;
    for (const auto& declaration : binary.classes) declarations.emplace(local_name(declaration.name), &declaration);
    for (const auto& text : binary.sl_api) {
        RecordReader reader(module, text);
        const auto kind = reader.take();
        if (kind == "function") {
            auto function = reader.function();
            const auto name = function.name.text;
            if (!exports.contains(name) || !arities.contains(name) || arities.at(name) != function.parameters.size()
                || function.modifiers.is_static || function.modifiers.is_abstract || function.modifiers.is_final
                || function.modifiers.access != Access::Public)
                reader.error("function signature does not match bytecode");
            function.exported = true;
            if (!module.functions.emplace(name, std::move(function)).second) reader.error("duplicate function");
            continue;
        }
        const auto name = reader.take();
        if (kind == "template") {
            Class type{};
            type.name = api_token(name);
            type.module = module.name;
            type.exported = reader.flag();
            std::set<std::string> parameters;
            while (reader.more()) {
                auto parameter = reader.take();
                if (!bytecode::identifier(parameter) || !parameters.insert(parameter).second) reader.error("invalid template parameter");
                type.type_parameters.push_back(api_token(std::move(parameter)));
            }
            if (!bytecode::identifier(name) || type.type_parameters.empty() || type.type_parameters.size() > Parser::nesting_limit
                || !module.classes.emplace(name, std::move(type)).second) reader.error("invalid template");
            continue;
        }
        const auto found = module.classes.find(name);
        if (found == module.classes.end() || !declarations.contains(name)) reader.error("unknown class '" + name + "'");
        auto& type = found->second;
        if (kind == "class") {
            if (type.has_sl_api) reader.error("duplicate class metadata");
            type.has_sl_api = true;
            type.is_final = reader.flag();
            type.is_sealed = reader.flag();
            while (reader.more()) type.permitted.push_back(api_token(reader.take()));
        } else if (kind == "specialization") {
            if (!type.has_sl_api || !type.template_name.empty()) reader.error("duplicate specialization metadata");
            type.template_name = reader.take();
            while (reader.more()) type.type_arguments.push_back(reader.take());
            if (type.type_arguments.empty() || type.type_arguments.size() > Parser::nesting_limit
                || specialization_symbol(type.template_name, type.type_arguments) != name) reader.error("invalid specialization identity");
            if (!module.specializations.emplace(std::pair{type.template_name, type.type_arguments}, name).second)
                reader.error("duplicate specialization");
        } else if (kind == "field") {
            auto field_name = reader.take();
            Field field{{api_token(field_name), internal_type(reader.take())}, std::nullopt, reader.modifiers()};
            const auto* declaration = declarations.at(name);
            const bool exists = field.modifiers.is_static
                ? globals.contains(member_symbol(type, "field", field_name))
                : std::ranges::any_of(declaration->fields, [&](const auto& parsed) { return parsed.field.name == field_name; });
            if (!type.has_sl_api || !exists || reader.more() || !bytecode::identifier(field_name)
                || field.modifiers.is_abstract || !type.fields.emplace(field_name, std::move(field)).second)
                reader.error("invalid field metadata");
        } else if (kind == "method" || kind == "constructor" || kind == "requirement") {
            auto function = reader.function();
            const auto key = signature(function);
            auto& target = kind == "method" ? type.methods : kind == "constructor" ? type.constructors : type.requirements;
            const auto symbol = member_symbol(type, kind == "constructor" ? "ctor" : kind, key);
            const bool virtual_method = kind == "requirement" || (kind == "method" && !function.modifiers.is_static
                && function.modifiers.access != Access::Private);
            const bool declared_method = !virtual_method || std::ranges::any_of(declarations.at(name)->methods,
                [&](const auto& parsed) { return parsed.name == "m_" + key && parsed.function == symbol
                    && parsed.is_abstract == function.modifiers.is_abstract; });
            const bool valid_ctor = kind != "constructor" || (function.name.text == "constructor"
                && !function.modifiers.is_static && !function.modifiers.is_abstract && !function.modifiers.is_final
                && function.result.is_any());
            if (!type.has_sl_api || !declared_method || !valid_ctor || !arities.contains(symbol)
                || arities.at(symbol) != function.parameters.size() + (function.modifiers.is_static ? 0u : 1u)
                || !target.emplace(key, std::move(function)).second) reader.error("method signature does not match bytecode");
        } else {
            reader.error("unknown record kind '" + kind + "'");
        }
    }
    for (auto& [name, type] : module.classes) {
        if (!type.template_name.empty()) {
            const auto origin = module.classes.find(type.template_name);
            if (origin == module.classes.end() || !is_template(origin->second)
                || origin->second.type_parameters.size() != type.type_arguments.size())
                throw std::runtime_error(module.path + ": invalid SL specialization metadata");
            type.type_parameters = origin->second.type_parameters;
        }
    }
    return module;
}

void validate_external_api(const Modules& modules, bool check_signatures) {
    // Metadata may refer to another supplied module or a source dependency.
    const auto valid_type = [&](std::string_view type) {
        std::size_t depth = 0;
        while (type.ends_with("[]")) {
            if (++depth > bytecode::maximum_type_depth) return false;
            type.remove_suffix(2);
        }
        if (depth && (type.empty() || type == "any")) return false;
        const auto* declared = lookup_class(modules, type);
        return type.empty() || type == "any" || type == "int" || type == "fault" || type == "array"
            || (declared && !is_template(*declared));
    };
    for (const auto& [name, module] : modules) {
        if (!module.precompiled) continue;
        auto check_type = [&](std::string_view type) {
            if (!valid_type(type)) throw std::runtime_error(module.path + ": unresolved SL API type '" + std::string(type) + "'");
        };
        auto check_functions = [&](const auto& functions) {
            for (const auto& [key, function] : functions) {
                check_type(function.result.spelling());
                for (const auto& parameter : function.parameters) check_type(parameter.type.spelling());
            }
        };
        if (check_signatures) check_functions(module.functions);
        for (const auto& [key, type] : module.classes) {
            if (is_template(type)) continue;
            if (!type.base.empty()) {
                const auto* base = lookup_class(modules, type.base);
                if (!base || is_template(*base) || base->is_interface) {
                    throw std::runtime_error(module.path + ": invalid external base class '" + type.base + "'");
                }
            }
            for (const auto& interface : type.interfaces) {
                const auto* contract = lookup_class(modules, interface.text);
                if (!contract || !contract->is_interface || is_template(*contract)) {
                    throw std::runtime_error(module.path + ": invalid external interface '" + interface.text + "'");
                }
            }
            if (check_signatures) {
                for (const auto& argument : type.type_arguments) check_type(argument);
                for (const auto& [field, info] : type.fields) check_type(info.declaration.type.spelling());
                check_functions(type.methods);
                check_functions(type.constructors);
                check_functions(type.requirements);
            }
        }
    }
}

} // namespace svm::language
