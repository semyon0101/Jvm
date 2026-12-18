#include "expression.hpp"
#include "lexer.hpp"
#include "fault.hpp"

#include <algorithm>
#include <utility>

namespace svm::language {
namespace {

void append(Parser& parser, Expr& expression, Expr operand) {
    expression.depth = std::max(expression.depth, operand.depth + 1);
    if (expression.depth > Parser::nesting_limit) {
        parser.error(expression.token, "expression nesting limit exceeded");
    }
    expression.operands.push_back(std::move(operand));
}

Expr primary(Parser& parser) {
    auto token = parser.take();
    if (token.kind == TokenKind::Number || token.text == "true" || token.text == "false") {
        return {ExprKind::Literal, std::move(token), {}};
    }
    if (token.text == "Fault") {
        parser.expect(".");
        auto member = parser.name();
        const auto name = token.text + "." + member.text;
        const auto code = parse_fault_constant(name);
        if (!code) {
            parser.error(member, "unknown fault constant '" + name + "'");
        }
        token.text = std::to_string(*code);
        return {ExprKind::Literal, std::move(token), {}};
    }
    if (token.text == "(") {
        auto result = expression(parser);
        parser.expect(")");
        return result;
    }
    if (token.text == "new") {
        auto type = parser.type_name();
        if (parser.match("[")) {
            Expr result{ExprKind::NewArray, std::move(type), {}};
            append(parser, result, expression(parser));
            parser.expect("]");
            return result;
        }
        parser.expect("(");
        Expr result{ExprKind::New, std::move(type), {}};
        if (!parser.match(")")) {
            do {
                append(parser, result, expression(parser));
            } while (parser.match(","));
            parser.expect(")");
        }
        return result;
    }
    if (token.kind == TokenKind::Name
        && (!is_keyword(token.text) || token.text == "this" || token.text == "super")) {
        return {ExprKind::Name, std::move(token), {}};
    }
    parser.error(token, "expected an expression");
}

Expr unary(Parser& parser) {
    const Parser::Nesting nesting(parser);
    if (parser.peek().text == "-" || parser.peek().text == "!") {
        auto operation = parser.take();
        if (operation.text == "-" && parser.peek().kind == TokenKind::Number) {
            auto negative = parser.take();
            negative.text.insert(negative.text.begin(), '-');
            return {ExprKind::Literal, std::move(negative), {}};
        }
        Expr result{ExprKind::Unary, std::move(operation), {}};
        append(parser, result, unary(parser));
        return result;
    }

    auto result = primary(parser);
    for (;;) {
        auto punctuation = parser.peek();
        if (parser.match(".")) {
            Expr member{ExprKind::Member, parser.name(), {}};
            append(parser, member, std::move(result));
            result = std::move(member);
        } else if (parser.match("[")) {
            Expr item{ExprKind::Index, std::move(punctuation), {}};
            append(parser, item, std::move(result));
            append(parser, item, expression(parser));
            parser.expect("]");
            result = std::move(item);
        } else if (parser.match("(")) {
            Expr call{ExprKind::Call, std::move(punctuation), {}};
            append(parser, call, std::move(result));
            if (!parser.match(")")) {
                do {
                    append(parser, call, expression(parser));
                } while (parser.match(","));
                parser.expect(")");
            }
            result = std::move(call);
        } else {
            return result;
        }
    }
}

}  // namespace

Expr expression(Parser& parser, int minimum) {
    const Parser::Nesting nesting(parser);
    auto left = unary(parser);
    for (;;) {
        const auto binary = std::ranges::find(operators, parser.peek().text, &BinaryOperator::spelling);
        if (binary == std::end(operators) || binary->precedence < minimum) {
            return left;
        }
        Expr combined{ExprKind::Binary, parser.take(), {}};
        // In operator position only, adjacent '>' and '=' form one comparison.
        auto& op = combined.token;
        if (op.text == ">" && parser.peek().line == op.line && parser.peek().column == op.column + 1
            && parser.match("=")) {
            op.text = ">=";
        }
        append(parser, combined, std::move(left));
        if (binary->kind == BinaryKind::Is || binary->kind == BinaryKind::Cast) {
            combined.kind = ExprKind::TypeCheck;
            append(parser, combined, {ExprKind::Name, parser.type_name(/*allow_comparison=*/true), {}});
        } else {
            append(parser, combined, expression(parser, binary->precedence + 1));
        }
        left = std::move(combined);
    }
}

}  // namespace svm::language
