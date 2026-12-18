#pragma once

#include "language.hpp"
#include "module.hpp"

#include <set>

namespace svm::language {

std::set<const Class*> linked_types(const Modules& modules);
std::set<const Class*> exported_implementations(const Modules& modules, const std::set<const Class*>& linked);
bytecode::Module emit_module(const Module& module, Modules& modules, const std::set<const Class*>& visible,
                        const std::set<const Class*>& linked);

}  // namespace svm::language
