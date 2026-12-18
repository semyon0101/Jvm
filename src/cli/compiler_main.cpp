#include "compiler.hpp"

#include <csignal>
#include <exception>
#include <iostream>
#include <string_view>

int main(int argc, char* argv[]) {
    if (argc != 3 || std::string_view(argv[1]) != "run") {
        std::cerr << "Usage: svmc run <program.sl>\n";
        return 2;
    }
#ifdef SIGPIPE
    std::signal(SIGPIPE, SIG_IGN);
#endif
    try {
        return svm::run_source_file(argv[2], std::cin, std::cout);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
