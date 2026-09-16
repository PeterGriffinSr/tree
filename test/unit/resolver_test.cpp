#include "resolver.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "ast.h"
#include "diagnostic.h"
#include "framework.h"
#include "lexer.h"
#include "parser.h"
#include "token.h"
using tree::BindingKind;
using tree::DiagnosticEngine;
using tree::Resolution;
using tree::Severity;

namespace {
struct ResolveResult {
    tree::Program prog;
    DiagnosticEngine diag;
    Resolution res;
};

ResolveResult resolve_src(const std::string& src) {
    DiagnosticEngine diag("<test>", src);
    std::vector<tree::Token> tokens = tree::lexer(src, diag);
    tree::Program prog = tree::parse(std::move(tokens), diag);
    Resolution res = tree::resolve(prog, diag);
    return ResolveResult{.prog = std::move(prog), .diag = std::move(diag), .res = std::move(res)};
}

std::vector<tree::ExprId> find_identifiers(const tree::Program& prog, const std::string& name) {
    std::vector<tree::ExprId> found;
    std::function<void(tree::ExprId)> walk = [&](tree::ExprId id) {
        const tree::Expr& e = prog.arena.get(id);
        tree::match(
            e.value,
            [&](const tree::Identifier& ident) {
                if (prog.arena.name(ident.name) == name)
                    found.push_back(id);
            },
            [&](const tree::TupleExpr& t) {
                for (const auto& f : t.fields)
                    walk(f.value);
            },
            [&](const tree::Call& c) {
                walk(c.callee);
                walk(c.arg);
            },
            [&](const tree::BinaryExpr& b) {
                walk(b.lhs);
                walk(b.rhs);
            },
            [&](const tree::Lambda& l) {
                walk(l.body);
            },
            [&](const tree::MultiClauseLambda& l) {
                for (const auto& clause : l.clauses)
                    walk(clause.body);
            },
            [&](const tree::Binding& b) {
                walk(b.value);
            },
            [&](const auto&) {});
    };
    for (const tree::ExprId id : prog.exprs)
        walk(id);
    return found;
}

std::optional<tree::ExprId> find_identifier(const tree::Program& prog, const std::string& name) {
    auto all = find_identifiers(prog, name);
    if (all.empty())
        return std::nullopt;
    return all.front();
}

std::optional<tree::BindingId> top_level_binding(const tree::Program& prog, const Resolution& res, const std::string& name) {
    for (uint32_t i = 0; i < res.bindings.size(); ++i) {
        const tree::BindingInfo& info = res.bindings[i];
        if ((info.kind == BindingKind::TopLevelFn || info.kind == BindingKind::TopLevelValue) &&
            prog.arena.name(info.name) == name) {
            return tree::BindingId{i};
        }
    }
    return std::nullopt;
}
}  // namespace

TEST(resolves_simple_top_level_value) {
    auto r = resolve_src("x = 5\ny = x");
    CHECK(!r.diag.has_errors());
    auto x_id = find_identifier(r.prog, "x");
    CHECK(x_id.has_value());
    if (!x_id)
        return;
    CHECK(x_id->index < r.res.identifier_binding.size());
    if (x_id->index >= r.res.identifier_binding.size())
        return;
    const tree::BindingId bound = r.res.identifier_binding[x_id->index];
    const tree::BindingInfo& info = r.res.get(bound);
    CHECK(info.kind == BindingKind::TopLevelValue);
    CHECK_EQ(r.prog.arena.name(info.name), std::string_view("x"));
}

TEST(resolves_lambda_parameter) {
    auto r = resolve_src("\\x -> x + 1");
    CHECK(!r.diag.has_errors());
    auto x_id = find_identifier(r.prog, "x");
    CHECK(x_id.has_value());
    if (!x_id)
        return;
    CHECK(x_id->index < r.res.identifier_binding.size());
    if (x_id->index >= r.res.identifier_binding.size())
        return;
    CHECK(r.res.get(r.res.identifier_binding[x_id->index]).kind == BindingKind::Local);
}

TEST(undefined_identifier_reports_error) {
    auto r = resolve_src("x = doesNotExist");
    CHECK(r.diag.has_errors());
    CHECK_EQ(r.diag.count(Severity::Error), static_cast<size_t>(1));
}

TEST(self_recursive_function_resolves) {
    auto r = resolve_src("factorial(n) = n * factorial((n - 1))");
    CHECK(!r.diag.has_errors());
    auto call_id = find_identifier(r.prog, "factorial");
    CHECK(call_id.has_value());
    if (!call_id)
        return;
    CHECK(call_id->index < r.res.identifier_binding.size());
    if (call_id->index >= r.res.identifier_binding.size())
        return;
    tree::BindingId bound = r.res.identifier_binding[call_id->index];
    CHECK(r.res.get(bound).kind == BindingKind::TopLevelFn);
    CHECK_EQ(r.prog.arena.name(r.res.get(bound).name), std::string_view("factorial"));
}

TEST(mutually_recursive_functions_resolve_regardless_of_order) {
    auto r = resolve_src(
        "filterList((_, ())) = ()\n"
        "filterList((pred, (h, t))) = select((pred(h), h, "
        "filterList((pred, t))))\n"
        "\n"
        "select((false, h, rest)) = (h, rest)\n"
        "select((true, h, rest)) = rest\n");
    CHECK(!r.diag.has_errors());
    auto select_call = find_identifier(r.prog, "select");
    CHECK(select_call.has_value());
    if (!select_call)
        return;
    CHECK(select_call->index < r.res.identifier_binding.size());
}

TEST(mutual_recursion_lands_in_same_binding_group) {
    auto r = resolve_src(
        "isEven(0) = true\n"
        "isEven(n) = isOdd((n - 1))\n"
        "\n"
        "isOdd(0) = false\n"
        "isOdd(n) = isEven((n - 1))\n");
    CHECK(!r.diag.has_errors());
    auto even_id = top_level_binding(r.prog, r.res, "isEven");
    auto odd_id = top_level_binding(r.prog, r.res, "isOdd");
    CHECK(even_id.has_value());
    CHECK(odd_id.has_value());
    if (!even_id || !odd_id)
        return;
    bool same_group = false;
    for (const auto& group : r.res.binding_groups) {
        bool has_even = false;
        bool has_odd = false;
        for (const tree::BindingId id : group) {
            if (id == *even_id)
                has_even = true;
            if (id == *odd_id)
                has_odd = true;
        }
        if (has_even && has_odd) {
            same_group = true;
            break;
        }
    }
    CHECK(same_group);
}

TEST(one_directional_dependency_lands_in_separate_groups) {
    auto r = resolve_src(
        "filterList((_, ())) = ()\n"
        "filterList((pred, (h, t))) = select((pred(h), h, "
        "filterList((pred, t))))\n"
        "\n"
        "select((false, h, rest)) = (h, rest)\n"
        "select((true, h, rest)) = rest\n");
    CHECK(!r.diag.has_errors());
    auto filter_id = top_level_binding(r.prog, r.res, "filterList");
    auto select_id = top_level_binding(r.prog, r.res, "select");
    CHECK(filter_id.has_value());
    CHECK(select_id.has_value());
    if (!filter_id || !select_id)
        return;
    size_t select_group_idx = SIZE_MAX;
    size_t filter_group_idx = SIZE_MAX;
    for (size_t i = 0; i < r.res.binding_groups.size(); ++i) {
        for (const tree::BindingId id : r.res.binding_groups[i]) {
            if (id == *filter_id)
                filter_group_idx = i;
            if (id == *select_id)
                select_group_idx = i;
        }
    }
    CHECK(filter_group_idx != SIZE_MAX);
    CHECK(select_group_idx != SIZE_MAX);
    CHECK(filter_group_idx != select_group_idx);
    CHECK(select_group_idx < filter_group_idx);
}

TEST(non_recursive_functions_land_in_separate_groups) {
    auto r = resolve_src("add((x, y)) = x + y\nsquare(x) = x * x");
    CHECK(!r.diag.has_errors());
    auto add_id = top_level_binding(r.prog, r.res, "add");
    auto square_id = top_level_binding(r.prog, r.res, "square");
    CHECK(add_id.has_value());
    CHECK(square_id.has_value());
    if (!add_id || !square_id)
        return;
    bool same_group = false;
    for (const auto& group : r.res.binding_groups) {
        bool has_add = false;
        bool has_square = false;
        for (const tree::BindingId id : group) {
            if (id == *add_id)
                has_add = true;
            if (id == *square_id)
                has_square = true;
        }
        if (has_add && has_square)
            same_group = true;
    }
    CHECK(!same_group);
}

TEST(non_adjacent_duplicate_function_reports_error) {
    auto r = resolve_src("f(x) = x\ng(y) = y\nf(x) = x + 1");
    CHECK(r.diag.has_errors());
    CHECK(r.diag.count(Severity::Error) >= static_cast<size_t>(1));
}

TEST(duplicate_binder_in_single_pattern_reports_error) {
    auto r = resolve_src("pair = (1, 2)\n(x, x) = pair");
    CHECK(r.diag.has_errors());
    CHECK_EQ(r.diag.count(Severity::Error), static_cast<size_t>(1));
    if (r.diag.count(Severity::Error) == 1) {
        CHECK_EQ(r.diag.all().back().message, std::string("duplicate binder 'x' in pattern"));
    }
}

TEST(sequential_top_level_value_shadowing_is_not_an_error) {
    auto r = resolve_src(
        "person = (name: \"Alice\", age: 30)\n"
        "(name: n, age: a, _) = person\n"
        "other = (name: \"Bob\", age: 40)\n"
        "(name: n, age: a, _) = other\n"
        "n\n");
    CHECK(!r.diag.has_errors());
}

TEST(later_shadowing_value_wins_for_subsequent_uses) {
    auto r = resolve_src("x = 1\nx = 2\ny = x");
    CHECK(!r.diag.has_errors());
    auto y_use = find_identifier(r.prog, "x");
    CHECK(y_use.has_value());
    if (!y_use)
        return;
    CHECK(y_use->index < r.res.identifier_binding.size());
    if (y_use->index >= r.res.identifier_binding.size())
        return;
    tree::BindingId bound = r.res.identifier_binding[y_use->index];

    std::vector<tree::BindingId> x_bindings;
    for (uint32_t i = 0; i < r.res.bindings.size(); ++i) {
        if (r.prog.arena.name(r.res.bindings[i].name) == "x" && r.res.bindings[i].kind == BindingKind::TopLevelValue) {
            x_bindings.push_back(tree::BindingId{i});
        }
    }
    CHECK_EQ(x_bindings.size(), static_cast<size_t>(2));
    if (x_bindings.size() != 2)
        return;
    CHECK(bound == x_bindings[1]);
}

TEST(nested_tuple_destructure_binds_all_locals) {
    auto r = resolve_src("fibAcc((n, (a, b))) = a + b + n");
    CHECK(!r.diag.has_errors());
    for (const char* binding_name : {"n", "a", "b"}) {
        auto id = find_identifier(r.prog, binding_name);
        CHECK(id.has_value());
        if (!id)
            continue;
        if (id->index >= r.res.identifier_binding.size())
            continue;
        tree::BindingId bound = r.res.identifier_binding[id->index];
        CHECK(r.res.get(bound).kind == BindingKind::Local);
    }
}

TEST(wildcard_and_literal_patterns_bind_nothing) {
    auto r = resolve_src("first((_, x)) = x\nfactorial(0) = 1");
    CHECK(!r.diag.has_errors());
}

TEST(named_field_pattern_binder_resolves_in_body) {
    auto r = resolve_src("getX((x: px, _)) = px");
    CHECK(!r.diag.has_errors());
    auto px_id = find_identifier(r.prog, "px");
    CHECK(px_id.has_value());
    if (!px_id)
        return;
    if (px_id->index < r.res.identifier_binding.size()) {
        tree::BindingId bound = r.res.identifier_binding[px_id->index];
        CHECK(r.res.get(bound).kind == BindingKind::Local);
    }
}

TEST(function_body_can_reference_later_defined_function) {
    auto r = resolve_src("caller(x) = helper(x)\nhelper(x) = x + 1");
    CHECK(!r.diag.has_errors());
}

TEST(local_shadows_top_level_name) {
    auto r = resolve_src("x = 1\nuseLocal(x) = x + 1");
    CHECK(!r.diag.has_errors());
    bool found_local = false;
    for (uint32_t i = 0; i < r.prog.arena.expr_count(); ++i) {
        const tree::ExprId id{i};
        const tree::Expr& e = r.prog.arena.get(id);
        const auto* ident = std::get_if<tree::Identifier>(&e.value);
        if (ident == nullptr || r.prog.arena.name(ident->name) != "x")
            continue;
        if (id.index >= r.res.identifier_binding.size())
            continue;
        const tree::BindingId bound = r.res.identifier_binding[id.index];
        if (!bound.valid())
            continue;
        if (r.res.get(bound).kind == BindingKind::Local) {
            found_local = true;
        }
    }
    CHECK(found_local);
}

TEST(value_dependency_is_recorded) {
    auto r = resolve_src("x = 1\ny = x + x");
    CHECK(!r.diag.has_errors());
    auto x_id = top_level_binding(r.prog, r.res, "x");
    auto y_id = top_level_binding(r.prog, r.res, "y");
    CHECK(x_id.has_value());
    CHECK(y_id.has_value());
    if (!x_id || !y_id)
        return;
    CHECK(y_id->index < r.res.top_level_deps.size());
    if (y_id->index >= r.res.top_level_deps.size())
        return;
    const auto& deps = r.res.top_level_deps[y_id->index];
    CHECK_EQ(deps.size(), static_cast<size_t>(1));
    if (!deps.empty())
        CHECK(deps.front() == *x_id);
}

TEST(value_dependencies_form_transitive_groups) {
    auto r = resolve_src("a = 1\nb = a\nc = b");
    CHECK(!r.diag.has_errors());
    auto a_id = top_level_binding(r.prog, r.res, "a");
    auto b_id = top_level_binding(r.prog, r.res, "b");
    auto c_id = top_level_binding(r.prog, r.res, "c");
    CHECK(a_id.has_value());
    CHECK(b_id.has_value());
    CHECK(c_id.has_value());
    if (!a_id || !b_id || !c_id)
        return;
    size_t a_group = SIZE_MAX;
    size_t b_group = SIZE_MAX;
    size_t c_group = SIZE_MAX;
    for (size_t i = 0; i < r.res.binding_groups.size(); ++i) {
        for (const tree::BindingId id : r.res.binding_groups[i]) {
            if (id == *a_id)
                a_group = i;
            if (id == *b_id)
                b_group = i;
            if (id == *c_id)
                c_group = i;
        }
    }
    CHECK(a_group != SIZE_MAX);
    CHECK(b_group != SIZE_MAX);
    CHECK(c_group != SIZE_MAX);
    if (a_group == SIZE_MAX || b_group == SIZE_MAX || c_group == SIZE_MAX)
        return;
    CHECK(a_group < b_group);
    CHECK(b_group < c_group);
}

TEST(shadowed_value_dependency_points_at_visible_binding) {
    auto r = resolve_src("x = 1\nx = 2\ny = x");
    CHECK(!r.diag.has_errors());
    std::vector<tree::BindingId> xs;
    for (uint32_t i = 0; i < r.res.bindings.size(); ++i) {
        const auto& binding = r.res.bindings[i];
        if (binding.kind == BindingKind::TopLevelValue && r.prog.arena.name(binding.name) == "x")
            xs.push_back(tree::BindingId{i});
    }
    CHECK_EQ(xs.size(), static_cast<size_t>(2));
    if (xs.size() != 2)
        return;
    auto y_id = top_level_binding(r.prog, r.res, "y");
    CHECK(y_id.has_value());
    if (!y_id)
        return;
    CHECK(y_id->index < r.res.top_level_deps.size());
    if (y_id->index >= r.res.top_level_deps.size())
        return;
    const auto& deps = r.res.top_level_deps[y_id->index];
    CHECK_EQ(deps.size(), static_cast<size_t>(1));
    if (!deps.empty())
        CHECK(deps.front() == xs[1]);
}

TEST(destructured_value_dependencies_apply_to_each_binding) {
    auto r = resolve_src("source = (1, 2)\n(x, y) = source\nz = x + y");
    CHECK(!r.diag.has_errors());
    auto x_id = top_level_binding(r.prog, r.res, "x");
    auto y_id = top_level_binding(r.prog, r.res, "y");
    auto z_id = top_level_binding(r.prog, r.res, "z");
    CHECK(x_id.has_value());
    CHECK(y_id.has_value());
    CHECK(z_id.has_value());
    if (!x_id || !y_id || !z_id)
        return;
    CHECK(x_id->index < r.res.top_level_deps.size());
    CHECK(y_id->index < r.res.top_level_deps.size());
    CHECK(z_id->index < r.res.top_level_deps.size());
    if (x_id->index >= r.res.top_level_deps.size() || y_id->index >= r.res.top_level_deps.size() ||
        z_id->index >= r.res.top_level_deps.size())
        return;
    const auto& x_deps = r.res.top_level_deps[x_id->index];
    const auto& y_deps = r.res.top_level_deps[y_id->index];
    const auto& z_deps = r.res.top_level_deps[z_id->index];
    auto source_id = top_level_binding(r.prog, r.res, "source");
    CHECK(source_id.has_value());
    if (!source_id)
        return;
    CHECK_EQ(x_deps.size(), static_cast<size_t>(1));
    CHECK_EQ(y_deps.size(), static_cast<size_t>(1));
    if (x_deps.size() == 1)
        CHECK(x_deps.front() == *source_id);
    if (y_deps.size() == 1)
        CHECK(y_deps.front() == *source_id);
    CHECK_EQ(z_deps.size(), static_cast<size_t>(2));
    if (z_deps.size() == 2) {
        CHECK(z_deps[0] == *x_id);
        CHECK(z_deps[1] == *y_id);
    }
}

TEST(function_dependency_is_recorded_and_deduplicated) {
    auto r = resolve_src("helper(x) = x + 1\ncaller(x) = helper(x) + helper(x)");
    CHECK(!r.diag.has_errors());
    auto helper_id = top_level_binding(r.prog, r.res, "helper");
    auto caller_id = top_level_binding(r.prog, r.res, "caller");
    CHECK(helper_id.has_value());
    CHECK(caller_id.has_value());
    if (!helper_id || !caller_id)
        return;
    CHECK(caller_id->index < r.res.top_level_deps.size());
    if (caller_id->index >= r.res.top_level_deps.size())
        return;
    const auto& deps = r.res.top_level_deps[caller_id->index];
    CHECK_EQ(deps.size(), static_cast<size_t>(1));
    if (!deps.empty())
        CHECK(deps.front() == *helper_id);
}

TEST(duplicate_function_does_not_add_dependencies_to_original_binding) {
    auto r = resolve_src("f(x) = x\ng(x) = f(x)\nf(x) = missing");
    CHECK(r.diag.has_errors());
    auto f_id = top_level_binding(r.prog, r.res, "f");
    auto g_id = top_level_binding(r.prog, r.res, "g");
    CHECK(f_id.has_value());
    CHECK(g_id.has_value());
    if (!f_id || !g_id)
        return;
    CHECK(f_id->index < r.res.top_level_deps.size());
    CHECK(g_id->index < r.res.top_level_deps.size());
    if (f_id->index >= r.res.top_level_deps.size() || g_id->index >= r.res.top_level_deps.size())
        return;
    const auto& f_deps = r.res.top_level_deps[f_id->index];
    const auto& g_deps = r.res.top_level_deps[g_id->index];
    CHECK(f_deps.empty());
    CHECK(!g_deps.empty());
    if (!g_deps.empty()) {
        CHECK_EQ(g_deps.size(), static_cast<size_t>(1));
        CHECK(g_deps.front() == *f_id);
    }
}

TEST(first_value_self_reference_is_undefined) {
    auto r = resolve_src("x = x");
    CHECK(r.diag.has_errors());
    CHECK_EQ(r.diag.count(Severity::Error), static_cast<size_t>(1));
}

TEST(later_value_can_reference_previous_value_with_same_name) {
    auto r = resolve_src("x = 1\nx = x + 1");
    CHECK(!r.diag.has_errors());
    std::vector<tree::BindingId> xs;
    for (uint32_t i = 0; i < r.res.bindings.size(); ++i) {
        if (r.res.bindings[i].kind == BindingKind::TopLevelValue && r.prog.arena.name(r.res.bindings[i].name) == "x") {
            xs.push_back(tree::BindingId{i});
        }
    }
    CHECK_EQ(xs.size(), static_cast<size_t>(2));
    if (xs.size() != 2)
        return;
    CHECK(xs[1].index < r.res.top_level_deps.size());
    if (xs[1].index >= r.res.top_level_deps.size())
        return;
    const auto& deps = r.res.top_level_deps[xs[1].index];
    CHECK_EQ(deps.size(), static_cast<size_t>(1));
    if (!deps.empty())
        CHECK(deps.front() == xs[0]);
}