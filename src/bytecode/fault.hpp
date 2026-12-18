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

}  // namespace svm
