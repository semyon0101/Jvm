#include "scope.hpp"

namespace svm::language {

std::size_t Scopes::allocate(const Token& token) {
    if (local_count_ == 65'536) {
        diagnostics_.error(token, "too many local variables");
    }
    return local_count_++;
}

Local Scopes::declare(const Token& name, std::string type, bool check_on_read, bool reachable) {
    auto& scope = scopes_.back();
    if (scope.contains(name.text)) {
        diagnostics_.error(name, "duplicate local '" + name.text + "'");
    }
    Local local{allocate(name), std::move(type), check_on_read};
    if (reachable && local.type != "int") {
        reference_slots_.push_back(local.index);
    }
    scope.emplace(name.text, local);
    return local;
}

const Local* Scopes::find(const std::string& name) const {
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
        if (const auto found = scope->find(name); found != scope->end()) {
            return &found->second;
        }
    }
    return nullptr;
}

std::vector<std::size_t> Scopes::leaving(std::size_t depth) const {
    std::vector<std::size_t> result;
    for (auto i = depth; i < scopes_.size(); ++i) {
        for (const auto& [name, local] : scopes_[i]) {
            if (local.type != "int") {
                result.push_back(local.index);
            }
        }
    }
    return result;
}

}  // namespace svm::language
