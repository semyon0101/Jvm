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
    Push, PushFault, Load, Store, Drop,
    Add, Sub, Mul, Div, Mod,
    Eq, Ne, Lt, Le, Gt, Ge,
    Jmp, Jz, Read, Write, Halt,
    Call, Invoke, Ret, Alloc, New, GetField, PutField, Is, Cast, Gload, Gstore,
    IsInt, IsFault, CheckFault, CheckInt, CheckArray, AllocTypedArray, CheckTypedArray, IsArray, IsTypedArray,
    Free, Hload, Hstore, Hlen, Try, Endtry, Throw,
};

enum class ExceptionKind { Any, Integer, Fault, Object, Array, TypedArray };

struct ExceptionFilter {
    ExceptionKind kind = ExceptionKind::Any;
    std::size_t index = 0;
};

struct Instruction {
    Opcode opcode;
    Word operand;
    std::size_t line;
    std::optional<std::size_t> scope = std::nullopt;
    ExceptionFilter exception_filter = {};
};

struct LocalRootMap {
    std::size_t instruction;
    std::vector<std::uint16_t> locals;
};

struct Function {
    std::string name;
    std::string source;
    std::size_t line;
    std::size_t arity;
    std::size_t local_count;
    std::vector<Instruction> code;
    // Maps are sorted by instruction index. Each call and allocation with locals has a map.
    std::vector<LocalRootMap> local_roots = {};
};

struct Field {
    std::string name;
};

struct Method {
    std::string name;
    std::size_t function_index;
    bool is_abstract;
};

struct Class {
    std::string name;
    std::optional<std::size_t> base;
    std::vector<Field> fields;
    std::vector<Method> methods;
    bool interface_type = false;
    bool abstract_type = false;
    std::vector<std::size_t> interfaces;
    std::string display_name = {};
};

struct FieldRef {
    std::size_t class_index;
    std::size_t field_index;
};

struct MethodRef {
    std::size_t class_index;
    std::size_t slot;
};

enum class ElementKind { Integer, Fault, Object, Array, TypedArray };

struct ArrayElement {
    ElementKind kind;
    std::size_t index = 0;
};

struct ModuleSource {
    std::string_view path;
    std::istream& stream;
};

namespace bytecode { struct Module; }

class Program {
public:
    const std::vector<Function>& functions() const { return functions_; }
    const std::vector<Class>& classes() const { return classes_; }
    const std::vector<FieldRef>& field_refs() const { return field_refs_; }
    const std::vector<MethodRef>& method_refs() const { return method_refs_; }
    const std::vector<ArrayElement>& array_elements() const { return array_elements_; }
    std::size_t entry() const { return entry_; }
    std::size_t global_count() const { return global_count_; }

private:
    friend Program link_program(std::vector<bytecode::Module> modules);
    Program(std::vector<Function> functions, std::vector<Class> classes,
            std::vector<FieldRef> field_refs, std::vector<MethodRef> method_refs,
            std::vector<ArrayElement> array_elements, std::size_t entry, std::size_t global_count)
        : functions_(std::move(functions)), classes_(std::move(classes)),
          field_refs_(std::move(field_refs)), method_refs_(std::move(method_refs)),
          array_elements_(std::move(array_elements)), entry_(entry), global_count_(global_count) {}

    std::vector<Function> functions_;
    std::vector<Class> classes_;
    std::vector<FieldRef> field_refs_;
    std::vector<MethodRef> method_refs_;
    std::vector<ArrayElement> array_elements_;
    std::size_t entry_;
    std::size_t global_count_;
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
struct HeapStatistics {
    std::size_t collections = 0;
    std::size_t reclaimed_blocks = 0;
};

int run(const Program& program, std::istream& input, std::ostream& output,
        HeapStatistics* heap_statistics = nullptr);

}  // namespace svm
