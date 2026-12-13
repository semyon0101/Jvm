#include "program.hpp"

#include <algorithm>
#include <bit>
#include <istream>
#include <limits>
#include <optional>
#include <ostream>
#include <unordered_map>
#include <variant>

namespace svm {
namespace {

struct Reference {
    std::uint64_t id;
    bool operator==(const Reference&) const = default;
};

using Value = std::variant<Word, Reference>;

enum class FaultCode : Word {
    DivisionByZero = -1,
    HeapIndex = -2,
    InvalidReference = -3,
    InvalidType = -4,
    Input = -5,
    Output = -6,
    Allocation = -7,
};

struct Fault {
    FaultCode code;
    std::string message;
};

struct Site {
    const Function& function;
    const Instruction& instruction;

    [[noreturn]] void error(std::string_view message) const {
        fail(function.source, instruction.line, message);
    }
};

struct Handler {
    std::size_t opener;
    std::size_t target;
    std::vector<Value> operands;
};

struct Frame {
    const Function* function;
    std::size_t pc = 0;
    std::vector<Value> locals;
    std::vector<Value> operands;
    std::vector<Handler> handlers;

    explicit Frame(const Function& body) : function(&body), locals(body.local_count) {}

    Value pop(const Site& site) {
        if (operands.empty()) {
            site.error("stack underflow");
        }
        const auto value = operands.back();
        operands.pop_back();
        return value;
    }

    void branch(std::size_t target) {
        const auto scope = function->code[target].scope;
        while (!handlers.empty() && handlers.back().opener != scope) {
            handlers.pop_back();
        }
        pc = target;
    }
};

struct HeapBlock {
    std::optional<std::size_t> class_id;  // Empty for arrays.
    std::vector<Value> cells;
};

class Heap {
public:
    Reference allocate(Word length) {
        constexpr Word limit = 65'536;
        if (length < 0 || length > limit) {
            throw Fault{FaultCode::Allocation, "heap allocation size must be between 0 and " + std::to_string(limit)};
        }
        return allocate_block(std::nullopt, static_cast<std::size_t>(length));
    }

    Reference allocate_object(std::size_t class_id, std::size_t field_count) {
        return allocate_block(class_id, field_count);
    }

    void release(Value value) {
        if (blocks_.erase(reference_id(value)) == 0) {
            throw Fault{FaultCode::InvalidReference, "invalid or freed heap reference"};
        }
    }

    Word length(Value value) {
        return static_cast<Word>(array_cells(value).size());
    }

    Value& cell(Value value, Word index) {
        auto& cells = array_cells(value);
        if (index < 0 || std::cmp_greater_equal(index, cells.size())) {
            throw Fault{FaultCode::HeapIndex, "heap index out of range: " + std::to_string(index)};
        }
        return cells[static_cast<std::size_t>(index)];
    }

    void check_receiver(Value value, std::size_t class_index) {
        if (block(value).class_id != class_index) {
            throw Fault{FaultCode::InvalidType, "expected an object of the specified class"};
        }
    }

    Value& field(Value value, const FieldRef& ref) {
        auto& object = block(value);
        if (object.class_id != ref.class_index) {
            throw Fault{FaultCode::InvalidType, "expected an object of the specified class"};
        }
        return object.cells[ref.field_index];
    }

private:
    Reference allocate_block(std::optional<std::size_t> class_id, std::size_t size) {
        if (next_id_ == 0) {
            throw Fault{FaultCode::Allocation, "heap reference space exhausted"};
        }
        const Reference reference{next_id_};
        blocks_.emplace(reference.id, HeapBlock{class_id, std::vector<Value>(size)});
        ++next_id_;
        return reference;
    }

    static std::uint64_t reference_id(Value value) {
        if (const auto* reference = std::get_if<Reference>(&value)) {
            return reference->id;
        }
        throw Fault{FaultCode::InvalidType, "expected a heap reference"};
    }

    HeapBlock& block(Value value) {
        const auto it = blocks_.find(reference_id(value));
        if (it == blocks_.end()) {
            throw Fault{FaultCode::InvalidReference, "invalid or freed heap reference"};
        }
        return it->second;
    }

    std::vector<Value>& array_cells(Value value) {
        auto& storage = block(value);
        if (storage.class_id.has_value()) {
            throw Fault{FaultCode::InvalidType, "expected an array"};
        }
        return storage.cells;
    }

    std::uint64_t next_id_ = 1;
    std::unordered_map<std::uint64_t, HeapBlock> blocks_;
};

Word integer(Value value) {
    if (const auto* word = std::get_if<Word>(&value)) {
        return *word;
    }
    throw Fault{FaultCode::InvalidType, "expected an integer"};
}

Word binary_result(Opcode opcode, Value left, Value right) {
    if (opcode == Opcode::Eq || opcode == Opcode::Ne) {
        const bool equal = left == right;
        return opcode == Opcode::Eq ? equal : !equal;
    }

    const Word lhs = integer(left);
    const Word rhs = integer(right);
    const auto unsigned_lhs = static_cast<std::uint64_t>(lhs);
    const auto unsigned_rhs = static_cast<std::uint64_t>(rhs);
    switch (opcode) {
        case Opcode::Add: return std::bit_cast<Word>(unsigned_lhs + unsigned_rhs);
        case Opcode::Sub: return std::bit_cast<Word>(unsigned_lhs - unsigned_rhs);
        case Opcode::Mul: return std::bit_cast<Word>(unsigned_lhs * unsigned_rhs);
        case Opcode::Div:
        case Opcode::Mod:
            if (rhs == 0) {
                throw Fault{FaultCode::DivisionByZero, "division by zero"};
            }
            if (lhs == std::numeric_limits<Word>::min() && rhs == -1) {
                return opcode == Opcode::Div ? lhs : 0;
            }
            return opcode == Opcode::Div ? lhs / rhs : lhs % rhs;
        case Opcode::Lt: return lhs < rhs;
        case Opcode::Le: return lhs <= rhs;
        case Opcode::Gt: return lhs > rhs;
        case Opcode::Ge: return lhs >= rhs;
        default: throw std::logic_error("expected a binary instruction");
    }
}

void call(std::vector<Frame>& frames, const Function& target, const Site& site,
          Heap& heap, std::optional<std::size_t> receiver_class = std::nullopt) {
    auto& operands = frames.back().operands;
    if (target.arity > operands.size()) {
        site.error("not enough operands for call to '" + target.name + "'");
    }
    const auto arguments = std::span(operands).last(target.arity);
    if (receiver_class) {
        heap.check_receiver(arguments.front(), *receiver_class);
    }
    Frame callee(target);
    std::ranges::copy(arguments, callee.locals.begin());
    operands.resize(operands.size() - target.arity);
    frames.push_back(std::move(callee));
}

bool dispatch_exception(std::vector<Frame>& frames, Word exception) {
    const auto target = std::find_if(frames.rbegin(), frames.rend(), [](const Frame& frame) {
        return !frame.handlers.empty();
    });
    if (target == frames.rend()) {
        return false;
    }

    frames.erase(target.base(), frames.end());
    auto& frame = frames.back();
    auto& handler = frame.handlers.back();
    frame.pc = handler.target;
    frame.operands = std::move(handler.operands);
    frame.handlers.pop_back();
    frame.operands.emplace_back(exception);
    return true;
}

[[noreturn]] void uncaught(const std::vector<Frame>& frames, Word exception, const Site& site) {
    std::string message = "uncaught exception: " + std::to_string(exception);
    for (auto frame = frames.rbegin(); frame != frames.rend(); ++frame) {
        const auto& function = *frame->function;
        message += "\n  at " + function.name + " ("
            + location(function.source, function.code[frame->pc - 1].line) + ")";
    }
    site.error(message);
}

}  // namespace

int run(const Program& program, std::istream& input, std::ostream& output) {
    const auto& functions = program.functions();
    if (program.entry() >= functions.size()) {
        throw std::logic_error("program has no entry function");
    }

    Heap heap;
    std::vector<Frame> frames;
    frames.emplace_back(functions[program.entry()]);
    for (;;) {
        auto& frame = frames.back();
        const auto& function = *frame.function;
        if (frame.pc == function.code.size()) {
            fail(function.source, function.code.back().line,
                 "execution reached end of function '" + function.name + "' without ret or halt");
        }
        const auto& instruction = function.code[frame.pc++];
        const Site site{function, instruction};
        const auto index = [&] { return static_cast<std::size_t>(instruction.operand); };
        const auto pop = [&] { return frame.pop(site); };
        const auto pop_int = [&] { return integer(pop()); };

        try {
            switch (instruction.opcode) {
                case Opcode::Push:
                    frame.operands.emplace_back(instruction.operand);
                    break;
                case Opcode::Load:
                    frame.operands.push_back(frame.locals[index()]);
                    break;
                case Opcode::Store:
                    frame.locals[index()] = pop();
                    break;
                case Opcode::Add: case Opcode::Sub: case Opcode::Mul: case Opcode::Div: case Opcode::Mod:
                case Opcode::Eq: case Opcode::Ne: case Opcode::Lt: case Opcode::Le: case Opcode::Gt: case Opcode::Ge: {
                    const auto rhs = pop();
                    const auto lhs = pop();
                    frame.operands.emplace_back(binary_result(instruction.opcode, lhs, rhs));
                    break;
                }
                case Opcode::Jmp:
                    frame.branch(index());
                    break;
                case Opcode::Jz:
                    if (pop_int() == 0) {
                        frame.branch(index());
                    }
                    break;
                case Opcode::Read: {
                    std::string token;
                    if (!(input >> token)) {
                        if (input.eof() && !input.bad()) {
                            frame.branch(index());
                            break;
                        }
                        throw Fault{FaultCode::Input, "cannot read input"};
                    }
                    const auto value = parse_word(token);
                    if (!value) {
                        throw Fault{FaultCode::Input, "invalid integer input: '" + token + "'"};
                    }
                    frame.operands.emplace_back(*value);
                    break;
                }
                case Opcode::Write:
                    if (!(output << pop_int() << '\n' << std::flush)) {
                        throw Fault{FaultCode::Output, "cannot write output"};
                    }
                    break;
                case Opcode::Halt:
                    return 0;
                case Opcode::Call:
                    call(frames, functions[index()], site, heap);
                    break;
                case Opcode::Invoke: {
                    const auto& method = program.method_refs()[index()];
                    call(frames, functions[method.function_index], site, heap, method.class_index);
                    break;
                }
                case Opcode::Ret: {
                    const auto result = pop();
                    if (frames.size() == 1) {
                        if (const auto* code = std::get_if<Word>(&result); code && *code >= 0 && *code <= 255) {
                            return static_cast<int>(*code);
                        }
                        site.error("entry function must return an exit code between 0 and 255");
                    }
                    frames.pop_back();
                    frames.back().operands.push_back(result);
                    break;
                }
                case Opcode::GetField:
                    frame.operands.push_back(heap.field(pop(), program.field_refs()[index()]));
                    break;
                case Opcode::PutField: {
                    const auto value = pop();
                    heap.field(pop(), program.field_refs()[index()]) = value;
                    break;
                }
                case Opcode::New: {
                    const auto& type = program.classes()[index()];
                    frame.operands.emplace_back(heap.allocate_object(index(), type.fields.size()));
                    break;
                }
                case Opcode::Alloc:
                    frame.operands.emplace_back(heap.allocate(pop_int()));
                    break;
                case Opcode::Free:
                    heap.release(pop());
                    break;
                case Opcode::Hlen:
                    frame.operands.emplace_back(heap.length(pop()));
                    break;
                case Opcode::Hload: {
                    const auto offset = pop_int();
                    const auto value = heap.cell(pop(), offset);
                    frame.operands.push_back(value);
                    break;
                }
                case Opcode::Hstore: {
                    const auto value = pop();
                    const auto offset = pop_int();
                    heap.cell(pop(), offset) = value;
                    break;
                }
                case Opcode::Try:
                    frame.handlers.push_back({frame.pc - 1, index(), frame.operands});
                    break;
                case Opcode::Endtry:
                    if (frame.handlers.empty()) {
                        site.error("endtry without an active handler");
                    }
                    frame.handlers.pop_back();
                    break;
                case Opcode::Throw: {
                    const auto code = pop_int();
                    if (!dispatch_exception(frames, code)) {
                        uncaught(frames, code, site);
                    }
                    break;
                }
            }
        } catch (const Fault& fault) {
            if (!dispatch_exception(frames, static_cast<Word>(fault.code))) {
                site.error(fault.message);
            }
        }
    }
}

}  // namespace svm
