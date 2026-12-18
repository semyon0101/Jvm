#include "compiler.hpp"

#include <csignal>
#include <exception>
#include <iostream>
#include <string_view>

int main(int argc, char* argv[]) {
    const bool run = argc >= 3 && std::string_view(argv[1]) == "run";
    const bool compile = argc >= 4 && std::string_view(argv[1]) == "compile";
    if (!run && !compile) {
        std::cerr << "Usage: svmc run <program.sl> [module.svm ...]\n"
                     "       svmc compile <program.sl> <output-directory> [module.svm ...]\n";
        return 2;
    }
#ifdef SIGPIPE
    std::signal(SIGPIPE, SIG_IGN);
#endif
    try {
        if (compile) {
            for (const auto& file : svm::compile_source_files(argv[2], argv[3], {argv + 4, static_cast<std::size_t>(argc - 4)})) {
                std::cout << file.string() << '\n';
            }
            return 0;
        }
        return svm::run_source_file(argv[2], std::cin, std::cout, nullptr,
                                    {argv + 3, static_cast<std::size_t>(argc - 3)});
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
