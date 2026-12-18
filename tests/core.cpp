#include "cli.hpp"
#include "module.hpp"
#include "program.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <sstream>
#include <string>
#include <string_view>

namespace {

svm::Program load(std::string_view source) {
    std::istringstream text{std::string(source)};
    return svm::load_program(text);
}

void check_cli(const char* path, std::string_view input, int status,
               std::string_view output = {}, std::string_view error = {}) {
    const char* args[] = {"svm", path};
    std::istringstream in{std::string(input)};
    std::ostringstream out;
    std::ostringstream err;
    CHECK(svm::run_cli(2, args, in, out, err) == status);
    CHECK(out.str() == output);
    CHECK(err.str() == error);
}

}  // namespace

TEST_CASE("CLI executes a sum loop from a file", "[cli]") {
    check_cli("examples/sum.svm", "5\n", 0, "15\n");
}

TEST_CASE("CLI takes the loop exit for zero input", "[cli]") {
    check_cli("examples/sum.svm", "0\n", 0, "0\n");
}

TEST_CASE("CLI executes a second program from a file", "[cli]") {
    check_cli("examples/arithmetic.svm", "", 0, "8\n2\n");
}

TEST_CASE("CLI reports invalid integer input with file and line", "[cli]") {
    check_cli("examples/sum.svm", "5x\n", 1, "",
              "examples/sum.svm:5: uncaught exception: Fault.Input (-5): invalid integer input: '5x'\n  at sum.main (examples/sum.svm:5)\n");
}

TEST_CASE("CLI follows the EOF branch for empty input", "[cli]") {
    check_cli("examples/sum.svm", "", 0, "0\n");
}

TEST_CASE("VM reads until EOF without a sentinel", "[vm]") {
    const auto program = load(R"(svm 1
module app
func main 0 0
read 3
write
jmp 0
halt
end
)");
    std::istringstream in("7 0 -3");
    std::ostringstream out;
    svm::run(program, in, out);
    CHECK(out.str() == "7\n0\n-3\n");
}

TEST_CASE("CLI reports a missing program", "[cli]") {
    check_cli("examples/missing.svm", "", 1, "",
              "examples/missing.svm: cannot open program\n");
}

TEST_CASE("CLI prints usage when no program is given", "[cli]") {
    const char* args[] = {"svm"};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(svm::run_cli(1, args, in, out, err) == 2);
    CHECK(out.str().empty());
    CHECK(err.str() == "Usage: svm <program.svm> [module.svm ...]\n");
}

TEST_CASE("Program without class declarations has no classes", "[loader]") {
    const auto program = load("svm 1\nmodule demo\nfunc main 0 0\nhalt\nend\n");
    CHECK(program.classes().empty());
}

TEST_CASE("Loader rejects invalid class hierarchies", "[loader][inheritance]") {
    const std::string header = "svm 1\nmodule app\n";
    const std::string main = "func main 0 0\nhalt\nend\n";
    CHECK_THROWS_WITH(load(header + "class A extends Missing\nend\n" + main),
                      "3: undefined base class 'app.Missing'");
    CHECK_THROWS_WITH(load(header + "class A extends B\nend\nclass B extends A\nend\n" + main),
                      "3: inheritance cycle involving 'app.A'");
    CHECK_THROWS_WITH(load(header + "class A extends A\nend\n" + main),
                      "3: inheritance cycle involving 'app.A'");
    CHECK_THROWS_WITH(load(header + "class A extends B C\nend\n" + main),
                      "3: expected 'class NAME [extends BASE]'");
    CHECK_THROWS_WITH(load(header + "class A\nfield value\nend\nclass B extends A\nfield value\nend\n" + main),
                      "7: field 'value' already exists in a base class");
    CHECK_THROWS_WITH(load(header + "class A\nmethod read a\nend\nclass B extends A\nmethod read b\nend\n"
                          "func a 1 1\nload 0\nret\nend\nfunc b 2 2\nload 0\nret\nend\n" + main),
                      "7: argument count mismatch for override 'app.B.read'");
}

TEST_CASE("Loader rejects an unsupported format version", "[loader]") {
    CHECK_THROWS_WITH(load("svm 2\nmodule app\nfunc main 0 0\nhalt\nend\n"),
                      "1: unsupported format version: 2");
}

TEST_CASE("Loader rejects an unknown instruction", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\nwat\nend\n"), "4: unknown instruction 'wat'");
}

TEST_CASE("Loader rejects an unexpected operand", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\nhalt 0\nend\n"), "4: 'halt' expects no operand");
}

TEST_CASE("Loader rejects an out-of-range integer", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\npush 9223372036854775808\nend\n"),
                      "4: invalid integer '9223372036854775808'");
}

TEST_CASE("Loader rejects a jump past the last instruction", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\njmp 1\nend\n"), "4: jump target out of range: 1");
}

TEST_CASE("Loader rejects an out-of-range local", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\nstore 0\nhalt\nend\n"), "4: local index out of range: 0");
}

TEST_CASE("Loader rejects a program with no instructions", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\nend\n"), "4: program has no instructions");
}

TEST_CASE("VM reports stack underflow", "[vm]") {
    const auto program = load("svm 1\nmodule app\nfunc main 0 0\npush 1\nsub\nhalt\nend\n");
    std::istringstream in;
    std::ostringstream out;
    CHECK_THROWS_WITH(svm::run(program, in, out), "5: stack underflow");
    CHECK(out.str().empty());
}

TEST_CASE("VM reports division by zero", "[vm]") {
    const auto program = load("svm 1\nmodule app\nfunc main 0 0\npush 1\npush 0\ndiv\nhalt\nend\n");
    std::istringstream in;
    std::ostringstream out;
    CHECK_THROWS_WITH(svm::run(program, in, out), "6: uncaught exception: Fault.DivisionByZero (-1): division by zero\n  at app.main (6)");
    CHECK(out.str().empty());
}

TEST_CASE("VM initializes locals to zero and reports falling off a function", "[vm]") {
    const auto program = load("svm 1\nmodule app\nfunc main 0 1\nload 0\nwrite\nend\n");
    std::istringstream in;
    std::ostringstream out;
    CHECK_THROWS_WITH(svm::run(program, in, out), "5: execution reached end of function 'app.main' without ret or halt");
    CHECK(out.str() == "0\n");
}

TEST_CASE("VM defines arithmetic at signed 64-bit limits", "[vm]") {
    const auto program = load(R"(svm 1
module app
func main 0 0
push 9223372036854775807
push 1
add
write
push -9223372036854775808
push -1
div
write
push -9223372036854775808
push -1
mod
write
halt
end
)");
    std::istringstream in;
    std::ostringstream out;
    svm::run(program, in, out);
    CHECK(out.str() == "-9223372036854775808\n-9223372036854775808\n0\n");
}

TEST_CASE("VM writes the result of each comparison", "[vm]") {
    const auto program = load(R"(svm 1
module app
func main 0 0
push 7
push 7
eq
write
push 7
push 8
ne
write
push -8
push 7
lt
write
push 8
push 8
le
write
push -8
push 7
gt
write
push 8
push 8
ge
write
halt
end
)");
    std::istringstream in;
    std::ostringstream out;
    svm::run(program, in, out);
    CHECK(out.str() == "1\n1\n1\n1\n0\n1\n");
}

TEST_CASE("Loader preserves field order in a class", "[loader]") {
    const auto program = load("svm 1\nmodule demo\nclass Point\nfield y\nfield x\nend\n"
                              "func main 0 0\nhalt\nend\n");
    REQUIRE(program.classes().size() == 1);
    const auto& point = program.classes().front();
    CHECK(point.name == "demo.Point");
    REQUIRE(point.fields.size() == 2);
    CHECK(point.fields[0].name == "y");
    CHECK(point.fields[1].name == "x");
    CHECK(point.methods.empty());
}

TEST_CASE("Loader rejects duplicate classes in one module", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule demo\nclass Point\nend\nclass Point\nend\n"),
                      "5: duplicate class 'demo.Point'");
}

TEST_CASE("Loader rejects duplicate fields in one class", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule demo\nclass Point\nfield x\nfield x\nend\n"),
                      "5: duplicate field 'x' in class 'demo.Point'");
}

TEST_CASE("Loader rejects invalid class and field names", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule demo\nclass 1Point\nend\n"), "3: expected 'class NAME [extends BASE]'");
    CHECK_THROWS_WITH(load("svm 1\nmodule demo\nclass Point\nfield x.y\nend\n"),
                      "4: expected 'field NAME'");
}

TEST_CASE("Loader requires end after a class", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule demo\nclass Point\nfield x\n"),
                      "5: expected 'end' after class 'demo.Point'");
}

TEST_CASE("Loader reports a missing method function", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule demo\nclass Point\nmethod move shift\nend\n"),
                      "4: undefined local function 'shift' for method 'move'");
}

TEST_CASE("Classes with the same name in different modules stay separate", "[loader]") {
    std::istringstream app("svm 1\nmodule app\nfunc main 0 0\nhalt\nend\nclass Point\nfield x\nend\n");
    std::istringstream lib("svm 1\nmodule lib\nclass Point\nfield y\nend\n");
    const svm::ModuleSource sources[] = {{"app.svm", app}, {"lib.svm", lib}};
    const auto program = svm::load_program(sources);
    const auto& classes = program.classes();
    REQUIRE(classes.size() == 2);
    CHECK(classes[0].name == "app.Point");
    CHECK(classes[1].name == "lib.Point");
    REQUIRE(classes[0].fields.size() == 1);
    REQUIRE(classes[1].fields.size() == 1);
    CHECK(classes[0].fields[0].name == "x");
    CHECK(classes[1].fields[0].name == "y");
}

TEST_CASE("Loader rejects new with an unknown class even after halt", "[loader]") {
    CHECK_THROWS_WITH(load("svm 1\nmodule demo\nfunc main 0 0\nhalt\nnew Missing\nend\n"),
                      "5: undefined class 'Missing'");
}

TEST_CASE("New rejects inaccessible foreign classes", "[loader]") {
    std::istringstream app("svm 1\nmodule app\nfunc main 0 0\nnew Point\nhalt\nend\n");
    std::istringstream lib("svm 1\nmodule lib\nclass Point\nend\n");
    const svm::ModuleSource sources[] = {{"app.svm", app}, {"lib.svm", lib}};
    CHECK_THROWS_WITH(svm::load_program(sources), "app.svm:4: undefined class 'Point'");
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\nnew lib.Point\nhalt\nend\n"),
                      "4: undefined class 'lib.Point'");
}

TEST_CASE("New resolves identical class names in the defining module", "[loader]") {
    std::istringstream app("svm 1\nmodule app\nclass Point\nend\nfunc main 0 0\nnew Point\nhalt\nend\n");
    std::istringstream lib("svm 1\nmodule lib\nclass Point\nend\nfunc make 0 0\nnew Point\nret\nend\n");
    const svm::ModuleSource sources[] = {{"app.svm", app}, {"lib.svm", lib}};
    const auto program = svm::load_program(sources);
    for (const auto& function : program.functions()) {
        const auto index = static_cast<std::size_t>(function.code.at(0).operand);
        CHECK(program.classes().at(index).name == function.name.substr(0, function.name.find('.')) + ".Point");
    }
}

TEST_CASE("Field names are checked before execution", "[loader]") {
    for (const std::string op : {"getfield", "putfield"}) {
        CAPTURE(op);
        const auto prefix = "svm 1\nmodule app\nclass Box\nfield value\nend\nfunc main 0 0\nhalt\n" + op;
        CHECK_THROWS_WITH(load(prefix + " Box.missing\nend\n"), "8: undefined field 'Box.missing'");
        CHECK_THROWS_WITH(load(prefix + " Missing.value\nend\n"), "8: undefined class 'Missing'");
        CHECK_THROWS_WITH(load(prefix + " value\nend\n"), "8: '" + op + "' expects CLASS.FIELD");
        CHECK_THROWS_WITH(load(prefix + " lib.Box.value\nend\n"), "8: undefined class 'lib.Box'");
    }
}

TEST_CASE("Field instructions cannot use classes from other modules", "[loader]") {
    for (const std::string op : {"getfield", "putfield"}) {
        CAPTURE(op);
        std::istringstream app("svm 1\nmodule app\nfunc main 0 0\n" + op + " Box.value\nhalt\nend\n");
        std::istringstream lib("svm 1\nmodule lib\nclass Box\nfield value\nend\n");
        const svm::ModuleSource sources[] = {{"app.svm", app}, {"lib.svm", lib}};
        CHECK_THROWS_WITH(svm::load_program(sources), "app.svm:4: undefined class 'Box'");
    }
}

TEST_CASE("Methods resolve local functions before and after the class", "[loader]") {
    const auto program = load(R"(svm 1
module app
func read_value 1 1
load 0
ret
end
class Counter
field value
method read read_value
method add counter_add
method increase counter_add
end
func main 0 0
halt
end
func counter_add 2 2
load 1
ret
end
)");
    const auto& methods = program.classes().at(0).methods;
    REQUIRE(methods.size() == 3);
    CHECK(methods[0].name == "read");
    CHECK(methods[0].function_index == 0);
    CHECK(methods[1].name == "add");
    CHECK(methods[1].function_index == 2);
    CHECK(methods[2].name == "increase");
    CHECK(methods[2].function_index == methods[1].function_index);
}

TEST_CASE("Method names are scoped to each class", "[loader]") {
    const auto program = load("svm 1\nmodule app\nfunc main 0 0\nhalt\nend\n"
                              "class A\nmethod run first\nend\nclass B\nmethod run second\nend\n"
                              "func second 1 1\nhalt\nend\nfunc first 1 1\nhalt\nend\n");
    const auto& a = program.classes().at(0).methods.at(0);
    const auto& b = program.classes().at(1).methods.at(0);
    CHECK(program.functions().at(a.function_index).name == "app.first");
    CHECK(program.functions().at(b.function_index).name == "app.second");
}

TEST_CASE("Method errors point to the declaration in the source file", "[loader]") {
    const auto parse = [](const std::string& declarations) {
        std::istringstream input("svm 1\nmodule app\nclass Box\n" + declarations +
                                 "\nend\nfunc main 0 0\nhalt\nend\nfunc run 1 1\nhalt\nend\n");
        const svm::ModuleSource sources[] = {{"app.svm", input}};
        return svm::load_program(sources);
    };
    CHECK_THROWS_WITH(parse("method go missing"),
                      "app.svm:4: undefined local function 'missing' for method 'go'");
    CHECK_THROWS_WITH(parse("method go run\nmethod go run"),
                      "app.svm:5: duplicate method 'go' in class 'app.Box'");
    CHECK_THROWS_WITH(parse("method go main"),
                      "app.svm:4: method function 'main' must take an object as its first argument");
    for (const auto* line : {"method", "method go", "method go run extra", "method 1go run",
                             "method go 1run", "method go lib.run"}) {
        CAPTURE(line);
        CHECK_THROWS_WITH(parse(line), "app.svm:4: expected 'method NAME FUNCTION'");
    }
}

TEST_CASE("An imported function cannot implement a local method", "[loader]") {
    std::istringstream app("svm 1\nmodule app\nimport lib.run 1\nclass Box\nmethod go run\nend\n"
                           "func main 0 0\nhalt\nend\n");
    std::istringstream lib("svm 1\nmodule lib\nexport run\nfunc run 1 1\nhalt\nend\n");
    const svm::ModuleSource sources[] = {{"app.svm", app}, {"lib.svm", lib}};
    CHECK_THROWS_WITH(svm::load_program(sources),
                      "app.svm:5: undefined local function 'run' for method 'go'");
}

TEST_CASE("Invoke resolves the declared class and virtual method slot", "[loader]") {
    const auto program = load("svm 1\nmodule app\nfunc main 0 0\nnew Box\ninvoke Box.read\nhalt\nend\n"
                              "class Box\nmethod read fetch\nend\nfunc fetch 1 1\nload 0\nret\nend\n");
    const auto& instruction = program.functions().at(program.entry()).code.at(1);
    REQUIRE(instruction.opcode == svm::Opcode::Invoke);
    const auto& ref = program.method_refs().at(static_cast<std::size_t>(instruction.operand));
    const auto& type = program.classes().at(ref.class_index);
    CHECK(type.name == "app.Box");
    CHECK(program.functions().at(type.methods.at(ref.slot).function_index).name == "app.fetch");
}

TEST_CASE("Loader checks invoke operands even after halt", "[loader]") {
    const auto parse = [](const std::string& name) {
        std::istringstream app("svm 1\nmodule app\nclass Box\nend\nfunc main 0 0\nhalt\ninvoke " + name + "\nend\n");
        std::istringstream lib("svm 1\nmodule lib\nclass Remote\nmethod read fetch\nend\n"
                               "func fetch 1 1\nload 0\nret\nend\n");
        const svm::ModuleSource sources[] = {{"app.svm", app}, {"lib.svm", lib}};
        return svm::load_program(sources);
    };
    CHECK_THROWS_WITH(parse("Missing.read"), "app.svm:7: undefined class 'Missing'");
    CHECK_THROWS_WITH(parse("Box.read"), "app.svm:7: undefined method 'Box.read'");
    CHECK_THROWS_WITH(parse("Remote.read"), "app.svm:7: undefined class 'Remote'");
    CHECK_THROWS_WITH(parse("read"), "app.svm:7: 'invoke' expects CLASS.METHOD");
    CHECK_THROWS_WITH(parse("lib.Remote.read"), "app.svm:7: undefined class 'lib.Remote'");
}

TEST_CASE("Repeated field and method operands reuse linked references", "[loader]") {
    const auto program = load(R"(svm 1
module app
class Box
field value
method value read
end
func main 0 1
new Box
store 0
load 0
invoke Box.value
write
load 0
invoke Box.value
write
load 0
free
halt
end
func read 1 1
load 0
push 7
putfield Box.value
load 0
getfield Box.value
ret
end
)");
    REQUIRE(program.field_refs().size() == 1);
    REQUIRE(program.method_refs().size() == 1);
    const auto& main = program.functions().at(program.entry());
    const auto& ref = program.method_refs().front();
    const auto& read = program.functions().at(program.classes().at(ref.class_index).methods.at(ref.slot).function_index);
    CHECK(main.code.at(3).operand == main.code.at(6).operand);
    CHECK(read.code.at(2).operand == read.code.at(4).operand);
}

TEST_CASE("Loader rejects a concrete class missing an interface method", "[loader][contracts]") {
    CHECK_THROWS_WITH(load(R"(svm 1
module app
interface I
method read stub
end
class X
implements I
end
func stub 1 1
push 0
ret
end
func main 0 0
new X
is I
write
halt
end
)"), "6: class 'app.X' has no compatible implementation of 'app.I.read'");
}

TEST_CASE("Loader checks inherited interface arity and abstract allocation", "[loader][contracts]") {
    const std::string source = R"(svm 1
module app
interface I
method read stub
end
class Base
abstract
implements I
end
func stub 1 1
push 0
ret
end
)";
    CHECK_THROWS_WITH(load(source + R"(class Child extends Base
method read incompatible
end
func incompatible 2 2
push 0
ret
end
func main 0 0
halt
end
)"), "14: class 'app.Child' has no compatible implementation of 'app.I.read'");
    CHECK_THROWS_WITH(load(source + "func main 0 0\nnew Base\nhalt\nend\n"),
                      "15: cannot instantiate an abstract class");
}

TEST_CASE("Empty functions report the physical module and end line", "[loader][regression]") {
    std::istringstream input("svm 1\nmodule empty\n.source path/to/file.sl\nfunc f 0 0\nend\n");
    const svm::ModuleSource sources[] = {{"empty.svm", input}};
    CHECK_THROWS_WITH(svm::load_program(sources), "empty.svm:5: program has no instructions");
}

TEST_CASE("Structured linking reports the module location for empty functions", "[loader][regression]") {
    std::istringstream input("svm 1\nmodule app\n.source file.sl\nfunc main 0 0\n.line 42\nhalt\nend\n");
    auto module = svm::bytecode::read_module({"app.svm", input});
    module.functions.front().body.code.clear();
    CHECK_THROWS_WITH(svm::link_program({module}), "app.svm:4: program has no instructions");
}

TEST_CASE("SVM push accepts named faults only as value operands", "[loader][exceptions]") {
    const auto program = load("svm 1\nmodule app\nfunc main 0 0\npush Fault.DivisionByZero\nwrite\nhalt\nend\n");
    std::istringstream input;
    std::ostringstream output;
    CHECK(svm::run(program, input, output) == 0);
    CHECK(output.str() == "-1\n");
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\npush Fault.Missing\nhalt\nend\n"),
        "4: unknown fault constant 'Fault.Missing'");
    CHECK_THROWS_WITH(load("svm 1\nmodule app\nfunc main 0 0\njmp Fault.Input\nhalt\nend\n"),
        "4: invalid integer 'Fault.Input'");
}
