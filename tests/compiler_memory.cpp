#include "compiler.hpp"
#include "program.hpp"
#include "source_fixture.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <sstream>

using svm::test::Sources;

TEST_CASE("Typed arrays retain their element type through aliases", "[compiler][arrays]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(interface Item { fn value() -> int; }
class Good implements Item { fn value() -> int { return 7; } }
class Wrong {}
fn main() {
    let values: int[] = new int[2];
    let erased: array = values;
    values[0] = 4;
    try { erased[0] = new Wrong(); } catch (code) { print(code); }
    print(values[0] + values[1]);
    let objects: Item[] = new Item[1];
    objects[0] = new Good();
    print(objects[0].value());
    let unknown: any = array(1);
    try { let invalid: int[] = unknown; } catch (code) { print(code); }
    print(unknown is array);
    print(unknown is int[]);
    let restored = erased as int[];
    print(restored[0]);
    let nested: int[][] = new int[][1];
    nested[0] = values;
    print(nested[0][0]);
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "-4\n4\n7\n-4\n1\n0\n4\n4\n");
}

TEST_CASE("Mutable arrays are invariant and incompatible stores fail during compilation", "[compiler][arrays]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Base {}
class Child extends Base {}
fn main() {
    let values: Base[] = new Child[2];
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("expected entry.Base[], got entry.Child[]"));
    sources.write("entry.sl", "class Box {} fn main() { let values = new int[1]; values[0] = new Box(); }");
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("expected int, got entry.Box"));
}

TEST_CASE("A vector written in source can grow and be imported as a class", "[compiler][arrays]") {
    const Sources sources;
    sources.write("vectors.sl", R"(export class IntVector {
    private field data: int[] = new int[1];
    private field used: int = 0;
    fn push(value: int) {
        if (this.used == len(this.data)) {
            let buffer = new int[len(this.data) * 2];
            let i = 0;
            while (i < this.used) {
                buffer[i] = this.data[i];
                i = i + 1;
            }
            free(this.data);
            this.data = buffer;
        }
        this.data[this.used] = value;
        this.used = this.used + 1;
    }
    fn get(index: int) -> int {
        if (index < 0 || index >= this.used) { throw 12; }
        return this.data[index];
    }
    fn size() -> int { return this.used; }
}
)");
    const auto entry = sources.write("entry.sl", R"(import vectors;
fn main() {
    let numbers: vectors.IntVector = new vectors.IntVector();
    numbers.push(11);
    numbers.push(22);
    numbers.push(33);
    print(numbers.size());
    print(numbers.get(0));
    print(numbers.get(2));
    try { numbers.get(3); } catch (code) { print(code); }
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "3\n11\n33\n12\n");
}

TEST_CASE("An imported generic vector preserves element types without native vector operations", "[compiler][arrays]") {
    const auto example = std::filesystem::path("examples/source/vector_demo.sl");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(example, input, output) == 0);
    CHECK(output.str() == "6\n60\n1\n41\n12\n");
}

TEST_CASE("Exported classes and interfaces work across modules without exposing hidden types", "[compiler][arrays]") {
    const Sources sources;
    sources.write("library.sl", R"(export interface Reader { fn read() -> int; }
export class Base {
    static field count: int;
    protected field value: int;
    protected constructor(value: int) { this.value = value; }
    fn read() -> int { return this.value; }
}
class Hidden {}
)");
    const auto entry = sources.write("entry.sl", R"(import library;
class Child extends library.Base implements library.Reader {
    constructor(value: int) { super(value); }
    fn read() -> int { return super.read() + 1; }
}
fn main() {
    library.Base.count = 8;
    let readers = new library.Reader[1];
    readers[0] = new Child(library.Base.count);
    print(readers[0].read());
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "9\n");

    sources.write("entry.sl", "import library;\nfn main() { new library.Hidden(); }\n");
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("unknown or unexported type 'library.Hidden'"));
}

TEST_CASE("Generic vectors enforce their element type at source level", "[compiler][arrays]") {
    const Sources sources;
    sources.write("vector.sl", R"(export class Vector<T> {
    field data: T[] = new T[1];
    fn push(value: T) { this.data[0] = value; }
}
)");
    const auto entry = sources.write("entry.sl", R"(import vector;
class Box {}
fn main() {
    let v = new vector.Vector<int>();
    v.push(new Box());
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("no matching overload for 'push'"));
}

TEST_CASE("Failed constructors leave only reachable objects alive", "[compiler][review]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Buffer {
    static field escaped: Buffer;
    field data: int[] = new int[2048];
    field self: any;
    constructor(keep: int) {
        this.self = this;
        this.data[0] = 77;
        if (keep) { Buffer.escaped = this; }
        throw 17;
    }
}
fn main() {
    try { new Buffer(1); } catch (code) { }
    let remaining = 200;
    while (remaining > 0) {
        try { new Buffer(0); } catch (code) { }
        remaining = remaining - 1;
    }
    print(Buffer.escaped.data[0]);
}
)");
    std::istringstream input;
    std::ostringstream output;
    svm::HeapStatistics statistics;
    REQUIRE(svm::run_source_file(entry, input, output, &statistics) == 0);
    CHECK(output.str() == "77\n");
    CHECK(statistics.collections > 0);
    CHECK(statistics.reclaimed_blocks > 200);
}

TEST_CASE("Leaving a scope releases its roots and preserves outer locals", "[compiler][gc]") {
    const Sources sources;
    std::string body;
    SECTION("normal exit") { body = "{ let tmp: any = array(32768); }"; }
    SECTION("break") { body = "while (1) { let tmp = array(32768); break; }"; }
    SECTION("continue") {
        body = "let i = 1; while (i) { i = 0; let tmp = array(32768); continue; }";
    }
    SECTION("exception") { body = "try { { let tmp = array(32768); throw 7; } } catch (e) {}"; }
    SECTION("catch exit") { body = "try { throw 7; } catch (e) { let tmp = array(32768); }"; }
    const auto entry = sources.write("entry.sl", "fn main() { let keep = array(2); " + body +
        " array(1); print(len(keep)); }");
    std::istringstream input;
    std::ostringstream output;
    svm::HeapStatistics statistics;
    REQUIRE(svm::run_source_file(entry, input, output, &statistics) == 0);
    CHECK(output.str() == "2\n");
    CHECK(statistics.reclaimed_blocks == 1);
}

TEST_CASE("Nested scopes preserve shadowed locals across exception and continue", "[compiler][gc][regression]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(fn main() {
    let keep = new int[1];
    keep[0] = 77;
    let i = 0;
    while (i < 20) {
        i = i + 1;
        try {
            let keep = array(32768);
            try {
                let inner = array(32768);
                throw 1;
            } catch (error) {
                let buffer = array(32768);
                if (i % 2) { continue; }
                throw 2;
            }
        } catch (error) {
            let buffer = array(32768);
        }
    }
    array(1);
    print(keep[0]);
})");
    std::istringstream input;
    std::ostringstream output;
    svm::HeapStatistics statistics;
    REQUIRE(svm::run_source_file(entry, input, output, &statistics) == 0);
    CHECK(output.str() == "77\n");
    CHECK(statistics.reclaimed_blocks == 70);
}

TEST_CASE("Typed catches select the first compatible handler across calls", "[compiler][exceptions]") {
    const Sources sources;
    sources.write("errors.sl", R"(export interface Problem { fn code() -> int; }
export class Base implements Problem { fn code() -> int { return 11; } }
export class Detail extends Base { fn code() -> int { return 22; } }
export fn fail() { throw new Detail(); })");
    const auto entry = sources.write("entry.sl", R"(import errors;
class Other {}
fn main() {
    try { errors.fail(); }
    catch (e: Other) { print(99); }
    catch (e: errors.Problem) { print(e.code()); }
    catch (e: any) { print(98); }
    try { print(1 / 0); }
    catch (e: errors.Base) { print(97); }
    catch (code) { print(code); }
    try { throw new int[1]; }
    catch (e: int[]) { print(len(e)); }
    catch (e: array) { print(96); }
    try { throw array(2); }
    catch (e: int[]) { print(95); }
    catch (e: array) { print(len(e)); }
    try { throw 7; } catch (e: any) { print(e is int); print(e as int); }
    try { throw new Other(); } catch (e: any) { print(e is int); print(e is Other); }
    try { try { throw new Other(); } catch (e) { print(94); } }
    catch (e: Other) { print(33); }
    try {
        try { throw new Other(); }
        catch (e: Other) { throw 44; }
        catch (e: int) { print(93); }
    } catch (e: int) { print(e); }
    try {} catch (e: Other) { print(92); } catch (e: int) { print(91); }
    print(55);
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "22\n-1\n1\n2\n1\n7\n0\n1\n33\n44\n55\n");
}

TEST_CASE("Exception objects survive GC and preserve identity on rethrow", "[compiler][exceptions][gc]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Error { field payload: int[] = new int[1]; }
fn fail(e: Error) { let unused = array(32768); array(1); throw e; }
fn main() {
    let original = new Error(); original.payload[0] = 123;
    let only_outer = new int[1]; only_outer[0] = 456;
    try {
        try { fail(original); } catch (e: int) { print(99); }
    } catch (e: Error) {
        array(32768); array(1);
        print(e == original); print(e.payload[0]); print(only_outer[0]);
        try { throw e; } catch (again: Error) { print(e == again); }
    }
    try { throw new Error(); } catch (e: Error) {
        array(32768); array(1); e.payload[0] = 789; print(e.payload[0]);
    }
})");
    std::istringstream input;
    std::ostringstream output;
    svm::HeapStatistics stats;
    REQUIRE(svm::run_source_file(entry, input, output, &stats) == 0);
    CHECK(output.str() == "1\n123\n456\n1\n789\n");
    CHECK(stats.collections >= 2);
}

TEST_CASE("Allocation faults and freed exception references stay catchable as integers", "[compiler][exceptions]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Error { field payload: int[] = new int[1]; }
class TooLarge { field data: array = array(65537); }
fn main() {
    try { throw new TooLarge(); } catch (e: TooLarge) { print(99); } catch (e: int) { print(e); }
    let error = new Error(); free(error);
    try { throw error; } catch (e: Error) { print(98); } catch (e: int) { print(e); }
    let other = new Error(); free(other.payload);
    try { try { throw other; } catch (e: Error) { print(e.payload[0]); } }
    catch (e: int) { print(e); }
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "-7\n-3\n-3\n");
}

TEST_CASE("Static initialization preserves object failures for subsequent access", "[compiler][exceptions]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Error { field code: int = 17; }
fn fail() -> int { throw new Error(); }
class Bad { static field value: int = fail(); }
fn main() {
    let first: any;
    try { print(Bad.value); } catch (e: Error) { first = e; }
    array(32768); array(1);
    try { print(Bad.value); } catch (e: Error) { print(first == e); print(e.code); }
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n17\n");
}

TEST_CASE("Catch types are validated and uncaught objects have useful diagnostics", "[compiler][exceptions]") {
    const Sources sources;
    const auto reject = [&](std::string_view text, std::string_view message) {
        const auto entry = sources.write("entry.sl", text);
        CHECK_THROWS_WITH(svm::compile_source_file(entry), Catch::Matchers::ContainsSubstring(std::string(message)));
    };
    reject("fn main() { try {} catch (e: Missing) {} }", "unknown or unexported type");
    reject("class Base {} class Child extends Base {} fn main() { try {} catch (e: Base) {} catch (e: Child) {} }",
           "unreachable catch");
    reject("fn main() { try {} catch (e: any) {} catch (e: int) {} }", "unreachable catch");
    reject("fn main() { try {} catch (e: int) {} print(e); }", "unknown local");
    const auto entry = sources.write("entry.sl", R"(class Error {}
fn fail() { throw new Error(); }
fn main() { try { fail(); } catch (e: int) {} })");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
        Catch::Matchers::ContainsSubstring("uncaught exception: entry.Error (reference #")
        && Catch::Matchers::ContainsSubstring("entry.fail") && Catch::Matchers::ContainsSubstring("entry.main"));
}

TEST_CASE("Generic exception filters and handler loop exits compose", "[compiler][exceptions]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Error<T, U> { field value: T; constructor(v: T) { this.value = v; } }
fn main() {
    let i = 0;
    while (i < 3) {
        i = i + 1;
        try { throw new Error<int, array>(i); }
        catch (e: Error<array, int>) { print(99); }
        catch (e: Error<int, array>) {
            print(e.value);
            if (i == 1) { continue; }
            break;
        }
        catch (e: any) { print(98); }
    }
    try { throw 7; } catch (e) { print(e); }
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n2\n7\n");
}
