#pragma once

#include "language.hpp"
#include <iosfwd>

namespace svm::language {

Module read_external_api(const std::filesystem::path& path);
void write_external_api(std::ostream& output, const Module& module);
void validate_external_api(const Modules& modules, bool check_signatures);

} // namespace svm::language
