#pragma once

#include "value.hpp"

#include <unordered_map>

namespace svm::runtime {

struct HeapBlock {
    std::optional<std::size_t> class_id;
    std::vector<Value> cells;
    std::optional<std::size_t> element_type;
    bool marked = false;
    HeapBlock* mark_next = nullptr;
};

struct Frame;

class Heap {
public:
    Heap(std::span<const Class> classes, std::span<const ArrayElement> elements);
    bool collection_due() const { return allocation_budget_ == 0; }
    void collect(std::span<const Value> globals, std::span<const Frame> frames, HeapStatistics* statistics);
    Reference allocate(Word length, std::optional<std::size_t> element_type = std::nullopt);
    Reference allocate_object(std::size_t class_id, std::size_t field_count);
    void release(Value value);
    Word length(Value value);
    void check_array_type(Value value, std::size_t element);
    bool is_array(Value value, std::optional<std::size_t> element = std::nullopt);
    Value read_cell(Value reference, Word index);
    void write_cell(Value reference, Word index, Value value);
    HeapBlock& object(Value value, std::size_t class_index);
    bool is_instance(Value value, std::size_t class_index);
    bool valid_exception(Value value) const;
    bool matches_exception(Value value, ExceptionFilter filter) const;
    std::optional<std::string> reference_type(Reference reference) const;
    Value& field(Value value, const FieldRef& ref);

private:
    bool matches(const HeapBlock& storage, std::size_t expected) const;
    static std::size_t offset(const HeapBlock& storage, Word index);
    void check_element(Value value, std::optional<std::size_t> type);
    Reference allocate_block(std::optional<std::size_t> class_id, std::size_t size,
                             std::optional<std::size_t> element_type = std::nullopt);
    static std::uint64_t reference_id(Value value);
    HeapBlock& block(Value value);
    HeapBlock& array(Value value);

    std::span<const Class> classes_;
    std::span<const ArrayElement> elements_;
    static constexpr std::size_t minimum_budget = 32'768;
    std::size_t allocation_budget_ = minimum_budget;
    std::uint64_t next_id_ = 1;
    std::unordered_map<std::uint64_t, HeapBlock> blocks_;
};

}  // namespace svm::runtime
