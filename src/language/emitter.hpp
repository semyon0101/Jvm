#pragma once

#include "language.hpp"
#include "lowered.hpp"
#include <iosfwd>

#include <set>

namespace svm::language {

std::set<const Class*> linked_types(const Modules& modules);
std::set<const Class*> exported_implementations(const Modules& modules, const std::set<const Class*>& linked);
detail::LoweredModule lower_module(const Module& module, Modules& modules);
void emit_module(std::ostream& output, const Module& module, const Modules& modules,
                 const detail::LoweredModule& lowered,
                 const std::set<const Class*>& visible, const std::set<const Class*>& linked);

}  // namespace svm::language
