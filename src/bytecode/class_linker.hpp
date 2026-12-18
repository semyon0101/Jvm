#pragma once

#include "module.hpp"
#include <map>
#include <set>

namespace svm::bytecode {

struct MemberIndex {
    std::size_t target;
    std::optional<std::size_t> reference;
};

struct ClassIndex {
    std::size_t id;
    std::map<std::string, MemberIndex> fields;
    std::map<std::string, MemberIndex> methods;
};

struct ClassDeclaration {
    const Module& module;
    const ParsedClass& parsed;
};

void build_class_layouts(std::vector<Class>& classes, const std::vector<ClassDeclaration>& declarations,
                         std::map<std::string, ClassIndex>& indices, const std::vector<Function>& functions,
                         const std::set<std::string>& exported_types);
void validate_concrete_classes(const std::vector<Class>& classes, const std::vector<ClassDeclaration>& declarations,
                               const std::map<std::string, ClassIndex>& indices, const std::vector<Function>& functions);
} // namespace svm::bytecode
