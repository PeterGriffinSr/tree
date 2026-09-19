#include "infer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "ast.h"
#include "diagnostic.h"
#include "name.h"
#include "resolver.h"
#include "span.h"

namespace {

using ExprValue = decltype(tree::Expr::value);

class Inferencer final {
public:
    Inferencer(const tree::Program& program,
               const tree::Resolution& resolution,
               tree::DiagnosticEngine& diagnostics)
        : program_(program)
        , arena_(program.arena)
        , resolution_(resolution)
        , diagnostics_(diagnostics) {
        result_.expression_types.assign(arena_.expr_count(), tree::TypeId{});
        result_.pattern_types.assign(arena_.pattern_count(), tree::TypeId{});
        result_.binding_schemes.resize(resolution_.bindings.size());
    }

    tree::TypeInference run() {
        for (const auto& group : resolution_.binding_groups) {
            infer_binding_group(group);
        }

        for (const tree::ExprId expr : program_.exprs) {
            if (!result_.expression_types[expr.index].valid()) {
                (void)infer_expr(expr);
            }
        }

        return std::move(result_);
    }

private:
    const tree::Program& program_;
    const tree::Arena& arena_;
    const tree::Resolution& resolution_;
    tree::DiagnosticEngine& diagnostics_;
    tree::TypeInference result_;
    std::unordered_set<uint32_t> inferred_owners_;

    [[nodiscard]] tree::TypeId fresh() {
        return result_.types.fresh_variable();
    }

    [[nodiscard]] bool is_function_value(tree::ExprId id) const {
        const auto& value = arena_.get(id).value;
        return std::holds_alternative<tree::Lambda>(value) ||
               std::holds_alternative<tree::MultiClauseLambda>(value);
    }

    [[nodiscard]] std::vector<tree::BindingId> owner_bindings(tree::ExprId owner) const {
        std::vector<tree::BindingId> bindings;
        for (std::size_t i = 0; i < resolution_.bindings.size(); ++i) {
            const auto& info = resolution_.bindings[i];
            if (info.top_level_expr == owner && (info.kind == tree::BindingKind::TopLevelValue ||
                                                 info.kind == tree::BindingKind::TopLevelFn)) {
                bindings.push_back(tree::BindingId{static_cast<uint32_t>(i)});
            }
        }
        return bindings;
    }

    void prepare_top_level_bindings(std::span<const tree::BindingId> bindings) {
        for (const tree::BindingId id : bindings) {
            if (result_.binding_schemes[id.index]) {
                continue;
            }

            const tree::BindingInfo& info = resolution_.get(id);
            if (info.kind == tree::BindingKind::TopLevelFn && info.top_level_expr.valid()) {
                const tree::Expr& owner = arena_.get(info.top_level_expr);
                const auto* binding = std::get_if<tree::Binding>(&owner.value);
                if (binding != nullptr && is_function_value(binding->value)) {
                    const auto* multi =
                        std::get_if<tree::MultiClauseLambda>(&arena_.get(binding->value).value);
                    const tree::TypeId parameter =
                        multi != nullptr ? result_.types.recursive() : fresh();
                    const tree::TypeId result =
                        multi != nullptr ? result_.types.recursive() : fresh();
                    result_.binding_schemes[id.index] =
                        tree::TypeScheme{.quantified = {},
                                         .type = result_.types.function(parameter, result)};
                    continue;
                }
            }

            result_.binding_schemes[id.index] = tree::TypeScheme{.quantified = {}, .type = fresh()};
        }
    }

    [[nodiscard]] tree::TypeId binding_type(const tree::BindingId id) const {
        const auto& scheme = result_.binding_schemes[id.index];
        if (!scheme) {
            throw std::logic_error("type inference binding has no scheme");
        }
        return scheme->type;
    }

    void infer_binding_group(std::span<const tree::BindingId> group) {
        std::vector<tree::ExprId> owners;
        std::unordered_set<uint32_t> owner_set;

        for (const tree::BindingId id : group) {
            const tree::BindingInfo& info = resolution_.get(id);
            if (!info.top_level_expr.valid()) {
                continue;
            }

            if (owner_set.insert(info.top_level_expr.index).second) {
                owners.push_back(info.top_level_expr);
            }
        }

        std::vector<tree::BindingId> all_owner_bindings;
        for (const tree::ExprId owner : owners) {
            const auto bindings = owner_bindings(owner);
            all_owner_bindings.insert(all_owner_bindings.end(), bindings.begin(), bindings.end());
        }
        prepare_top_level_bindings(all_owner_bindings);

        for (const tree::ExprId owner : owners) {
            if (inferred_owners_.contains(owner.index)) {
                continue;
            }
            infer_top_level_owner(owner);
            inferred_owners_.insert(owner.index);
        }

        for (const tree::BindingId id : group) {
            generalize_binding(id);
        }
    }

    void infer_top_level_owner(tree::ExprId owner) {
        const tree::Expr& expression = arena_.get(owner);
        const auto* binding = std::get_if<tree::Binding>(&expression.value);
        if (binding == nullptr) {
            (void)infer_expr(owner);
            return;
        }

        const auto bindings = owner_bindings(owner);
        const bool named_function =
            !bindings.empty() &&
            resolution_.get(bindings.front()).kind == tree::BindingKind::TopLevelFn &&
            is_function_value(binding->value);

        tree::TypeId value_type;
        if (named_function) {
            value_type = infer_function_value(arena_.get(binding->value).value,
                                              binding_type(bindings.front()));
        } else {
            value_type = infer_expr(binding->value);
        }

        if (named_function) {
            if (bindings.empty()) {
                return;
            }

            unify_or_report(
                binding->target.valid() ? expression.span : arena_.get(binding->value).span,
                binding_type(bindings.front()),
                value_type);
        } else {
            infer_pattern(binding->target, value_type);
        }

        result_.expression_types[owner.index] = value_type;
    }

    void generalize_binding(tree::BindingId id) {
        if (id.index >= result_.binding_schemes.size() || !result_.binding_schemes[id.index]) {
            return;
        }

        std::optional<tree::TypeScheme>& scheme_opt = result_.binding_schemes[id.index];
        if (!scheme_opt) {
            return;
        }

        tree::TypeScheme& scheme = *scheme_opt;
        scheme.type = result_.types.prune(scheme.type);
        const std::vector<tree::TypeVarId> env_free = environment_free_variables(id);

        std::vector<tree::TypeVarId> free;
        collect_free_variables(scheme.type, free);

        std::vector<tree::TypeVarId> quantified;
        std::ranges::copy_if(free,
                             std::back_inserter(quantified),
                             [&env_free](tree::TypeVarId variable) {
                                 return std::ranges::find(env_free, variable) == env_free.end();
                             });

        std::ranges::sort(quantified, [](tree::TypeVarId lhs, tree::TypeVarId rhs) {
            return lhs.index < rhs.index;
        });

        const auto unique_end = std::ranges::unique(quantified);
        quantified.erase(unique_end.begin(), unique_end.end());

        scheme.quantified = std::move(quantified);
    }

    [[nodiscard]] std::vector<tree::TypeVarId> environment_free_variables(
        tree::BindingId excluded) const {
        std::vector<tree::TypeVarId> free;
        for (uint32_t i = 0; i < result_.binding_schemes.size(); ++i) {
            if (i == excluded.index) {
                continue;
            }

            const std::optional<tree::TypeScheme>& scheme_opt = result_.binding_schemes[i];
            if (!scheme_opt) {
                continue;
            }

            const tree::BindingKind kind = resolution_.bindings[i].kind;
            if (kind == tree::BindingKind::Local || kind == tree::BindingKind::Parameter) {
                continue;
            }

            const tree::TypeScheme& scheme = *scheme_opt;
            std::vector<tree::TypeVarId> local;
            collect_free_variables(scheme.type, local);
            std::ranges::copy_if(local,
                                 std::back_inserter(free),
                                 [&scheme](tree::TypeVarId variable) {
                                     return std::ranges::find(scheme.quantified, variable) ==
                                            scheme.quantified.end();
                                 });
        }

        std::ranges::sort(free, [](tree::TypeVarId lhs, tree::TypeVarId rhs) {
            return lhs.index < rhs.index;
        });

        const auto unique_end = std::ranges::unique(free);
        free.erase(unique_end.begin(), unique_end.end());

        return free;
    }

    void collect_free_variables(tree::TypeId id, std::vector<tree::TypeVarId>& out) const {
        std::unordered_set<uint32_t> seen;
        collect_free_variables(id, out, seen);
    }

    void collect_free_variables(tree::TypeId id,
                                std::vector<tree::TypeVarId>& out,
                                std::unordered_set<uint32_t>& seen) const {
        const tree::TypeId resolved = result_.types.prune(id);
        if (!seen.insert(resolved.index).second) {
            return;
        }

        const tree::Type& type = result_.types.get(resolved);

        switch (type.kind) {
            case tree::TypeKind::Variable:
                out.push_back(type.variable);
                return;

            case tree::TypeKind::Primitive:
                return;

            case tree::TypeKind::Function:
                collect_free_variables(type.first, out, seen);
                collect_free_variables(type.second, out, seen);
                return;

            case tree::TypeKind::Tuple:
            case tree::TypeKind::Record:
                for (const tree::TypeField& field : result_.types.fields(resolved)) {
                    collect_free_variables(field.type, out, seen);
                }
                return;

            case tree::TypeKind::Variant:
                for (const tree::TypeId alternative : result_.types.alternatives(resolved)) {
                    collect_free_variables(alternative, out, seen);
                }
                return;

            case tree::TypeKind::Recursive:
                if (type.first.valid()) {
                    collect_free_variables(type.first, out, seen);
                }
                return;
        }
    }

    [[nodiscard]] tree::TypeId instantiate(const tree::TypeScheme& scheme) {
        return instantiate_impl(scheme, false);
    }

    [[nodiscard]] tree::TypeId instantiate_all(const tree::TypeScheme& scheme) {
        return instantiate_impl(scheme, true);
    }

    [[nodiscard]] tree::TypeId instantiate_impl(const tree::TypeScheme& scheme,
                                                bool all_free_variables) {
        std::vector<tree::TypeVarId> free;
        if (all_free_variables) {
            collect_free_variables(scheme.type, free);
        } else {
            free = scheme.quantified;
        }

        std::unordered_map<uint32_t, tree::TypeId> replacements;
        replacements.reserve(free.size());
        for (const tree::TypeVarId variable : free) {
            replacements.emplace(variable.index, fresh());
        }

        std::unordered_map<uint32_t, tree::TypeId> memo;
        memo.reserve(32);
        return copy_for_instantiation(scheme.type, replacements, memo);
    }

    [[nodiscard]] tree::TypeId copy_for_instantiation(
        tree::TypeId id,
        const std::unordered_map<uint32_t, tree::TypeId>& replacements,
        std::unordered_map<uint32_t, tree::TypeId>& memo) {
        const tree::TypeId resolved = result_.types.prune(id);

        if (const auto it = memo.find(resolved.index); it != memo.end()) {
            return it->second;
        }

        const tree::TypeKind kind = result_.types.get(resolved).kind;

        switch (kind) {
            case tree::TypeKind::Variable: {
                const tree::TypeVarId variable = result_.types.get(resolved).variable;
                const auto it = replacements.find(variable.index);
                return it == replacements.end() ? resolved : it->second;
            }

            case tree::TypeKind::Primitive: {
                const tree::PrimitiveType primitive = result_.types.get(resolved).primitive;
                switch (primitive) {
                    case tree::PrimitiveType::Float:
                        return result_.types.float_type();
                    case tree::PrimitiveType::String:
                        return result_.types.string_type();
                    case tree::PrimitiveType::Bool:
                        return result_.types.bool_type();
                }
                break;
            }

            case tree::TypeKind::Function: {
                const tree::TypeId first = result_.types.get(resolved).first;
                const tree::TypeId second = result_.types.get(resolved).second;
                const tree::TypeId parameter = copy_for_instantiation(first, replacements, memo);
                const tree::TypeId result = copy_for_instantiation(second, replacements, memo);
                const tree::TypeId copy = result_.types.function(parameter, result);
                memo.emplace(resolved.index, copy);
                return copy;
            }

            case tree::TypeKind::Tuple: {
                std::vector<tree::TypeId> field_types;
                std::ranges::transform(result_.types.fields(resolved),
                                       std::back_inserter(field_types),
                                       &tree::TypeField::type);

                std::vector<tree::TypeId> elements;
                elements.reserve(field_types.size());
                std::ranges::transform(
                    field_types,
                    std::back_inserter(elements),
                    [&](tree::TypeId field_type) {
                        return copy_for_instantiation(field_type, replacements, memo);
                    });
                const tree::TypeId copy = result_.types.tuple(elements);
                memo.emplace(resolved.index, copy);
                return copy;
            }

            case tree::TypeKind::Record: {
                std::vector<tree::TypeField> original_fields;
                std::ranges::copy(result_.types.fields(resolved),
                                  std::back_inserter(original_fields));

                std::vector<tree::TypeField> fields;
                fields.reserve(original_fields.size());
                std::ranges::transform(
                    original_fields,
                    std::back_inserter(fields),
                    [&](const tree::TypeField& field) {
                        return tree::TypeField{
                            .name = field.name,
                            .type = copy_for_instantiation(field.type, replacements, memo)};
                    });
                const tree::TypeId copy = result_.types.record(fields);
                memo.emplace(resolved.index, copy);
                return copy;
            }

            case tree::TypeKind::Variant: {
                std::vector<tree::TypeId> original_alternatives;
                std::ranges::copy(result_.types.alternatives(resolved),
                                  std::back_inserter(original_alternatives));

                std::vector<tree::TypeId> alternatives;
                alternatives.reserve(original_alternatives.size());
                std::ranges::transform(
                    original_alternatives,
                    std::back_inserter(alternatives),
                    [&](tree::TypeId alternative) {
                        return copy_for_instantiation(alternative, replacements, memo);
                    });
                const tree::TypeId copy = result_.types.variant(alternatives);
                memo.emplace(resolved.index, copy);
                return copy;
            }

            case tree::TypeKind::Recursive: {
                const tree::TypeId body_id = result_.types.get(resolved).first;
                const tree::TypeId copy = result_.types.recursive();
                memo.emplace(resolved.index, copy);
                if (body_id.valid()) {
                    const tree::TypeId body = copy_for_instantiation(body_id, replacements, memo);
                    result_.types.set_recursive_body(copy, body);
                }
                return copy;
            }
        }

        return resolved;
    }

    [[nodiscard]] tree::TypeId infer_expr(tree::ExprId id) {
        if (result_.expression_types[id.index].valid()) {
            return result_.expression_types[id.index];
        }

        const tree::Expr& expression = arena_.get(id);
        const tree::TypeId type = tree::match(
            expression.value,
            [&](const tree::FloatLiteral&) {
                return result_.types.float_type();
            },
            [&](const tree::StringLiteral&) {
                return result_.types.string_type();
            },
            [&](const tree::BoolLiteral&) {
                return result_.types.bool_type();
            },
            [&](const tree::Identifier&) {
                if (id.index >= resolution_.identifier_binding.size()) {
                    return fresh();
                }

                const tree::BindingId binding = resolution_.identifier_binding[id.index];
                if (!binding.valid() || binding.index >= result_.binding_schemes.size() ||
                    !result_.binding_schemes[binding.index]) {
                    return fresh();
                }

                const tree::BindingKind kind = resolution_.bindings[binding.index].kind;
                if (kind == tree::BindingKind::TopLevelFn) {
                    return instantiate_all(*result_.binding_schemes[binding.index]);
                }
                return instantiate(*result_.binding_schemes[binding.index]);
            },
            [&](const tree::TupleExpr& tuple) {
                bool record = false;
                for (const auto& field : tuple.fields) {
                    record = record || field.name.valid();
                }

                if (!record) {
                    std::vector<tree::TypeId> elements;
                    elements.reserve(tuple.fields.size());
                    std::ranges::transform(tuple.fields,
                                           std::back_inserter(elements),
                                           [&](const auto& field) {
                                               return infer_expr(field.value);
                                           });
                    return result_.types.tuple(elements);
                }

                std::vector<tree::TypeField> fields;
                fields.reserve(tuple.fields.size());
                for (const auto& field : tuple.fields) {
                    if (!field.name.valid()) {
                        diagnostics_.report(tree::Severity::Error,
                                            arena_.get(field.value).span,
                                            "record fields must be named");
                        continue;
                    }
                    fields.push_back(
                        tree::TypeField{.name = field.name, .type = infer_expr(field.value)});
                }
                return result_.types.record(fields);
            },
            [&](const tree::Call& call) {
                const tree::TypeId callee = infer_expr(call.callee);
                const tree::TypeId argument = infer_expr(call.arg);
                const tree::TypeId result = fresh();
                const tree::TypeId expected = result_.types.function(argument, result);
                unify_or_report(expression.span, callee, expected);
                return result;
            },
            [&](const tree::BinaryExpr& binary) {
                const tree::TypeId lhs = infer_expr(binary.lhs);
                const tree::TypeId rhs = infer_expr(binary.rhs);

                switch (binary.op) {
                    case tree::BinaryOp::Add:
                    case tree::BinaryOp::Sub:
                    case tree::BinaryOp::Mul:
                    case tree::BinaryOp::Div:
                    case tree::BinaryOp::Mod:
                        unify_or_report(expression.span, lhs, result_.types.float_type());
                        unify_or_report(expression.span, rhs, result_.types.float_type());
                        return result_.types.float_type();

                    case tree::BinaryOp::Equal:
                        unify_or_report(expression.span, lhs, rhs);
                        return result_.types.bool_type();

                    case tree::BinaryOp::LessThan:
                        unify_or_report(expression.span, lhs, result_.types.float_type());
                        unify_or_report(expression.span, rhs, result_.types.float_type());
                        return result_.types.bool_type();
                }
                return fresh();
            },
            [&](const tree::UnaryExpr& unary) {
                const tree::TypeId operand = infer_expr(unary.operand);
                unify_or_report(expression.span, operand, result_.types.float_type());
                return result_.types.float_type();
            },
            [&](const tree::Lambda& lambda) {
                return infer_lambda(lambda.param, lambda.body);
            },
            [&](const tree::MultiClauseLambda& lambda) {
                return infer_multi_clause_lambda(lambda);
            },
            [&](const tree::Binding& binding) {
                return infer_expr(binding.value);
            });

        result_.expression_types[id.index] = type;
        return type;
    }

    [[nodiscard]] tree::TypeId infer_function_value(const ExprValue& value, tree::TypeId expected) {
        return tree::match(
            value,
            [&](const tree::Lambda& lambda) {
                return infer_lambda(lambda.param, lambda.body, expected);
            },
            [&](const tree::MultiClauseLambda& lambda) {
                return infer_multi_clause_lambda(lambda, expected);
            },
            [&](const auto&) -> tree::TypeId {
                throw std::logic_error("infer_function_value called for a non-function expression");
            });
    }

    [[nodiscard]] tree::TypeId infer_lambda(tree::PatternId parameter,
                                            tree::ExprId body,
                                            tree::TypeId expected = {}) {
        tree::TypeId function_type = expected;
        if (!function_type.valid()) {
            function_type = result_.types.function(fresh(), fresh());
        }

        const tree::TypeId resolved = result_.types.prune(function_type);
        if (result_.types.kind(resolved) != tree::TypeKind::Function) {
            return function_type;
        }

        const tree::TypeId parameter_type = result_.types.get(resolved).first;
        const tree::TypeId result_type = result_.types.get(resolved).second;
        infer_pattern(parameter, parameter_type);
        const tree::TypeId body_type = infer_expr(body);
        unify_or_report(arena_.get(body).span, result_type, body_type);
        return function_type;
    }

    [[nodiscard]] tree::TypeId infer_multi_clause_lambda(const tree::MultiClauseLambda& lambda,
                                                         tree::TypeId expected = {}) {
        tree::TypeId function_type = expected;
        if (!function_type.valid()) {
            function_type =
                result_.types.function(result_.types.recursive(), result_.types.recursive());
        }

        const tree::TypeId resolved = result_.types.prune(function_type);
        if (result_.types.kind(resolved) != tree::TypeKind::Function) {
            return function_type;
        }

        const tree::TypeId parameter_type = result_.types.get(resolved).first;
        const tree::TypeId result_type = result_.types.get(resolved).second;

        std::vector<tree::TypeId> clause_parameters;
        std::vector<tree::TypeId> clause_results;
        clause_parameters.reserve(lambda.clauses.size());
        clause_results.reserve(lambda.clauses.size());

        for (const auto& clause : lambda.clauses) {
            const tree::TypeId clause_parameter = fresh();
            infer_pattern(clause.param, clause_parameter);
            clause_parameters.push_back(clause_parameter);
            clause_results.push_back(fresh());
        }

        if (result_.types.kind(parameter_type) == tree::TypeKind::Recursive &&
            !result_.types.recursive_resolved(parameter_type)) {
            const tree::TypeId parameter_body = result_.types.variant(clause_parameters);
            result_.types.set_recursive_body(parameter_type, parameter_body);
        }

        if (result_.types.kind(result_type) == tree::TypeKind::Recursive &&
            !result_.types.recursive_resolved(result_type)) {
            const tree::TypeId result_body = result_.types.variant(clause_results);
            result_.types.set_recursive_body(result_type, result_body);
        }

        for (size_t i = 0; i < lambda.clauses.size(); ++i) {
            const tree::TypeId body_type = infer_expr(lambda.clauses[i].body);
            unify_or_report(arena_.get(lambda.clauses[i].body).span, clause_results[i], body_type);
        }

        return function_type;
    }

    void infer_pattern(tree::PatternId id, tree::TypeId expected) {
        if (result_.pattern_types[id.index].valid()) {
            unify_or_report(arena_.get(id).span, result_.pattern_types[id.index], expected);
            return;
        }

        const tree::Pattern& pattern = arena_.get(id);
        tree::match(
            pattern.value,
            [&](const tree::WildcardPattern&) {},
            [&](const tree::VarPattern&) {
                if (id.index >= resolution_.pattern_binding.size()) {
                    return;
                }

                const tree::BindingId binding = resolution_.pattern_binding[id.index];
                if (!binding.valid()) {
                    return;
                }

                if (!result_.binding_schemes[binding.index]) {
                    result_.binding_schemes[binding.index] =
                        tree::TypeScheme{.quantified = {}, .type = fresh()};
                }
                unify_or_report(pattern.span, binding_type(binding), expected);
            },
            [&](const tree::FloatPattern&) {
                unify_or_report(pattern.span, expected, result_.types.float_type());
            },
            [&](const tree::StringPattern&) {
                unify_or_report(pattern.span, expected, result_.types.string_type());
            },
            [&](const tree::BoolPattern&) {
                unify_or_report(pattern.span, expected, result_.types.bool_type());
            },
            [&](const tree::TuplePattern& tuple) {
                bool record = false;
                for (const auto& field : tuple.fields) {
                    record = record || field.name.valid();
                }

                if (!record) {
                    std::vector<tree::TypeId> element_types;
                    element_types.reserve(tuple.fields.size());
                    for (size_t i = 0; i < tuple.fields.size(); ++i) {
                        (void)i;
                        element_types.push_back(fresh());
                    }

                    const tree::TypeId tuple_type = result_.types.tuple(element_types);
                    unify_or_report(pattern.span, expected, tuple_type);
                    for (size_t i = 0; i < tuple.fields.size(); ++i) {
                        infer_pattern(tuple.fields[i].pattern, element_types[i]);
                    }
                    return;
                }

                infer_record_pattern(pattern, tuple, expected);
            });

        result_.pattern_types[id.index] = expected;
    }

    void infer_record_pattern(const tree::Pattern& pattern,
                              const tree::TuplePattern& tuple,
                              tree::TypeId expected) {
        const tree::TypeId resolved = result_.types.prune(expected);

        if (result_.types.kind(resolved) != tree::TypeKind::Variable) {
            if (result_.types.kind(resolved) != tree::TypeKind::Record) {
                report_pattern_mismatch(pattern.span, expected, result_.types.record({}));
                return;
            }

            for (const auto& field : tuple.fields) {
                if (!field.name.valid()) {
                    continue;
                }

                const auto actual = find_record_field(resolved, field.name);
                if (!actual) {
                    diagnostics_.report(
                        tree::Severity::Error,
                        arena_.get(field.pattern).span,
                        std::format("record has no field '{}'", arena_.name(field.name)));
                    continue;
                }
                infer_pattern(field.pattern, *actual);
            }
            return;
        }

        std::vector<tree::TypeField> fields;
        for (const auto& field : tuple.fields) {
            if (!field.name.valid()) {
                continue;
            }

            if (std::ranges::find_if(fields, [name = field.name](const tree::TypeField& existing) {
                    return existing.name == name;
                }) != fields.end()) {
                diagnostics_.report(
                    tree::Severity::Error,
                    arena_.get(field.pattern).span,
                    std::format("duplicate record field '{}'", arena_.name(field.name)));
                continue;
            }

            const tree::TypeId field_type = fresh();
            fields.push_back(tree::TypeField{.name = field.name, .type = field_type});
            infer_pattern(field.pattern, field_type);
        }

        const tree::TypeId record = result_.types.record(fields);
        unify_or_report(pattern.span, expected, record);
    }

    [[nodiscard]] std::optional<tree::TypeId> find_record_field(tree::TypeId record,
                                                                tree::NameId name) const {
        const auto fields_span = result_.types.fields(record);
        const auto it = std::ranges::find_if(fields_span, [name](const tree::TypeField& field) {
            return field.name == name;
        });
        if (it == fields_span.end()) {
            return std::nullopt;
        }
        return it->type;
    }

    void report_pattern_mismatch(tree::Span span,
                                 tree::TypeId expected,
                                 tree::TypeId pattern_type) {
        (void)expected;
        (void)pattern_type;
        diagnostics_.report(tree::Severity::Error, span, "pattern does not match the value type");
    }

    void unify_or_report(tree::Span span, tree::TypeId lhs, tree::TypeId rhs) {
        const std::optional<tree::TypeError> error = result_.types.unify(lhs, rhs);
        if (!error) {
            return;
        }

        switch (error->kind) {
            case tree::TypeErrorKind::OccursCheck:
                diagnostics_.report(tree::Severity::Error,
                                    span,
                                    "infinite type detected during inference");
                break;
            case tree::TypeErrorKind::PrimitiveMismatch:
            case tree::TypeErrorKind::KindMismatch:
                diagnostics_.report(tree::Severity::Error, span, "type mismatch");
                break;
            case tree::TypeErrorKind::TupleArityMismatch:
                diagnostics_.report(tree::Severity::Error, span, "tuple arity mismatch");
                break;
            case tree::TypeErrorKind::RecordArityMismatch:
            case tree::TypeErrorKind::RecordFieldMismatch:
                diagnostics_.report(tree::Severity::Error, span, "record shape mismatch");
                break;
            case tree::TypeErrorKind::NoVariantAlternative:
                diagnostics_.report(tree::Severity::Error,
                                    span,
                                    "pattern does not match the value type");
                break;
        }
    }
};

}  // namespace

namespace tree {

TypeInference infer(const Program& program,
                    const Resolution& resolution,
                    DiagnosticEngine& diagnostics) {
    Inferencer inferencer(program, resolution, diagnostics);
    return inferencer.run();
}

}  // namespace tree
