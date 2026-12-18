#pragma once

#include "fault.hpp"
#include <variant>

namespace svm::runtime {

struct Reference {
    std::uint64_t id;
    bool operator==(const Reference&) const = default;
};

using Value = std::variant<Word, Reference>;

struct Fault {
    FaultCode code;
    std::string message;
};

}  // namespace svm::runtime
