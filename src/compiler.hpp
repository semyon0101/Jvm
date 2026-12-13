#pragma once

#include <filesystem>
#include <iosfwd>

namespace svm {

struct HeapStatistics;

int run_source_file(const std::filesystem::path& entry, std::istream& input, std::ostream& output,
                    HeapStatistics* heap_statistics = nullptr);

}  // namespace svm
