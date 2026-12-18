#include "module.hpp"
#include "program.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <sstream>
#include <string_view>

namespace {

struct Result {
    std::string output;
    svm::HeapStatistics statistics;
};

Result run_with_gc(std::string_view code, std::string_view input = {}) {
    std::istringstream program{std::string(code)};
    std::istringstream in{std::string(input)};
    std::ostringstream out;
    Result result;
    REQUIRE(svm::run(svm::load_program(program), in, out, &result.statistics) == 0);
    result.output = out.str();
    REQUIRE(result.statistics.collections > 0);
    return result;
}

}  // namespace

TEST_CASE("Dead raw SVM locals are collected without explicit cleanup", "[runtime][gc][liveness]") {
    SECTION("no local is ever read") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 1
push 32768
alloc
store 0
push 1
alloc
drop
halt
end
)");
        CHECK(result.output.empty());
        CHECK(result.statistics.reclaimed_blocks == 1);
    }
    SECTION("jump skips the last use") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 1
push 32768
alloc
store 0
jmp 7
load 0
hlen
write
push 1
alloc
drop
halt
end
)");
        CHECK(result.output.empty());
        CHECK(result.statistics.reclaimed_blocks == 1);
    }
    SECTION("a subsequent overwrite kills only the old value") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 1
push 32768
alloc
store 0
push 1
alloc
store 0
load 0
hlen
write
halt
end
)");
        CHECK(result.output == "1\n");
        CHECK(result.statistics.reclaimed_blocks == 1);
    }
    SECTION("an array reachable from another local is preserved") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 2
push 32768
alloc
store 0
load 0
store 1
push 1
alloc
drop
load 1
hlen
write
halt
end
)");
        CHECK(result.output == "32768\n");
        CHECK(result.statistics.reclaimed_blocks == 0);
    }
}

TEST_CASE("Liveness follows conditional and EOF branches", "[runtime][gc][liveness]") {
    SECTION("conditional jump") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 1
push 32768
alloc
store 0
push 1
alloc
drop
read 11
jz 11
load 0
hlen
write
halt
end
)", "1");
        CHECK(result.output == "32768\n");
        CHECK(result.statistics.reclaimed_blocks == 0);
    }
    SECTION("EOF jump is the only future use") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 1
push 32768
alloc
store 0
push 1
alloc
drop
read 9
drop
halt
load 0
hlen
write
halt
end
)");
        CHECK(result.output == "32768\n");
        CHECK(result.statistics.reclaimed_blocks == 0);
    }
    SECTION("backward edge in a loop") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 2
push 32768
alloc
store 0
push 2
store 1
load 0
hlen
write
push 1
alloc
drop
load 1
push 1
sub
store 1
load 1
jz 18
jmp 5
halt
end
)");
        CHECK(result.output == "32768\n32768\n");
        CHECK(result.statistics.reclaimed_blocks == 0);
    }
}

TEST_CASE("A handler can read a local whose normal continuation overwrites it", "[runtime][gc][liveness]") {
    SECTION("allocation faults in the current frame") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 1
push 32768
alloc
store 0
try 9
push -1
alloc
store 0
endtry
halt
drop
load 0
hlen
write
halt
end
)");
        CHECK(result.output == "32768\n");
        CHECK(result.statistics.reclaimed_blocks == 0);
    }
    SECTION("callee throws after collecting") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 1
push 32768
alloc
store 0
try 8
call fail
store 0
endtry
halt
drop
load 0
hlen
write
halt
end
func fail 0 0
push 1
alloc
drop
push 9
throw
end
)");
        CHECK(result.output == "32768\n");
        CHECK(result.statistics.reclaimed_blocks == 0);
    }
    SECTION("nested handler rethrows to the outer handler") {
        const auto result = run_with_gc(R"(svm 1
module app
func main 0 1
push 32768
alloc
store 0
try 12
try 9
call fail
store 0
endtry
jmp 10
throw
endtry
halt
drop
load 0
hlen
write
halt
end
func fail 0 0
push 1
alloc
drop
push 9
throw
end
)");
        CHECK(result.output == "32768\n");
        CHECK(result.statistics.reclaimed_blocks == 0);
    }
    SECTION("virtual callee throws after collecting") {
        const auto result = run_with_gc(R"(svm 1
module app
class Worker
method run work
end
func main 0 1
push 32768
alloc
store 0
try 9
new Worker
invoke Worker.run
store 0
endtry
halt
drop
load 0
hlen
write
halt
end
func work 1 1
push 32768
alloc
drop
push 1
alloc
drop
push 9
throw
end
)");
        CHECK(result.output == "32768\n");
        CHECK(result.statistics.reclaimed_blocks >= 1);
    }
}

TEST_CASE("Suspended recursive frames keep their live values", "[runtime][gc][liveness]") {
    const auto result = run_with_gc(R"(svm 1
module app
func main 0 0
push 5
call recur
write
halt
end
func recur 1 2
load 0
jz 13
push 32768
alloc
store 1
load 0
push 1
sub
call recur
load 1
hlen
add
ret
push 0
ret
end
)");
    CHECK(result.output == "163840\n");
    CHECK(result.statistics.reclaimed_blocks == 0);
}

TEST_CASE("Root filtering keeps stack operands and globals independently of locals", "[runtime][gc][liveness]") {
    const auto result = run_with_gc(R"(svm 1
module app
global keep
func main 0 1
push 1
alloc
push 2
alloc
gstore keep
push 32768
alloc
store 0
push 1
alloc
drop
hlen
write
gload keep
hlen
write
halt
end
)");
    CHECK(result.output == "1\n2\n");
    CHECK(result.statistics.reclaimed_blocks == 1);
}

TEST_CASE("Root maps support the largest valid local index", "[runtime][gc][liveness]") {
    const auto result = run_with_gc(R"(svm 1
module app
func main 0 65536
push 32768
alloc
store 65535
push 1
alloc
drop
load 65535
hlen
write
halt
end
)");
    CHECK(result.output == "32768\n");
    CHECK(result.statistics.reclaimed_blocks == 0);
}

TEST_CASE("Every allocation and call with locals has a root map", "[loader][gc][liveness]") {
    std::istringstream input(R"(svm 1
module app
class Worker
method run work
end
func main 0 1
push 1
alloc
store 0
push 1
allocarray int
drop
new Worker
invoke Worker.run
drop
call finish
drop
load 0
hlen
write
push 1
alloc
drop
halt
end
func work 1 1
push 1
alloc
drop
push 0
ret
end
func finish 0 0
push 0
ret
end
)");
    const auto program = svm::load_program(input);
    const auto& maps = program.functions().at(program.entry()).local_roots;
    REQUIRE(maps.size() == 6);
    CHECK(maps[0].instruction == 1);
    CHECK(maps[0].locals.empty());
    CHECK(maps[1].instruction == 4);
    CHECK(maps[2].instruction == 6);
    CHECK(maps[3].instruction == 7);
    CHECK(maps[4].instruction == 9);
    for (std::size_t i = 1; i <= 4; ++i) {
        CHECK(maps[i].locals == std::vector<std::uint16_t>{0});
    }
    CHECK(maps[5].instruction == 15);
    CHECK(maps[5].locals.empty());
}

TEST_CASE("Linking fails when a required root map exceeds analysis limits", "[loader][gc][liveness]") {
    std::istringstream input("svm 1\nmodule app\nfunc main 0 1\nload 0\nalloc\ndrop\nhalt\nend\n");
    std::vector<svm::bytecode::Module> modules;
    modules.push_back(svm::bytecode::read_module({"app.svm", input}));
    auto& code = modules.front().functions.front().body.code;
    code.resize(1'000'000, {svm::Opcode::Halt, 0, 7});
    CHECK_THROWS_WITH(svm::link_program(std::move(modules)), "local liveness scratch limit exceeded in 'app.main'");
}
