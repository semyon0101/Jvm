#pragma once

#include "fault.hpp"
#include <variant>

namespace svm::runtime {

struct Reference {
    std::uint64_t id;
    bool operator==(const Reference&) const = default;
};

using Value = std::variant<Word, Reference, FaultCode>;

inline bool is_integer(Value value) {
    return std::holds_alternative<Word>(value) || std::holds_alternative<FaultCode>(value);
}

struct Fault {
    FaultCode code;
    std::string message;
};

}  // namespace svm::runtime
