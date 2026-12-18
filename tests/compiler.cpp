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
                      Catch::Matchers::ContainsSubstring("entry.sl:3: uncaught exception: Fault.DivisionByZero (-1): division by zero"));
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

TEST_CASE("External SL functions link to independent SVM files and check their boundary types", "[compiler][extern]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(extern fn native.twice(value: int) -> int;
extern fn native.invalid() -> int;
export fn identity(x: int) -> int { return x; }
fn main() {
    print(native.twice(21));
    let dynamic: any = array(1);
    try { native.twice(dynamic); } catch (code) { print(code); }
    try { native.invalid(); } catch (code) { print(code); }
})");
    const auto native = sources.write("native.svm", R"(svm 1
module native
export twice
export invalid
import entry.identity 1
func twice 1 1
    load 0
    push 2
    mul
    call entry.identity
    ret
end
func invalid 0 0
    push 1
    alloc
    ret
end
)");
    const auto filename = native.string();
    const char* paths[] = {filename.c_str()};
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output, nullptr, paths) == 0);
    CHECK(output.str() == "42\n-4\n-4\n");
    CHECK_THROWS_WITH(svm::compile_source_file(entry), Catch::Matchers::ContainsSubstring("unresolved import"));
    const auto files = svm::compile_source_files(entry, entry.parent_path() / "compiled");
    const auto compiled = files.front().string();
    const char* standalone[] = {compiled.c_str(), filename.c_str()};
    output.str("");
    REQUIRE(svm::run(svm::load_program_files(standalone), input, output) == 0);
    CHECK(output.str() == "42\n-4\n-4\n");
}

TEST_CASE("External declarations reject invalid signatures and allow standalone SL libraries", "[compiler][extern]") {
    const Sources sources;
    const auto library = sources.write("library.sl", "export fn twice(x: int) -> int { return x * 2; }");
    const auto files = svm::compile_source_files(library, library.parent_path() / "compiled");
    REQUIRE(files.size() == 1);
    const auto compiled = files.front().string();
    const char* paths[] = {compiled.c_str()};
    std::string source;
    std::string diagnostic;
    SECTION("valid earlier compilation") {
        const auto entry = sources.write("entry.sl", "extern fn library.twice(x: int) -> int; fn main(){print(library.twice(7));}");
        std::istringstream input;
        std::ostringstream output;
        REQUIRE(svm::run_source_file(entry, input, output, nullptr, paths) == 0);
        CHECK(output.str() == "14\n");
        return;
    }
    SECTION("duplicate external symbol") {
        source = "extern fn library.twice(x: int); extern fn library.twice(y: int); fn main(){}";
        diagnostic = "duplicate external function";
    }
    SECTION("duplicate parameter") {
        source = "extern fn library.twice(x: int, x: int); fn main(){}";
        diagnostic = "duplicate parameter";
    }
    SECTION("wrong call arity") {
        source = "extern fn library.twice(x: int); fn main(){library.twice();}";
        diagnostic = "wrong number of arguments";
    }
    SECTION("wrong link arity") {
        source = "extern fn library.twice(x: int, y: int); fn main(){library.twice(1,2);}";
        diagnostic = "argument count mismatch";
    }
    SECTION("source import conflict") {
        source = "import library; extern fn library.twice(x: int); fn main(){}";
        diagnostic = "conflicts with a source declaration";
    }
    SECTION("inconsistent signatures in source graph") {
        sources.write("other.sl", "extern fn library.twice(x: array); export fn f(){} ");
        source = "import other; extern fn library.twice(x: int); fn main(){}";
        diagnostic = "conflicting external declaration";
    }
    const auto entry = sources.write("entry.sl", source);
    CHECK_THROWS_WITH(svm::compile_source_file(entry, paths), Catch::Matchers::ContainsSubstring(diagnostic));
}

TEST_CASE("Generic type argument tuples preserve order and nested types across modules", "[compiler][generics]") {
    const Sources sources;
    sources.write("library.sl", R"(export class Pair<A, B> {
    field first: A;
    field second: B;
    constructor(a: A, b: B) { this.first = a; this.second = b; }
    fn left() -> A { return this.first; }
    fn right() -> B { return this.second; }
})");
    const auto entry = sources.write("entry.sl", R"(import library;
class Item { fn value() -> int { return 7; } }
class Other { fn value() -> int { return 9; } }
class Factory<A,B> {
    fn make(a:A, b:B) -> library.Pair<A,B> { return new library.Pair<A,B>(a,b); }
}
fn main() {
    let p = new Factory<Item,Other>().make(new Item(), new Other());
    print(p.left().value()); print(p.right().value());
    print(p is library.Pair<Other,Item>);
    print(p is library.Pair<Item,Other>);
    let nested = new library.Pair<library.Pair<Item,Other>,int[]>(p,new int[2]);
    print(nested.left().right().value()); print(len(nested.right()));
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "7\n9\n0\n1\n9\n2\n");
}

TEST_CASE("Multiple generic parameters reject malformed and incompatible types", "[compiler][generics]") {
    const Sources sources;
    std::string source;
    std::string diagnostic;
    SECTION("duplicate parameter") {
        source = "class Pair<A,A> {} fn main(){}";
        diagnostic = "duplicate type parameter";
    }
    SECTION("too few arguments") {
        source = "class Pair<A,B> {} fn main(){new Pair<int>();}";
        diagnostic = "wrong number of type arguments";
    }
    SECTION("too many arguments") {
        source = "class Pair<A,B> {} fn main(){new Pair<int,int,int>();}";
        diagnostic = "wrong number of type arguments";
    }
    SECTION("unknown second argument") {
        source = "class Pair<A,B> {} fn main(){new Pair<int,Missing>();}";
        diagnostic = "unknown or unexported type";
    }
    SECTION("invalid generic signature without instantiation") {
        source = "class Pair<A,B> {} class Holder<T,U> { field missing:Pair<T>; } fn main(){}";
        diagnostic = "wrong number of type arguments";
    }
    SECTION("overloads collide after substitution") {
        source = "class Pair<A,B>{ fn f(x:A){} fn f(x:B){} } fn main(){new Pair<int,int>();}";
        diagnostic = "duplicate signature";
    }
    SECTION("generic parameter cannot be specialized") {
        source = "class Pair<A,B>{ field invalid:A<B>; } fn main(){new Pair<int,int>();}";
        diagnostic = "type parameter does not accept type arguments";
    }
    SECTION("incorrect tuple assignment") {
        source = "class Pair<A,B>{} class Item{} fn main(){let p:Pair<int,Item> = new Pair<Item,int>();}";
        diagnostic = "expected entry.Pair<int, entry.Item>";
    }
    SECTION("recursive type growth") {
        source = "class Pair<A,B>{ field next:Pair<A[],B>; } fn main(){new Pair<int,int>();}";
        diagnostic = "nesting limit";
    }
    const auto entry = sources.write("entry.sl", source);
    CHECK_THROWS_WITH(svm::compile_source_file(entry), Catch::Matchers::ContainsSubstring(diagnostic));
}

TEST_CASE("Terminating statements leave no dead instructions or fallback epilogue", "[compiler][regression]") {
    const Sources sources;
    using enum svm::Opcode;
    const auto check = [&](std::string_view source, const std::vector<svm::Opcode>& expected) {
        CAPTURE(source);
        const auto program = svm::compile_source_file(sources.write("entry.sl", source));
        std::vector<svm::Opcode> actual;
        for (const auto& instruction : program.functions().at(program.entry()).code) {
            actual.push_back(instruction.opcode);
        }
        CHECK(actual == expected);
    };
    check("fn main() -> int { { let x = array(1); return len(x); print(88); } }",
          {Push, Alloc, Store, Load, Hlen, Ret});
    check("fn main() { throw 7; print(88); }", {Push, Throw});
    check("fn main() { if (1) { return 1; } else { throw 2; } print(88); }",
          {Push, Jz, Push, Ret, Push, Throw});
    check("fn main() { try { throw 1; let dead = array(1); } catch (e) { return e; } print(88); }",
          {Try, Push, Throw, Endtry, Store, Load, Ret});
}

TEST_CASE("Unreachable statements still receive semantic checks", "[compiler][regression]") {
    const Sources sources;
    const auto reject = [&](std::string_view source, const char* message) {
        const auto entry = sources.write("entry.sl", source);
        CHECK_THROWS_WITH(svm::compile_source_file(entry), Catch::Matchers::ContainsSubstring(message));
    };
    reject("fn main() { return 0; unknown(); }", "unknown function 'unknown'");
    reject("fn main() { throw 1; let x: int = array(1); }", "expected int, got array");
    reject("fn main() { if (1) { return; } else { throw 1; } break; }", "break outside a loop");
    reject("class C {} fn f() -> C { if (1) { return new C(); } } fn main() {}",
           "needs an explicit return or throw on every path");
}

TEST_CASE("Terminated branches preserve loop exits and exception handlers", "[compiler][regression]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Item {
    constructor() { return; print(88); }
    fn value() -> int { return 42; }
}
fn choose(n: int) -> Item {
    try {
        while (n) {
            if (n == 1) { return new Item(); break; }
            if (n == 2) { break; } else { n = n - 1; continue; }
        }
        throw 7;
    } catch (e) {
        print(e);
        return new Item();
    }
}
fn main() { print(choose(1).value()); print(choose(3).value()); })");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "42\n7\n42\n");
}

TEST_CASE("Directories cannot be opened as entry or imported source modules", "[compiler][regression]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", "import foo; fn main() {}");
    const auto directory = entry.parent_path() / "foo.sl";
    REQUIRE(std::filesystem::create_directory(directory));
    const auto diagnostic = directory.string() + ": cannot open source file";
    CHECK_THROWS_WITH(svm::compile_source_file(directory), diagnostic);
    CHECK_THROWS_WITH(svm::compile_source_file(entry), diagnostic);
}

TEST_CASE("SL fault constants name integers without requiring objects", "[compiler][exceptions]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(fn main() {
    try { print(1 / 0); } catch (e: int) { print(e == Fault.DivisionByZero); }
    try { throw Fault.Allocation; } catch (e: int) { print(e == Fault.Allocation); }
    print(Fault.HeapIndex);
    print(Fault.InvalidReference);
    print(Fault.InvalidType);
    print(Fault.Input);
    print(Fault.Output);
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n1\n-2\n-3\n-4\n-5\n-6\n");
    const auto reject = [&](std::string_view source, std::string_view message) {
        CHECK_THROWS_WITH(svm::compile_source_file(sources.write("entry.sl", source)),
            Catch::Matchers::ContainsSubstring(std::string(message)));
    };
    reject("fn main() { print(Fault.Missing); }", "unknown fault constant 'Fault.Missing'");
    reject("fn main() { Fault.Input = 3; }", "expected a writable local");
    reject("fn main() { let Fault = 3; }", "expected an identifier");
}
