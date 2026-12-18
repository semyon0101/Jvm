#pragma once

#include "value.hpp"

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
