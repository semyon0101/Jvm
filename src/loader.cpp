#include "program.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

namespace svm {
namespace {

enum class Operand { None, Value, Local, Target, Symbol, MemberName, ArrayElement };

struct InstructionSpec {
    std::string_view name;
    Opcode opcode;
    Operand operand = Operand::None;
};

constexpr InstructionSpec instructions[] = {
    {"push", Opcode::Push, Operand::Value},
    {"load", Opcode::Load, Operand::Local}, {"store", Opcode::Store, Operand::Local},
    {"add", Opcode::Add}, {"sub", Opcode::Sub}, {"mul", Opcode::Mul},
    {"div", Opcode::Div}, {"mod", Opcode::Mod},
    {"eq", Opcode::Eq}, {"ne", Opcode::Ne}, {"lt", Opcode::Lt},
    {"le", Opcode::Le}, {"gt", Opcode::Gt}, {"ge", Opcode::Ge},
    {"jmp", Opcode::Jmp, Operand::Target}, {"jz", Opcode::Jz, Operand::Target},
    {"read", Opcode::Read, Operand::Target}, {"write", Opcode::Write}, {"halt", Opcode::Halt},
    {"call", Opcode::Call, Operand::Symbol}, {"ret", Opcode::Ret},
    {"invoke", Opcode::Invoke, Operand::MemberName},
    {"getfield", Opcode::GetField, Operand::MemberName},
    {"putfield", Opcode::PutField, Operand::MemberName},
    {"new", Opcode::New, Operand::Symbol},
    {"is", Opcode::Is, Operand::Symbol}, {"cast", Opcode::Cast, Operand::Symbol},
    {"checkint", Opcode::CheckInt}, {"checkarray", Opcode::CheckArray},
    {"allocarray", Opcode::AllocTypedArray, Operand::ArrayElement},
    {"checktypedarray", Opcode::CheckTypedArray, Operand::ArrayElement},
    {"isarray", Opcode::IsArray}, {"istypedarray", Opcode::IsTypedArray, Operand::ArrayElement},
    {"gload", Opcode::Gload, Operand::Symbol}, {"gstore", Opcode::Gstore, Operand::Symbol},
    {"alloc", Opcode::Alloc}, {"free", Opcode::Free}, {"hlen", Opcode::Hlen},
    {"hload", Opcode::Hload}, {"hstore", Opcode::Hstore},
    {"try", Opcode::Try, Operand::Target}, {"endtry", Opcode::Endtry}, {"throw", Opcode::Throw},
};

struct Reader {
    const ModuleSource& source;
    std::size_t line = 0;
    std::vector<std::string> tokens;

    [[noreturn]] void error(std::string_view message) const { fail(source.path, line, message); }

    bool next() {
        std::string text;
        tokens.clear();
        while (std::getline(source.stream, text)) {
            ++line;
            if (const auto comment = text.find('#'); comment != std::string::npos) {
                text.erase(comment);
            }
            std::istringstream statement(text);
            for (std::string token; statement >> token;) {
                tokens.push_back(std::move(token));
            }
            if (!tokens.empty()) {
                return true;
            }
        }
        if (source.stream.bad() || !source.stream.eof()) {
            fail(source.path, line + 1, "cannot read program");
        }
        return false;
    }

    void require(std::string_view directive) {
        if (!next()) {
            fail(source.path, line + 1, "expected '" + std::string(directive) + "' directive");
        }
        if (tokens[0] != directive || tokens.size() != 2) {
            error("expected '" + std::string(directive) + "' followed by "
                  + (directive == "module" ? "one name" : "one integer"));
        }
    }

    Word number(std::size_t index) const {
        if (const auto value = parse_word(tokens[index])) {
            return *value;
        }
        error("invalid integer '" + tokens[index] + "'");
    }

    std::size_t count(std::size_t index, std::string_view kind) const {
        constexpr Word limit = 65'536;
        const auto value = number(index);
        if (value < 0 || value > limit) {
            error(std::string(kind) + " must be between 0 and " + std::to_string(limit));
        }
        return static_cast<std::size_t>(value);
    }
};

struct SymbolReference {
    std::size_t instruction;
    std::string symbol;
};

struct ParsedFunction {
    Function body;
    std::vector<SymbolReference> references;
};

struct Declaration {
    std::string name;
    std::size_t line;
    std::size_t arity = 0;
};

struct ParsedMethod {
    std::string name;
    std::string function;
    std::size_t line;
    bool is_abstract;
};

struct ParsedField {
    Field field;
    std::size_t line;
};

struct ParsedClass {
    std::string name;
    std::optional<std::string> base;
    std::size_t line;
    std::vector<ParsedField> fields;
    std::vector<ParsedMethod> methods;
    bool interface_type = false;
    bool abstract_type = false;
    std::vector<Declaration> interfaces;
};

struct Module {
    std::string source;
    std::string name;
    std::size_t name_line = 1;
    std::vector<Declaration> imports;
    std::vector<Declaration> exports;
    std::vector<ParsedFunction> functions;
    std::vector<ParsedClass> classes;
    std::vector<Declaration> globals;
    std::vector<Declaration> exported_types;
    std::vector<Declaration> exported_globals;
};

bool name_start(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

bool identifier(std::string_view text) {
    return !text.empty() && name_start(text.front()) && std::ranges::all_of(text.substr(1), [](char ch) {
        return name_start(ch) || (ch >= '0' && ch <= '9');
    });
}

bool qualified(std::string_view text) {
    const auto dot = text.find('.');
    return dot != std::string_view::npos && identifier(text.substr(0, dot))
        && identifier(text.substr(dot + 1));
}

bool type_name(std::string_view name) {
    return identifier(name) || qualified(name);
}

bool member_name(std::string_view name) {
    const auto dot = name.rfind('.');
    return dot != std::string_view::npos && type_name(name.substr(0, dot)) && identifier(name.substr(dot + 1));
}

bool array_element_name(std::string_view name) {
    while (name.ends_with("[]")) {
        name.remove_suffix(2);
    }
    return type_name(name);
}

std::string qualified_name(const Module& module, const std::string& name) {
    return qualified(name) ? name : module.name + "." + name;
}

void read_instruction(Reader& reader, ParsedFunction& function) {
    const auto& name = reader.tokens[0];
    const auto spec = std::ranges::find(instructions, name, &InstructionSpec::name);
    if (spec == std::end(instructions)) {
        reader.error("unknown instruction '" + name + "'");
    }

    Word operand = 0;
    if (spec->operand == Operand::None) {
        if (reader.tokens.size() != 1) {
            reader.error("'" + name + "' expects no operand");
        }
    } else if (spec->operand == Operand::MemberName) {
        if (reader.tokens.size() != 2 || !member_name(reader.tokens[1])) {
            const auto format = spec->opcode == Opcode::Invoke ? "CLASS.METHOD" : "CLASS.FIELD";
            reader.error("'" + name + "' expects " + format);
        }
        function.references.push_back({function.body.code.size(), reader.tokens[1]});
    } else if (spec->operand == Operand::ArrayElement) {
        if (reader.tokens.size() != 2 || !array_element_name(reader.tokens[1])) {
            reader.error("'" + name + "' expects one array element type");
        }
        function.references.push_back({function.body.code.size(), reader.tokens[1]});
    } else if (spec->operand == Operand::Symbol) {
        const bool type_check = spec->opcode == Opcode::Is || spec->opcode == Opcode::Cast;
        if (reader.tokens.size() != 2 || !type_name(reader.tokens[1])) {
            if (spec->opcode == Opcode::New) {
                reader.error("'new' expects one local class name");
            }
            if (type_check) {
                reader.error("'" + name + "' expects one type name");
            }
            reader.error(spec->opcode == Opcode::Call ? "'call' expects one function name" : "'" + name + "' expects one name");
        }
        function.references.push_back({function.body.code.size(), reader.tokens[1]});
    } else {
        if (reader.tokens.size() != 2) {
            reader.error("'" + name + "' expects one integer operand");
        }
        operand = reader.number(1);
        if (spec->operand == Operand::Local
            && (operand < 0 || std::cmp_greater_equal(operand, function.body.local_count))) {
            reader.error("local index out of range: " + reader.tokens[1]);
        }
    }
    function.body.code.push_back({spec->opcode, operand, reader.line});
}

bool is_branch(Opcode opcode) {
    return opcode == Opcode::Jmp || opcode == Opcode::Jz || opcode == Opcode::Read;
}

void validate_body(Function& function, std::size_t end_line) {
    if (function.code.empty()) {
        fail(function.source, end_line, "program has no instructions");
    }
    std::optional<std::size_t> scope;
    for (std::size_t pc = 0; pc < function.code.size(); ++pc) {
        auto& instruction = function.code[pc];
        instruction.scope = scope;
        if (instruction.opcode == Opcode::Try) {
            scope = pc;
        } else if (instruction.opcode == Opcode::Endtry) {
            if (!scope) {
                fail(function.source, instruction.line, "endtry without a matching try");
            }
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

ParsedFunction read_function(Reader& reader, const Module& module) {
    if (reader.tokens.size() != 4 || !identifier(reader.tokens[1])) {
        reader.error("expected 'func NAME ARGS LOCALS'");
    }
    const auto arity = reader.count(2, "argument count");
    const auto local_count = reader.count(3, "local count");
    if (arity > local_count) {
        reader.error("local count cannot be smaller than argument count");
    }
    ParsedFunction function{
        {module.name + "." + reader.tokens[1], module.source, reader.line, arity, local_count, {}}, {}
    };
    std::optional<std::size_t> source_line;
    while (reader.next()) {
        if (reader.tokens[0] == "end") {
            if (reader.tokens.size() != 1) {
                reader.error("'end' expects no operand");
            }
            validate_body(function.body, reader.line);
            return function;
        }
        if (reader.tokens[0] == ".line") {
            if (reader.tokens.size() != 2) {
                reader.error("expected '.line NUMBER'");
            }
            const auto mapped = reader.number(1);
            if (mapped <= 0 || !std::in_range<std::size_t>(mapped)) {
                reader.error("source line out of range");
            }
            source_line = static_cast<std::size_t>(mapped);
            continue;
        }
        read_instruction(reader, function);
        if (source_line) {
            function.body.code.back().line = *source_line;
        }
    }
    fail(module.source, reader.line + 1, "expected 'end' after function '" + function.body.name + "'");
}

ParsedClass read_class(Reader& reader, const Module& module) {
    const auto& tokens = reader.tokens;
    if ((tokens.size() != 2 && tokens.size() != 4) || !identifier(tokens[1])
        || (tokens.size() == 4 && (tokens[2] != "extends" || !type_name(tokens[3])))) {
        reader.error("expected 'class NAME [extends BASE]'");
    }
    const auto prefix = module.name + ".";
    const bool interface_type = tokens[0] == "interface";
    ParsedClass type{prefix + tokens[1], std::nullopt, reader.line, {}, {}, interface_type, interface_type, {}};
    if (tokens.size() == 4) {
        type.base = qualified_name(module, tokens[3]);
    }
    std::set<std::string> fields;
    std::set<std::string> methods;
    std::set<std::string> interfaces;
    while (reader.next()) {
        const auto& directive = reader.tokens[0];
        if (directive == "end") {
            if (reader.tokens.size() != 1) {
                reader.error("'end' expects no operand");
            }
            return type;
        }
        if (directive == "abstract") {
            if (reader.tokens.size() != 1 || type.abstract_type) {
                reader.error("invalid abstract class declaration");
            }
            type.abstract_type = true;
            continue;
        }
        if (directive == "implements") {
            if (type.interface_type || reader.tokens.size() != 2 || !type_name(reader.tokens[1])) {
                reader.error("expected 'implements INTERFACE' in class");
            }
            const auto name = qualified_name(module, reader.tokens[1]);
            if (!interfaces.insert(name).second) {
                reader.error("duplicate implemented interface '" + name + "'");
            }
            type.interfaces.push_back({name, reader.line});
            continue;
        }
        if (directive == "method") {
            const auto size = reader.tokens.size();
            if ((size != 3 && size != 4) || !identifier(reader.tokens[1]) || !identifier(reader.tokens[2])
                || (size == 4 && reader.tokens[3] != "abstract")) {
                reader.error("expected 'method NAME FUNCTION'");
            }
            const auto& name = reader.tokens[1];
            if (!methods.insert(name).second) {
                reader.error("duplicate method '" + name + "' in class '" + type.name + "'");
            }
            type.methods.push_back({name, reader.tokens[2], reader.line, size == 4 || type.interface_type});
            continue;
        }
        if (directive != "field") {
            reader.error("expected 'field NAME', 'method NAME FUNCTION' or 'end' in class '" + type.name + "'");
        }
        if (type.interface_type) {
            reader.error("interfaces cannot declare instance fields");
        }
        if (reader.tokens.size() != 2 || !identifier(reader.tokens[1])) {
            reader.error("expected 'field NAME'");
        }
        const auto& name = reader.tokens[1];
        if (!fields.insert(name).second) {
            reader.error("duplicate field '" + name + "' in class '" + type.name + "'");
        }
        type.fields.push_back({{name}, reader.line});
    }
    fail(module.source, reader.line + 1, "expected 'end' after class '" + type.name + "'");
}

Module read_module(const ModuleSource& source) {
    Reader reader{source, 0, {}};
    reader.require("svm");
    if (const auto version = reader.number(1); version != 1) {
        reader.error("unsupported format version: " + std::to_string(version));
    }
    reader.require("module");
    if (!identifier(reader.tokens[1])) {
        reader.error("invalid module name '" + reader.tokens[1] + "'");
    }
    Module module{std::string(source.path), reader.tokens[1], reader.line, {}, {}, {}, {}, {}, {}, {}};
    std::set<std::string> class_names;
    while (reader.next()) {
        const auto& directive = reader.tokens[0];
        if (directive == "func") {
            module.functions.push_back(read_function(reader, module));
        } else if (directive == "class" || directive == "interface") {
            const auto line = reader.line;
            auto type = read_class(reader, module);
            if (!class_names.insert(type.name).second) {
                fail(module.source, line, "duplicate class '" + type.name + "'");
            }
            module.classes.push_back(std::move(type));
        } else if (directive == "global") {
            if (reader.tokens.size() != 2 || !identifier(reader.tokens[1])) {
                reader.error("expected 'global NAME'");
            }
            module.globals.push_back({reader.tokens[1], reader.line});
        } else if (directive == "exporttype" || directive == "exportglobal") {
            if (reader.tokens.size() != 2 || !identifier(reader.tokens[1])) {
                reader.error("expected '" + directive + " NAME'");
            }
            auto& exports = directive == "exporttype" ? module.exported_types : module.exported_globals;
            exports.push_back({reader.tokens[1], reader.line});
        } else if (directive == "import") {
            if (reader.tokens.size() != 3 || !qualified(reader.tokens[1])) {
                reader.error("expected 'import MODULE.FUNCTION ARGS'");
            }
            module.imports.push_back({reader.tokens[1], reader.line, reader.count(2, "argument count")});
        } else if (directive == "export") {
            if (reader.tokens.size() != 2 || !identifier(reader.tokens[1])) {
                reader.error("expected 'export FUNCTION'");
            }
            module.exports.push_back({reader.tokens[1], reader.line});
        } else {
            reader.error("unknown module directive '" + directive + "'");
        }
    }
    return module;
}

using FunctionIndex = std::map<std::string, std::size_t>;
struct ExportedFunction {
    std::size_t index;
    std::size_t arity;
};

struct MemberIndex {
    std::size_t target;
    std::optional<std::size_t> reference;
};

struct ClassIndex {
    std::size_t id;
    std::map<std::string, MemberIndex> fields;
    std::map<std::string, MemberIndex> methods;
};

struct ClassDeclaration {
    const Module& module;
    const ParsedClass& parsed;
};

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

struct LinkedProgram {
    std::vector<Function> functions;
    std::vector<Class> classes;
    std::vector<FieldRef> field_refs;
    std::vector<MethodRef> method_refs;
    std::vector<ArrayElement> array_elements;
    std::size_t entry;
    std::size_t global_count;
};

std::size_t link_array_element(const Module& module, const Instruction& instruction, std::string spelling,
                               const std::map<std::string, ClassIndex>& classes, FunctionIndex& indices,
                               std::vector<ArrayElement>& elements) {
    std::size_t dimensions = 0;
    while (spelling.ends_with("[]")) {
        spelling.resize(spelling.size() - 2);
        ++dimensions;
    }

    ArrayElement base{ElementKind::Integer};
    if (spelling == "array") {
        base.kind = ElementKind::Array;
    } else if (spelling != "int") {
        spelling = qualified_name(module, spelling);
        const auto element_class = classes.find(spelling);
        if (element_class == classes.end()) {
            fail(module.source, instruction.line, "undefined array element type '" + spelling + "'");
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
            Class type{parsed.name, std::nullopt, {}, {}, parsed.interface_type, parsed.abstract_type, {}};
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
        for (const auto& symbol : module.imports) {
            const auto exported = exports.find(symbol.name);
            if (exported == exports.end()) {
                fail(module.source, symbol.line, "unresolved import '" + symbol.name + "'");
            }
            if (exported->second.arity != symbol.arity) {
                fail(module.source, symbol.line, "argument count mismatch for import '" + symbol.name + "'");
            }
            if (!imports.emplace(symbol.name, exported->second.index).second) {
                fail(module.source, symbol.line, "duplicate import '" + symbol.name + "'");
            }
        }
        for (const auto& function : module.functions) {
            for (const auto& ref : function.references) {
                auto& instruction = functions[index].code[ref.instruction];
                if (instruction.opcode == Opcode::Call) {
                    const auto& table = qualified(ref.symbol) ? imports : local_indices[module_id];
                    const auto target = table.find(ref.symbol);
                    if (target == table.end()) {
                        fail(module.source, instruction.line, "undefined function '" + ref.symbol + "'");
                    }
                    instruction.operand = static_cast<Word>(target->second);
                    continue;
                }
                if (instruction.opcode == Opcode::Gload || instruction.opcode == Opcode::Gstore) {
                    const auto name = qualified_name(module, ref.symbol);
                    const auto global = globals.find(name);
                    if (global == globals.end()
                        || (!name.starts_with(module.name + ".") && !exported_globals.contains(name))) {
                        fail(module.source, instruction.line, "undefined global '" + ref.symbol + "'");
                    }
                    instruction.operand = static_cast<Word>(global->second);
                    continue;
                }
                if (instruction.opcode == Opcode::AllocTypedArray || instruction.opcode == Opcode::CheckTypedArray
                    || instruction.opcode == Opcode::IsTypedArray) {
                    instruction.operand = static_cast<Word>(link_array_element(module, instruction, ref.symbol,
                                                                             class_indices, array_indices, array_elements));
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
                    fail(module.source, instruction.line, "undefined class '" + class_name + "'");
                }
                auto& members = type->second;
                if (instruction.opcode == Opcode::New || instruction.opcode == Opcode::Is
                    || instruction.opcode == Opcode::Cast) {
                    if (instruction.opcode == Opcode::New && classes[members.id].interface_type) {
                        fail(module.source, instruction.line, "cannot instantiate an interface");
                    }
                    if (instruction.opcode == Opcode::New && classes[members.id].abstract_type) {
                        fail(module.source, instruction.line, "cannot instantiate an abstract class");
                    }
                    instruction.operand = static_cast<Word>(members.id);
                    continue;
                }

                const bool invoke = instruction.opcode == Opcode::Invoke;
                auto& names = invoke ? members.methods : members.fields;
                const auto member = names.find(ref.symbol.substr(dot + 1));
                if (member == names.end()) {
                    const auto kind = invoke ? "method" : "field";
                    fail(module.source, instruction.line, std::string("undefined ") + kind + " '" + ref.symbol + "'");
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

    return {std::move(functions), std::move(classes), std::move(field_refs), std::move(method_refs), std::move(array_elements),
            entry->second, globals.size()};
}

}  // namespace

Program load_program(std::istream& source) {
    const std::array sources{ModuleSource{"", source}};
    return load_program(sources);
}

Program load_program(std::span<const ModuleSource> sources) {
    std::vector<Module> modules;
    modules.reserve(sources.size());
    for (const auto& source : sources) {
        modules.push_back(read_module(source));
    }
    auto linked = link(std::move(modules));
    return Program(std::move(linked.functions), std::move(linked.classes),
                   std::move(linked.field_refs), std::move(linked.method_refs), std::move(linked.array_elements),
                   linked.entry, linked.global_count);
}

Program load_program_files(std::span<const char* const> paths) {
    std::vector<Module> modules;
    modules.reserve(paths.size());
    for (const char* path : paths) {
        std::ifstream stream(path);
        if (!stream) {
            throw std::runtime_error(std::string(path) + ": cannot open program");
        }
        modules.push_back(read_module({path, stream}));
    }
    auto linked = link(std::move(modules));
    return Program(std::move(linked.functions), std::move(linked.classes),
                   std::move(linked.field_refs), std::move(linked.method_refs), std::move(linked.array_elements),
                   linked.entry, linked.global_count);
}

}  // namespace svm
