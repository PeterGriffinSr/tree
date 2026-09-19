#include "framework.h"

#include <array>
#include "type.h"

namespace {

using tree::NameId;
using tree::TypeContext;
using tree::TypeErrorKind;
using tree::TypeField;
using tree::TypeId;
using tree::TypeKind;

TEST(fresh_type_variables_are_distinct) {
    TypeContext types;

    const TypeId lhs = types.fresh_variable();
    const TypeId rhs = types.fresh_variable();

    CHECK(lhs != rhs);
    CHECK(types.kind(lhs) == TypeKind::Variable);
    CHECK(types.kind(rhs) == TypeKind::Variable);
}

TEST(unification_binds_a_type_variable_to_a_primitive) {
    TypeContext types;
    const TypeId variable = types.fresh_variable();

    CHECK(!types.unify(variable, types.float_type()));
    CHECK(types.prune(variable) == types.float_type());
}

TEST(unification_binds_function_components) {
    TypeContext types;
    const TypeId parameter = types.fresh_variable();
    const TypeId result = types.fresh_variable();
    const TypeId inferred = types.function(parameter, result);
    const TypeId expected = types.function(types.string_type(), types.bool_type());

    CHECK(!types.unify(inferred, expected));
    CHECK(types.prune(parameter) == types.string_type());
    CHECK(types.prune(result) == types.bool_type());
}

TEST(occurs_check_rejects_recursive_types) {
    TypeContext types;
    const TypeId variable = types.fresh_variable();
    const TypeId function = types.function(variable, types.float_type());

    const auto error = types.unify(variable, function);

    CHECK(error.has_value());
    CHECK(error->kind == TypeErrorKind::OccursCheck);
    CHECK(types.prune(variable) == variable);
}

TEST(unification_rolls_back_on_nested_failure) {
    TypeContext types;
    const TypeId variable = types.fresh_variable();
    const std::array<TypeId, 2> lhs_fields{variable, types.float_type()};
    const std::array<TypeId, 2> rhs_fields{types.string_type(), types.string_type()};
    const TypeId lhs = types.tuple(lhs_fields);
    const TypeId rhs = types.tuple(rhs_fields);

    const auto error = types.unify(lhs, rhs);

    CHECK(error.has_value());
    CHECK(error->kind == TypeErrorKind::PrimitiveMismatch);
    CHECK(types.prune(variable) == variable);
    CHECK(!types.unify(variable, types.bool_type()));
}

TEST(tuple_types_unify_element_by_element) {
    TypeContext types;
    const TypeId first = types.fresh_variable();
    const TypeId second = types.fresh_variable();
    const std::array<TypeId, 2> lhs_fields{first, second};
    const std::array<TypeId, 2> rhs_fields{types.float_type(), types.string_type()};

    const TypeId lhs = types.tuple(lhs_fields);
    const TypeId rhs = types.tuple(rhs_fields);

    CHECK(!types.unify(lhs, rhs));
    CHECK(types.prune(first) == types.float_type());
    CHECK(types.prune(second) == types.string_type());
}

TEST(record_types_require_the_same_field_names) {
    TypeContext types;
    const NameId x{0};
    const NameId y{1};
    const TypeField lhs_field{.name = x, .type = types.float_type()};
    const TypeField rhs_field{.name = y, .type = types.float_type()};

    const TypeId lhs = types.record(std::array{lhs_field});
    const TypeId rhs = types.record(std::array{rhs_field});

    const auto error = types.unify(lhs, rhs);

    CHECK(error.has_value());
    CHECK(error->kind == TypeErrorKind::RecordFieldMismatch);
    CHECK(error->field == x);
}

TEST(record_types_unify_field_types) {
    TypeContext types;
    const NameId x{0};
    const TypeId variable = types.fresh_variable();
    const TypeField lhs_field{.name = x, .type = variable};
    const TypeField rhs_field{.name = x, .type = types.bool_type()};

    const TypeId lhs = types.record(std::array{lhs_field});
    const TypeId rhs = types.record(std::array{rhs_field});

    CHECK(!types.unify(lhs, rhs));
    CHECK(types.prune(variable) == types.bool_type());
}

}  // namespace
