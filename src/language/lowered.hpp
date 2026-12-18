#pragma once

#include "program.hpp"
#include <iosfwd>
#include <map>

namespace svm::language::detail {

// A checked instruction before relocation. Unlike runtime Instruction, this
// representation carries a symbolic operand and has no execution-time scope.
struct UnlinkedInstruction {
    Opcode opcode;
    Word operand;
    std::size_t line;
    std::optional<std::string> symbol = std::nullopt;
};

struct LoweredFunction {
    std::string name;
    std::size_t arity;
    std::size_t local_count;
    std::vector<UnlinkedInstruction> code;
};

struct LoweredModule {
    std::vector<LoweredFunction> functions;
    std::map<std::string, std::size_t> imports;
};

void write_lowered_function(std::ostream& output, const LoweredFunction& function);

} // namespace svm::language::detail
