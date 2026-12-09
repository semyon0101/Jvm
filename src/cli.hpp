#pragma once

#include <iosfwd>

namespace svm {

int run_cli(int argc, const char* const argv[], std::istream& input,
            std::ostream& output, std::ostream& diagnostics);

}  // namespace svm
