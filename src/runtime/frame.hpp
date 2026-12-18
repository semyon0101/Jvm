#pragma once

#include "value.hpp"

#include <algorithm>

namespace svm::runtime {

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

    std::span<const std::uint16_t> live_locals() const {
        if (locals.empty()) {
            return {};
        }
        // The active frame is executing pc - 1. Suspended frames are waiting
        // at their call/invoke at pc - 1, including its exceptional continuation.
        const auto current = pc - 1;
        const auto& maps = function->local_roots;
        const auto found = std::ranges::lower_bound(maps, current, {}, &LocalRootMap::instruction);
        if (found == maps.end() || found->instruction != current) {
            throw std::logic_error("missing local root map for '" + function->name + "'");
        }
        return found->locals;
    }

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

}  // namespace svm::runtime
