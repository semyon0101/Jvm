#pragma once

#include "program.hpp"
#include <array>

namespace svm::bytecode {

inline constexpr std::size_t maximum_type_depth = 128;
inline constexpr std::size_t maximum_handler_depth = 1024;

enum class Operand { None, Value, Local, Target, Symbol, MemberName, ArrayElement };

struct InstructionSpec {
    std::string_view name;
    Opcode opcode;
    Operand operand = Operand::None;
    bool safepoint = false;
    bool falls_through = true;
    bool may_throw = true;
};

inline constexpr InstructionSpec instructions[] = {
    {"push", Opcode::Push, Operand::Value}, {"pushfault", Opcode::PushFault, Operand::Value},
    {"load", Opcode::Load, Operand::Local}, {"store", Opcode::Store, Operand::Local},
    {"drop", Opcode::Drop},
    {"add", Opcode::Add}, {"sub", Opcode::Sub}, {"mul", Opcode::Mul},
    {"div", Opcode::Div}, {"mod", Opcode::Mod},
    {"eq", Opcode::Eq}, {"ne", Opcode::Ne}, {"lt", Opcode::Lt},
    {"le", Opcode::Le}, {"gt", Opcode::Gt}, {"ge", Opcode::Ge},
    {"jmp", Opcode::Jmp, Operand::Target, false, false, false}, {"jz", Opcode::Jz, Operand::Target},
    {"read", Opcode::Read, Operand::Target}, {"write", Opcode::Write}, {"halt", Opcode::Halt, Operand::None, false, false, false},
    {"call", Opcode::Call, Operand::Symbol, true}, {"ret", Opcode::Ret, Operand::None, false, false},
    {"invoke", Opcode::Invoke, Operand::MemberName, true},
    {"getfield", Opcode::GetField, Operand::MemberName},
    {"putfield", Opcode::PutField, Operand::MemberName},
    {"new", Opcode::New, Operand::Symbol, true},
    {"is", Opcode::Is, Operand::Symbol}, {"cast", Opcode::Cast, Operand::Symbol},
    {"isint", Opcode::IsInt}, {"isfault", Opcode::IsFault}, {"checkfault", Opcode::CheckFault}, {"checkint", Opcode::CheckInt}, {"checkarray", Opcode::CheckArray},
    {"allocarray", Opcode::AllocTypedArray, Operand::ArrayElement, true},
    {"checktypedarray", Opcode::CheckTypedArray, Operand::ArrayElement},
    {"isarray", Opcode::IsArray}, {"istypedarray", Opcode::IsTypedArray, Operand::ArrayElement},
    {"gload", Opcode::Gload, Operand::Symbol}, {"gstore", Opcode::Gstore, Operand::Symbol},
    {"alloc", Opcode::Alloc, Operand::None, true}, {"free", Opcode::Free}, {"hlen", Opcode::Hlen},
    {"hload", Opcode::Hload}, {"hstore", Opcode::Hstore},
    {"try", Opcode::Try, Operand::Target}, {"endtry", Opcode::Endtry}, {"throw", Opcode::Throw, Operand::None, false, false},
};

inline constexpr auto specs_by_opcode = [] {
    std::array<std::size_t, static_cast<std::size_t>(Opcode::Throw) + 1> result{};
    result.fill(std::size(instructions));
    for (std::size_t i = 0; i < std::size(instructions); ++i) {
        result[static_cast<std::size_t>(instructions[i].opcode)] = i;
    }
    return result;
}();
static_assert([] {
    if (specs_by_opcode.size() != std::size(instructions)) return false;
    for (auto index : specs_by_opcode) if (index >= std::size(instructions)) return false;
    return true;
}(), "every opcode needs exactly one instruction metadata entry");

inline constexpr const InstructionSpec* instruction_spec(Opcode opcode) {
    const auto index = static_cast<std::size_t>(opcode);
    return index < specs_by_opcode.size() ? &instructions[specs_by_opcode[index]] : nullptr;
}

// Escape bytes that cannot appear in a whitespace-delimited path token.
inline std::string encode_source_path(std::string_view path) {
    constexpr std::string_view hex = "0123456789ABCDEF";
    std::string result;
    for (char raw : path) {
        const auto ch = static_cast<unsigned char>(raw);
        if (ch <= 32 || ch >= 127 || ch == '%' || ch == '#') {
            result += '%';
            result += hex[ch >> 4];
            result += hex[ch & 15];
        } else {
            result += static_cast<char>(ch);
        }
    }
    return result;
}

inline std::optional<std::string> decode_source_path(std::string_view token) {
    std::string result;
    for (std::size_t i = 0; i < token.size(); ++i) {
        if (token[i] != '%') {
            result += token[i];
            continue;
        }
        if (token.size() - i < 3) {
            return std::nullopt;
        }
        unsigned int byte{};
        const auto begin = token.data() + i + 1;
        const auto [end, error] = std::from_chars(begin, begin + 2, byte, 16);
        if (error != std::errc{} || end != begin + 2 || byte == 0) {
            return std::nullopt;
        }
        result += static_cast<char>(byte);
        i += 2;
    }
    return result;
}

}  // namespace svm::bytecode
