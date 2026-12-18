#include "cli.hpp"
#include "program.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <sstream>

namespace {

int run_source(const char* source, std::ostream& out) {
    std::istringstream program(source);
    std::istringstream input;
    return svm::run(svm::load_program(program), input, out);
}

}  // namespace

TEST_CASE("Collection traces the saved operand stack of a caller's handler", "[runtime][review]") {
    std::istringstream program(R"(svm 1
module app
func main 0 2
push 1
alloc
store 0
load 0
push 0
push 31
hstore
load 0
try 18
store 0
push 0
store 0
call churn
store 1
push 9
throw
endtry
halt
write
push 0
hload
write
halt
end
func churn 0 2
push 300
store 0
load 0
jz 12
push 2048
alloc
store 1
load 0
push 1
sub
store 0
jmp 2
push 0
ret
end
)");
    std::istringstream input;
    std::ostringstream output;
    svm::HeapStatistics statistics;
    REQUIRE(svm::run(svm::load_program(program), input, output, &statistics) == 0);
    CHECK(output.str() == "9\n31\n");
    CHECK(statistics.collections > 0);
    CHECK(statistics.reclaimed_blocks > 200);
}

TEST_CASE("CLI links two modules with recursive calls, heap and exceptions", "[runtime]") {
    const char* args[] = {"svm", "examples/runtime.svm", "examples/support.svm"};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(svm::run_cli(3, args, in, out, err) == 0);
    CHECK(out.str() == "15\n42\n");
    CHECK(err.str().empty());
}

TEST_CASE("Calls preserve argument order and the caller operand stack", "[runtime]") {
    std::ostringstream out;
    run_source(R"(svm 1
module app
func main 0 0
push 10
push 8
push 3
call difference
add
write
push 0
ret
end
func difference 2 2
load 0
load 1
sub
ret
end
)", out);
    CHECK(out.str() == "15\n");
}

TEST_CASE("Freed heap references fail even after another allocation", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source(R"(svm 1
module app
func main 0 1
push 1
alloc
store 0
load 0
free
push 1
alloc
free
load 0
push 0
hload
halt
end
)", out), "14: uncaught exception: Fault.InvalidReference (-3): invalid or freed heap reference\n  at app.main (14)");
}

TEST_CASE("Heap cells start at zero and accesses are bounds checked", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source(R"(svm 1
module app
func main 0 1
push 1
alloc
store 0
load 0
push 0
hload
write
load 0
push 1
hload
halt
end
)", out), "13: uncaught exception: Fault.HeapIndex (-2): heap index out of range: 1\n  at app.main (13)");
    CHECK(out.str() == "0\n");
}

TEST_CASE("Handlers restore their saved operands and can rethrow to an outer handler", "[runtime]") {
    std::ostringstream out;
    run_source(R"(svm 1
module app
func main 0 0
push 30
try 11
try 8
write
push 12
throw
endtry
jmp 9
throw
endtry
halt
add
write
halt
end
)", out);
    CHECK(out.str() == "30\n42\n");
}

TEST_CASE("Unhandled exceptions report the throw and its callers", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source(R"(svm 1
module app
func main 0 0
call f
halt
end
func f 0 0
push 7
throw
end
)", out), Catch::Matchers::ContainsSubstring("9: uncaught exception: 7")
          && Catch::Matchers::ContainsSubstring("app.main"));
}

TEST_CASE("Linker rejects unresolved imports before running main", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source(R"(svm 1
module app
import missing.f 0
func main 0 0
push 1
write
halt
end
)", out), "3: unresolved import 'missing.f'");
    CHECK(out.str().empty());
}

TEST_CASE("Linker checks import arity and names the source file", "[runtime]") {
    std::istringstream main("svm 1\nmodule app\nimport lib.f 1\nfunc main 0 0\nhalt\nend\n");
    std::istringstream library("svm 1\nmodule lib\nexport f\nfunc f 0 0\nhalt\nend\n");
    const std::array sources{svm::ModuleSource{"entry.svm", main}, svm::ModuleSource{"lib.svm", library}};
    CHECK_THROWS_WITH(svm::load_program(sources), "entry.svm:3: argument count mismatch for import 'lib.f'");
}

TEST_CASE("Linker does not resolve private functions through imports", "[runtime]") {
    std::istringstream main("svm 1\nmodule app\nimport lib.f 0\nfunc main 0 0\nhalt\nend\n");
    std::istringstream library("svm 1\nmodule lib\nfunc f 0 0\nhalt\nend\n");
    const std::array sources{svm::ModuleSource{"entry.svm", main}, svm::ModuleSource{"lib.svm", library}};
    CHECK_THROWS_WITH(svm::load_program(sources), "entry.svm:3: unresolved import 'lib.f'");
}

TEST_CASE("Linker rejects duplicate module names", "[runtime]") {
    std::istringstream main("svm 1\nmodule app\nfunc main 0 0\nhalt\nend\n");
    std::istringstream library("svm 1\nmodule app\n");
    const std::array sources{svm::ModuleSource{"entry.svm", main}, svm::ModuleSource{"lib.svm", library}};
    CHECK_THROWS_WITH(svm::load_program(sources), "lib.svm:2: duplicate module 'app'");
}

TEST_CASE("Linker rejects a call without a matching import", "[runtime]") {
    std::istringstream main("svm 1\nmodule app\nfunc main 0 0\ncall lib.f\nhalt\nend\n");
    std::istringstream library("svm 1\nmodule lib\nexport f\nfunc f 0 0\nhalt\nend\n");
    const std::array sources{svm::ModuleSource{"entry.svm", main}, svm::ModuleSource{"lib.svm", library}};
    CHECK_THROWS_WITH(svm::load_program(sources), "entry.svm:4: undefined function 'lib.f'");
}

TEST_CASE("An opaque heap reference can be passed, returned and stored in another block", "[runtime]") {
    std::ostringstream out;
    run_source(R"(svm 1
module app
func main 0 1
push 1
alloc
store 0
load 0
push 0
push 3
call make
hstore
load 0
push 0
hload
hlen
write
load 0
push 0
hload
free
load 0
free
halt
end
func make 1 1
load 0
alloc
ret
end
)", out);
    CHECK(out.str() == "3\n");
}

TEST_CASE("An integer cannot be used as a heap reference", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source("svm 1\nmodule app\nfunc main 0 0\npush 1\nfree\nhalt\nend\n", out),
                      "5: uncaught exception: Fault.InvalidType (-4): expected a heap reference\n  at app.main (5)");
}

TEST_CASE("Endtry removes the current handler", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source(R"(svm 1
module app
func main 0 0
try 4
endtry
push 8
throw
halt
end
)", out), Catch::Matchers::ContainsSubstring("7: uncaught exception: 8"));
}

TEST_CASE("Calls reject an insufficient number of operands", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source(R"(svm 1
module app
func main 0 0
call f
halt
end
func f 1 1
load 0
ret
end
)", out), "4: not enough operands for call to 'app.f'");
}

TEST_CASE("Leaving a try block by jumping removes its handler", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source(R"(svm 1
module app
func main 0 0
try 7
jmp 4
endtry
halt
push 42
throw
halt
write
halt
end
)", out), Catch::Matchers::ContainsSubstring("uncaught exception: 42"));
    CHECK(out.str().empty());
}

TEST_CASE("Loader rejects a jump into a protected block", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source(R"(svm 1
module app
func main 0 0
jmp 2
try 4
halt
endtry
halt
end
)", out), "4: jump into a protected block");
}

TEST_CASE("Arithmetic and heap faults reach a caller handler", "[runtime]") {
    std::ostringstream out;
    run_source(R"(svm 1
module app
func main 0 0
try 4
call divide
endtry
halt
write
try 11
push 0
alloc
push 0
hload
endtry
write
halt
end
func divide 0 0
push 1
push 0
div
ret
end
)", out);
    CHECK(out.str() == "-1\n-2\n");
}

TEST_CASE("Entry return value becomes the exit status", "[runtime]") {
    std::ostringstream out;
    CHECK(run_source("svm 1\nmodule app\nfunc main 0 0\npush 7\nret\nend\n", out) == 7);
    CHECK(run_source("svm 1\nmodule app\nfunc main 0 0\npush 255\nret\nend\n", out) == 255);
    CHECK_THROWS_WITH(run_source("svm 1\nmodule app\nfunc main 0 0\npush 256\nret\nend\n", out),
                      "5: entry function must return an exit code between 0 and 255");
}

TEST_CASE("Loader rejects a try without its closing endtry", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source("svm 1\nmodule app\nfunc main 0 0\ntry 1\nhalt\nend\n", out),
                      "4: try without a matching endtry");
}

TEST_CASE("EOF exits a protected block and removes the handler", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source(R"(svm 1
module app
func main 0 0
try 6
read 4
endtry
halt
push 42
throw
write
halt
end
)", out), Catch::Matchers::ContainsSubstring("uncaught exception: 42"));
    CHECK(out.str().empty());
}

TEST_CASE("An output stream error is catchable", "[runtime]") {
    std::ostringstream out;
    out.setstate(std::ios::badbit);
    CHECK(run_source(R"(svm 1
module app
func main 0 0
try 5
push 42
write
endtry
halt
push 6
add
ret
end
)", out) == 0);
}

TEST_CASE("Input stream exceptions preserve normal EOF and invalid input handling", "[runtime][regression]") {
    std::istringstream program(R"(svm 1
module app
func main 0 0
try 5
read 3
write
endtry
halt
write
halt
end
)");
    std::istringstream input;
    std::string expected;
    SECTION("empty") { expected = ""; }
    SECTION("last token") { input.str("7"); expected = "7\n"; }
    SECTION("invalid token") { input.str("abc"); expected = "-5\n"; }
    input.exceptions(std::ios::failbit | std::ios::badbit | std::ios::eofbit);
    std::ostringstream output;
    REQUIRE(svm::run(svm::load_program(program), input, output) == 0);
    CHECK(output.str() == expected);
}

TEST_CASE("Foreign typed arrays require exported element types", "[loader][regression]") {
    std::istringstream app(R"(svm 1
module app
func main 0 0
push 1
allocarray lib.Hidden
hlen
write
halt
end
)");
    std::string declaration = "svm 1\nmodule lib\nclass Hidden\nend\n";
    bool exported = false;
    SECTION("hidden") {}
    SECTION("exported") { declaration += "exporttype Hidden\n"; exported = true; }
    std::istringstream library(declaration);
    const std::array sources{svm::ModuleSource{"app", app}, svm::ModuleSource{"lib", library}};
    if (exported) {
        std::istringstream input;
        std::ostringstream output;
        CHECK(svm::run(svm::load_program(sources), input, output) == 0);
        CHECK(output.str() == "1\n");
    } else {
        CHECK_THROWS_WITH(svm::load_program(sources), Catch::Matchers::ContainsSubstring("unexported array element"));
    }
}

TEST_CASE("Output stream exceptions are catchable by SVM", "[runtime][regression]") {
    std::istringstream program(R"(svm 1
module app
func main 0 0
try 5
push 1
write
endtry
halt
push -1
mul
ret
end
)");
    std::istringstream input;
    std::ostream output(nullptr);
    try {
        output.exceptions(std::ios::badbit | std::ios::failbit);
    } catch (const std::ios_base::failure&) {
        // A stream without a buffer starts in an error state.
    }
    CHECK(svm::run(svm::load_program(program), input, output) == 6);
}

TEST_CASE("Overwriting a local releases its former root and Drop removes the operand", "[runtime][regression]") {
    std::istringstream program(R"(svm 1
module app
func main 0 1
push 32768
alloc
store 0
push 0
store 0
push 1
alloc
drop
load 0
write
halt
end
)");
    std::istringstream input;
    std::ostringstream output;
    svm::HeapStatistics statistics;
    CHECK(svm::run(svm::load_program(program), input, output, &statistics) == 0);
    CHECK(output.str() == "0\n");
    CHECK(statistics.reclaimed_blocks == 1);
}

TEST_CASE("Handwritten SVM filters exceptions by resolved type", "[runtime][exceptions]") {
    std::ostringstream out;
    CHECK(run_source(R"(svm 1
module app
class Error
end
class Child extends Error
end
func main 0 0
try 9 Error
try 6 int
new Child
throw
endtry
halt
drop
halt
endtry
is Child
write
halt
end
)", out) == 0);
    CHECK(out.str() == "1\n");
    CHECK_THROWS_WITH(run_source("svm 1\nmodule app\nfunc main 0 0\ntry 3 Missing\nendtry\nhalt\nhalt\nend\n", out),
        Catch::Matchers::ContainsSubstring("undefined exception type 'Missing'"));
    CHECK_THROWS_WITH(run_source("svm 1\nmodule app\nfunc main 0 0\ntry 3 int extra\nendtry\nhalt\nhalt\nend\n", out),
        Catch::Matchers::ContainsSubstring("try expects TARGET [TYPE]"));
    CHECK_THROWS_WITH(run_source("svm 1\nmodule app\nfunc main 0 0\npush 1\nallocarray int\nthrow\nend\n", out),
        Catch::Matchers::ContainsSubstring("uncaught exception: int[] (reference #"));
}

TEST_CASE("Host bad_alloc reaches integer handler without allocating an exception object", "[runtime][exceptions]") {
    struct FailingBuffer : std::streambuf {
        int_type overflow(int_type) override { throw std::bad_alloc{}; }
    } buffer;
    std::ostream output(&buffer);
    output.exceptions(std::ios::badbit);
    std::istringstream input;
    std::istringstream source(R"(svm 1
module app
class Error
end
func main 0 0
try 9 int
try 6 Error
push 1
write
endtry
halt
halt
halt
endtry
push -1
mul
ret
end
)");
    CHECK(svm::run(svm::load_program(source), input, output) == 7);
}
