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

enum class Operand { None, Value, Local, Target, Symbol, MemberName };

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
};

struct ParsedClass {
    std::string name;
    std::vector<Field> fields;
    std::vector<ParsedMethod> methods;
};

struct Module {
    std::string source;
    std::string name;
    std::size_t name_line = 1;
    std::vector<Declaration> imports;
    std::vector<Declaration> exports;
    std::vector<ParsedFunction> functions;
    std::vector<ParsedClass> classes;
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
        if (reader.tokens.size() != 2 || !qualified(reader.tokens[1])) {
            const auto format = spec->opcode == Opcode::Invoke ? "CLASS.METHOD" : "CLASS.FIELD";
            reader.error("'" + name + "' expects " + format);
        }
        function.references.push_back({function.body.code.size(), reader.tokens[1]});
    } else if (spec->operand == Operand::Symbol) {
        const bool is_class = spec->opcode == Opcode::New;
        if (reader.tokens.size() != 2 || (!identifier(reader.tokens[1])
            && (is_class || !qualified(reader.tokens[1])))) {
            reader.error(is_class ? "'new' expects one local class name"
                                  : "'call' expects one function name");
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
    while (reader.next()) {
        if (reader.tokens[0] == "end") {
            if (reader.tokens.size() != 1) {
                reader.error("'end' expects no operand");
            }
            validate_body(function.body, reader.line);
            return function;
        }
        read_instruction(reader, function);
    }
    fail(module.source, reader.line + 1, "expected 'end' after function '" + function.body.name + "'");
}

ParsedClass read_class(Reader& reader, const Module& module) {
    if (reader.tokens.size() != 2 || !identifier(reader.tokens[1])) {
        reader.error("expected 'class NAME'");
    }
    ParsedClass type{module.name + "." + reader.tokens[1], {}, {}};
    std::set<std::string> fields;
    std::set<std::string> methods;
    while (reader.next()) {
        const auto& directive = reader.tokens[0];
        if (directive == "end") {
            if (reader.tokens.size() != 1) {
                reader.error("'end' expects no operand");
            }
            return type;
        }
        if (directive == "method") {
            if (reader.tokens.size() != 3 || !identifier(reader.tokens[1]) || !identifier(reader.tokens[2])) {
                reader.error("expected 'method NAME FUNCTION'");
            }
            const auto& name = reader.tokens[1];
            if (!methods.insert(name).second) {
                reader.error("duplicate method '" + name + "' in class '" + type.name + "'");
            }
            type.methods.push_back({name, reader.tokens[2], reader.line});
            continue;
        }
        if (directive != "field") {
            reader.error("expected 'field NAME', 'method NAME FUNCTION' or 'end' in class '" + type.name + "'");
        }
        if (reader.tokens.size() != 2 || !identifier(reader.tokens[1])) {
            reader.error("expected 'field NAME'");
        }
        const auto& name = reader.tokens[1];
        if (!fields.insert(name).second) {
            reader.error("duplicate field '" + name + "' in class '" + type.name + "'");
        }
        type.fields.push_back({name});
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
    Module module{std::string(source.path), reader.tokens[1], reader.line, {}, {}, {}, {}};
    std::set<std::string> class_names;
    while (reader.next()) {
        const auto& directive = reader.tokens[0];
        if (directive == "func") {
            module.functions.push_back(read_function(reader, module));
        } else if (directive == "class") {
            const auto line = reader.line;
            auto type = read_class(reader, module);
            if (!class_names.insert(type.name).second) {
                fail(module.source, line, "duplicate class '" + type.name + "'");
            }
            module.classes.push_back(std::move(type));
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

struct LinkedProgram {
    std::vector<Function> functions;
    std::vector<Class> classes;
    std::vector<FieldRef> field_refs;
    std::vector<MethodRef> method_refs;
    std::size_t entry;
};

LinkedProgram link(std::vector<Module> modules) {
    if (modules.empty()) {
        throw std::invalid_argument("expected at least one program file");
    }
    std::set<std::string> module_names;
    std::vector<FunctionIndex> local_indices;
    std::map<std::string, ExportedFunction> exports;
    std::vector<Function> functions;

    std::vector<Class> classes;
    std::vector<FieldRef> field_refs;
    std::vector<MethodRef> method_refs;
    std::map<std::string, ClassIndex> class_indices;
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
        for (auto& parsed : module.classes) {
            Class type{std::move(parsed.name), std::move(parsed.fields), {}};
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
                type.methods.push_back({method.name, target->second});
            }
            ClassIndex members{classes.size(), {}, {}};
            for (std::size_t i = 0; i < type.fields.size(); ++i) {
                members.fields.emplace(type.fields[i].name, MemberIndex{i, std::nullopt});
            }
            for (const auto& method : type.methods) {
                members.methods.emplace(method.name, MemberIndex{method.function_index, std::nullopt});
            }
            class_indices.emplace(type.name, std::move(members));
            classes.push_back(std::move(type));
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

                const auto dot = ref.symbol.find('.');
                const auto class_name = ref.symbol.substr(0, dot);
                const auto type = class_indices.find(module.name + "." + class_name);
                if (type == class_indices.end()) {
                    fail(module.source, instruction.line, "undefined class '" + class_name + "'");
                }
                auto& members = type->second;
                if (instruction.opcode == Opcode::New) {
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

    return {std::move(functions), std::move(classes), std::move(field_refs), std::move(method_refs), entry->second};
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
                   std::move(linked.field_refs), std::move(linked.method_refs), linked.entry);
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
                   std::move(linked.field_refs), std::move(linked.method_refs), linked.entry);
}

}  // namespace svm
