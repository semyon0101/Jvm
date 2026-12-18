#pragma once

#include "program.hpp"

namespace svm {

enum class FaultCode : Word {
    DivisionByZero = -1,
    HeapIndex = -2,
    InvalidReference = -3,
    InvalidType = -4,
    Input = -5,
    Output = -6,
    Allocation = -7,
};

struct NamedFault {
    std::string_view name;
    FaultCode code;
};

inline constexpr NamedFault named_faults[] = {
    {"Fault.DivisionByZero", FaultCode::DivisionByZero},
    {"Fault.HeapIndex", FaultCode::HeapIndex},
    {"Fault.InvalidReference", FaultCode::InvalidReference},
    {"Fault.InvalidType", FaultCode::InvalidType},
    {"Fault.Input", FaultCode::Input},
    {"Fault.Output", FaultCode::Output},
    {"Fault.Allocation", FaultCode::Allocation},
};

inline std::optional<Word> parse_fault_constant(std::string_view name) {
    for (const auto& fault : named_faults) {
        if (fault.name == name) {
            return static_cast<Word>(fault.code);
        }
    }
    return std::nullopt;
}

inline std::string_view fault_name(Word code) {
    for (const auto& fault : named_faults) {
        if (static_cast<Word>(fault.code) == code) {
            return fault.name;
        }
    }
    return {};
}

}  // namespace svm
