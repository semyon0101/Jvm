#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace svm::language {

// A value-semantic type identity. Primitive kinds are explicit; nominal and
// array identities use their canonical spelling, independently of module order.
enum class TypeKind { Any, Integer, Fault, Array, TypedArray, Named };

class TypeId {
public:
    TypeId() = default;
    TypeId(const char* spelling) : TypeId(std::string_view(spelling)) {}
    TypeId(std::string_view spelling) : spelling_(spelling.empty() ? "any" : spelling), kind_(classify(spelling_)) {}
    TypeId(const std::string& spelling) : TypeId(std::string_view(spelling)) {}

    TypeKind kind() const { return kind_; }
    bool is_any() const { return kind_ == TypeKind::Any; }
    bool is_typed_array() const { return kind_ == TypeKind::TypedArray; }
    const std::string& spelling() const { return spelling_; }
    TypeId element() const {
        if (!is_typed_array()) throw std::logic_error("expected a typed array type");
        return TypeId(std::string_view(spelling_).substr(0, spelling_.size() - 2));
    }
    TypeId array_of() const { return is_any() ? TypeId("array") : TypeId(spelling_ + "[]"); }
    bool operator==(const TypeId&) const = default;

private:
    static TypeKind classify(std::string_view spelling) {
        if (spelling == "any") return TypeKind::Any;
        if (spelling == "int") return TypeKind::Integer;
        if (spelling == "fault") return TypeKind::Fault;
        if (spelling == "array") return TypeKind::Array;
        if (spelling.ends_with("[]")) return TypeKind::TypedArray;
        return TypeKind::Named;
    }
    std::string spelling_ = "any";
    TypeKind kind_ = TypeKind::Any;
};

} // namespace svm::language
