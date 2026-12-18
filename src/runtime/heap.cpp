#include "heap.hpp"
#include "frame.hpp"

#include <algorithm>

namespace svm::runtime {

Heap::Heap(std::span<const Class> classes, std::span<const ArrayElement> elements)
    : classes_(classes), elements_(elements) {}

void Heap::collect(std::span<const Value> globals, std::span<const Frame> frames, HeapStatistics* statistics) {
    // Blocks form the worklist themselves, so collection can run even when
    // host allocations fail. No blocks are inserted or erased during marking.
    HeapBlock* pending = nullptr;
    const auto mark = [&](const Value& value) {
        if (const auto* reference = std::get_if<Reference>(&value)) {
            const auto block = blocks_.find(reference->id);
            if (block != blocks_.end() && !block->second.marked) {
                block->second.marked = true;
                block->second.mark_next = pending;
                pending = &block->second;
            }
        }
    };
    std::ranges::for_each(globals, mark);
    for (const auto& frame : frames) {
        for (const auto index : frame.live_locals()) {
            mark(frame.locals[index]);
        }
        std::ranges::for_each(frame.operands, mark);
        for (const auto& handler : frame.handlers) {
            std::ranges::for_each(handler.operands, mark);
        }
    }
    while (pending) {
        auto* block = pending;
        pending = block->mark_next;
        block->mark_next = nullptr;
        for (const auto& value : block->cells) {
            mark(value);
        }
    }

    const auto before = blocks_.size();
    std::size_t live_cost = 0;
    std::erase_if(blocks_, [](const auto& item) { return !item.second.marked; });
    for (auto& [id, block] : blocks_) {
        block.marked = false;
        live_cost += block.cells.size() + 1;
    }
    allocation_budget_ = std::max(minimum_budget, live_cost);
    if (statistics) {
        ++statistics->collections;
        statistics->reclaimed_blocks += before - blocks_.size();
    }
}

Reference Heap::allocate(Word length, std::optional<std::size_t> element_type) {
    constexpr Word limit = 65'536;
    if (length < 0 || length > limit) {
        throw Fault{FaultCode::Allocation, "heap allocation size must be between 0 and " + std::to_string(limit)};
    }
    return allocate_block(std::nullopt, static_cast<std::size_t>(length), element_type);
}

Reference Heap::allocate_object(std::size_t class_id, std::size_t field_count) {
    return allocate_block(class_id, field_count);
}

void Heap::release(Value value) {
    if (blocks_.erase(reference_id(value)) == 0) {
        throw Fault{FaultCode::InvalidReference, "invalid or freed heap reference"};
    }
}

Word Heap::length(Value value) {
    return static_cast<Word>(array(value).cells.size());
}

void Heap::check_array_type(Value value, std::size_t element) {
    if (array(value).element_type != element) {
        throw Fault{FaultCode::InvalidType, "array has a different element type"};
    }
}

bool Heap::is_array(Value value, std::optional<std::size_t> element) {
    if (!std::holds_alternative<Reference>(value)) {
        return false;
    }
    const auto& storage = block(value);
    return !storage.class_id && (!element || storage.element_type == element);
}

Value Heap::read_cell(Value reference, Word index) {
    const auto& storage = array(reference);
    const auto value = storage.cells[offset(storage, index)];
    check_element(value, storage.element_type);
    return value;
}

void Heap::write_cell(Value reference, Word index, Value value) {
    auto& storage = array(reference);
    const auto position = offset(storage, index);
    check_element(value, storage.element_type);
    storage.cells[position] = value;
}

HeapBlock& Heap::object(Value value, std::size_t class_index) {
    auto& storage = block(value);
    if (matches(storage, class_index)) {
        return storage;
    }
    throw Fault{FaultCode::InvalidType, "expected an object of the specified class"};
}

bool Heap::is_instance(Value value, std::size_t class_index) {
    return std::holds_alternative<Reference>(value) && matches(block(value), class_index);
}

bool Heap::valid_exception(Value value) const {
    const auto* ref = std::get_if<Reference>(&value);
    return !ref || blocks_.contains(ref->id);
}

bool Heap::matches_exception(Value value, ExceptionFilter filter) const {
    if (filter.kind == ExceptionKind::Any) {
        return true;
    }
    const auto* ref = std::get_if<Reference>(&value);
    if (!ref) {
        return filter.kind == ExceptionKind::Integer
            || (filter.kind == ExceptionKind::Fault && std::holds_alternative<FaultCode>(value));
    }
    const auto found = blocks_.find(ref->id);
    if (found == blocks_.end()) {
        return false;
    }
    const auto& storage = found->second;
    switch (filter.kind) {
        case ExceptionKind::Object: return matches(storage, filter.index);
        case ExceptionKind::Array: return !storage.class_id;
        case ExceptionKind::TypedArray: return !storage.class_id && storage.element_type == filter.index;
        default: return false;
    }
}

std::optional<std::string> Heap::reference_type(Reference reference) const {
    const auto id = reference.id;
    const auto found = blocks_.find(id);
    if (found == blocks_.end()) {
        return std::nullopt;
    }
    const auto& storage = found->second;
    const auto class_display = [&](std::size_t id) -> const std::string& {
        const auto& type = classes_[id];
        return type.display_name.empty() ? type.name : type.display_name;
    };
    std::string type;
    if (storage.class_id) {
        type = class_display(*storage.class_id);
    } else if (storage.element_type) {
        auto element = elements_[*storage.element_type];
        std::size_t dimensions = 1;
        while (element.kind == ElementKind::TypedArray) {
            ++dimensions;
            element = elements_[element.index];
        }
        switch (element.kind) {
            case ElementKind::Integer: type = "int"; break;
            case ElementKind::Fault: type = "fault"; break;
            case ElementKind::Object: type = class_display(element.index); break;
            case ElementKind::Array: type = "array"; break;
            case ElementKind::TypedArray: break;
        }
        while (dimensions-- > 0) {
            type += "[]";
        }
    } else {
        type = "array";
    }
    return type;
}

Value& Heap::field(Value value, const FieldRef& ref) {
    return object(value, ref.class_index).cells[ref.field_index];
}

bool Heap::matches(const HeapBlock& storage, std::size_t expected) const {
    for (auto type = storage.class_id; type; type = classes_[*type].base) {
        const auto& interfaces = classes_[*type].interfaces;
        if (*type == expected || std::ranges::find(interfaces, expected) != interfaces.end()) {
            return true;
        }
    }
    return false;
}

std::size_t Heap::offset(const HeapBlock& storage, Word index) {
    if (index < 0 || std::cmp_greater_equal(index, storage.cells.size())) {
        throw Fault{FaultCode::HeapIndex, "heap index out of range: " + std::to_string(index)};
    }
    return static_cast<std::size_t>(index);
}

void Heap::check_element(Value value, std::optional<std::size_t> type) {
    if (!type) {
        return;
    }
    const auto& element = elements_[*type];
    switch (element.kind) {
        case ElementKind::Integer:
            if (!is_integer(value)) {
                throw Fault{FaultCode::InvalidType, "array element must be an integer"};
            }
            break;
        case ElementKind::Fault:
            if (!std::holds_alternative<FaultCode>(value)) {
                throw Fault{FaultCode::InvalidType, "array element must be a system fault"};
            }
            break;
        case ElementKind::Object:
            object(value, element.index);
            break;
        case ElementKind::Array:
            array(value);
            break;
        case ElementKind::TypedArray:
            check_array_type(value, element.index);
            break;
    }
}

Reference Heap::allocate_block(std::optional<std::size_t> class_id, std::size_t size,
                             std::optional<std::size_t> element_type) {
    if (next_id_ == 0) {
        throw Fault{FaultCode::Allocation, "heap reference space exhausted"};
    }
    const Reference reference{next_id_};
    blocks_.emplace(reference.id, HeapBlock{class_id, std::vector<Value>(size), element_type});
    allocation_budget_ -= std::min(allocation_budget_, size + 1);
    ++next_id_;
    return reference;
}

std::uint64_t Heap::reference_id(Value value) {
    if (const auto* reference = std::get_if<Reference>(&value)) {
        return reference->id;
    }
    throw Fault{FaultCode::InvalidType, "expected a heap reference"};
}

HeapBlock& Heap::block(Value value) {
    const auto it = blocks_.find(reference_id(value));
    if (it == blocks_.end()) {
        throw Fault{FaultCode::InvalidReference, "invalid or freed heap reference"};
    }
    return it->second;
}

HeapBlock& Heap::array(Value value) {
    auto& storage = block(value);
    if (storage.class_id.has_value()) {
        throw Fault{FaultCode::InvalidType, "expected an array"};
    }
    return storage;
}

}  // namespace svm::runtime
