#include "framework.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "diagnostic.h"
#include "infer.h"
#include "lexer.h"
#include "parser.h"
#include "resolver.h"
#include "type.h"

namespace {

struct InferResult {
    tree::Program program;
    tree::DiagnosticEngine diagnostics;
    tree::Resolution resolution;
    tree::TypeInference inference;
};

InferResult infer_src(const std::string& source) {
    tree::DiagnosticEngine diagnostics("<test>", source);
    std::vector<tree::Token> tokens = tree::lexer(source, diagnostics);
    tree::Program program = tree::parse(std::move(tokens), diagnostics);
    tree::Resolution resolution = tree::resolve(program, diagnostics);
    tree::TypeInference inference = tree::infer(program, resolution, diagnostics);

    return InferResult{.program = std::move(program),
                       .diagnostics = std::move(diagnostics),
                       .resolution = std::move(resolution),
                       .inference = std::move(inference)};
}

std::optional<tree::BindingId> top_level_binding(const tree::Program& program,
                                                 const tree::Resolution& resolution,
                                                 std::string_view name) {
    for (uint32_t i = 0; i < resolution.bindings.size(); ++i) {
        const auto& binding = resolution.bindings[i];
        if ((binding.kind == tree::BindingKind::TopLevelFn ||
             binding.kind == tree::BindingKind::TopLevelValue) &&
            program.arena.name(binding.name) == name) {
            return tree::BindingId{i};
        }
    }
    return std::nullopt;
}

}  // namespace

TEST(infers_and_generalizes_identity) {
    auto r = infer_src(
        "id = \\x -> x\n"
        "one = id(1)\n"
        "truth = id(true)\n");

    CHECK(!r.diagnostics.has_errors());

    const auto id = top_level_binding(r.program, r.resolution, "id");
    const auto one = top_level_binding(r.program, r.resolution, "one");
    const auto truth = top_level_binding(r.program, r.resolution, "truth");
    CHECK(id.has_value());
    CHECK(one.has_value());
    CHECK(truth.has_value());
    if (!id || !one || !truth)
        return;

    CHECK(r.inference.binding_schemes[id->index].has_value());
    CHECK_EQ(r.inference.binding_schemes[id->index]->quantified.size(), static_cast<size_t>(1));
    CHECK(r.inference.types.kind(r.inference.binding_schemes[one->index]->type) ==
          tree::TypeKind::Primitive);
    CHECK(r.inference.types.get(r.inference.binding_schemes[one->index]->type).primitive ==
          tree::PrimitiveType::Float);
    CHECK(r.inference.types.get(r.inference.binding_schemes[truth->index]->type).primitive ==
          tree::PrimitiveType::Bool);
}

TEST(infers_function_arguments_and_arithmetic) {
    auto r = infer_src("add((x, y)) = x + y\n");

    CHECK(!r.diagnostics.has_errors());
    const auto add = top_level_binding(r.program, r.resolution, "add");
    CHECK(add.has_value());
    if (!add)
        return;

    const auto& scheme = *r.inference.binding_schemes[add->index];
    const tree::TypeId function = r.inference.types.prune(scheme.type);
    CHECK(r.inference.types.kind(function) == tree::TypeKind::Function);

    const tree::Type& function_type = r.inference.types.get(function);
    CHECK(r.inference.types.kind(function_type.first) == tree::TypeKind::Tuple);
    CHECK(r.inference.types.kind(function_type.second) == tree::TypeKind::Primitive);
    CHECK(r.inference.types.get(function_type.second).primitive == tree::PrimitiveType::Float);
}

TEST(infers_mutually_recursive_function_group) {
    auto r = infer_src(
        "isEven(0) = true\n"
        "isEven(n) = isOdd((n - 1))\n"
        "isOdd(0) = false\n"
        "isOdd(n) = isEven((n - 1))\n");

    CHECK(!r.diagnostics.has_errors());
    const auto even = top_level_binding(r.program, r.resolution, "isEven");
    const auto odd = top_level_binding(r.program, r.resolution, "isOdd");
    CHECK(even.has_value());
    CHECK(odd.has_value());
    if (!even || !odd)
        return;

    const tree::TypeId even_type = r.inference.types.prune(r.inference.binding_schemes[even->index]->type);
    const tree::TypeId odd_type = r.inference.types.prune(r.inference.binding_schemes[odd->index]->type);
    CHECK(r.inference.types.kind(even_type) == tree::TypeKind::Function);
    CHECK(r.inference.types.kind(odd_type) == tree::TypeKind::Function);
}

TEST(infers_top_level_destructuring) {
    auto r = infer_src(
        "pair = (1, true)\n"
        "(x, y) = pair\n");

    CHECK(!r.diagnostics.has_errors());
    const auto x = top_level_binding(r.program, r.resolution, "x");
    const auto y = top_level_binding(r.program, r.resolution, "y");
    CHECK(x.has_value());
    CHECK(y.has_value());
    if (!x || !y)
        return;

    CHECK(r.inference.types.get(r.inference.binding_schemes[x->index]->type).primitive ==
          tree::PrimitiveType::Float);
    CHECK(r.inference.types.get(r.inference.binding_schemes[y->index]->type).primitive ==
          tree::PrimitiveType::Bool);
}

TEST(infers_named_record_destructuring) {
    auto r = infer_src(
        "person = (name: \"Alice\", age: 30)\n"
        "(name: n, _) = person\n");

    CHECK(!r.diagnostics.has_errors());
    const auto n = top_level_binding(r.program, r.resolution, "n");
    CHECK(n.has_value());
    if (!n)
        return;

    CHECK(r.inference.types.get(r.inference.binding_schemes[n->index]->type).primitive ==
          tree::PrimitiveType::String);
}

TEST(rejects_infinite_function_type) {
    auto r = infer_src("loop = \\x -> x(x)\n");

    CHECK(r.diagnostics.has_errors());
    CHECK(r.diagnostics.count(tree::Severity::Error) >= static_cast<size_t>(1));
}

TEST(rejects_arithmetic_on_non_float) {
    auto r = infer_src("bad = true + 1\n");

    CHECK(r.diagnostics.has_errors());
    CHECK(r.diagnostics.count(tree::Severity::Error) >= static_cast<size_t>(1));
}


TEST(infers_recursive_structural_pattern_functions) {
    auto r = infer_src(
        "sumList(()) = 0\n"
        "sumList((x, rest)) = x + sumList(rest)\n"
        "treeSum(()) = 0\n"
        "treeSum((value: v, left: l, right: r)) = v + treeSum(l) + treeSum(r)\n"
        "len(()) = 0\n"
        "len((_, tail)) = 1 + len(tail)\n"
        "mapList((_, ())) = ()\n"
        "mapList((f, (h, t))) = (f(h), mapList((f, t)))\n"
        "filterList((_, ())) = ()\n"
        "filterList((pred, (h, t))) = select((pred(h), h, filterList((pred, t))))\n"
        "select((true, h, rest)) = (h, rest)\n"
        "select((false, h, rest)) = rest\n");

    CHECK(!r.diagnostics.has_errors());
}

TEST(infers_polymorphic_recursive_accumulator) {
    auto r = infer_src(
        "revAcc(((), acc)) = acc\n"
        "revAcc(((h, t), acc)) = revAcc((t, (h, acc)))\n"
        "reverse((lst)) = revAcc((lst, ()))\n");

    CHECK(!r.diagnostics.has_errors());
}
