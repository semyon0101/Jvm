#include "scope.hpp"

namespace svm::language {

std::size_t Scopes::allocate(const Token& token) {
    if (local_count_ == 65'536) {
        diagnostics_.error(token, "too many local variables");
    }
    return local_count_++;
}

Local Scopes::declare(const Token& name, std::string type, bool check_on_read) {
    auto& scope = scopes_.back();
    if (scope.contains(name.text)) {
        diagnostics_.error(name, "duplicate local '" + name.text + "'");
    }
    Local local{allocate(name), std::move(type), check_on_read};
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

}  // namespace svm::language
