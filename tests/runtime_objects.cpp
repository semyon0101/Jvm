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
