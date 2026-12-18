#pragma once

#include "program.hpp"

namespace svm::bytecode {

enum class Operand { None, Value, Local, Target, Symbol, MemberName, ArrayElement };

struct InstructionSpec {
    std::string_view name;
    Opcode opcode;
    Operand operand = Operand::None;
};

inline constexpr InstructionSpec instructions[] = {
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
