#include "statement.hpp"

namespace svm::language {
namespace {

Statement statement(Parser& parser);

Statement block(Parser& parser) {
    const Parser::Nesting nesting(parser);
    Statement result{StatementKind::Block, parser.expect("{")};
    while (!parser.match("}")) {
        result.blocks.push_back(statement(parser));
    }
    return result;
}

Expr condition(Parser& parser) {
    parser.expect("(");
    auto result = expression(parser);
    parser.expect(")");
    return result;
}

Statement statement(Parser& parser) {
    const auto first = parser.peek();
    if (first.text == "{") {
        return block(parser);
    }
    if (parser.match("if") || parser.match("while")) {
        Statement result{first.text == "if" ? StatementKind::If : StatementKind::While, first};
        result.expressions.push_back(condition(parser));
        result.blocks.push_back(block(parser));
        if (result.kind == StatementKind::If && parser.match("else")) {
            result.blocks.push_back(block(parser));
        }
        return result;
    }
    if (parser.match("try")) {
        Statement result{StatementKind::Try, first};
        result.blocks.push_back(block(parser));
        parser.expect("catch");
        do {
            parser.expect("(");
            auto name = parser.name();
            auto annotation = parser.type();
            parser.expect(")");
            auto handler = block(parser);
            handler.name = std::move(name);
            handler.annotation = std::move(annotation);
            result.blocks.push_back(std::move(handler));
        } while (parser.match("catch"));
        return result;
    }
    Statement result{StatementKind::Expression, first};
    if (parser.match("let")) {
        result.kind = StatementKind::Let;
        result.name = parser.name();
        result.annotation = parser.type();
        if (parser.match("=")) {
            result.expressions.push_back(expression(parser));
        }
    } else if (parser.match("break")) {
        result.kind = StatementKind::Break;
    } else if (parser.match("continue")) {
        result.kind = StatementKind::Continue;
    } else if (parser.match("throw")) {
        result.kind = StatementKind::Throw;
        result.expressions.push_back(expression(parser));
    } else if (parser.match("return")) {
        result.kind = StatementKind::Return;
        if (parser.peek().text != ";") {
            result.expressions.push_back(expression(parser));
        }
    } else {
        result.expressions.push_back(expression(parser));
        if (parser.match("=")) {
            result.kind = StatementKind::Assign;
            result.expressions.push_back(expression(parser));
        }
    }
    parser.expect(";");
    return result;
}

}  // namespace

void parse_bodies(Modules& modules) {
    for (auto& [module_name, module] : modules) {
        std::set<std::string> generic_names;
        for (const auto& [name, type] : module.classes) {
            if (is_template(type)) {
                generic_names.insert(name);
                generic_names.insert(module_name + "." + name);
            }
        }
        for (const auto& [imported, token] : module.imports) {
            for (const auto& [name, type] : modules.at(imported).classes) {
                if (type.exported && is_template(type)) {
                    generic_names.insert(imported + "." + name);
                }
            }
        }
        for (const auto& [other_name, other] : modules) {
            if (other.precompiled) {
                for (const auto& [name, type] : other.classes) {
                    if (type.exported && is_template(type)) generic_names.insert(other_name + "." + name);
                }
            }
        }
        const auto parse_function = [&](Function& function, const Class* owner) {
            if (function.body) {
                Parser parser(module, *function.body, generic_names, owner);
                function.syntax = std::make_shared<Statement>(block(parser));
            }
        };
        for (auto& [name, function] : module.functions) {
            parse_function(function, nullptr);
        }
        for (auto& [name, type] : module.classes) {
            for (auto& [key, function] : type.methods) {
                parse_function(function, &type);
            }
            for (auto& [key, function] : type.constructors) {
                parse_function(function, &type);
            }
            for (auto& [key, field] : type.fields) {
                if (field.initializer) {
                    Parser parser(module, *field.initializer, generic_names, &type);
                    field.syntax = std::make_shared<Expr>(expression(parser));
                    parser.expect(";");
                }
            }
        }
    }
}

}  // namespace svm::language
