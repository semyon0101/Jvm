#pragma once

#include "program.hpp"

#include <filesystem>
#include <iosfwd>

namespace svm {

std::vector<std::filesystem::path> compile_source_files(const std::filesystem::path& entry,
                                                       const std::filesystem::path& directory);
Program compile_source_file(const std::filesystem::path& entry);

int run_source_file(const std::filesystem::path& entry, std::istream& input, std::ostream& output,
                    HeapStatistics* heap_statistics = nullptr);

}  // namespace svm
