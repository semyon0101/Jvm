#include "compiler.hpp"
#include "module.hpp"
#include "source_fixture.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <fstream>
#include <sstream>

using svm::test::Sources;

TEST_CASE("Mixed SVM modules cannot bypass SL field and virtual call contracts", "[review][types]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(export class A { field x: int; }
export interface I { fn get() -> int; fn accept(x: int) -> int; }
extern fn native.make() -> I;
extern fn native.corrupt(a: A);
extern fn native.accept(a: A, unused: int) -> int;
fn main() {
    let a = new A(); native.corrupt(a);
    try { let n: int = a.x; print(99); } catch (e: fault) { print(e == Fault.InvalidType); }
    try { let n = native.make().get(); print(99); } catch (e: fault) { print(e == Fault.InvalidType); }
    let bad: any = array(1);
    try { native.make().accept(bad); print(99); } catch (e: fault) { print(e == Fault.InvalidType); }
    try { native.accept(a, free(a)); print(99); } catch (e: fault) { print(e == Fault.InvalidReference); }
})");
    const auto native = sources.write("native.svm", R"(svm 1
module native
class Fake
implements entry.I
method m_3_get get
method m_6_accept_3_696e74 accept_any
end
export make
export corrupt
export accept
func make 0 0
new Fake
ret
end
func get 1 1
push 1
alloc
ret
end
func accept_any 2 2
push 77
ret
end
func corrupt 1 1
load 0
push 1
alloc
putfield entry.A.x
push 0
ret
end
func accept 2 2
push 77
ret
end
)");
    const auto path = native.string();
    const char* external[] = {path.c_str()};
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output, nullptr, external) == 0);
    CHECK(output.str() == "1\n1\n1\n1\n");
}

TEST_CASE("Structured linking validates indexes and symbol relocations", "[review][loader]") {
    std::istringstream text("svm 1\nmodule app\nfunc main 0 1\nload 0\nret\nend\n");
    auto module = svm::bytecode::read_module({"app.svm", text});
    SECTION("negative local index") { module.functions[0].body.code[0].operand = -1; }
    SECTION("invalid arity") { module.functions[0].body.arity = 2; }
    SECTION("reference outside code") { module.functions[0].references.push_back({99, "main"}); }
    SECTION("missing reference") { module.functions[0].body.code[0].opcode = svm::Opcode::Call; }
    SECTION("unknown opcode") { module.functions[0].body.code[0].opcode = static_cast<svm::Opcode>(999); }
    CHECK_THROWS_AS(svm::link_program({module}), std::runtime_error);
}

TEST_CASE("Precompiled modules expose typed classes and methods without source files", "[review][modules]") {
    const Sources sources;
    const auto library = sources.write("library.sl", R"(export class Error { field code: int = 42; fn value() -> int { return this.code; } }
export fn fail() { throw new Error(); }
export class Box<T> { field value: T; constructor(v: T) { this.value = v; } }
export fn box() -> Box<int> { return new Box<int>(7); }
)");
    const auto files = svm::compile_source_files(library, library.parent_path() / "compiled");
    REQUIRE(files.size() == 1);
    REQUIRE(std::filesystem::remove(library));
    const auto path = files[0].string();
    const char* external[] = {path.c_str()};
    const auto app = sources.write("app.sl", R"(import library;
fn main() {
    try { library.fail(); } catch (e: library.Error) { print(e.value()); }
    print(new library.Error().code);
    let b: library.Box<int> = library.box(); print(b.value);
    print(new library.Box<int>(9).value);
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(app, input, output, nullptr, external) == 0);
    CHECK(output.str() == "42\n42\n7\n9\n");
    const auto client_files = svm::compile_source_files(app, app.parent_path() / "client", external);
    REQUIRE(client_files.size() == 1);
    const auto client = client_files[0].string();
    const char* modules[] = {client.c_str(), path.c_str()};
    output.str("");
    REQUIRE(svm::run(svm::load_program_files(modules), input, output) == 0);
    CHECK(output.str() == "42\n42\n7\n9\n");
}

TEST_CASE("Named faults preserve provenance and match the fault type", "[review][exceptions]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(fn main() {
    try { throw -1; } catch (e: fault) { print(99); } catch (e: int) { print(e == Fault.DivisionByZero); }
    try { print(1 / 0); } catch (e: fault) { print(e == Fault.DivisionByZero); print(e is int); print(e is fault); }
    try { throw Fault.Allocation; } catch (e: int) { print(e is fault); print(e == -7); }
    let a = new fault[1]; a[0] = Fault.Input; print(a[0] == Fault.Input);
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "0\n1\n1\n1\n1\n0\n1\n");
}

TEST_CASE("Dead external calls do not create imports and halt terminates control flow", "[review][compiler]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", "class A {} extern fn native.x(); fn stop() -> A { halt(); } fn main() { return; native.x(); }");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str().empty());
    CHECK_THROWS_WITH(svm::compile_source_file(sources.write("entry.sl", "fn main(){free(123);}")),
        Catch::Matchers::ContainsSubstring("free expects a reference"));
}

TEST_CASE("Compilation does not partially overwrite outputs on a destination conflict", "[review][compiler]") {
    const Sources sources;
    sources.write("dep.sl", "export fn f() {} ");
    const auto entry = sources.write("entry.sl", "import dep; fn main(){ dep.f(); }");
    const auto output = entry.parent_path() / "out";
    REQUIRE(std::filesystem::create_directories(output / "dep.svm"));
    { std::ofstream existing(output / "entry.svm"); existing << "original"; }
    CHECK_THROWS_AS(svm::compile_source_files(entry, output), std::runtime_error);
    std::ifstream existing(output / "entry.svm");
    std::string text;
    existing >> text;
    CHECK(text == "original");
}

TEST_CASE("Generic diagnostics use source type names and link errors use source locations", "[review][diagnostics]") {
    const Sources sources;
    auto entry = sources.write("entry.sl", "class Error<T> {} fn main(){throw new Error<int>();}");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
        Catch::Matchers::ContainsSubstring("uncaught exception: entry.Error<int>"));
    entry = sources.write("entry.sl", "extern fn native.f();\nfn main(){native.f();}");
    CHECK_THROWS_WITH(svm::compile_source_file(entry),
        Catch::Matchers::ContainsSubstring("entry.sl:2: unresolved import 'native.f'"));
}

TEST_CASE("Generic specialization identity is independent of discovery order", "[review][generics]") {
    const Sources sources;
    auto entry = sources.write("entry.sl", "class Box<T> {} fn main(){new Box<int>(); new Box<array>();}");
    const auto first = svm::compile_source_file(entry);
    entry = sources.write("entry.sl", "class Box<T> {} fn main(){new Box<array>(); new Box<int>();}");
    const auto second = svm::compile_source_file(entry);
    REQUIRE(first.classes().size() == 2);
    REQUIRE(second.classes().size() == first.classes().size());
    for (std::size_t i = 0; i < first.classes().size(); ++i) {
        CHECK(first.classes()[i].name == second.classes()[i].name);
        CHECK(first.classes()[i].display_name == second.classes()[i].display_name);
    }
}
