#include "type.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <iterator>
#include <limits>
#include <ranges>
#include <stdexcept>

namespace tree {

TypeContext::TypeContext() {
    float_type_ = add_type(Type{.kind = TypeKind::Primitive,
                                .variable = {},
                                .primitive = PrimitiveType::Float,
                                .first = {},
                                .second = {},
                                .fields_begin = 0,
                                .fields_count = 0,
                                .alternatives_begin = 0,
                                .alternatives_count = 0});
    string_type_ = add_type(Type{.kind = TypeKind::Primitive,
                                 .variable = {},
                                 .primitive = PrimitiveType::String,
                                 .first = {},
                                 .second = {},
                                 .fields_begin = 0,
                                 .fields_count = 0,
                                 .alternatives_begin = 0,
                                 .alternatives_count = 0});
    bool_type_ = add_type(Type{.kind = TypeKind::Primitive,
                               .variable = {},
                               .primitive = PrimitiveType::Bool,
                               .first = {},
                               .second = {},
                               .fields_begin = 0,
                               .fields_count = 0,
                               .alternatives_begin = 0,
                               .alternatives_count = 0});
}

TypeId TypeContext::fresh_variable() {
    if (types_.size() >= std::numeric_limits<uint32_t>::max() ||
        substitutions_.size() >= std::numeric_limits<uint32_t>::max()) {
        throw std::length_error("TypeContext exceeds uint32_t range");
    }

    const TypeVarId variable{static_cast<uint32_t>(substitutions_.size())};
    substitutions_.push_back(TypeId{});

    return add_type(Type{.kind = TypeKind::Variable,
                         .variable = variable,
                         .primitive = {},
                         .first = {},
                         .second = {},
                         .fields_begin = 0,
                         .fields_count = 0,
                         .alternatives_begin = 0,
                         .alternatives_count = 0});
}

TypeId TypeContext::recursive() {
    return add_type(Type{.kind = TypeKind::Recursive,
                         .variable = {},
                         .primitive = {},
                         .first = {},
                         .second = {},
                         .fields_begin = 0,
                         .fields_count = 0,
                         .alternatives_begin = 0,
                         .alternatives_count = 0});
}

void TypeContext::set_recursive_body(TypeId recursive_id, TypeId body) {
    assert(recursive_id.valid());
    Type& type = types_[recursive_id.index];
    assert(type.kind == TypeKind::Recursive);
    assert(!type.first.valid());
    type.first = body;
}

bool TypeContext::recursive_resolved(TypeId recursive_id) const noexcept {
    assert(recursive_id.valid() && recursive_id.index < types_.size());
    const Type& type = types_[recursive_id.index];
    assert(type.kind == TypeKind::Recursive);
    return type.first.valid();
}

TypeId TypeContext::recursive_body(TypeId recursive_id) const noexcept {
    const Type& type = get(recursive_id);
    assert(type.kind == TypeKind::Recursive);
    return type.first;
}

TypeId TypeContext::function(TypeId parameter, TypeId result) {
    return add_type(Type{.kind = TypeKind::Function,
                         .variable = {},
                         .primitive = {},
                         .first = parameter,
                         .second = result,
                         .fields_begin = 0,
                         .fields_count = 0,
                         .alternatives_begin = 0,
                         .alternatives_count = 0});
}

TypeId TypeContext::tuple(std::span<const TypeId> element_types) {
    if (fields_.size() > std::numeric_limits<uint32_t>::max() - element_types.size()) {
        throw std::length_error("TypeContext tuple fields exceed uint32_t range");
    }

    const auto begin = static_cast<uint32_t>(fields_.size());
    std::ranges::transform(element_types, std::back_inserter(fields_), [](TypeId element_type) {
        return TypeField{.name = {}, .type = element_type};
    });

    return add_type(Type{.kind = TypeKind::Tuple,
                         .variable = {},
                         .primitive = {},
                         .first = {},
                         .second = {},
                         .fields_begin = begin,
                         .fields_count = static_cast<uint32_t>(element_types.size()),
                         .alternatives_begin = 0,
                         .alternatives_count = 0});
}

TypeId TypeContext::record(std::span<const TypeField> record_fields) {
    if (fields_.size() > std::numeric_limits<uint32_t>::max() - record_fields.size()) {
        throw std::length_error("TypeContext record fields exceed uint32_t range");
    }

    const auto begin = static_cast<uint32_t>(fields_.size());
    fields_.insert(fields_.end(), record_fields.begin(), record_fields.end());

    return add_type(Type{.kind = TypeKind::Record,
                         .variable = {},
                         .primitive = {},
                         .first = {},
                         .second = {},
                         .fields_begin = begin,
                         .fields_count = static_cast<uint32_t>(record_fields.size()),
                         .alternatives_begin = 0,
                         .alternatives_count = 0});
}

TypeId TypeContext::variant(std::span<const TypeId> variant_alternatives) {
    if (alternatives_.size() > std::numeric_limits<uint32_t>::max() - variant_alternatives.size()) {
        throw std::length_error("TypeContext variant alternatives exceed uint32_t range");
    }

    const auto begin = static_cast<uint32_t>(alternatives_.size());
    alternatives_.insert(alternatives_.end(),
                         variant_alternatives.begin(),
                         variant_alternatives.end());

    return add_type(Type{.kind = TypeKind::Variant,
                         .variable = {},
                         .primitive = {},
                         .first = {},
                         .second = {},
                         .fields_begin = 0,
                         .fields_count = 0,
                         .alternatives_begin = begin,
                         .alternatives_count = static_cast<uint32_t>(variant_alternatives.size())});
}

const Type& TypeContext::get(TypeId id) const noexcept {
    assert(id.valid() && id.index < types_.size());
    return types_[id.index];
}

TypeKind TypeContext::kind(TypeId id) const noexcept {
    return get(prune(id)).kind;
}

TypeId TypeContext::prune(TypeId id) const noexcept {
    return prune_impl(id);
}

std::span<const TypeField> TypeContext::fields(TypeId id) const noexcept {
    const Type& type = get(prune(id));
    assert(type.kind == TypeKind::Tuple || type.kind == TypeKind::Record);

    return std::span<const TypeField>(fields_).subspan(type.fields_begin, type.fields_count);
}

std::span<const TypeId> TypeContext::alternatives(TypeId id) const noexcept {
    const Type& type = get(prune(id));
    assert(type.kind == TypeKind::Variant);

    return std::span<const TypeId>(alternatives_)
        .subspan(type.alternatives_begin, type.alternatives_count);
}

std::optional<TypeError> TypeContext::unify(TypeId lhs, TypeId rhs) {
    std::vector<TypeVarId> changes;
    std::vector<uint64_t> active_pairs;
    const std::optional<TypeError> error = unify_impl(lhs, rhs, changes, active_pairs);

    if (error) {
        undo(changes);
    }

    return error;
}

TypeId TypeContext::add_type(const Type& type) {
    if (types_.size() >= std::numeric_limits<uint32_t>::max()) {
        throw std::length_error("TypeContext exceeds uint32_t range");
    }

    types_.push_back(type);
    return TypeId{static_cast<uint32_t>(types_.size() - 1)};
}

TypeId TypeContext::prune_impl(TypeId id) const noexcept {
    const Type& type = get(id);
    if (type.kind != TypeKind::Variable) {
        return id;
    }

    const TypeId substitution = substitutions_[type.variable.index];
    if (!substitution.valid()) {
        return id;
    }

    return prune_impl(substitution);
}

bool TypeContext::occurs(TypeVarId variable, TypeId id) const noexcept {
    std::vector<TypeId> pending{id};
    std::vector<uint8_t> seen(types_.size(), 0);

    while (!pending.empty()) {
        const TypeId current = prune(pending.back());
        pending.pop_back();

        if (current.index >= seen.size() || seen[current.index] != 0) {
            continue;
        }
        seen[current.index] = 1;

        const Type& type = get(current);
        switch (type.kind) {
            case TypeKind::Variable:
                if (type.variable == variable) {
                    return true;
                }
                break;

            case TypeKind::Primitive:
                break;

            case TypeKind::Function:
                pending.push_back(type.first);
                pending.push_back(type.second);
                break;

            case TypeKind::Tuple:
            case TypeKind::Record: {
                const auto current_fields = fields(current);
                std::ranges::transform(current_fields,
                                       std::back_inserter(pending),
                                       &TypeField::type);
                break;
            }

            case TypeKind::Variant: {
                const auto current_alternatives = alternatives(current);
                std::ranges::copy(current_alternatives, std::back_inserter(pending));
                break;
            }

            case TypeKind::Recursive:
                if (type.first.valid()) {
                    pending.push_back(type.first);
                }
                break;
        }
    }

    return false;
}

std::optional<TypeError> TypeContext::unify_variable(TypeVarId variable,
                                                     TypeId other,
                                                     std::vector<TypeVarId>& changes) {
    if (occurs(variable, other)) {
        return TypeError{.kind = TypeErrorKind::OccursCheck,
                         .lhs = TypeId{},
                         .rhs = other,
                         .field = {}};
    }

    bind(variable, other, changes);
    return std::nullopt;
}

std::optional<TypeError> TypeContext::unify_variant(TypeId variant_side,
                                                    TypeId other,
                                                    std::vector<TypeVarId>& changes,
                                                    std::vector<uint64_t>& active_pairs) {
    const std::vector<TypeId> choices(alternatives(variant_side).begin(),
                                      alternatives(variant_side).end());

    for (size_t i = choices.size(); i-- > 0;) {
        const size_t change_count = changes.size();
        auto candidate_error = unify_impl(choices[i], other, changes, active_pairs);
        if (!candidate_error) {
            return std::nullopt;
        }
        undo(std::vector<TypeVarId>(changes.begin() + static_cast<std::ptrdiff_t>(change_count),
                                    changes.end()));
        changes.resize(change_count);
    }

    return TypeError{.kind = TypeErrorKind::NoVariantAlternative,
                     .lhs = variant_side,
                     .rhs = other,
                     .field = {}};
}

std::optional<TypeError> TypeContext::unify_tuple(TypeId lhs,
                                                  TypeId rhs,
                                                  const Type& lhs_type,
                                                  const Type& rhs_type,
                                                  std::vector<TypeVarId>& changes,
                                                  std::vector<uint64_t>& active_pairs) {
    if (lhs_type.fields_count != rhs_type.fields_count) {
        return TypeError{.kind = TypeErrorKind::TupleArityMismatch,
                         .lhs = lhs,
                         .rhs = rhs,
                         .field = {}};
    }

    const auto lhs_fields = fields(lhs);
    const auto rhs_fields = fields(rhs);
    for (size_t i = 0; i < lhs_fields.size(); ++i) {
        auto error = unify_impl(lhs_fields[i].type, rhs_fields[i].type, changes, active_pairs);
        if (error) {
            return error;
        }
    }
    return std::nullopt;
}

std::optional<TypeError> TypeContext::unify_record(TypeId lhs,
                                                   TypeId rhs,
                                                   std::vector<TypeVarId>& changes,
                                                   std::vector<uint64_t>& active_pairs) {
    const auto lhs_fields = fields(lhs);
    const auto rhs_fields = fields(rhs);

    for (const TypeField& lhs_field : lhs_fields) {
        const auto rhs_it =
            std::ranges::find_if(rhs_fields, [name = lhs_field.name](const TypeField& field) {
                return field.name == name;
            });

        if (rhs_it == rhs_fields.end()) {
            return TypeError{.kind = TypeErrorKind::RecordFieldMismatch,
                             .lhs = lhs,
                             .rhs = rhs,
                             .field = lhs_field.name};
        }

        auto error = unify_impl(lhs_field.type, rhs_it->type, changes, active_pairs);
        if (error) {
            return error;
        }
    }

    if (lhs_fields.size() != rhs_fields.size()) {
        const auto missing_it = std::ranges::find_if(rhs_fields, [&](const TypeField& rhs_field) {
            return std::ranges::find_if(lhs_fields,
                                        [name = rhs_field.name](const TypeField& field) {
                                            return field.name == name;
                                        }) == lhs_fields.end();
        });

        return TypeError{.kind = TypeErrorKind::RecordArityMismatch,
                         .lhs = lhs,
                         .rhs = rhs,
                         .field = missing_it == rhs_fields.end() ? NameId{} : missing_it->name};
    }

    return std::nullopt;
}

std::optional<TypeError> TypeContext::unify_same_kind(TypeId lhs,
                                                      TypeId rhs,
                                                      const Type& lhs_type,
                                                      const Type& rhs_type,
                                                      std::vector<TypeVarId>& changes,
                                                      std::vector<uint64_t>& active_pairs) {
    switch (lhs_type.kind) {
        case TypeKind::Variable:
            assert(false && "variables handled above");
            return std::nullopt;

        case TypeKind::Primitive:
            if (lhs_type.primitive != rhs_type.primitive) {
                return TypeError{.kind = TypeErrorKind::PrimitiveMismatch,
                                 .lhs = lhs,
                                 .rhs = rhs,
                                 .field = {}};
            }
            return std::nullopt;

        case TypeKind::Function: {
            auto error = unify_impl(lhs_type.first, rhs_type.first, changes, active_pairs);
            if (!error) {
                error = unify_impl(lhs_type.second, rhs_type.second, changes, active_pairs);
            }
            return error;
        }

        case TypeKind::Tuple:
            return unify_tuple(lhs, rhs, lhs_type, rhs_type, changes, active_pairs);

        case TypeKind::Record:
            return unify_record(lhs, rhs, changes, active_pairs);

        case TypeKind::Variant:
        case TypeKind::Recursive:
            return std::nullopt;
    }

    return std::nullopt;
}

std::optional<TypeError> TypeContext::unify_impl(TypeId lhs,
                                                 TypeId rhs,
                                                 std::vector<TypeVarId>& changes,
                                                 std::vector<uint64_t>& active_pairs) {
    lhs = prune(lhs);
    rhs = prune(rhs);

    if (lhs == rhs) {
        return std::nullopt;
    }

    const uint64_t pair_key = (static_cast<uint64_t>(lhs.index) << 32U) | rhs.index;
    if (std::ranges::find(active_pairs, pair_key) != active_pairs.end()) {
        return std::nullopt;
    }

    const Type& lhs_type = get(lhs);
    const Type& rhs_type = get(rhs);

    if (lhs_type.kind == TypeKind::Variable) {
        return unify_variable(lhs_type.variable, rhs, changes);
    }

    if (rhs_type.kind == TypeKind::Variable) {
        return unify_variable(rhs_type.variable, lhs, changes);
    }

    if (lhs_type.kind == TypeKind::Recursive && !lhs_type.first.valid()) {
        return std::nullopt;
    }

    if (rhs_type.kind == TypeKind::Recursive && !rhs_type.first.valid()) {
        return std::nullopt;
    }

    active_pairs.push_back(pair_key);

    std::optional<TypeError> error;
    if (lhs_type.kind == TypeKind::Recursive) {
        error = unify_impl(lhs_type.first, rhs, changes, active_pairs);
    } else if (rhs_type.kind == TypeKind::Recursive) {
        error = unify_impl(lhs, rhs_type.first, changes, active_pairs);
    } else if (lhs_type.kind == TypeKind::Variant) {
        error = unify_variant(lhs, rhs, changes, active_pairs);
    } else if (rhs_type.kind == TypeKind::Variant) {
        error = unify_impl(rhs, lhs, changes, active_pairs);
    } else if (lhs_type.kind != rhs_type.kind) {
        error = TypeError{.kind = TypeErrorKind::KindMismatch, .lhs = lhs, .rhs = rhs, .field = {}};
    } else {
        error = unify_same_kind(lhs, rhs, lhs_type, rhs_type, changes, active_pairs);
    }

    active_pairs.pop_back();
    return error;
}

void TypeContext::bind(TypeVarId variable, TypeId type, std::vector<TypeVarId>& changes) {
    substitutions_[variable.index] = type;
    changes.push_back(variable);
}

void TypeContext::undo(const std::vector<TypeVarId>& changes) noexcept {
    for (auto change : std::views::reverse(changes)) {
        substitutions_[change.index] = TypeId{};
    }
}

}  // namespace tree
