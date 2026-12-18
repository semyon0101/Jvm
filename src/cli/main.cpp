#include "cli.hpp"

#include <csignal>
#include <iostream>

int main(int argc, char* argv[]) {
#ifdef SIGPIPE
    std::signal(SIGPIPE, SIG_IGN);
#endif
    return svm::run_cli(argc, argv, std::cin, std::cout, std::cerr);
}
