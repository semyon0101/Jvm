#include "compiler.hpp"
#include "heap.hpp"
#include "source_fixture.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <new>
#include <sstream>

namespace {
// This replacement is confined to a separate test executable. A failure is
// injected once, leaving the rest of the interpreter available for recovery.
thread_local long fail_after = -1;

struct FailAllocation {
    explicit FailAllocation(long index) { fail_after = index; }
    ~FailAllocation() { fail_after = -1; }
};
}

void* operator new(std::size_t size) {
    if (fail_after >= 0 && fail_after-- == 0) throw std::bad_alloc{};
    if (void* pointer = std::malloc(size == 0 ? 1 : size)) return pointer;
    throw std::bad_alloc{};
}
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new(size); } catch (...) { return nullptr; }
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try { return ::operator new[](size); } catch (...) { return nullptr; }
}
void operator delete(void* pointer, const std::nothrow_t&) noexcept { std::free(pointer); }
void operator delete[](void* pointer, const std::nothrow_t&) noexcept { std::free(pointer); }

TEST_CASE("Static initialization remains consistent if an allocation fails", "[review][oom]") {
    const svm::test::Sources sources;
    const auto entry = sources.write("entry.sl", R"(class A { static field x: int = 123; static fn get() -> int { return A.x; } }
fn main() {
    try { print(A.get()); } catch (e: fault) { print(e); }
    try { print(A.get()); } catch (e: fault) { print(e); }
})");
    const auto program = svm::compile_source_file(entry);
    bool caught = false;
    bool recovered = false;
    for (long allocation = 0; allocation < 128; ++allocation) {
        std::istringstream input;
        std::ostringstream output;
        try {
            int status;
            { const FailAllocation failure(allocation); status = svm::run(program, input, output); }
            CAPTURE(allocation);
            CHECK(status == 0);
            const auto text = output.str();
            CHECK((text == "123\n123\n" || text == "-7\n123\n" || text == "-7\n-7\n" || text == "123\n-7\n"));
            caught = caught || text.find("-7") != std::string::npos;
            recovered = recovered || text == "-7\n123\n";
        } catch (const std::bad_alloc&) {
            // Startup or handler registration can fail before the handler exists.
        }
    }
    CHECK(caught);
    CHECK(recovered);
}

TEST_CASE("Mark and sweep uses no host allocation during collection", "[review][oom][gc]") {
    svm::runtime::Heap heap({}, {});
    const auto live = heap.allocate(1);
    const auto child = heap.allocate(1);
    heap.write_cell(live, 0, child);
    heap.allocate(1);
    const svm::runtime::Value roots[] = {live};
    svm::HeapStatistics statistics;
    {
        const FailAllocation failure(0);
        heap.collect(roots, {}, &statistics);
    }
    CHECK(statistics.reclaimed_blocks == 1);
    CHECK(heap.read_cell(live, 0) == svm::runtime::Value(child));
    CHECK(heap.length(child) == 1);
}
