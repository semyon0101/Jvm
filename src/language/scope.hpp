#pragma once

#include "language.hpp"

namespace svm::language {

struct Local {
    std::size_t index;
    TypeId type;
    bool check_on_read = false;
};

class Scopes {
public:
    explicit Scopes(const Parser& diagnostics) : diagnostics_(diagnostics) { open(); }

    void open() { scopes_.emplace_back(); }
    void close() { scopes_.pop_back(); }
    std::size_t local_count() const { return local_count_; }

    std::size_t temporary(const Token& token) { return allocate(token); }
    Local declare(const Token& name, TypeId type, bool check_on_read);
    const Local* find(const std::string& name) const;

private:
    std::size_t allocate(const Token& token);
    const Parser& diagnostics_;
    std::vector<std::map<std::string, Local>> scopes_;
    std::size_t local_count_ = 0;
};

}  // namespace svm::language
