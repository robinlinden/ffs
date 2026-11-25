// SPDX-FileCopyrightText: 2026 Robin Lindén <dev@robinlinden.eu>
//
// SPDX-License-Identifier: BSD-2-Clause

#include "starlark/interpreter.h"

#include "starlark/ast.h"

#include <etest/etest2.h>

#include <expected>

namespace {

auto run(auto starlark) { return starlark::Interpreter{}.run(starlark); }

constexpr auto failure(starlark::Error error) {
    return std::expected<starlark::Value, starlark::Error>{std::unexpected{error}};
}

} // namespace

int main() {
    using namespace starlark;

    etest::Suite s{};

    s.add_test("to_string(Value)", [](etest::IActions &a) {
        a.expect_eq(to_string(Value{std::int64_t{42}}), "42");
        a.expect_eq(to_string(Value{std::string{"hello"}}), "hello");
        a.expect_eq(
            to_string(Value{std::vector<Value>{{std::int64_t{1}}, {std::int64_t{2}}}}), "[1, 2]");
        a.expect_eq(
            to_string(Value{Dict{{{Value{"key"}, Value{42}}, {Value{1}, Value{"value"}}}}}),
            "{key: 42, 1: value}");
        a.expect_eq(
            to_string(Value{std::make_shared<NativeFn>([](auto const &) { return Value{}; })}),
            "[NativeFunction]");
    });

    s.add_test("Program", [](etest::IActions &a) {
        Program program{
            .statements{
                AssignStmt{
                    .target = Identifier{"B"},
                    .value = StringLiteral{"hello"},
                },
                AssignStmt{
                    .target = Identifier{"A"},
                    .value = Identifier{"B"},
                },
                ExpressionStmt{
                    .expr = Identifier{"A"},
                },
            },
        };

        a.expect_eq(run(program), Value{std::string{"hello"}});

        // Empty programs are fine too.
        a.expect_eq(run(Program{.statements{}}), Value{});
    });

    s.add_test("AssignStmt", [](etest::IActions &a) {
        auto stmt = AssignStmt{
            .target = Identifier{"foo"},
            .value = StringLiteral{"bar"},
        };

        a.expect_eq(run(stmt), Value{std::string{"bar"}});
    });

    s.add_test("ExpressionStmt", [](etest::IActions &a) {
        auto stmt = ExpressionStmt{
            .expr = StringLiteral{"hello world"},
        };

        a.expect_eq(run(stmt), Value{std::string{"hello world"}});
    });

    s.add_test("Expression", [](etest::IActions &a) {
        auto expr = Expression{StringLiteral{"hello world"}};
        a.expect_eq(run(expr), Value{std::string{"hello world"}});
    });

    s.add_test("Identifier", [](etest::IActions &a) {
        Interpreter interpreter{};
        interpreter.variables["greeting"] = Value{std::string{"hello"}};

        auto ident = Identifier{"greeting"};
        a.expect_eq(interpreter.run(ident), Value{std::string{"hello"}});

        auto missing_ident = Identifier{"missing"};
        a.expect_eq(interpreter.run(missing_ident), failure(Error::UnknownIdentifier));

        // TODO(robinlinden): This should break once True/False have been
        // blessed w/ proper keywordness.
        a.expect_eq(interpreter.run(Identifier{"True"}), Value{std::int64_t{1}});
        a.expect_eq(interpreter.run(Identifier{"False"}), Value{std::int64_t{0}});

        interpreter.variables["True"] = Value{std::string{"shadowed"}};
        a.expect_eq(interpreter.run(Identifier{"True"}), Value{std::string{"shadowed"}});
    });

    s.add_test("LoadStmt", [](etest::IActions &a) {
        Interpreter i;
        i.module_loader = [&](std::string_view module_name) {
            a.expect_eq(module_name, "//:defs.bzl");
            return ModuleExports{
                {"original", Value{17}},
                {"other", Value{"value"}},
            };
        };

        a.expect_eq(
            i.run(
                LoadStmt{
                    .module_name = "//:defs.bzl",
                    .symbols{{"alias", "original"}, {"second", "other"}},
                }),
            Value{});

        a.expect_eq(i.variables.at("alias"), Value{17});
        a.expect_eq(i.variables.at("second"), Value{"value"});
    });

    s.add_test("LoadStmt, missing loader or export", [](etest::IActions &a) {
        LoadStmt load{
            .module_name = "//:defs.bzl",
            .symbols{{"first", "present"}, {"second", "missing"}},
        };

        Interpreter without_loader;
        a.expect_eq(without_loader.run(load), failure(Error::ModuleLoaderUnavailable));

        Interpreter i;
        i.variables["first"] = Value{"unchanged"};
        i.module_loader = [](std::string_view) { return ModuleExports{{"present", Value{1}}}; };

        a.expect_eq(i.run(load), failure(Error::MissingExport));
        a.expect_eq(i.variables.at("first"), Value{"unchanged"});
        a.expect_eq(i.variables.find("second"), i.variables.end());
    });

    s.add_test("LoadStmt, failed module load", [](etest::IActions &a) {
        Interpreter i;
        i.module_loader = [](std::string_view) { return std::nullopt; };

        a.expect_eq(
            i.run(LoadStmt{.module_name = "//:missing.bzl"}), failure(Error::ModuleLoadFailed));
    });

    s.add_test("Program stops at the first failed stmt", [](etest::IActions &a) {
        Program program{
            .statements{
                LoadStmt{.module_name = "//:missing.bzl", .symbols{{"value", "value"}}},
                AssignStmt{.target = Identifier{"after_load"}, .value = IntLiteral{1}},
            },
        };

        Interpreter i;
        a.expect_eq(i.run(program), failure(Error::ModuleLoaderUnavailable));
        a.expect_eq(i.variables.find("after_load"), i.variables.end());
    });

    s.add_test("StringLiteral", [](etest::IActions &a) {
        auto str_lit = StringLiteral{"hello world"};
        a.expect_eq(run(str_lit), Value{std::string{"hello world"}});
    });

    s.add_test("ListExpr", [](etest::IActions &a) {
        auto list_expr = ListExpr{
            .elements{
                Expression{StringLiteral{"foo"}},
                Expression{StringLiteral{"bar"}},
                Expression{StringLiteral{"baz"}},
            },
        };

        a.expect_eq(
            run(list_expr),
            Value{std::vector<Value>{
                Value{std::string{"foo"}},
                Value{std::string{"bar"}},
                Value{std::string{"baz"}},
            }});
    });

    s.add_test("DictExpr", [](etest::IActions &a) {
        auto dict_expr = DictExpr{
            .entries{
                {Expression{StringLiteral{"foo"}}, Expression{IntLiteral{42}}},
                {Expression{IntLiteral{1}}, Expression{StringLiteral{"bar"}}},
            },
        };

        auto result = run(dict_expr);
        a.expect_eq(result, Value{Dict{{{Value{"foo"}, Value{42}}, {Value{1}, Value{"bar"}}}}});
        a.expect_eq(value_type(Value{Dict{}}), ValueType::Dictionary);
        a.expect_eq(run(DictExpr{}), Value{Dict{}});

        dict_expr.entries.push_back({Expression{StringLiteral{"foo"}}, Expression{IntLiteral{13}}});
        a.expect_eq(run(dict_expr), failure(Error::DuplicateDictKey));

        dict_expr.entries.pop_back();
        dict_expr.entries.front().second = Identifier{"missing"};
        a.expect_eq(run(dict_expr), failure(Error::UnknownIdentifier));

        dict_expr.entries.front().second = IntLiteral{42};
        dict_expr.entries.front().first = Identifier{"missing"};
        a.expect_eq(run(dict_expr), failure(Error::UnknownIdentifier));
    });

    s.add_test("SliceExpr, bad target", [](etest::IActions &a) {
        auto slice_expr = SliceExpr{
            .target = std::make_shared<Expression>(CallExpr{
                .target = std::make_shared<Expression>(Identifier{"no!"}),
                .args{},
            }),
            .index = std::make_shared<Expression>(IntLiteral{0}),
        };

        // Error in lhs.
        a.expect_eq(run(slice_expr), failure(Error::UnknownIdentifier));

        // Unsupported lhs.
        *slice_expr.target = IntLiteral{13};
        a.expect_eq(run(slice_expr), failure(Error::InvalidSliceTarget));
    });

    s.add_test("SliceExpr, string target", [](etest::IActions &a) {
        auto slice_expr = SliceExpr{
            .target = std::make_shared<Expression>(StringLiteral{"hi"}),
            // We're switching the index to test different scenarios, so this
            // doesn't matter.
            .index = std::make_shared<Expression>(IntLiteral{}),
        };

        auto &idx = *slice_expr.index;

        idx = IntLiteral{0};
        a.expect_eq(run(slice_expr), Value{"h"});

        idx = IntLiteral{1};
        a.expect_eq(run(slice_expr), Value{"i"});

        idx = StringLiteral{"a"};
        a.expect_eq(run(slice_expr), failure(Error::InvalidSliceIndex));

        idx = IntLiteral{-1};
        a.expect_eq(run(slice_expr), failure(Error::InvalidSliceIndex));

        idx = IntLiteral{2};
        a.expect_eq(run(slice_expr), failure(Error::SliceIndexOutOfBounds));
    });

    s.add_test("SliceExpr, list target", [](etest::IActions &a) {
        auto slice_expr = SliceExpr{
            .target = std::make_shared<Expression>(ListExpr{
                .elements{
                    Expression{StringLiteral{"first!"}},
                    Expression{IntLiteral{2}},
                },
            }),
            // We're switching the index to test different scenarios, so this
            // doesn't matter.
            .index = std::make_shared<Expression>(IntLiteral{}),
        };

        auto &idx = *slice_expr.index;

        idx = IntLiteral{0};
        a.expect_eq(run(slice_expr), Value{"first!"});

        idx = IntLiteral{1};
        a.expect_eq(run(slice_expr), Value{2});

        idx = StringLiteral{"a"};
        a.expect_eq(run(slice_expr), failure(Error::InvalidSliceIndex));

        idx = IntLiteral{-1};
        a.expect_eq(run(slice_expr), failure(Error::InvalidSliceIndex));

        idx = IntLiteral{2};
        a.expect_eq(run(slice_expr), failure(Error::SliceIndexOutOfBounds));
    });

    s.add_test("MemberExpr, removesuffix", [](etest::IActions &a) {
        auto removesuffix = MemberExpr{
            .target = std::make_shared<Expression>(StringLiteral{"parser_test.cc"}),
            .member = Identifier{"removesuffix"},
        };

        auto call = CallExpr{
            .target = std::make_shared<Expression>(removesuffix),
            .args{Argument{.expr = StringLiteral{".cc"}}},
        };
        a.expect_eq(run(call), Value{std::string{"parser_test"}});

        call.args.front().expr = StringLiteral{".h"};
        a.expect_eq(run(call), Value{std::string{"parser_test.cc"}});

        CallExpr no_args{
            .target = std::make_shared<Expression>(removesuffix),
            .args{},
        };
        a.expect_eq(run(no_args), failure(Error::BadArgument));

        CallExpr bad_suffix{
            .target = std::make_shared<Expression>(removesuffix),
            .args{Argument{.expr = IntLiteral{42}}},
        };
        a.expect_eq(run(bad_suffix), failure(Error::BadArgument));

        Interpreter interpreter{};
        interpreter.variables["filename"] = Value{std::string{"parser_test.cc"}};
        MemberExpr variable_removesuffix{
            .target = std::make_shared<Expression>(Identifier{"filename"}),
            .member = Identifier{"removesuffix"},
        };
        CallExpr variable_call{
            .target = std::make_shared<Expression>(variable_removesuffix),
            .args{Argument{.expr = StringLiteral{".cc"}}},
        };
        a.expect_eq(interpreter.run(variable_call), Value{std::string{"parser_test"}});

        MemberExpr bad_target{
            .target = std::make_shared<Expression>(IntLiteral{42}),
            .member = Identifier{"removesuffix"},
        };
        a.expect_eq(run(bad_target), failure(Error::UnknownIdentifier));

        MemberExpr unknown_member{
            .target = std::make_shared<Expression>(StringLiteral{"test"}),
            .member = Identifier{"unknown"},
        };
        a.expect_eq(run(unknown_member), failure(Error::UnknownIdentifier));
    });

    s.add_test("ListComp", [](etest::IActions &a) {
        ListComp list_comp{
            .element = std::make_shared<Expression>(CallExpr{
                .target = std::make_shared<Expression>(MemberExpr{
                    .target = std::make_shared<Expression>(Identifier{"src"}),
                    .member = Identifier{"removesuffix"},
                }),
                .args{Argument{.expr = StringLiteral{".cc"}}},
            }),
            .iterator_var = Identifier{"src"},
            .iterable = std::make_shared<Expression>(ListExpr{
                .elements{
                    Expression{StringLiteral{"parser_test.cc"}},
                    Expression{StringLiteral{"interpreter_test.cc"}},
                },
            }),
        };

        Interpreter i;
        i.variables["src"] = Value{std::string{"preserved"}};
        a.expect_eq(
            i.run(list_comp),
            Value{std::vector<Value>{
                Value{std::string{"parser_test"}},
                Value{std::string{"interpreter_test"}},
            }});
        a.expect_eq(i.variables["src"], Value{std::string{"preserved"}});

        i.variables.erase("src");
        a.expect_eq(
            i.run(list_comp),
            Value{std::vector<Value>{
                Value{std::string{"parser_test"}},
                Value{std::string{"interpreter_test"}},
            }});
        a.expect_eq(i.variables.find("src"), i.variables.end());
    });

    s.add_test("ListComp, element error restores iterator", [](etest::IActions &a) {
        ListComp list_comp{
            .element = std::make_shared<Expression>(Identifier{"missing"}),
            .iterator_var = Identifier{"src"},
            .iterable = std::make_shared<Expression>(ListExpr{
                .elements{Expression{StringLiteral{"one"}}},
            }),
        };

        Interpreter i;
        i.variables["src"] = Value{std::string{"preserved"}};
        a.expect_eq(i.run(list_comp), failure(Error::UnknownIdentifier));
        a.expect_eq(i.variables["src"], Value{std::string{"preserved"}});

        i.variables.erase("src");
        a.expect_eq(i.run(list_comp), failure(Error::UnknownIdentifier));
        a.expect_eq(i.variables.find("src"), i.variables.end());
    });

    s.add_test("ListComp, not iterable", [](etest::IActions &a) {
        ListComp list_comp{
            .element = std::make_shared<Expression>(Identifier{"missing"}),
            .iterator_var = Identifier{"src"},
            .iterable = std::make_shared<Expression>(IntLiteral{.value = 42}),
        };

        Interpreter i;
        a.expect_eq(i.run(list_comp), failure(Error::NotIterable));
    });

    s.add_test("CallExpr, native function", [](etest::IActions &a) {
        Interpreter i;
        bool called = false;
        i.variables["native"] =
            Value{std::make_shared<NativeFn>([&](auto const &) -> std::expected<Value, Error> {
                called = true;
                return Value{42};
            })};

        auto call = CallExpr{
            .target = std::make_shared<Expression>(Identifier{"native"}),
            .args{},
        };

        a.expect_eq(i.run(call), Value{42});
        a.expect_eq(called, true);
    });

    s.add_test("CallExpr, native function, with args", [](etest::IActions &a) {
        Interpreter i;
        i.variables["native"] =
            Value{std::make_shared<NativeFn>([&](auto const &args) -> std::expected<Value, Error> {
                a.expect_eq(args.at(0), NativeArgument{.value = Value{"first"}});
                a.expect_eq(args.at(1), NativeArgument{.value = Value{2}});
                a.expect_eq(args.at(2), NativeArgument{.name = "third", .value = Value{"3!"}});
                return Value{19};
            })};

        auto call = CallExpr{
            .target = std::make_shared<Expression>(Identifier{"native"}),
            .args{
                Argument{.expr = StringLiteral{"first"}},
                Argument{.expr = IntLiteral{2}},
                Argument{.name = Identifier{"third"}, .expr = StringLiteral{"3!"}},
            },
        };

        a.expect_eq(i.run(call), Value{19});
    });

    s.add_test("CallExpr, error handling", [](etest::IActions &a) {
        CallExpr call{.target = std::make_shared<Expression>(Identifier{"fn"})};

        // Non-existent function.
        a.expect_eq(run(call), failure(Error::UnknownIdentifier));

        // Calling non-function.
        Interpreter i;
        i.variables["fn"] = Value{42};
        a.expect_eq(i.run(call), failure(Error::NotCallable));

        // Error evaluating arguments.
        i.variables["fn"] =
            Value{std::make_shared<NativeFn>([](auto const &) { return Value{1}; })};
        a.expect_eq(i.run(call), Value{1});
        call.args.push_back(Argument{.expr = Identifier{"hi"}});
        a.expect_eq(i.run(call), failure(Error::UnknownIdentifier));
        call.args.clear();

        // Error in native function.
        i.variables["fn"] = Value{std::make_shared<NativeFn>(
            [](auto const &) { return std::unexpected{Error::NotCallable}; })};
        a.expect_eq(i.run(call), failure(Error::NotCallable));
    });

    return s.run();
}
