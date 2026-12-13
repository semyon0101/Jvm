#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace svm {

using Word = std::int64_t;

enum class Opcode {
    Push, Load, Store,
    Add, Sub, Mul, Div, Mod,
    Eq, Ne, Lt, Le, Gt, Ge,
    Jmp, Jz, Read, Write, Halt,
    Call, Invoke, Ret, Alloc, New, GetField, PutField, Free, Hload, Hstore, Hlen, Try, Endtry, Throw,
};

struct Instruction {
    Opcode opcode;
    Word operand;
    std::size_t line;
    std::optional<std::size_t> scope = std::nullopt;
};

struct Function {
    std::string name;
    std::string source;
    std::size_t line;
    std::size_t arity;
    std::size_t local_count;
    std::vector<Instruction> code;
};

struct Field {
    std::string name;
};

struct Method {
    std::string name;
    std::size_t function_index;
};

struct Class {
    std::string name;
    std::vector<Field> fields;
    std::vector<Method> methods;
};

struct FieldRef {
    std::size_t class_index;
    std::size_t field_index;
};

struct MethodRef {
    std::size_t class_index;
    std::size_t function_index;
};

struct ModuleSource {
    std::string_view path;
    std::istream& stream;
};

class Program {
public:
    const std::vector<Function>& functions() const { return functions_; }
    const std::vector<Class>& classes() const { return classes_; }
    const std::vector<FieldRef>& field_refs() const { return field_refs_; }
    const std::vector<MethodRef>& method_refs() const { return method_refs_; }
    std::size_t entry() const { return entry_; }

private:
    friend Program load_program(std::span<const ModuleSource> sources);
    friend Program load_program_files(std::span<const char* const> paths);
    Program(std::vector<Function> functions, std::vector<Class> classes,
            std::vector<FieldRef> field_refs, std::vector<MethodRef> method_refs, std::size_t entry)
        : functions_(std::move(functions)), classes_(std::move(classes)),
          field_refs_(std::move(field_refs)), method_refs_(std::move(method_refs)), entry_(entry) {}

    std::vector<Function> functions_;
    std::vector<Class> classes_;
    std::vector<FieldRef> field_refs_;
    std::vector<MethodRef> method_refs_;
    std::size_t entry_;
};

inline std::optional<Word> parse_word(std::string_view token) {
    Word value{};
    const auto end = token.data() + token.size();
    const auto [next, error] = std::from_chars(token.data(), end, value);
    if (error == std::errc{} && next == end) {
        return value;
    }
    return std::nullopt;
}

inline std::string location(std::string_view source, std::size_t line) {
    std::string prefix(source);
    if (!prefix.empty()) {
        prefix += ':';
    }
    return prefix + std::to_string(line);
}

[[noreturn]] inline void fail(std::string_view source, std::size_t line, std::string_view message) {
    throw std::runtime_error(location(source, line) + ": " + std::string(message));
}

Program load_program(std::istream& source);
Program load_program(std::span<const ModuleSource> sources);
Program load_program_files(std::span<const char* const> paths);
int run(const Program& program, std::istream& input, std::ostream& output);

}  // namespace svm
