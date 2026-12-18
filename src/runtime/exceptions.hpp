#pragma once

#include "frame.hpp"
#include "heap.hpp"

namespace svm::runtime {
bool dispatch_exception(std::vector<Frame>& frames, const Heap& heap, Value exception);
[[noreturn]] void uncaught(const std::vector<Frame>& frames, const Heap& heap, Value exception,
                           const Site& site, std::string_view detail = {});
} // namespace svm::runtime
