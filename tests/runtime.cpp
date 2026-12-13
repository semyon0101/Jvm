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
)", out), "14: invalid or freed heap reference");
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
)", out), "13: heap index out of range: 1");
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
                      "5: expected a heap reference");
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

TEST_CASE("New creates distinct objects that free releases independently", "[runtime]") {
    std::ostringstream out;
    CHECK(run_source(R"(svm 1
module app
func main 0 2
new Point
store 0
new Point
store 1
load 0
load 1
eq
write
load 0
free
load 1
free
halt
end
class Point
field x
field y
end
)", out) == 0);
    CHECK(out.str() == "0\n");
}

TEST_CASE("Array operations reject objects and a second free fails", "[runtime]") {
    std::ostringstream out;
    CHECK(run_source(R"(svm 1
module app
class Box
field value
end
func main 0 1
new Box
store 0
try 7
load 0
hlen
endtry
halt
write
try 14
load 0
push 0
hload
endtry
halt
write
try 22
load 0
push 0
push 42
hstore
endtry
halt
write
load 0
free
try 30
load 0
free
endtry
halt
write
halt
end
)", out) == 0);
    CHECK(out.str() == "-4\n-4\n-4\n-3\n");
}

TEST_CASE("Fields start at zero and are independent across fields and instances", "[runtime]") {
    std::ostringstream out;
    CHECK(run_source(R"(svm 1
module app
func main 0 2
new Point
store 0
new Point
store 1
load 0
getfield Point.x
write
load 0
push 42
putfield Point.x
load 0
push 17
putfield Point.y
load 1
push 8
putfield Point.x
load 0
getfield Point.x
write
load 0
getfield Point.y
write
load 1
getfield Point.x
write
load 1
getfield Point.y
write
load 0
free
load 1
free
halt
end
class Point
field x
field y
end
)", out) == 0);
    CHECK(out.str() == "0\n42\n17\n8\n0\n");
}

TEST_CASE("Fields preserve object references", "[runtime]") {
    std::ostringstream out;
    CHECK(run_source(R"(svm 1
module app
class Item
end
class Box
field item
end
func main 0 2
new Box
store 0
new Item
store 1
load 0
load 1
putfield Box.item
load 0
getfield Box.item
load 1
eq
write
load 0
free
load 1
free
halt
end
)", out) == 0);
    CHECK(out.str() == "1\n");
}

TEST_CASE("Field faults are caught by SVM handlers", "[runtime]") {
    struct Receiver {
        const char* setup;
        const char* expected;
        const char* cleanup = "";
    };
    const Receiver cases[] = {
        {"push 1\nstore 0\n", "-4\n"},
        {"push 1\nalloc\nstore 0\n", "-4\n", "load 0\nfree\n"},
        {"new Other\nstore 0\n", "-4\n", "load 0\nfree\n"},
        {"new Box\nstore 0\nload 0\nfree\n", "-3\n"},
    };
    for (const auto& receiver : cases) {
        for (const std::string operation : {"getfield", "push 7\nputfield"}) {
            CAPTURE(receiver.setup, operation);
            const std::string source = std::string(R"(svm 1
module app
class Box
field value
end
class Other
field value
end
func main 0 1
)") + receiver.setup + R"(load 0
call access
write
)" + receiver.cleanup + R"(halt
end
func access 1 1
)" + (operation == "getfield" ? "try 5\n" : "try 6\n") +
                "load 0\n" + operation + " Box.value\nendtry\nhalt\nret\nend\n";
            std::ostringstream out;
            CHECK(run_source(source.c_str(), out) == 0);
            CHECK(out.str() == receiver.expected);
        }
    }
}

TEST_CASE("Invoke passes the receiver and ordered arguments and preserves the caller stack", "[runtime]") {
    std::ostringstream out;
    CHECK(run_source(R"(svm 1
module app
class Box
field value
method difference subtract
end
func subtract 3 3
load 0
load 1
load 2
sub
putfield Box.value
load 0
getfield Box.value
ret
end
func main 0 2
new Box
store 0
new Box
store 1
push 100
load 1
push 19
push 7
invoke Box.difference
write
write
load 0
getfield Box.value
write
load 1
getfield Box.value
write
load 0
free
load 1
free
halt
end
)", out) == 0);
    CHECK(out.str() == "12\n100\n0\n12\n");
}

TEST_CASE("Nested invokes resolve same-named methods by class", "[runtime]") {
    std::ostringstream out;
    CHECK(run_source(R"(svm 1
module app
class A
method read first
method twice double_read
end
class B
method read second
end
func first 1 1
push 3
ret
end
func second 1 1
push 9
ret
end
func double_read 1 1
load 0
invoke A.read
push 2
mul
ret
end
func main 0 1
new A
store 0
load 0
invoke A.twice
write
load 0
free
new B
store 0
load 0
invoke B.read
write
load 0
free
halt
end
)", out) == 0);
    CHECK(out.str() == "6\n9\n");
}

TEST_CASE("Caller catches invoke receiver faults and exceptions from the method", "[runtime]") {
    struct Case {
        const char* setup;
        const char* expected;
        const char* cleanup = "";
    };
    const Case cases[] = {
        {"push 1\nstore 0\n", "-4\n"},
        {"push 1\nalloc\nstore 0\n", "-4\n", "load 0\nfree\n"},
        {"new Other\nstore 0\n", "-4\n", "load 0\nfree\n"},
        {"new Box\nstore 0\nload 0\nfree\n", "-3\n"},
        {"new Box\nstore 0\n", "42\n", "load 0\nfree\n"},
    };
    for (const auto& test : cases) {
        CAPTURE(test.setup);
        const std::string source = std::string(R"(svm 1
module app
class Box
method fail raise
end
class Other
method fail raise
end
func raise 2 2
load 1
throw
end
func main 0 1
)") + test.setup + R"(load 0
call check
write
)" + test.cleanup + R"(halt
end
func check 1 1
try 6
load 0
push 42
invoke Box.fail
endtry
halt
ret
end
)";
        std::ostringstream out;
        CHECK(run_source(source.c_str(), out) == 0);
        CHECK(out.str() == test.expected);
    }
}

TEST_CASE("Invoke reports missing operands just like call", "[runtime]") {
    std::ostringstream out;
    CHECK_THROWS_WITH(run_source("svm 1\nmodule app\nclass Box\nmethod set update\nend\n"
                                 "func update 2 2\nload 1\nret\nend\nfunc main 0 0\n"
                                 "push 1\ninvoke Box.set\nhalt\nend\n", out),
                      "12: not enough operands for call to 'app.update'");
}

TEST_CASE("CLI runs two independent counters from objects.svm", "[runtime]") {
    const char* args[] = {"svm", "examples/objects.svm"};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(svm::run_cli(2, args, in, out, err) == 0);
    CHECK(out.str() == "10\n20\n15\n20\n");
    CHECK(err.str().empty());
}

TEST_CASE("A method reads a linked object's current field value", "[runtime]") {
    std::ostringstream out;
    CHECK(run_source(R"(svm 1
module links
class Node
    field value
    field next
    method link node_link
    method nextValue node_next_value
end

func node_link 2 2
    load 0
    load 1
    putfield Node.next
    load 0
    ret
end

func node_next_value 1 1
    load 0
    getfield Node.next
    getfield Node.value
    ret
end

func main 0 2
    new Node
    store 0
    new Node
    store 1
    load 0
    push 7
    putfield Node.value
    load 0
    load 1
    invoke Node.link
    invoke Node.nextValue
    write
    load 1
    push 42
    putfield Node.value
    load 0
    invoke Node.nextValue
    write
    load 0
    free
    load 1
    free
    halt
end
)", out) == 0);
    CHECK(out.str() == "0\n42\n");
}

TEST_CASE("Objects returned by another module keep their defining class", "[runtime]") {
    std::istringstream app(R"(svm 1
module app
import lib.make 0
class Box
field value
method read fetch
end
func fetch 1 1
load 0
getfield Box.value
ret
end
func main 0 1
call lib.make
store 0
try 7
load 0
invoke Box.read
endtry
halt
write
load 0
free
halt
end
)");
    std::istringstream lib(R"(svm 1
module lib
export make
class Box
field value
method read fetch
end
func fetch 1 1
load 0
getfield Box.value
ret
end
func make 0 1
new Box
store 0
load 0
push 42
putfield Box.value
load 0
invoke Box.read
write
load 0
ret
end
)");
    const svm::ModuleSource sources[] = {{"app.svm", app}, {"lib.svm", lib}};
    std::istringstream in;
    std::ostringstream out;
    CHECK(svm::run(svm::load_program(sources), in, out) == 0);
    CHECK(out.str() == "42\n-4\n");
}

TEST_CASE("One virtual call selects the implementation of each receiver", "[runtime][inheritance]") {
    std::ostringstream out;
    CHECK(run_source(R"(svm 1
module app
class Leaf extends Child
end
class Child extends Base
field extra
method unused base_read
method read child_read
end
class Base
field value
method read base_read
method original base_read
end
func base_read 1 1
load 0
getfield Base.value
ret
end
func child_read 1 1
load 0
getfield Child.value
load 0
getfield Child.extra
add
ret
end
func show 1 1
load 0
invoke Base.read
write
push 0
ret
end
func main 0 1
new Base
store 0
load 0
push 3
putfield Base.value
load 0
call show
store 0
new Leaf
store 0
load 0
push 4
putfield Base.value
load 0
push 5
putfield Child.extra
load 0
call show
load 0
invoke Leaf.original
write
halt
end
)", out) == 0);
    CHECK(out.str() == "3\n9\n4\n");
}
