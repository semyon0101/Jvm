#include "cli.hpp"
#include "program.hpp"

#include <ostream>

namespace svm {

int run_cli(int argc, const char* const argv[], std::istream& input,
            std::ostream& output, std::ostream& diagnostics) {
    if (argc < 2) {
        diagnostics << "Usage: svm <program.svm> [module.svm ...]\n";
        return 2;
    }

    try {
        const auto paths = std::span(argv + 1, static_cast<std::size_t>(argc - 1));
        return run(load_program_files(paths), input, output);
    } catch (const std::exception& error) {
        diagnostics << error.what() << '\n';
        return 1;
    }
}

}  // namespace svm
