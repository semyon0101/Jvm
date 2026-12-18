#include "exceptions.hpp"

namespace svm::runtime {
namespace {
std::string describe_exception(const Heap& heap, Value value) {
    if (const auto* integer = std::get_if<Word>(&value)) return std::to_string(*integer);
    if (const auto* fault = std::get_if<FaultCode>(&value)) {
        const auto code = static_cast<Word>(*fault);
        return std::string(fault_name(code)) + " (" + std::to_string(code) + ")";
    }
    const auto reference = std::get<Reference>(value);
    const auto type = heap.reference_type(reference);
    return type ? *type + " (reference #" + std::to_string(reference.id) + ")"
                : "invalid reference #" + std::to_string(reference.id);
}
} // namespace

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
                           const Site& site, std::string_view detail) {
    std::string message = "uncaught exception: " + describe_exception(heap, exception);
    if (!detail.empty()) {
        message += ": ";
        message += detail;
    }
    for (auto frame = frames.rbegin(); frame != frames.rend(); ++frame) {
        const auto& function = *frame->function;
        message += "\n  at " + function.name + " ("
            + location(function.source, function.code[frame->pc - 1].line) + ")";
    }
    site.error(message);
}
} // namespace svm::runtime
