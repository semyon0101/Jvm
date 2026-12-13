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
    std::optional<std::size_t> element_type;
    bool marked = false;
};

class Heap {
public:
    Heap(std::span<const Class> classes, std::span<const ArrayElement> elements)
        : classes_(classes), elements_(elements) {}

    void collect_if_due(std::span<const Frame> frames, std::span<const Value> globals,
                        HeapStatistics* statistics) {
        if (allocation_budget_ != 0) {
            return;
        }

        std::vector<HeapBlock*> pending;
        const auto mark = [&](std::span<const Value> values) {
            for (const auto& value : values) {
                if (const auto* reference = std::get_if<Reference>(&value)) {
                    const auto block = blocks_.find(reference->id);
                    if (block != blocks_.end() && !block->second.marked) {
                        block->second.marked = true;
                        pending.push_back(&block->second);
                    }
                }
            }
        };
        mark(globals);
        for (const auto& frame : frames) {
            mark(frame.locals);
            mark(frame.operands);
            for (const auto& handler : frame.handlers) {
                mark(handler.operands);
            }
        }
        while (!pending.empty()) {
            const auto* block = pending.back();
            pending.pop_back();
            mark(block->cells);
        }

        const auto before = blocks_.size();
        std::size_t live_cost = 0;
        std::erase_if(blocks_, [](const auto& item) { return !item.second.marked; });
        for (auto& [id, block] : blocks_) {
            block.marked = false;
            live_cost += block.cells.size() + 1;
        }
        allocation_budget_ = std::max(minimum_budget, live_cost);
        if (statistics) {
            ++statistics->collections;
            statistics->reclaimed_blocks += before - blocks_.size();
        }
    }

    Reference allocate(Word length, std::optional<std::size_t> element_type = std::nullopt) {
        constexpr Word limit = 65'536;
        if (length < 0 || length > limit) {
            throw Fault{FaultCode::Allocation, "heap allocation size must be between 0 and " + std::to_string(limit)};
        }
        return allocate_block(std::nullopt, static_cast<std::size_t>(length), element_type);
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
        return static_cast<Word>(array(value).cells.size());
    }

    void check_array_type(Value value, std::size_t element) {
        if (array(value).element_type != element) {
            throw Fault{FaultCode::InvalidType, "array has a different element type"};
        }
    }

    bool is_array(Value value, std::optional<std::size_t> element = std::nullopt) {
        if (!std::holds_alternative<Reference>(value)) {
            return false;
        }
        const auto& storage = block(value);
        return !storage.class_id && (!element || storage.element_type == element);
    }

    Value read_cell(Value reference, Word index) {
        const auto& storage = array(reference);
        const auto value = storage.cells[offset(storage, index)];
        check_element(value, storage.element_type);
        return value;
    }

    void write_cell(Value reference, Word index, Value value) {
        auto& storage = array(reference);
        const auto position = offset(storage, index);
        check_element(value, storage.element_type);
        storage.cells[position] = value;
    }

    HeapBlock& object(Value value, std::size_t class_index, std::span<const Class> classes) {
        auto& storage = block(value);
        if (matches(storage, class_index, classes)) {
            return storage;
        }
        throw Fault{FaultCode::InvalidType, "expected an object of the specified class"};
    }

    bool is_instance(Value value, std::size_t class_index, std::span<const Class> classes) {
        return std::holds_alternative<Reference>(value) && matches(block(value), class_index, classes);
    }

    Value& field(Value value, const FieldRef& ref, std::span<const Class> classes) {
        return object(value, ref.class_index, classes).cells[ref.field_index];
    }

private:
    static bool matches(const HeapBlock& storage, std::size_t expected, std::span<const Class> classes) {
        for (auto type = storage.class_id; type; type = classes[*type].base) {
            const auto& interfaces = classes[*type].interfaces;
            if (*type == expected || std::ranges::find(interfaces, expected) != interfaces.end()) {
                return true;
            }
        }
        return false;
    }

    static std::size_t offset(const HeapBlock& storage, Word index) {
        if (index < 0 || std::cmp_greater_equal(index, storage.cells.size())) {
            throw Fault{FaultCode::HeapIndex, "heap index out of range: " + std::to_string(index)};
        }
        return static_cast<std::size_t>(index);
    }

    void check_element(Value value, std::optional<std::size_t> type) {
        if (!type) {
            return;
        }
        const auto& element = elements_[*type];
        switch (element.kind) {
            case ElementKind::Integer:
                if (!std::holds_alternative<Word>(value)) {
                    throw Fault{FaultCode::InvalidType, "array element must be an integer"};
                }
                break;
            case ElementKind::Object:
                object(value, element.index, classes_);
                break;
            case ElementKind::Array:
                array(value);
                break;
            case ElementKind::TypedArray:
                check_array_type(value, element.index);
                break;
        }
    }

    Reference allocate_block(std::optional<std::size_t> class_id, std::size_t size,
                             std::optional<std::size_t> element_type = std::nullopt) {
        if (next_id_ == 0) {
            throw Fault{FaultCode::Allocation, "heap reference space exhausted"};
        }
        const Reference reference{next_id_};
        blocks_.emplace(reference.id, HeapBlock{class_id, std::vector<Value>(size), element_type});
        allocation_budget_ -= std::min(allocation_budget_, size + 1);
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

    HeapBlock& array(Value value) {
        auto& storage = block(value);
        if (storage.class_id.has_value()) {
            throw Fault{FaultCode::InvalidType, "expected an array"};
        }
        return storage;
    }

    std::span<const Class> classes_;
    std::span<const ArrayElement> elements_;
    static constexpr std::size_t minimum_budget = 32'768;
    std::size_t allocation_budget_ = minimum_budget;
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

std::span<const Value> call_arguments(std::span<const Value> operands, const Function& target, const Site& site) {
    if (target.arity > operands.size()) {
        site.error("not enough operands for call to '" + target.name + "'");
    }
    return operands.last(target.arity);
}

void call(std::vector<Frame>& frames, const Function& target, const Site& site) {
    auto& operands = frames.back().operands;
    const auto arguments = call_arguments(operands, target, site);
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

int run(const Program& program, std::istream& input, std::ostream& output,
        HeapStatistics* heap_statistics) {
    if (heap_statistics) {
        *heap_statistics = {};
    }
    const auto& functions = program.functions();
    const auto& classes = program.classes();
    std::vector<Value> globals(program.global_count());
    if (program.entry() >= functions.size()) {
        throw std::logic_error("program has no entry function");
    }

    Heap heap{classes, program.array_elements()};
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
                case Opcode::Gload:
                    frame.operands.push_back(globals[index()]);
                    break;
                case Opcode::Gstore:
                    globals[index()] = pop();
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
                    call(frames, functions[index()], site);
                    break;
                case Opcode::Invoke: {
                    const auto& method = program.method_refs()[index()];
                    const auto& declared = classes[method.class_index].methods[method.slot];
                    const auto arguments = call_arguments(frame.operands, functions[declared.function_index], site);
                    const auto& receiver = heap.object(arguments.front(), method.class_index, classes);
                    const auto& available = classes[*receiver.class_id].methods;
                    if (classes[method.class_index].interface_type) {
                        const auto implementation = std::ranges::find(available, declared.name, &Method::name);
                        if (implementation == available.end()
                            || functions[implementation->function_index].arity != arguments.size()) {
                            throw Fault{FaultCode::InvalidType, "receiver has no compatible interface method"};
                        }
                        call(frames, functions[implementation->function_index], site);
                    } else {
                        call(frames, functions[available[method.slot].function_index], site);
                    }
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
                    frame.operands.push_back(heap.field(pop(), program.field_refs()[index()], classes));
                    break;
                case Opcode::PutField: {
                    const auto value = pop();
                    heap.field(pop(), program.field_refs()[index()], classes) = value;
                    break;
                }
                case Opcode::New: {
                    // Collect before consuming operands or creating a reference outside a VM root.
                    heap.collect_if_due(frames, globals, heap_statistics);
                    const auto& type = classes[index()];
                    frame.operands.emplace_back(heap.allocate_object(index(), type.fields.size()));
                    break;
                }
                case Opcode::Is:
                    frame.operands.emplace_back(Word{heap.is_instance(pop(), index(), classes)});
                    break;
                case Opcode::Cast: {
                    const auto value = pop();
                    heap.object(value, index(), classes);
                    frame.operands.push_back(value);
                    break;
                }
                case Opcode::CheckInt: {
                    const auto value = pop();
                    integer(value);
                    frame.operands.push_back(value);
                    break;
                }
                case Opcode::CheckArray: {
                    const auto value = pop();
                    heap.length(value);
                    frame.operands.push_back(value);
                    break;
                }
                case Opcode::CheckTypedArray: {
                    const auto value = pop();
                    heap.check_array_type(value, index());
                    frame.operands.push_back(value);
                    break;
                }
                case Opcode::IsArray:
                    frame.operands.emplace_back(Word{heap.is_array(pop())});
                    break;
                case Opcode::IsTypedArray:
                    frame.operands.emplace_back(Word{heap.is_array(pop(), index())});
                    break;
                case Opcode::Alloc:
                    heap.collect_if_due(frames, globals, heap_statistics);
                    frame.operands.emplace_back(heap.allocate(pop_int()));
                    break;
                case Opcode::AllocTypedArray:
                    heap.collect_if_due(frames, globals, heap_statistics);
                    frame.operands.emplace_back(heap.allocate(pop_int(), index()));
                    break;
                case Opcode::Free:
                    heap.release(pop());
                    break;
                case Opcode::Hlen:
                    frame.operands.emplace_back(heap.length(pop()));
                    break;
                case Opcode::Hload: {
                    const auto offset = pop_int();
                    const auto value = heap.read_cell(pop(), offset);
                    frame.operands.push_back(value);
                    break;
                }
                case Opcode::Hstore: {
                    const auto value = pop();
                    const auto offset = pop_int();
                    heap.write_cell(pop(), offset, value);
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
