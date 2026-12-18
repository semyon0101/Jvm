#pragma once

#include "program.hpp"

namespace svm::bytecode {

struct SymbolReference {
    std::size_t instruction;
    std::string symbol;
};

struct ParsedFunction {
    Function body;
    std::vector<SymbolReference> references;
};

struct Declaration {
    std::string name;
    std::size_t line;
    std::size_t arity = 0;
};

struct ParsedMethod {
    std::string name;
    std::string function;
    std::size_t line;
    bool is_abstract;
};

struct ParsedField {
    Field field;
    std::size_t line;
};

struct ParsedClass {
    std::string name;
    std::optional<std::string> base;
    std::size_t line;
    std::vector<ParsedField> fields;
    std::vector<ParsedMethod> methods;
    bool interface_type = false;
    bool abstract_type = false;
    std::vector<Declaration> interfaces;
    std::string display_name = {};
};

struct Module {
    std::string source;
    std::string name;
    std::size_t name_line = 1;
    std::vector<Declaration> imports;
    std::vector<Declaration> exports;
    std::vector<ParsedFunction> functions;
    std::vector<ParsedClass> classes;
    std::vector<Declaration> globals;
    std::vector<Declaration> exported_types;
    std::vector<Declaration> exported_globals;
    std::vector<std::string> sl_api = {};
};

struct LinkedProgram {
    std::vector<Function> functions;
    std::vector<Class> classes;
    std::vector<FieldRef> field_refs;
    std::vector<MethodRef> method_refs;
    std::vector<ArrayElement> array_elements;
    std::size_t entry;
    std::size_t global_count;
};

bool identifier(std::string_view text);
bool qualified(std::string_view text);
bool type_name(std::string_view name);
bool member_name(std::string_view name);
bool array_element_name(std::string_view name);
std::string qualified_name(const Module& module, const std::string& name);
void validate_module(Module& module);
void validate_body(Function& function, std::string_view module_source, std::size_t end_line);
Module read_module(const ModuleSource& source);
LinkedProgram link(std::vector<Module> modules);

}  // namespace svm::bytecode

namespace svm {
Program link_program(std::vector<bytecode::Module> modules);
}
