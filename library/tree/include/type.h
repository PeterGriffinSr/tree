#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

#include "name.h"

namespace tree {

struct TypeId {
    uint32_t index = std::numeric_limits<uint32_t>::max();

    [[nodiscard]] constexpr bool valid() const noexcept {
        return index != std::numeric_limits<uint32_t>::max();
    }

    friend constexpr bool operator==(TypeId, TypeId) = default;
};

struct TypeVarId {
    uint32_t index = std::numeric_limits<uint32_t>::max();

    [[nodiscard]] constexpr bool valid() const noexcept {
        return index != std::numeric_limits<uint32_t>::max();
    }

    friend constexpr bool operator==(TypeVarId, TypeVarId) = default;
};

enum class PrimitiveType : uint8_t {
    Float,
    String,
    Bool,
};

enum class TypeKind : uint8_t {
    Variable,
    Primitive,
    Function,
    Tuple,
    Record,
    Variant,
    Recursive,
};

struct TypeField {
    NameId name;
    TypeId type;
};

struct Type {
    TypeKind kind = TypeKind::Variable;
    TypeVarId variable;
    PrimitiveType primitive{};
    TypeId first;
    TypeId second;
    uint32_t fields_begin = 0;
    uint32_t fields_count = 0;
    uint32_t alternatives_begin = 0;
    uint32_t alternatives_count = 0;
};

enum class TypeErrorKind : uint8_t {
    OccursCheck,
    PrimitiveMismatch,
    KindMismatch,
    TupleArityMismatch,
    RecordArityMismatch,
    RecordFieldMismatch,
    NoVariantAlternative,
};

struct TypeError {
    TypeErrorKind kind{};
    TypeId lhs;
    TypeId rhs;
    NameId field;
};

class TypeContext {
public:
    TypeContext();

    [[nodiscard]] TypeId fresh_variable();
    [[nodiscard]] TypeId recursive();
    void set_recursive_body(TypeId recursive_id, TypeId body);
    [[nodiscard]] bool recursive_resolved(TypeId recursive_id) const noexcept;
    [[nodiscard]] TypeId recursive_body(TypeId recursive_id) const noexcept;

    [[nodiscard]] TypeId float_type() const noexcept {
        return float_type_;
    }

    [[nodiscard]] TypeId string_type() const noexcept {
        return string_type_;
    }

    [[nodiscard]] TypeId bool_type() const noexcept {
        return bool_type_;
    }

    [[nodiscard]] TypeId function(TypeId parameter, TypeId result);
    [[nodiscard]] TypeId tuple(std::span<const TypeId> element_types);
    [[nodiscard]] TypeId record(std::span<const TypeField> record_fields);
    [[nodiscard]] TypeId variant(std::span<const TypeId> variant_alternatives);

    [[nodiscard]] const Type& get(TypeId id) const noexcept;
    [[nodiscard]] TypeKind kind(TypeId id) const noexcept;
    [[nodiscard]] TypeId prune(TypeId id) const noexcept;
    [[nodiscard]] std::span<const TypeField> fields(TypeId id) const noexcept;
    [[nodiscard]] std::span<const TypeId> alternatives(TypeId id) const noexcept;

    [[nodiscard]] std::optional<TypeError> unify(TypeId lhs, TypeId rhs);

private:
    [[nodiscard]] TypeId add_type(const Type& type);
    [[nodiscard]] TypeId prune_impl(TypeId id) const noexcept;
    [[nodiscard]] bool occurs(TypeVarId variable, TypeId id) const noexcept;
    [[nodiscard]] std::optional<TypeError> unify_variable(TypeVarId variable,
                                                          TypeId other,
                                                          std::vector<TypeVarId>& changes);
    [[nodiscard]] std::optional<TypeError> unify_variant(TypeId variant_side,
                                                         TypeId other,
                                                         std::vector<TypeVarId>& changes,
                                                         std::vector<uint64_t>& active_pairs);
    [[nodiscard]] std::optional<TypeError> unify_same_kind(TypeId lhs,
                                                           TypeId rhs,
                                                           const Type& lhs_type,
                                                           const Type& rhs_type,
                                                           std::vector<TypeVarId>& changes,
                                                           std::vector<uint64_t>& active_pairs);
    [[nodiscard]] std::optional<TypeError> unify_tuple(TypeId lhs,
                                                       TypeId rhs,
                                                       const Type& lhs_type,
                                                       const Type& rhs_type,
                                                       std::vector<TypeVarId>& changes,
                                                       std::vector<uint64_t>& active_pairs);
    [[nodiscard]] std::optional<TypeError> unify_record(TypeId lhs,
                                                        TypeId rhs,
                                                        std::vector<TypeVarId>& changes,
                                                        std::vector<uint64_t>& active_pairs);
    [[nodiscard]] std::optional<TypeError> unify_impl(TypeId lhs,
                                                      TypeId rhs,
                                                      std::vector<TypeVarId>& changes,
                                                      std::vector<uint64_t>& active_pairs);
    void bind(TypeVarId variable, TypeId type, std::vector<TypeVarId>& changes);
    void undo(const std::vector<TypeVarId>& changes) noexcept;

    std::vector<Type> types_;
    std::vector<TypeField> fields_;
    std::vector<TypeId> substitutions_;
    std::vector<TypeId> alternatives_;

    TypeId float_type_;
    TypeId string_type_;
    TypeId bool_type_;
};

}  // namespace tree
