#include "resolution.hpp"

namespace svm::language::detail {
void Resolver::require_type(const TypeId& expected, const TypeId& actual, const Token& where) const {
    if (expected.is_any() || actual.is_any() || subtype(modules_, actual, expected)) return;
    parser_.error(where, "expected " + display_type(modules_, expected.spelling()) + ", got " + display_type(modules_, actual.spelling()));
}

bool Resolver::can_access(const Class& declaring, Access visibility) const {
    return visibility == Access::Public || owner_ == &declaring
        || (visibility == Access::Protected && owner_
            && subtype(modules_, class_name(*owner_), class_name(declaring)));
}

void Resolver::access(const Class& declaring, Access visibility, const Token& where) const {
    if (!can_access(declaring, visibility)) {
        parser_.error(where, "member of '" + declaring.name.text + "' is not accessible");
    }
}

MemberCandidate Resolver::select(const std::vector<MemberCandidate>& candidates,
                                       const std::vector<TypeId>& actual, const Token& where) const {
    const auto parameter = [&](const Function& function, std::size_t i) {
        const auto& item = function.parameters[i];
        return item.type;
    };
    const auto accepts = [&](const TypeId& given, const TypeId& expected) {
        return given.is_any() || expected.is_any() || subtype(modules_, given, expected);
    };
    std::vector<MemberCandidate> applicable;
    const MemberCandidate* inaccessible = nullptr;
    for (const auto& candidate : candidates) {
        if (candidate.function->parameters.size() != actual.size()) {
            continue;
        }
        bool compatible = true;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            compatible = compatible && accepts(actual[i], parameter(*candidate.function, i));
        }
        if (!compatible) {
            continue;
        }
        if (can_access(*candidate.owner, candidate.function->modifiers.access)) {
            applicable.push_back(candidate);
        } else if (!inaccessible) {
            inaccessible = &candidate;
        }
    }
    if (applicable.empty()) {
        if (inaccessible) {
            access(*inaccessible->owner, inaccessible->function->modifiers.access, where);
        }
        parser_.error(where, "no matching overload for '" + where.text + "'");
    }
    for (const auto& candidate : applicable) {
        bool best = true;
        for (const auto& other : applicable) {
            if (candidate.function == other.function) {
                continue;
            }
            bool narrower = false;
            for (std::size_t i = 0; i < actual.size(); ++i) {
                const auto left = parameter(*candidate.function, i);
                const auto right = parameter(*other.function, i);
                if (actual[i].is_any()) {
                    best = best && (left.is_any() || left == right);
                } else {
                    best = best && (right.is_any() || (!left.is_any() && subtype(modules_, left, right)));
                }
                narrower = narrower || left != right;
            }
            best = best && narrower;
        }
        if (best) {
            return candidate;
        }
    }
    parser_.error(where, "ambiguous overload for '" + where.text + "'");
}

} // namespace svm::language::detail
