#include "compiler.hpp"
#include "program.hpp"
#include "source_fixture.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <sstream>

using svm::test::Sources;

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

TEST_CASE("Deferred interface contracts do not replace inherited implementations", "[compiler][regression]") {
    const Sources sources;
    const auto entry = sources.write("entry.sl", R"(interface I { fn run() -> int; }
class A { protected fn run() -> int { return 7; } }
abstract class B extends A implements I {}
class C extends B { fn run() -> int { return super.run() + 1; } }
class X { private fn run() -> int { return 9; } }
abstract class Y extends X implements I {}
class Z extends Y { fn run() -> int { return 10; } }
fn main() { let b: B = new C(); let y: Y = new Z(); print(b.run()); print(y.run()); })");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "8\n10\n");
}

TEST_CASE("Interface diagnostics point to the source of the overriding obligation", "[compiler][regression]") {
    const Sources sources;
    sources.write("library.sl", std::string(15, '\n') + "export interface I { fn run(); }");
    const auto entry = sources.write("entry.sl", R"(import library;
class A { protected final fn run() {} }
abstract class B extends A implements library.I {}
fn main() {})");
    CHECK_THROWS_WITH(svm::compile_source_file(entry), Catch::Matchers::ContainsSubstring("entry.sl:3:16: cannot override final method"));
}

TEST_CASE("An abstract class can defer a covariant public interface override", "[compiler][oop][regression]") {
    const Sources sources;
    const std::string base = R"(class Animal {}
class Dog extends Animal {}
interface I { fn make() -> Dog; }
class Base { public fn make() -> Animal { return new Animal(); } }
abstract class Mid extends Base implements I {}
)";
    const auto entry = sources.write("entry.sl", base + R"(class Child extends Mid {
    public fn make() -> Dog { return new Dog(); }
    fn original() -> Animal { return super.make(); }
}
fn main() {
    let child = new Child();
    let mid: Mid = child;
    let dog: Dog = mid.make();
    print(dog is Dog);
    print(child.original() is Dog);
})");
    std::istringstream input;
    std::ostringstream output;
    REQUIRE(svm::run_source_file(entry, input, output) == 0);
    CHECK(output.str() == "1\n0\n");

    sources.write("entry.sl", base + "class Child extends Mid {} fn main() {}");
    CHECK_THROWS_WITH(svm::compile_source_file(entry),
                      Catch::Matchers::ContainsSubstring("entry.sl:6:7: missing compatible implementation of 'I.make'"));
}

TEST_CASE("Deferred public overrides preserve final, static and result constraints", "[compiler][oop][regression]") {
    const Sources sources;
    const auto reject = [&](const std::string& method, const char* message) {
        const auto entry = sources.write("entry.sl", "class Animal {} class Dog extends Animal {} "
            "interface I { fn make() -> Dog; } class Base { public " + method + " } "
            "abstract class Mid extends Base implements I {} fn main() {}");
        CHECK_THROWS_WITH(svm::compile_source_file(entry), Catch::Matchers::ContainsSubstring(message));
    };
    reject("final fn make() -> Animal { return new Animal(); }", "cannot override final method 'make'");
    reject("static fn make() -> Animal { return new Animal(); }", "incompatible override of 'make'");
    reject("fn make() -> int { return 1; }", "incompatible interface result types for 'make'");
}

TEST_CASE("A base constructor call must be the first top-level statement", "[compiler][oop][regression]") {
    const Sources sources;
    const auto reject = [&](const std::string& body, const std::string& base = "") {
        CAPTURE(body);
        const auto entry = sources.write("entry.sl", "class Base { " + base + " }\n"
            "class Child extends Base { constructor() { " + body + " } } fn main() {}");
        CHECK_THROWS_WITH(svm::compile_source_file(entry),
                          Catch::Matchers::ContainsSubstring("super(...) must be the first statement of a constructor"));
    };
    reject("let x = 1; super();");
    reject("let x = 1; super(x);", "constructor(x: int) {}");
    reject("if (1) { super(); }");
    reject("while (0) { super(); }");
    reject("{ super(); }");
    reject("super(); super();");
    reject("super(super());");
    reject("try {} catch (e) { super(); }");
    reject("let x = super();");

    const auto entry = sources.write("entry.sl", "fn main() { super(); }");
    CHECK_THROWS_WITH(svm::compile_source_file(entry),
                      Catch::Matchers::ContainsSubstring("super(...) is only allowed in a constructor"));
}
