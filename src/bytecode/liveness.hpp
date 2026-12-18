#pragma once

#include "program.hpp"

namespace svm::bytecode {

void analyze_local_liveness(std::span<Function> functions);

}  // namespace svm::bytecode
