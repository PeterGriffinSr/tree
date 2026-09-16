#include "ast.h"

#include <string_view>

#include "framework.h"

TEST(name_interner_reuses_ids) {
    tree::NameInterner interner;

    const tree::NameId first = interner.intern("value");
    const tree::NameId second = interner.intern(std::string_view("value"));
    const tree::NameId third = interner.intern("other");

    CHECK(first.valid());
    CHECK(first == second);
    CHECK(first != third);
    CHECK_EQ(interner.size(), static_cast<size_t>(2));
    CHECK_EQ(interner.get(first), std::string_view("value"));
    CHECK_EQ(interner.get(third), std::string_view("other"));
}

TEST(name_ids_are_stored_in_ast) {
    tree::Program program;
    const tree::NameId answer_name = program.arena.intern_name("answer");

    const tree::ExprId id =
        program.arena.make_expr<tree::Identifier>(tree::Span{tree::Position{1, 1}, tree::Position{1, 7}},
                                                  answer_name);

    const auto& identifier = std::get<tree::Identifier>(program.arena.get(id).value);
    CHECK(identifier.name == answer_name);
    CHECK_EQ(program.arena.name(identifier.name), std::string_view("answer"));
}

TEST(name_interner_survives_program_clone) {
    tree::Program program;
    const tree::NameId answer_name = program.arena.intern_name("answer");
    program.exprs.push_back(
        program.arena.make_expr<tree::Identifier>(tree::Span{tree::Position{1, 1}, tree::Position{1, 7}},
                                                  answer_name));

    tree::Program copy = tree::clone(program);
    const auto& identifier =
        std::get<tree::Identifier>(copy.arena.get(copy.exprs.front()).value);

    CHECK_EQ(copy.arena.name(identifier.name), std::string_view("answer"));
    CHECK_EQ(copy.arena.name(identifier.name), program.arena.name(answer_name));
}
