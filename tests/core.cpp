#include "cli.hpp"
#include "program.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <sstream>
#include <string>
#include <string_view>

namespace {

svm::Program load(std::string_view source) {
    std::istringstream text{std::string(source)};
    return svm::load_program(text);
}

void check_cli(const char* path, std::string_view input, int status,
               std::string_view output = {}, std::string_view error = {}) {
    const char* args[] = {"svm", path};
    std::istringstream in{std::string(input)};
    std::ostringstream out;
    std::ostringstream err;
    CHECK(svm::run_cli(2, args, in, out, err) == status);
    CHECK(out.str() == output);
    CHECK(err.str() == error);
}

}  // namespace

TEST_CASE("CLI executes a sum loop from a file", "[cli]") {
    check_cli("examples/sum.svm", "5\n", 0, "15\n");
}

TEST_CASE("CLI takes the loop exit for zero input", "[cli]") {
    check_cli("examples/sum.svm", "0\n", 0, "0\n");
}

TEST_CASE("CLI executes a second program from a file", "[cli]") {
    check_cli("examples/arithmetic.svm", "", 0, "8\n2\n");
}

TEST_CASE("CLI reports invalid integer input with file and line", "[cli]") {
    check_cli("examples/sum.svm", "5x\n", 1, "",
              "examples/sum.svm:5: invalid integer input: '5x'\n");
}

TEST_CASE("CLI follows the EOF branch for empty input", "[cli]") {
    check_cli("examples/sum.svm", "", 0, "0\n");
}

TEST_CASE("VM reads until EOF without a sentinel", "[vm]") {
    const auto program = load(R"(svm 1
module app
func main 0 0
read 3
write
jmp 0
halt
end
)");
    std::istringstream in("7 0 -3");
    std::ostringstream out;
    svm::run(program, in, out);
    CHECK(out.str() == "7\n0\n-3\n");
}

TEST_CASE("CLI reports a missing program", "[cli]") {
    check_cli("examples/missing.svm", "", 1, "",
              "examples/missing.svm: cannot open program\n");
}

TEST_CASE("CLI prints usage when no program is given", "[cli]") {
    const char* args[] = {"svm"};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(svm::run_cli(1, args, in, out, err) == 2);
    CHECK(out.str().empty());
    CHECK(err.str() == "Usage: svm <program.svm> [module.svm ...]\n");
}

TEST_CASE("Program without class declarations has no classes", "[loader]") {
    const auto program = load("svm 1\nmodule demo\nfunc main 0 0\nhalt\nend\n");
    CHECK(program.classes().empty());
}

TEST_CASE("Loader rejects an unsupported format version", "[loader]") {
    CHECK_THROWS_WITH(load("svm 2\nmodule app\nfunc main 0 0\nhalt\nend\n"),
                      "1: unsupported format version: 2");
}

TEST_CASE("Loader rejects an unknown instruction", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\nwat\nend\n"), "4: unknown instruction 'wat'");
}

TEST_CASE("Loader rejects an unexpected operand", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\nhalt 0\nend\n"), "4: 'halt' expects no operand");
}

TEST_CASE("Loader rejects an out-of-range integer", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\npush 9223372036854775808\nend\n"),
                      "4: invalid integer '9223372036854775808'");
}

TEST_CASE("Loader rejects a jump past the last instruction", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\njmp 1\nend\n"), "4: jump target out of range: 1");
}

TEST_CASE("Loader rejects an out-of-range local", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\nstore 0\nhalt\nend\n"), "4: local index out of range: 0");
}

TEST_CASE("Loader rejects a program with no instructions", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\nend\n"), "4: program has no instructions");
}

TEST_CASE("VM reports stack underflow", "[vm]") {
    const auto program = load("svm 1\nmodule app\nfunc main 0 0\npush 1\nsub\nhalt\nend\n");
    std::istringstream in;
    std::ostringstream out;
    CHECK_THROWS_WITH(svm::run(program, in, out), "5: stack underflow");
    CHECK(out.str().empty());
}

TEST_CASE("VM reports division by zero", "[vm]") {
    const auto program = load("svm 1\nmodule app\nfunc main 0 0\npush 1\npush 0\ndiv\nhalt\nend\n");
    std::istringstream in;
    std::ostringstream out;
    CHECK_THROWS_WITH(svm::run(program, in, out), "6: division by zero");
    CHECK(out.str().empty());
}

TEST_CASE("VM initializes locals to zero and reports falling off a function", "[vm]") {
    const auto program = load("svm 1\nmodule app\nfunc main 0 1\nload 0\nwrite\nend\n");
    std::istringstream in;
    std::ostringstream out;
    CHECK_THROWS_WITH(svm::run(program, in, out), "5: execution reached end of function 'app.main' without ret or halt");
    CHECK(out.str() == "0\n");
}

TEST_CASE("VM defines arithmetic at signed 64-bit limits", "[vm]") {
    const auto program = load(R"(svm 1
module app
func main 0 0
push 9223372036854775807
push 1
add
write
push -9223372036854775808
push -1
div
write
push -9223372036854775808
push -1
mod
write
halt
end
)");
    std::istringstream in;
    std::ostringstream out;
    svm::run(program, in, out);
    CHECK(out.str() == "-9223372036854775808\n-9223372036854775808\n0\n");
}

TEST_CASE("VM writes the result of each comparison", "[vm]") {
    const auto program = load(R"(svm 1
module app
func main 0 0
push 7
push 7
eq
write
push 7
push 8
ne
write
push -8
push 7
lt
write
push 8
push 8
le
write
push -8
push 7
gt
write
push 8
push 8
ge
write
halt
end
)");
    std::istringstream in;
    std::ostringstream out;
    svm::run(program, in, out);
    CHECK(out.str() == "1\n1\n1\n1\n0\n1\n");
}
