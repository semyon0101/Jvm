#pragma once

#include "language.hpp"

namespace svm::language {

enum class ExprKind { Literal, FaultConstant, Name, Unary, Binary, TypeCheck, New, NewArray, Call, Member, Index };

struct Expr {
    ExprKind kind;
    Token token;
    std::vector<Expr> operands;
    std::size_t depth = 1;
};

enum class BinaryKind { Or, And, Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual,
                        Is, Cast, Add, Subtract, Multiply, Divide, Modulo };

struct BinaryOperator {
    std::string_view spelling;
    int precedence;
    BinaryKind kind;
};

inline constexpr BinaryOperator operators[] = {
    {"||", 1, BinaryKind::Or}, {"&&", 2, BinaryKind::And},
    {"==", 3, BinaryKind::Equal}, {"!=", 3, BinaryKind::NotEqual},
    {"<", 4, BinaryKind::Less}, {"<=", 4, BinaryKind::LessEqual},
    {">", 4, BinaryKind::Greater}, {">=", 4, BinaryKind::GreaterEqual},
    {"is", 4, BinaryKind::Is}, {"instanceof", 4, BinaryKind::Is}, {"as", 7, BinaryKind::Cast},
    {"+", 5, BinaryKind::Add}, {"-", 5, BinaryKind::Subtract},
    {"*", 6, BinaryKind::Multiply}, {"/", 6, BinaryKind::Divide}, {"%", 6, BinaryKind::Modulo},
};

Expr expression(Parser& parser, int minimum = 1);

}  // namespace svm::language
