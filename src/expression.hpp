#pragma once

#include "language.hpp"

namespace svm::language {

enum class ExprKind { Literal, Name, Unary, Binary, TypeCheck, New, NewArray, Call, Member, Index };

struct Expr {
    ExprKind kind;
    Token token;
    std::vector<Expr> operands;
};

struct BinaryOperator {
    std::string_view spelling;
    int precedence;
    std::string_view instruction;
};

inline constexpr BinaryOperator operators[] = {
    {"||", 1, ""}, {"&&", 2, ""},
    {"==", 3, "eq"}, {"!=", 3, "ne"},
    {"<", 4, "lt"}, {"<=", 4, "le"}, {">", 4, "gt"}, {">=", 4, "ge"},
    {"is", 4, "is"}, {"instanceof", 4, "is"}, {"as", 7, "cast"},
    {"+", 5, "add"}, {"-", 5, "sub"},
    {"*", 6, "mul"}, {"/", 6, "div"}, {"%", 6, "mod"},
};

Expr expression(Parser& parser, int minimum = 1);

}  // namespace svm::language
