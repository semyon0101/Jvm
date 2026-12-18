#pragma once

#include "expression.hpp"

namespace svm::language {

enum class StatementKind { Block, Let, If, While, Break, Continue, Try, Throw, Return, Assign, Expression };

struct Statement {
    StatementKind kind;
    Token token;
    Token name{};
    std::string annotation{};
    std::vector<Expr> expressions{};
    std::vector<Statement> blocks{};
};

void parse_bodies(Modules& modules);

}  // namespace svm::language
