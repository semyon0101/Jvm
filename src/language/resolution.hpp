#pragma once

#include "types.hpp"

namespace svm::language::detail {
struct MemberCandidate {
    const Class* owner;
    const Function* function;
};

// Pure semantic resolution: no instructions, local allocation or imports.
class Resolver {
public:
    Resolver(const Modules& modules, const Class* owner, const Parser& parser)
        : modules_(modules), owner_(owner), parser_(parser) {}
    void require_type(const TypeId& expected, const TypeId& actual, const Token& where) const;
    bool can_access(const Class& declaring, Access visibility) const;
    void access(const Class& declaring, Access visibility, const Token& where) const;
    MemberCandidate select(const std::vector<MemberCandidate>& candidates,
                           const std::vector<TypeId>& actual, const Token& where) const;
private:
    const Modules& modules_;
    const Class* owner_;
    const Parser& parser_;
};
} // namespace svm::language::detail
