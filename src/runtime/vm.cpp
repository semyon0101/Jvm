#include "program.hpp"
#include "frame.hpp"
#include "heap.hpp"

#include <algorithm>
#include <bit>
#include <istream>
#include <limits>
#include <new>
#include <optional>
#include <ostream>

namespace svm {
namespace {

using namespace runtime;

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
    frames.push_back(std::move(callee));
    auto& caller_operands = frames[frames.size() - 2].operands;
    caller_operands.resize(caller_operands.size() - target.arity);
}

bool dispatch_exception(std::vector<Frame>& frames, const Heap& heap, Value exception) {
    for (std::size_t i = frames.size(); i-- > 0;) {
        auto& frame = frames[i];
        for (std::size_t j = frame.handlers.size(); j-- > 0;) {
            auto& handler = frame.handlers[j];
            const auto filter = frame.function->code[handler.opener].exception_filter;
            if (!heap.matches_exception(exception, filter)) {
                continue;
            }
            // The snapshot reserves space for the exception when the handler is installed.
            // Unwinding and delivering the exception therefore require no allocation.
            frame.pc = handler.target;
            frame.operands = std::move(handler.operands);
            frame.handlers.erase(frame.handlers.begin() + static_cast<std::ptrdiff_t>(j), frame.handlers.end());
            frames.erase(frames.begin() + static_cast<std::ptrdiff_t>(i + 1), frames.end());
            frame.operands.emplace_back(exception);
            return true;
        }
    }
    return false;
}

[[noreturn]] void uncaught(const std::vector<Frame>& frames, const Heap& heap, Value exception,
                           const Site& site) {
    std::string message = "uncaught exception: " + heap.describe_exception(exception);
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
    using namespace runtime;
    const auto& functions = program.functions();
    const auto& classes = program.classes();
    std::vector<Value> globals(program.global_count());
    if (program.entry() >= functions.size()) {
        throw std::logic_error("program has no entry function");
    }

    Heap heap{classes, program.array_elements()};
    std::vector<Frame> frames;
    frames.emplace_back(functions[program.entry()]);
    const auto collect = [&](bool force = false) {
        if (!force && !heap.collection_due()) {
            return;
        }
        heap.collect(globals, frames, heap_statistics);
    };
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
        const auto allocate = [&](auto operation) {
            collect();
            try {
                return operation();
            } catch (const std::bad_alloc&) {
                collect(true);
                return operation();
            }
        };

        std::optional<Value> thrown;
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
                case Opcode::Drop:
                    pop();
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
                    try {
                        input >> token;
                    } catch (const std::bad_alloc&) {
                        throw;
                    } catch (...) {
                        // Stream state still identifies a normal EOF and a completed final token.
                        if (input.bad() || (!input.eof() && input.fail())) {
                            throw Fault{FaultCode::Input, "cannot read input"};
                        }
                    }
                    if (input.fail()) {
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
                case Opcode::Write: {
                    const auto value = pop_int();
                    try {
                        output << value << '\n' << std::flush;
                    } catch (const std::bad_alloc&) {
                        throw;
                    } catch (...) {
                        throw Fault{FaultCode::Output, "cannot write output"};
                    }
                    if (!output) {
                        throw Fault{FaultCode::Output, "cannot write output"};
                    }
                    break;
                }
                case Opcode::Halt:
                    return 0;
                case Opcode::Call:
                    call(frames, functions[index()], site);
                    break;
                case Opcode::Invoke: {
                    const auto& method = program.method_refs()[index()];
                    const auto& declared = classes[method.class_index].methods[method.slot];
                    const auto arguments = call_arguments(frame.operands, functions[declared.function_index], site);
                    const auto& receiver = heap.object(arguments.front(), method.class_index);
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
                    frames[frames.size() - 2].operands.push_back(result);
                    frames.pop_back();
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
                    // Collect before consuming operands or creating a reference outside a VM root.
                    const auto& type = classes[index()];
                    frame.operands.emplace_back(allocate([&] {
                        return heap.allocate_object(index(), type.fields.size());
                    }));
                    break;
                }
                case Opcode::Is:
                    frame.operands.emplace_back(Word{heap.is_instance(pop(), index())});
                    break;
                case Opcode::Cast: {
                    const auto value = pop();
                    heap.object(value, index());
                    frame.operands.push_back(value);
                    break;
                }
                case Opcode::IsInt:
                    frame.operands.emplace_back(Word{std::holds_alternative<Word>(pop())});
                    break;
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
                case Opcode::Alloc: {
                    const auto length = pop_int();
                    frame.operands.emplace_back(allocate([&] { return heap.allocate(length); }));
                    break;
                }
                case Opcode::AllocTypedArray: {
                    const auto length = pop_int();
                    frame.operands.emplace_back(allocate([&] { return heap.allocate(length, index()); }));
                    break;
                }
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
                case Opcode::Try: {
                    Handler handler{frame.pc - 1, index(), frame.operands};
                    handler.operands.reserve(handler.operands.size() + 1);
                    frame.handlers.push_back(std::move(handler));
                    break;
                }
                case Opcode::Endtry:
                    if (frame.handlers.empty()) {
                        site.error("endtry without an active handler");
                    }
                    frame.handlers.pop_back();
                    break;
                case Opcode::Throw: {
                    const auto value = pop();
                    if (!heap.valid_exception(value)) {
                        throw Fault{FaultCode::InvalidReference, "cannot throw an invalid or freed heap reference"};
                    }
                    thrown = value;
                    break;
                }
            }
        } catch (const Fault& fault) {
            const Value exception = static_cast<Word>(fault.code);
            if (!dispatch_exception(frames, heap, exception)) {
                site.error(fault.message);
            }
        } catch (const std::bad_alloc&) {
            const Value exception = static_cast<Word>(FaultCode::Allocation);
            if (!dispatch_exception(frames, heap, exception)) {
                // Avoid building an allocating stack trace when host memory is exhausted.
                throw;
            }
        }
        if (thrown && !dispatch_exception(frames, heap, *thrown)) {
            uncaught(frames, heap, *thrown, site);
        }
    }
}

}  // namespace svm
