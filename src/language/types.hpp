#pragma once

#include "language.hpp"

namespace svm::language {

std::string class_name(const Class& type);
std::string specialization_symbol(std::string_view name, const std::vector<std::string>& arguments);
const Class* visible_class(const Modules& modules, const Module& module, std::string_view name);
std::string display_type(const Modules& modules, const std::string& type);
TypeId value_type(Modules& modules, const Module& module, std::string_view type,
                       const Token& where, const Parser& parser, const Class* owner = nullptr, std::size_t depth = 0);
const Class* base_of(const Modules& modules, const Class& type);
bool subtype(const Modules& modules, const TypeId& actual, const TypeId& expected);
std::string member_symbol(const Class& type, std::string_view kind, std::string_view name = {});
Function implicit_constructor(const Class& type);
bool has_instance_initializers(const Class& type);
void normalize_types(Modules& modules);

}  // namespace svm::language
