#pragma once

#include "program.hpp"

#include <filesystem>
#include <iosfwd>

namespace svm {

std::vector<std::filesystem::path> compile_source_files(const std::filesystem::path& entry,
                                                       const std::filesystem::path& directory,
                                                       std::span<const char* const> external_modules = {});
Program compile_source_file(const std::filesystem::path& entry,
                            std::span<const char* const> external_modules = {});

int run_source_file(const std::filesystem::path& entry, std::istream& input, std::ostream& output,
                    HeapStatistics* heap_statistics = nullptr,
                    std::span<const char* const> external_modules = {});

}  // namespace svm
