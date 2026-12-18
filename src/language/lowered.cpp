#include "lowered.hpp"
#include "format.hpp"
#include "fault.hpp"

#include <ostream>

namespace svm::language::detail {

void write_lowered_function(std::ostream& output, const LoweredFunction& function) {
    output << "func " << function.name << ' ' << function.arity << ' ' << function.local_count << '\n';
    std::size_t source_line = 0;
    for (const auto& instruction : function.code) {
        const auto* spec = bytecode::instruction_spec(instruction.opcode);
        if (!spec) throw std::logic_error("cannot emit unknown opcode");
        if (instruction.line != source_line) {
            output << "    .line " << instruction.line << '\n';
            source_line = instruction.line;
        }
        // Keep named faults readable in generated SVM as well as in SL.
        if (instruction.opcode == Opcode::PushFault) {
            output << "    push " << fault_name(instruction.operand) << '\n';
            continue;
        }
        output << "    " << spec->name;
        switch (spec->operand) {
            case bytecode::Operand::None: break;
            case bytecode::Operand::Value:
            case bytecode::Operand::Local:
            case bytecode::Operand::Target:
                output << ' ' << instruction.operand;
                if (instruction.symbol) output << ' ' << *instruction.symbol;
                break;
            case bytecode::Operand::Symbol:
            case bytecode::Operand::MemberName:
            case bytecode::Operand::ArrayElement:
                output << ' ' << instruction.symbol.value();
                break;
        }
        output << '\n';
    }
    output << "end\n\n";
}

} // namespace svm::language::detail
