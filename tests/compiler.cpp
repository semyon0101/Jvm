#include "compiler.hpp"
#include "program.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <fstream>
#include <sstream>

namespace {

class Sources {
public:
    Sources()
        : root_(std::filesystem::temp_directory_path() /
                ("svmc-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        REQUIRE(std::filesystem::create_directory(root_));
    }

    ~Sources() {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
    }

    std::filesystem::path write(std::string_view name, std::string_view source) const {
        auto path = root_ / name;
        std::ofstream file(path);
        REQUIRE(file << source << std::flush);
        return path;
    }

private:
    std::filesystem::path root_;
};

}  // namespace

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

TEST_CASE("Source interfaces, abstract methods and checked casts dispatch to concrete classes", "[compiler][oop]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(interface Reader {
    fn read() -> int;
}
interface Scale {
    fn scale() -> int;
}
abstract class Base implements Reader, Scale {
    abstract fn scale() -> int;
}
class Sensor extends Base {
    fn read() -> int { return 7; }
    fn scale() -> int { return 3; }
}
fn show(reader: Reader) -> int {
    if (reader is Sensor) {
        let sensor = reader as Sensor;
        return sensor.read() + reader.read();
    }
    return 0;
}
fn base_read(reader: Base) -> int { return reader.read(); }
fn scale(item: Scale) -> int { return item.scale(); }
fn main() {
    let sensor = new Sensor();
    print(show(sensor) + base_read(sensor) + scale(sensor));
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "24\n");
}

TEST_CASE("Constructors initialize base and own fields and super bypasses virtual dispatch", "[compiler][oop]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Base {
    protected field value: int = 2;
    constructor(start: int) { this.value = this.value + start; }
    fn read() -> int { return this.value; }
}
final class Child extends Base {
    private field extra: int = 3;
    constructor(start: int) { super(start); }
    fn read() -> int { return super.read() + this.extra; }
}
fn main() { print(new Child(5).read()); }
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "10\n");
}

TEST_CASE("Direct instance calls check the receiver after argument evaluation", "[compiler][oop]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Base {
    fn value() -> int { return 8; }
}
class Box extends Base {
    private fn secret(n: int) -> int { return n + 7; }
    fn probe(other: Box) {
        print(other.secret(0));
        print(super.value());
        try { print(other.secret(free(other))); } catch (e) { print(e); }
        try { print(other.secret(1)); } catch (e) { print(e); }
        free(this);
        try { print(this.secret(0)); } catch (e) { print(e); }
        try { print(super.value()); } catch (e) { print(e); }
        try { print(this.value()); } catch (e) { print(e); }
    }
}
fn main() { new Box().probe(new Box()); })");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "7\n8\n-3\n-3\n-3\n-3\n-3\n");
}

TEST_CASE("An abstract class can defer a protected method's public interface contract", "[compiler][contracts]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(interface Reader { fn read() -> int; }
class Base { protected fn read() -> int { return 1; } }
abstract class Middle extends Base implements Reader {}
class Concrete extends Middle { public fn read() -> int { return 2; } }
fn main() {
    let m: Middle = new Concrete();
    let r: Reader = m;
    print(m.read());
    print(r.read());
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "2\n2\n");
}

TEST_CASE("A deferred interface contract preserves a narrower inherited result", "[compiler][contracts]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Animal {}
class Dog extends Animal {}
interface Factory { fn make() -> Animal; }
class Base { protected fn make() -> Dog { return new Dog(); } }
abstract class Middle extends Base implements Factory {}
class Concrete extends Middle { fn make() -> Dog { return new Dog(); } }
fn main() {
    let m: Middle = new Concrete();
    let dog: Dog = m.make();
    print(dog is Dog);
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n");
}

TEST_CASE("Static members, overloads and covariant overrides share the source language", "[compiler][oop]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Base {
    fn copy() -> Base { return new Base(); }
}
class Child extends Base {
    fn copy() -> Child { return new Child(); }
    static field count: int = 2;
    static fn add(x: int) -> int {
        Child.count = Child.count + x;
        return Child.count;
    }
    static fn add(x: int, y: int) -> int { return Child.add(x + y); }
}
fn main() {
    let c: Base = new Child();
    print(c.copy() is Child);
    print(Child.add(3));
    print(Child.add(1, 2));
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n5\n8\n");
}

TEST_CASE("OOP modifiers and incomplete contracts are checked before execution", "[compiler][oop]") {
    const Sources sources;
    std::istringstream input;
    std::ostringstream output;
    const auto reject = [&](std::string_view program, const char* message) {
        const auto entry = sources.write("entry.sl", program);
        CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                          Catch::Matchers::ContainsSubstring(message));
        CHECK(output.str().empty());
    };
    reject("interface I { fn run() -> int; } class C implements I {} fn main() {}",
           "missing compatible implementation of 'I.run'");
    reject("interface I { fn run(); } class A { protected fn run() {} } "
           "abstract class B extends A implements I {} class C extends B {} fn main() {}",
           "missing compatible implementation of 'I.run'");
    reject("interface I { fn run(); } class A { protected final fn run() {} } "
           "abstract class B extends A implements I {} fn main() {}",
           "cannot override final method 'run'");
    reject("interface I { fn run(); } abstract class A extends B implements I {} class B extends A {} fn main() {}",
           "inheritance cycle");
    reject("abstract class A implements Missing {} fn main() {}", "unknown interface 'Missing'");
    reject("abstract class A { abstract fn run(); } fn main() { new A(); }",
           "cannot instantiate abstract type 'A'");
    reject("final class A {} class B extends A {} fn main() {}", "cannot extend 'A'");
    reject("sealed class A permits B {} class B extends A {} class C extends A {} fn main() {}",
           "class is not permitted to extend 'A'");
    reject("class A { final fn f() {} } class B extends A { fn f() {} } fn main() {}",
           "cannot override final method 'f'");
    reject("class A { private field value: int; } fn main() { let a = new A(); print(a.value); }",
           "member of 'A' is not accessible");
    reject("class A { final field value: int = 1; } fn main() { let a = new A(); a.value = 2; }",
           "cannot assign to a final field");
}

TEST_CASE("Checked casts reject unrelated instances and overload resolution uses static types", "[compiler][oop]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(sealed class Base permits Child {}
final class Child extends Base {}
class Unrelated {}
class Rules {
    static fn label(x: Base) -> int { return 1; }
    static fn label(x: Child) -> int { return 2; }
    static fn label(x: any) -> int { return 3; }
}
fn main() {
    let derived = new Child();
    let base: Base = derived;
    let opaque: any = derived;
    print(Rules.label(derived));
    print(Rules.label(base));
    print(Rules.label(opaque));
    print(base instanceof Child);
    try { base as Unrelated; } catch (code) { print(code); }
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "2\n1\n3\n1\n-4\n");
}

TEST_CASE("Fields initialize in declaration order and static initialization runs once", "[compiler][oop]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Counter {
    static field z: int = 2;
    static field a: int = Counter.z + 3;
    field y: int = Counter.a;
    field b: int = this.y + 1;
    constructor(value: int) { this.b = this.b + value; }
    constructor() {}
}
fn main() {
    print(new Counter().b);
    Counter.z = 100;
    print(Counter.a);
    print(new Counter(10).b);
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "6\n5\n16\n");
}

TEST_CASE("Dynamic values are checked at typed writes, calls and returns", "[compiler][contracts]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(interface I { fn run() -> int; }
class Good implements I { fn run() -> int { return 7; } }
class Box { field value: int; }
class BadInit { field value: int = unknown(); }

fn unknown() -> any { return array(1); }
fn wrong_result() -> int { return unknown(); }
fn only_integer(value: int) { print(99); }
fn only_interface(value: I) { print(value.run()); }

fn main() {
    let bad: any = unknown();
    let local: int = 5;
    let box = new Box();
    try { local = bad; print(99); } catch (code) { print(code); }
    print(local);
    try { box.value = bad; print(99); } catch (code) { print(code); }
    print(box.value);
    try { only_integer(bad); } catch (code) { print(code); }
    try { wrong_result(); print(99); } catch (code) { print(code); }
    try { new BadInit(); print(99); } catch (code) { print(code); }
    try { let invalid: array = bad[0]; print(99); } catch (code) { print(code); }
    try { only_interface(bad); } catch (code) { print(code); }
    let valid: any = new Good();
    only_interface(valid);
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "-4\n5\n-4\n0\n-4\n-4\n-4\n-4\n-4\n7\n");
}

TEST_CASE("Covariant contracts do not depend on the order of implemented interfaces", "[compiler][contracts]") {
    const Sources sources;
    for (const std::string order : {"Wide, Narrow", "Narrow, Wide"}) {
        const auto entry = sources.write("entry.sl", R"(class Animal {}
class Dog extends Animal {}
interface Wide { fn make() -> Animal; }
interface Narrow { fn make() -> Dog; }
abstract class AbstractFactory implements )" + order + R"( {}
class Factory extends AbstractFactory { fn make() -> Dog { return new Dog(); } }
fn main() {
    let factory: AbstractFactory = new Factory();
    print(factory.make() is Dog);
}
)");
        std::istringstream input;
        std::ostringstream output;
        CHECK(svm::run_source_file(entry, input, output) == 0);
        CHECK(output.str() == "1\n");
    }
}

TEST_CASE("A constructor may start its body with a super method call", "[compiler][contracts]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Base {
    constructor() { print(1); }
    fn setup() { print(2); }
}
class Child extends Base {
    constructor() { super.setup(); }
}
fn main() { new Child(); }
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n2\n");
}

TEST_CASE("Field initializers cannot capture constructor parameters", "[compiler][contracts]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Box {
    field value: int = argument;
    constructor(argument: int) {}
}
fn main() { print(new Box(7).value); }
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("unknown local 'argument'"));
    CHECK(output.str().empty());
}

TEST_CASE("Dynamic checks preserve imported nominal types and check foreign parameters", "[compiler][contracts]") {
    const Sources sources;
    sources.write("library.sl", R"(class Point {}
export fn make() -> Point { return new Point(); }
export fn accept(value: Point) -> int { return 7; }
)");
    const auto entry = sources.write("entry.sl", R"(import library;
fn main() {
    let point = library.make();
    let wrong: any = array(1);
    try { point = wrong; print(99); } catch (code) { print(code); }
    try { library.accept(wrong); print(99); } catch (code) { print(code); }
    print(library.accept(point));
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "-4\n-4\n7\n");
}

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

TEST_CASE("Foreign callers can use inherited public members of an exported class", "[compiler][review]") {
    const Sources sources;
    sources.write("library.sl", R"(class Hidden {
    static field count: int = 9;
    static fn add(x: int) -> int { return Hidden.count + x; }
    fn compute() -> int { return 7; }
}
export class Base extends Hidden {}
)");
    const auto entry = sources.write("entry.sl", R"(import library;
class Child extends library.Base {
    fn compute() -> int { return super.compute() + 1; }
}
fn main() {
    print(new Child().compute());
    print(library.Base.count);
    library.Base.count = 10;
    print(library.Base.add(2));
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "8\n9\n12\n");

    sources.write("entry.sl", "import library;\nfn main() { new library.Hidden(); }\n");
    CHECK_THROWS_WITH(svm::run_source_file(entry, input, output),
                      Catch::Matchers::ContainsSubstring("unknown or unexported type 'library.Hidden'"));
}

TEST_CASE("Overload resolution considers only accessible methods and constructors", "[compiler][review]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(class Choice {
    private field code: int;
    private constructor(value: int) { this.code = 1; }
    public constructor(value: any) { this.code = 2; }
    private fn pick(value: int) -> int { return 3; }
    public fn pick(value: any) -> int { return 4; }
    fn internal() -> int { return this.pick(10); }
    fn result() -> int { return this.code; }
}
fn main() {
    let choice = new Choice(10);
    print(choice.result());
    print(choice.pick(10));
    print(choice.internal());
}
)");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "2\n4\n3\n");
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
