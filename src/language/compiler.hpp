#pragma once

#include "module.hpp"

#include <filesystem>
#include <iosfwd>

namespace svm {

std::vector<bytecode::Module> compile_source_modules(const std::filesystem::path& entry);
Program compile_source_file(const std::filesystem::path& entry);

int run_source_file(const std::filesystem::path& entry, std::istream& input, std::ostream& output,
                    HeapStatistics* heap_statistics = nullptr);

}  // namespace svm
