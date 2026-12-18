#include "module.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

namespace svm::bytecode {

enum class Operand { None, Value, Local, Target, Symbol, MemberName, ArrayElement };

struct InstructionSpec {
    std::string_view name;
    Opcode opcode;
    Operand operand = Operand::None;
};

constexpr InstructionSpec instructions[] = {
    {"push", Opcode::Push, Operand::Value},
    {"load", Opcode::Load, Operand::Local}, {"store", Opcode::Store, Operand::Local},
    {"clearlocal", Opcode::ClearLocal, Operand::Local}, {"drop", Opcode::Drop},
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

}  // namespace svm::bytecode

namespace svm {

using namespace bytecode;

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
    return link_program(std::move(modules));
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
    return link_program(std::move(modules));
}

}  // namespace svm
