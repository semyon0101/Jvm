#pragma once

#include "language.hpp"

#include <span>

namespace svm::language {

struct Local {
    std::size_t index;
    std::string type;
    bool check_on_read = false;
};

// Each declaration receives a stable frame slot. Closed scopes retain their reachable slot
// history so an exception handler can clear every slot in its protected region.
class Scopes {
public:
    explicit Scopes(const Parser& diagnostics) : diagnostics_(diagnostics) { open(); }

    void open() { scopes_.emplace_back(); }
    void close() { scopes_.pop_back(); }
    std::size_t depth() const { return scopes_.size(); }
    std::size_t local_count() const { return local_count_; }
    std::size_t mark() const { return reference_slots_.size(); }

    Local declare(const Token& name, std::string type, bool check_on_read, bool reachable);
    const Local* find(const std::string& name) const;
    std::vector<std::size_t> leaving(std::size_t depth) const;
    std::span<const std::size_t> since(std::size_t mark) const {
        return std::span(reference_slots_).subspan(mark);
    }

private:
    std::size_t allocate(const Token& token);
    const Parser& diagnostics_;
    std::vector<std::map<std::string, Local>> scopes_;
    std::vector<std::size_t> reference_slots_;
    std::size_t local_count_ = 0;
};

}  // namespace svm::language
