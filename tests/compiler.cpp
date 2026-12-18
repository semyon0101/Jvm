#include "compiler.hpp"
#include "program.hpp"
#include "source_fixture.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <sstream>

using svm::test::Sources;

TEST_CASE("Source-only demo uses imports, objects, virtual calls, arrays, exceptions and EOF", "[compiler]") {
    std::istringstream input("2 3 -8 5");
    std::ostringstream output;
    CHECK(svm::run_source_file("examples/source/main.sl", input, output) == 0);
    CHECK(output.str() == "42\n10\n20\n");
}

TEST_CASE("Source expressions, recursion and loop control compile to working instructions", "[compiler]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(fn factorial(n: int) -> int {
    if (n <= 1) { return 1; }
    return n * factorial(n - 1);
}
fn main() {
    let cache = array(2);
    cache[0] = factorial(5);
    print(cache[0] + len(cache) * 3);
    print(-9223372036854775808);
    let i = 0;
    while (true) {
        i = i + 1;
        try {
            if (i == 1) { continue; }
            if (i == 3) { break; }
            print(i);
        } catch (code) {
            print(code);
        }
    }
    if (false && 1 / 0 > 0) { print(999); }
    if (true || 1 / 0 > 0) { print(17 % 5); }
    free(cache);
    return 7;
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 7);
    CHECK(output.str() == "126\n-9223372036854775808\n2\n2\n");
}

TEST_CASE("Source imports are transitive and functions need to be exported", "[compiler]") {
    const Sources sources;
    sources.write("leaf.sl", "export fn value() -> int { return 19; }\nfn hidden() { return 0; }\n");
    sources.write("middle.sl", "import leaf;\nexport fn value() { return leaf.value(); }\n");
    const auto entry = sources.write("entry.sl", "import middle;\nfn main() { print(middle.value()); }\n");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "19\n");

    sources.write("entry.sl", "import leaf;\nfn main() { leaf.hidden(); }\n");
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("entry.sl:2:18: module 'leaf' does not export 'hidden'"));
}

TEST_CASE("A local type cannot share its name with an imported module", "[compiler][imports]") {
    const Sources sources;
    sources.write("settings.sl", "export fn read() -> int { return 100; }");
    const std::string type = R"(class settings {
    static field value: int = 5;
    static fn read() -> int { return 8; }
}
)";
    std::string declarations;
    SECTION("import first") { declarations = "import settings;\n" + type; }
    SECTION("class first") { declarations = type + "import settings;\n"; }
    const auto entry = sources.write("entry.sl", declarations +
        "fn main() { print(settings.value); print(settings.read()); }");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("type 'settings' conflicts with imported module"));
    CHECK(output.str().empty());
}

TEST_CASE("A comparison can follow a cast or type test without parentheses", "[compiler][expressions]") {
    const Sources sources;
    sources.write("library.sl", "export class Item {}\nexport class Box<T> {}");
    const auto entry = sources.write("entry.sl", R"(import library;
class Item {}
fn main() {
    let v: any = 1;
    let limit = 2;
    print(v as int < 2);
    print(v as int < limit);
    print(v as int < limit > 0);
    print(new Item() is Item < limit);
    print(new library.Item() is library.Item < limit > 0);
    print(new library.Box<int>() is library.Box<int> < limit);
    print(v as int >= limit);
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n1\n1\n1\n1\n1\n0\n");
}

TEST_CASE("Generic closing brackets can touch assignment and comparison operators", "[compiler][expressions]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Box<T> {}
class Holder { field box: Box<int>=new Box<int>(); }
fn main() {
    let x: Box<int>=new Box<int>();
    let nested: Box<Box<int>>=new Box<Box<int>>();
    print(x is Box<int>==1);
    print(nested is Box<Box<int>>);
    print(new Holder().box is Box<int>);
    print(2>=2);
    print(1>=2);
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n1\n1\n1\n0\n");
}

TEST_CASE("Compiler and runtime report positions in the original source", "[compiler]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", "fn main() {\n    print(missing);\n}\n");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("entry.sl:2:11: unknown local 'missing'"));
    CHECK(output.str().empty());

    sources.write("entry.sl", "fn main() {\n    let x = 1;\n    print(x / 0);\n}\n");
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("entry.sl:3: division by zero"));
}

TEST_CASE("Logical operators check only evaluated any operands", "[compiler][logic]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(fn main() {
    let v: any = array(1);
    try { print(1 && v); } catch (code) { print(code); }
    try { print(0 || v); } catch (code) { print(code); }
    try { print(!v); } catch (code) { print(code); }
    print(0 && v);
    print(1 || v);
    v = 7;
    print(1 && v);
    print(!v);
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "-4\n-4\n-4\n0\n1\n1\n0\n");
}

TEST_CASE("Generic parameters shadow class names in type tests", "[compiler][regression]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class T<U> {}
class Checker<T> { fn test(x: T) -> int { return x is T < 2; } }
class Item {}
fn main() { print(new Checker<Item>().test(new Item())); })");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n");
}

TEST_CASE("Unused generic bodies and field initializers are syntax checked", "[compiler][regression]") {
    const Sources sources;
    std::string source;
    SECTION("body") { source = "class G<T> { fn bad() { let = ; } }"; }
    SECTION("field") { source = "class G<T> { field value: T = ; }"; }
    SECTION("keyword") { source = "class G<T> { fn bad() { let x = return; } }"; }
    const auto entry = sources.write("entry.sl", source + " fn main() { print(1); }");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS(svm::run_source_file(entry, input, output));
    CHECK(output.str().empty());
}

TEST_CASE("Generic factories can instantiate a caller's non-exported class", "[compiler][regression]") {
    const Sources sources;
    sources.write("library.sl", "export class Factory<T> { fn make() -> T { return new T(); } }");
    const auto entry = sources.write("entry.sl", R"(import library;
class Item { fn value() -> int { return 7; } }
fn main() { print(new library.Factory<Item>().make().value()); })");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "7\n");
}

TEST_CASE("Compiler-generated names are reserved in source type references", "[compiler][regression]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", "class Box<T> {} fn main(){new Box<int>(); new _sl_type_0();}");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("reserved"));
}

TEST_CASE("Deep expressions produce a compiler diagnostic", "[compiler][regression]") {
    const Sources sources;
    std::string expression;
    SECTION("left-associative") {
        for (int i = 0; i < 500; ++i) expression += "1+";
        expression += "1";
    }
    SECTION("nested") { expression = std::string(500, '(') + "1" + std::string(500, ')'); }
    const auto entry = sources.write("entry.sl", "fn main(){print(" + expression + ");}");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("nesting limit"));
}

TEST_CASE("Compiler output can be linked and executed independently", "[compiler][regression]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", "fn main() { print(42); }");
    const auto files = svm::compile_source_files(entry, entry.parent_path() / "compiled");
    REQUIRE(files.size() == 1);
    REQUIRE(files.front().filename() == "entry.svm");
    const auto path = files.front().string();
    const char* paths[] = {path.c_str()};
    const auto program = svm::load_program_files(paths);
    for (int i = 0; i < 2; ++i) {
        std::istringstream input;
        std::ostringstream output;
        REQUIRE(svm::run(program, input, output) == 0);
        CHECK(output.str() == "42\n");
    }
}

TEST_CASE("Comments at EOF preserve their source position", "[compiler][regression]") {
    const Sources sources;
    const std::string text = "fn main(){ // comment";
    const auto entry = sources.write("entry.sl", text);
    CHECK_THROWS_WITH(svm::compile_source_file(entry),
                      Catch::Matchers::ContainsSubstring("entry.sl:1:" + std::to_string(text.size() + 1)));
}
