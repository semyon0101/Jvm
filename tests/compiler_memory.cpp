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
