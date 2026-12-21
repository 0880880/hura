#include "typechecker.hpp"
#include "parser.h"

#include "parse_data.h"
#include "type.hpp"
#include "userdata.hpp"

#include <iostream>
#include <map>
#include <stdexcept>
#include <utility>

struct VarDecl {
  Symbol name;
  TypeRef type;
};

struct TCContext {
  Module &mod;
  std::deque<std::vector<VarDecl>> scopes = {{}};

  void push_scope() { scopes.push_back({}); }

  void pop_scope() { scopes.pop_back(); }

  VarDecl &find(Symbol name) {
    for (int i = scopes.size() - 1; i >= 0; --i) {
      for (VarDecl &v : scopes[i]) {
        if (v.name == name) {
          return v;
        }
      }
    }
    throw std::runtime_error("Could not find variable with such name");
  }

  VarDecl &find(std::string_view name) { return find(strings().intern(name)); }
};

#define ANY_INT                                                                \
  Type::Kind::U8, Type::Kind::U16, Type::Kind::U32, Type::Kind::U64,           \
      Type::Kind::I8, Type::Kind::I16, Type::Kind::I32, Type::Kind::I64

template <typename... Expected>
void assert_type(TypeRef t, std::string_view message, Expected... expected) {
  static_assert((std::is_same_v<Expected, Type::Kind> && ...),
                "All expected types must be Type::Kind");

  if (((t->kind == expected) || ...)) [[likely]] {
    return;
  }

  std::cerr << message << '\n';
  std::fflush(stderr);
  std::abort();
}

template <typename... Expected>
void assert_type_ne(TypeRef t, std::string_view message, Expected... expected) {
  static_assert((std::is_same_v<Expected, Type::Kind> && ...),
                "All expected types must be Type::Kind");

  if (((t->kind != expected) && ...)) [[likely]] {
    return;
  }

  std::cerr << message << '\n';
  std::fflush(stderr);
  std::abort();
}

void assert_type(TypeRef t, TypeRef o, std::string_view message) {
  if (t == o) [[likely]] {
    return;
  }

  std::cerr << message << '\n';
  std::fflush(stderr);
  std::abort();
}

constexpr bool is_int(Type::Kind kind) {
  switch (kind) {
  case Type::Kind::U8:
  case Type::Kind::I8:
  case Type::Kind::U16:
  case Type::Kind::I16:
  case Type::Kind::U32:
  case Type::Kind::I32:
  case Type::Kind::U64:
  case Type::Kind::I64:
    return true;
  default:
    return false;
  }
}

constexpr bool is_sint(Type::Kind kind) {
  switch (kind) {
  case Type::Kind::I8:
  case Type::Kind::I16:
  case Type::Kind::I32:
  case Type::Kind::I64:
    return true;
  default:
    return false;
  }
}

constexpr bool is_uint(Type::Kind kind) {
  switch (kind) {
  case Type::Kind::U8:
  case Type::Kind::U16:
  case Type::Kind::U32:
  case Type::Kind::U64:
    return true;
  default:
    return false;
  }
}

constexpr bool is_float(Type::Kind kind) {
  return kind == Type::Kind::F32 || kind == Type::Kind::F64;
}

constexpr bool is_number(Type::Kind kind) {
  switch (kind) {
  case Type::Kind::IntLiteral:
  case Type::Kind::FloatLiteral:
  case Type::Kind::U8:
  case Type::Kind::I8:
  case Type::Kind::U16:
  case Type::Kind::I16:
  case Type::Kind::U32:
  case Type::Kind::I32:
  case Type::Kind::U64:
  case Type::Kind::I64:
  case Type::Kind::F32:
  case Type::Kind::F64:
    return true;
  default:
    return false;
  }
}

constexpr int integer_level(Type::Kind kind) {
  switch (kind) {
  case Type::Kind::U8:
    return 1;
  case Type::Kind::I8:
    return 2;
  case Type::Kind::U16:
    return 3;
  case Type::Kind::I16:
    return 4;
  case Type::Kind::U32:
    return 5;
  case Type::Kind::I32:
    return 6;
  case Type::Kind::U64:
    return 7;
  case Type::Kind::I64:
    return 8;
  default:
    return 0;
  }
}

void upgrade_type(Node &node, Type::Kind expected) {
  TypeThing *ptr = &static_cast<Userdata *>(node.user_data)->type;

  if (!is_number(ptr->t->kind)) {
    if (ptr->t->kind != expected) {
      throw std::runtime_error("Unexpected type");
    }
    return;
  }

  if ((ptr->t->kind == Type::Kind::IntLiteral &&
       (is_int(expected) || is_float(expected))) ||
      (ptr->t->kind == Type::Kind::FloatLiteral && is_float(expected))) {
    *ptr = to_tthing(types().make_primitive(expected));
  } else {
    // error
    throw std::runtime_error("Unexpected type");
  }
}

void upgrade_types(Node &lnode, Node &rnode) {
  TypeThing *left_ptr = &static_cast<Userdata *>(lnode.user_data)->type;
  TypeThing *right_ptr = &static_cast<Userdata *>(rnode.user_data)->type;

  if (!is_number(left_ptr->t->kind) || !is_number(right_ptr->t->kind)) {
    // error
    throw std::runtime_error("Unexpected types");
  }

  if (left_ptr->t->kind == Type::Kind::IntLiteral &&
      right_ptr->t->kind == Type::Kind::FloatLiteral) {
    *left_ptr = to_tthing(types().make_primitive(Type::Kind::FloatLiteral));
  } else if (left_ptr->t->kind == Type::Kind::FloatLiteral &&
             right_ptr->t->kind == Type::Kind::IntLiteral) {
    *right_ptr = to_tthing(types().make_primitive(Type::Kind::FloatLiteral));
  } else {
    if ((left_ptr->t->kind == Type::Kind::IntLiteral &&
         (is_int(right_ptr->t->kind) || is_float(right_ptr->t->kind))) ||
        (left_ptr->t->kind == Type::Kind::FloatLiteral &&
         is_float(right_ptr->t->kind))) {
      *left_ptr = to_tthing(right_ptr->t);
    } else if ((right_ptr->t->kind == Type::Kind::IntLiteral &&
                (is_int(left_ptr->t->kind) || is_float(left_ptr->t->kind))) ||
               (right_ptr->t->kind == Type::Kind::FloatLiteral &&
                is_float(left_ptr->t->kind))) {
      *right_ptr = to_tthing(left_ptr->t);
    }
  }
}

bool unify(TypeRef pattern, TypeRef type,
           std::map<Symbol, TypeRef> &substitution_map) {
  TypeRef p = pattern, t = type;
  if (p == t) {
    return false;
  }
  while (true) {
    if ((p->is(Type::Kind::Pointer) && t->is(Type::Kind::Pointer)) ||
        (p->is(Type::Kind::Reference) && t->is(Type::Kind::Reference)) ||
        (p->is(Type::Kind::Nullable) && t->is(Type::Kind::Nullable)) ||
        (p->is(Type::Kind::Slice) && t->is(Type::Kind::Slice))) {
      p = p->inner;
      t = t->inner;
    } else if (p->is(Type::Kind::TypeVar)) {
      if (substitution_map.contains(p->payload) &&
          substitution_map[t->payload] != t) {
        throw std::runtime_error("Type bind mismatch");
      }
      substitution_map[p->payload] = t;
      return true;
    } else {
      throw std::runtime_error("Invalid type");
    }
  }
}

TypeRef substitute(TypeRef type, std::map<Symbol, TypeRef> &substitution_map) {
  switch (type->kind) {
  case Type::Kind::Pointer:
    return types().make_pointer(substitute(type->inner, substitution_map));
  case Type::Kind::Reference:
    return types().make_reference(substitute(type->inner, substitution_map));
  case Type::Kind::Nullable:
    return types().make_nullable(substitute(type->inner, substitution_map));
  case Type::Kind::Slice:
    return types().make_slice(substitute(type->inner, substitution_map));
  case Type::Kind::Array:
    return types().make_array(substitute(type->inner, substitution_map),
                              type->payload);
  case Type::Kind::TypeVar:
    if (!substitution_map.contains(type->payload)) {
      throw std::runtime_error("Invalid type var.");
    }
    return substitution_map[type->payload];
  default:
    return type;
  }
}

TypeThing expr_type(TCContext &ctx, Parser::ExprNode &expr);

TypeThing primary_type(TCContext &ctx, Parser::PrimaryNode &primary) {
  switch (primary.kind()) {
  case Parser::PrimaryKind::BOOLEAN: {
    TypeThing t = to_tthing(types().make_primitive(Type::Kind::Boolean));
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::NUMBER: {
    bool is_float = false;
    for (char c : substr(ctx.mod, primary.number())) {
      if (c == '.') {
        is_float = true;
        break;
      }
    }
    TypeThing t = to_tthing(types().make_primitive(
        is_float ? Type::Kind::FloatLiteral : Type::Kind::IntLiteral));
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::CH: {
    TypeThing t = to_tthing(types().make_primitive(Type::Kind::U8));
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::GROUP: {
    TypeThing t = expr_type(ctx, primary.group().expr());
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::IDENTIFIER: {
    const std::string_view id = substr(ctx.mod, primary.identifier());
    if (id == "ptrcast") {
      TypeRef T = types().make_var(strings().intern("T")),
              V = types().make_var(strings().intern("V"));
      TypeThing t = to_tthing(types().make_generic_intrinsic(
          Intrinsic::ptrcast, types().make_pointer(T), {{T, V}},
          {{types().make_pointer(V)}}));
      primary.user_data = new Userdata{t};
      return t;
    } else if (id == "bitcast") {
      TypeRef T = types().make_var(strings().intern("T")),
              V = types().make_var(strings().intern("V"));
      TypeThing t = to_tthing(types().make_generic_intrinsic(
          Intrinsic::bitcast, T, {{T, V}}, {{V}}));
      primary.user_data = new Userdata{t};
      return t;
    } else if (id == "trunc") {
      TypeRef T = types().make_var(strings().intern("T")),
              V = types().make_var(strings().intern("V"));
      TypeThing t = to_tthing(
          types().make_generic_intrinsic(Intrinsic::trunc, T, {{T, V}}, {{V}}));
      primary.user_data = new Userdata{t};
      return t;
    } else if (id == "cast") {
      TypeRef T = types().make_var(strings().intern("T")),
              V = types().make_var(strings().intern("V"));
      TypeThing t = to_tthing(
          types().make_generic_intrinsic(Intrinsic::cast, T, {{T, V}}, {{V}}));
      primary.user_data = new Userdata{t};
      return t;
    }
    VarDecl var = ctx.find(id);
    TypeThing t = to_tthing(var.type, true);
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::_ERROR: {
    TypeThing t = to_tthing(types().make_primitive(Type::Kind::Error));
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::STRING: {
    TypeThing t = to_tthing(types().make_struct(decls().declare(
        GLOBAL_DECL, UserTypeDecl::Kind::Struct, strings().intern("string"))));
    primary.user_data = new Userdata{t};
    return t;
  }
  }
}

TypeThing postfix_type(TCContext &ctx, Parser::PostfixExprNode &postfix) {
  if (auto *primary = postfix.try_as<Parser::PostfixExpr_primaryNode>()) {
    TypeThing t = primary_type(ctx, primary->get());
    postfix.user_data = new Userdata{t};
    return t;
  } else if (auto *pm = postfix.try_as<Parser::PostfixExpr_pmNode>()) {
    TypeThing struct_type = postfix_type(ctx, pm->expr());
    assert_type(struct_type.t, "PM LHS must be struct.", Type::Kind::Struct);
    UserTypeDecl &decl = decls().get(DeclId::from(struct_type.t->payload));
    Symbol name = strings().intern(substr(ctx.mod, pm->name()));
    for (const Field &field : decl.fields) {
      if (field.name == name) { // check accessiblity
        TypeThing m = to_tthing(field.type, true);
        postfix.user_data = new Userdata{m};
        return m;
      }
    }
    for (const Method &method : decl.methods) {
      if (method.name == name) { // check accessiblity
        TypeThing m = to_tthing(method.type, true);
        postfix.user_data = new Userdata{m};
        return m;
      }
    }
    throw std::runtime_error("No member with name ...");
  } else if (auto *index = postfix.try_as<Parser::PostfixExpr_indexNode>()) {
    TypeThing t = postfix_type(ctx, index->expr());
    TypeThing idx_type = expr_type(ctx, index->idx());
    assert_type(t.t, "Can only index array, slice, or pointer",
                Type::Kind::Array, Type::Kind::Slice, Type::Kind::Pointer);
    assert_type(idx_type.t, "Index must be integer.", ANY_INT);
    TypeThing out = to_tthing(t.t->inner, true);
    postfix.user_data = new Userdata{out};
    return out;
  } else if (auto *slice_all =
                 postfix.try_as<Parser::PostfixExpr_slice_allNode>()) {
    TypeThing t = postfix_type(ctx, slice_all->expr());
    assert_type(t.t, "Can only slice pointer, array, or another slice.",
                Type::Kind::Pointer, Type::Kind::Array, Type::Kind::Slice);
    TypeThing slice_type = to_tthing(types().make_slice(t.t));
    postfix.user_data = new Userdata{slice_type};
    return slice_type;
  } else if (auto *slice_left =
                 postfix.try_as<Parser::PostfixExpr_slice_leftNode>()) {
    TypeThing t = postfix_type(ctx, slice_left->expr());
    assert_type(t.t, "Can only slice pointer, array, or another slice.",
                Type::Kind::Pointer, Type::Kind::Array, Type::Kind::Slice);
    TypeThing left = expr_type(ctx, slice_left->left());
    assert_type(left.t, "Slice index can only be int", ANY_INT);
    TypeThing slice_type = to_tthing(types().make_slice(t.t));
    postfix.user_data = new Userdata{slice_type};
    return slice_type;
  } else if (auto *slice_right =
                 postfix.try_as<Parser::PostfixExpr_slice_rightNode>()) {
    TypeThing t = postfix_type(ctx, slice_right->expr());
    assert_type(t.t, "Can only slice pointer, array, or another slice.",
                Type::Kind::Pointer, Type::Kind::Array, Type::Kind::Slice);
    TypeThing right = expr_type(ctx, slice_right->right());
    assert_type(right.t, "Slice index can only be int", ANY_INT);
    TypeThing slice_type = to_tthing(types().make_slice(t.t));
    postfix.user_data = new Userdata{slice_type};
    return slice_type;
  } else if (auto *slice = postfix.try_as<Parser::PostfixExpr_sliceNode>()) {
    TypeThing t = postfix_type(ctx, slice->expr());
    assert_type(t.t, "Can only slice pointer, array, or another slice.",
                Type::Kind::Pointer, Type::Kind::Array, Type::Kind::Slice);
    TypeThing left = expr_type(ctx, slice->left());
    assert_type(left.t, "Slice left index can only be int", ANY_INT);
    TypeThing right = expr_type(ctx, slice->right());
    assert_type(right.t, "Slice right index can only be int", ANY_INT);
    TypeThing slice_type = to_tthing(types().make_slice(t.t));
    postfix.user_data = new Userdata{slice_type};
    return slice_type;
  } else if (auto *call = postfix.try_as<Parser::PostfixExpr_callNode>()) {
    TypeThing func_type = postfix_type(ctx, call->expr());
    assert_type_ne(func_type.t, "Calling generic function without <>",
                   Type::Kind::GenericFunc);
    assert_type(func_type.t, "Expression is not a function", Type::Kind::Func);
    if (func_type.t->is_intrinsic) {
      throw std::runtime_error("Invalid call to intrinsic");
    }
    Parser::ArgsOptNode *args_opt = &call->args();
    std::vector<TypeRef> params;
    if (args_opt->kind() == Parser::ArgsOptKind::HAS) {
      Parser::ArgsNode *args = &args_opt->has().args();
      while (args != nullptr) {
        if (args->kind() == Parser::ArgsKind::MORE) {
          params.push_back(expr_type(ctx, args->more().last()).t);
          args = &args->more().rest();
        } else {
          params.push_back(expr_type(ctx, args->single().get()).t);
          args = nullptr;
        }
      }
    }
    if (func_type.t->params.size() != params.size()) {
      throw std::runtime_error(
          "Function call expected N arguments but got M instead.");
    }
    for (size_t i = 0, j = params.size() - 1; i < params.size(); ++i, --j) {
      if (params[j] != func_type.t->params[i]) {
        throw std::runtime_error("Type mismatch");
      }
    }
    TypeThing out = to_tthing(func_type.t->inner);
    postfix.user_data = new Userdata{out};
    return out;
  } else if (auto *generic =
                 postfix.try_as<Parser::PostfixExpr_genericNode>()) {
    TypeThing func_type = postfix_type(ctx, generic->expr());
    assert_type(func_type.t, "Cannot call function with <>", Type::Kind::Func);
    assert_type(func_type.t, "Expression is not a generic function",
                Type::Kind::GenericFunc);
    Parser::ArgsOptNode *args_opt = &call->args();
    std::vector<TypeRef> params;
    if (args_opt->kind() == Parser::ArgsOptKind::HAS) {
      Parser::ArgsNode *args = &args_opt->has().args();
      while (args != nullptr) {
        if (args->kind() == Parser::ArgsKind::MORE) {
          params.push_back(expr_type(ctx, args->more().last()).t);
          args = &args->more().rest();
        } else {
          params.push_back(expr_type(ctx, args->single().get()).t);
          args = nullptr;
        }
      }
    }
    Parser::TypesOptNode *generic_params_opt = &generic->types();
    std::vector<TypeRef> types;
    if (generic_params_opt->kind() == Parser::TypesOptKind::HAS) {
      Parser::TypesNode *generic_params = &generic_params_opt->has().types();
      while (generic_params != nullptr) {
        if (generic_params->kind() == Parser::TypesKind::MORE) {
          types.push_back(parse_type(ctx.mod, generic_params->more().last()));
          generic_params = &generic_params->more().rest();
        } else {
          types.push_back(parse_type(ctx.mod, generic_params->single().get()));
          generic_params = nullptr;
        }
      }
    }
    std::map<Symbol, TypeRef> substitution_map;
    bool end = false;
    for (size_t i = params.size() - 1; i >= 0; --i) {
      size_t j = params.size() - 1 - i;
      bool inferred = unify(func_type.t->params[func_type.t->payload + j],
                            params[i], substitution_map);
      if (!inferred && !end) {
        end = true;
      } else if (inferred && end) {
        throw std::runtime_error("Mixing generics is not valid");
      }
    }
    if (func_type.t->payload != types.size() + substitution_map.size()) {
      throw std::runtime_error("Generic function call expected N generic "
                               "arguments but got M instead.");
    }
    if (func_type.t->params.size() != params.size() + types.size()) {
      throw std::runtime_error("Generic function call expected N "
                               "arguments but got M instead.");
    }
    for (size_t i = 0, j = types.size() - 1; i < types.size(); ++i, --j) {
      substitution_map[func_type.t->params[i]->payload] = types[j];
    }

    TypeRef ret_type = func_type.t->inner;
    if (ret_type->is(Type::Kind::TypeVar)) {
      if (!substitution_map.contains(ret_type->payload)) {
        std::unreachable();
      }
      ret_type = substitution_map[ret_type->payload];
    }

    if (func_type.t->is_intrinsic) {
      switch (func_type.t->payload) {
      case static_cast<uint64_t>(Intrinsic::ptrcast):
        break;
      case static_cast<uint64_t>(Intrinsic::bitcast): {
        assert_type(ret_type, "Return type must be a struct",
                    Type::Kind::Struct);
        assert_type(params[0], "Input type must be a struct",
                    Type::Kind::Struct);
        const UserTypeDecl &ret_decl =
            decls().get(DeclId::from(ret_type->payload));
        const UserTypeDecl &param_decl =
            decls().get(DeclId::from(params[0]->payload));
        if (ret_decl.size != param_decl.size) {
          throw std::runtime_error(
              "Struct [return]'s size doesn't match struct [param]'s size");
        }
        break;
      }
      case static_cast<uint64_t>(Intrinsic::trunc): {
        if (!is_number(ret_type->kind)) {
          throw std::runtime_error("Return type must be a number");
        }
        if (!is_number(params[0]->kind)) {
          throw std::runtime_error("Input type must be a number");
        }
        if (ret_type == params[0]) {
          throw std::runtime_error(
              "Input type and return type are equal, useless cast.");
        }
        if (is_float(ret_type->kind)) {
          assert_type(ret_type, "Return type must be F32", Type::Kind::F32);
          assert_type(params[0], "Input type must be F64", Type::Kind::F64);
        }
        if (is_int(ret_type->kind)) {
          if (!is_float(params[0]->kind)) {
            if (integer_level(params[0]->kind) <
                integer_level(ret_type->kind)) {
              throw std::runtime_error(
                  "Cannot trunc X to Y (mismatched levels)");
            }
          }
        }
        break;
      }
      case static_cast<uint64_t>(Intrinsic::cast): {
        if (!is_number(ret_type->kind)) {
          throw std::runtime_error("Return type must be a number");
        }
        if (!is_number(params[0]->kind)) {
          throw std::runtime_error("Input type must be a number");
        }
        if (ret_type == params[0]) {
          throw std::runtime_error(
              "Input type and return type are equal, useless cast.");
        }
        if (is_float(ret_type->kind)) {
          assert_type(ret_type, "Return type must be F64", Type::Kind::F64);
          assert_type(params[0], "Input type must be F32", Type::Kind::F32);
        }
        if (is_int(ret_type->kind)) {
          if (!is_float(params[0]->kind)) {
            if (is_sint(ret_type->kind) && is_uint(params[0]->kind)) {
              throw std::runtime_error("Cannot cast uint to sint");
            }
            if (integer_level(params[0]->kind) >
                integer_level(ret_type->kind)) {
              throw std::runtime_error(
                  "Cannot cast X to Y (mismatched levels)");
            }
          }
        }
        break;
      }
      default: {
        throw std::runtime_error("Invalid call to intrinsic");
      }
      }
    }

    TypeThing out = to_tthing(ret_type);
    postfix.user_data = new Userdata{out};
    return out;
  }
  std::unreachable();
}

TypeThing unary_type(TCContext &ctx, Parser::UnaryExprNode &unary) {
  switch (unary.kind()) {
  case Parser::UnaryExprKind::NO_UNARY: {
    TypeThing left = postfix_type(ctx, unary.no_unary().expr());
    unary.user_data = new Userdata{left};
    return left;
  }
  case Parser::UnaryExprKind::UNARY: {
    TypeThing left = unary_type(ctx, unary.unary().expr());
    switch (unary.unary().op().kind()) {
    case Parser::UnaryOpKind::AMPERSAND: {
      TypeThing t = to_tthing(types().make_pointer(left.t));
      unary.user_data = new Userdata{t};
      return t;
    }
    case Parser::UnaryOpKind::TIMES: {
      assert_type(left.t, "Type must be pointer or reference",
                  Type::Kind::Pointer, Type::Kind::Reference);
      TypeThing t = to_tthing(left.t->inner, true);
      unary.user_data = new Userdata{t};
      return t;
    }
    default:
      unary.user_data = new Userdata{left};
      return left;
    }
  }
  case Parser::UnaryExprKind::TRY_ABORT: {
    TypeThing left = unary_type(ctx, unary.try_abort().expr());
    left.is_lvalue = false;
    unary.user_data = new Userdata{left};
    return left;
  }
  case Parser::UnaryExprKind::TRY_NULLABLE: {
    TypeThing left = unary_type(ctx, unary.try_nullable().expr());
    TypeThing t = to_tthing(types().make_nullable(left.t));
    unary.user_data = new Userdata{t};
    return t;
  }
  case Parser::UnaryExprKind::_COPY: {
    TypeThing left = unary_type(ctx, unary._copy().expr());
    assert_type(left.t, "copy expression must be a struct", Type::Kind::Struct);
    left.is_lvalue = false;
    unary.user_data = new Userdata{left};
    return left;
  }
  case Parser::UnaryExprKind::_MOVE: {
    TypeThing left = unary_type(ctx, unary._move().expr());
    assert_type(left.t, "move expression must be a struct or a pointer",
                Type::Kind::Struct, Type::Kind::Pointer);
    left.is_lvalue = false;
    unary.user_data = new Userdata{left};
    return left;
  }
  }
}

TypeThing mul_type(TCContext &ctx, Parser::MulExprNode &mul) {
  if (mul.kind() == Parser::MulExprKind::NO_MUL) {
    TypeThing left = unary_type(ctx, mul.no_mul().left());
    mul.user_data = new Userdata{left};
    return left;
  } else {
    upgrade_types(mul.mul().left(), mul.mul().right());

    TypeThing left = mul_type(ctx, mul.mul().left());
    TypeThing right = unary_type(ctx, mul.mul().right());

    assert_type(left.t, right.t, "Type mismatch");
    left.is_lvalue = false;

    mul.user_data = new Userdata{left};

    return left;
  }
}

TypeThing add_type(TCContext &ctx, Parser::AddExprNode &add) {
  if (add.kind() == Parser::AddExprKind::NO_ADD) {
    TypeThing left = mul_type(ctx, add.no_add().left());
    add.user_data = new Userdata{left};
    return left;
  } else {
    upgrade_types(add.add().left(), add.add().right());

    TypeThing left = add_type(ctx, add.add().left());
    TypeThing right = mul_type(ctx, add.add().right());

    assert_type(left.t, right.t, "Type mismatch");
    left.is_lvalue = false;

    add.user_data = new Userdata{left};

    return left;
  }
}

TypeThing shift_type(TCContext &ctx, Parser::ShiftExprNode &shift) {
  if (shift.kind() == Parser::ShiftExprKind::NO_SHIFT) {
    TypeThing left = add_type(ctx, shift.no_shift().left());
    shift.user_data = new Userdata{left};
    return left;
  } else {
    TypeThing left = shift_type(ctx, shift.shift().left());
    TypeThing right = add_type(ctx, shift.shift().right());

    assert_type(left.t, "LHS must be int", ANY_INT);
    assert_type(right.t, "RHS must be int", ANY_INT);
    left.is_lvalue = false;

    shift.user_data = new Userdata{left};

    return left;
  }
}

TypeThing rel_type(TCContext &ctx, Parser::RelExprNode &rel) {
  if (rel.kind() == Parser::RelExprKind::NO_REL) {
    TypeThing left = shift_type(ctx, rel.no_rel().left());
    rel.user_data = new Userdata{left};
    return left;
  } else {
    upgrade_types(rel.rel().left(), rel.rel().right());

    TypeThing left = rel_type(ctx, rel.rel().left());
    TypeThing right = shift_type(ctx, rel.rel().right());

    assert_type(left.t, right.t, "Type mismatch");

    TypeThing t = to_tthing(types().make_primitive(Type::Kind::Boolean));

    rel.user_data = new Userdata{t};

    return t;
  }
}

TypeThing eq_type(TCContext &ctx, Parser::EQExprNode &eq) {
  if (eq.kind() == Parser::EQExprKind::NO_EQ) {
    TypeThing left = rel_type(ctx, eq.no_eq().left());
    eq.user_data = new Userdata{left};
    return left;
  } else {
    upgrade_types(eq.eq().left(), eq.eq().right());

    TypeThing left = eq_type(ctx, eq.eq().left());
    TypeThing right = rel_type(ctx, eq.eq().right());

    assert_type(left.t, right.t, "Type mismatch");

    TypeThing t = to_tthing(types().make_primitive(Type::Kind::Boolean));

    eq.user_data = new Userdata{t};

    return t;
  }
}

TypeThing and_type(TCContext &ctx, Parser::ANDExprNode &ande) {
  if (ande.kind() == Parser::ANDExprKind::NO_AND) {
    TypeThing left = eq_type(ctx, ande.no_and().left());
    ande.user_data = new Userdata{left};
    return left;
  } else {
    TypeThing left = and_type(ctx, ande._and().left());
    TypeThing right = eq_type(ctx, ande._and().right());

    assert_type(left.t, "Expected int", ANY_INT);
    assert_type(right.t, "Expected int", ANY_INT);
    assert_type(left.t, right.t, "Type mismatch");

    left.is_lvalue = false;

    ande.user_data = new Userdata{left};

    return left;
  }
}

TypeThing xor_type(TCContext &ctx, Parser::XORExprNode &xore) {
  if (xore.kind() == Parser::XORExprKind::NO_XOR) {
    TypeThing left = and_type(ctx, xore.no_xor().left());
    xore.user_data = new Userdata{left};
    return left;
  } else {
    TypeThing left = xor_type(ctx, xore._xor().left());
    TypeThing right = and_type(ctx, xore._xor().right());

    assert_type(left.t, "Expected int", Type::Kind::Boolean, ANY_INT);
    assert_type(right.t, "Expected int", Type::Kind::Boolean, ANY_INT);
    assert_type(left.t, right.t, "Type mismatch");

    left.is_lvalue = false;

    xore.user_data = new Userdata{left};

    return left;
  }
}

TypeThing or_type(TCContext &ctx, Parser::ORExprNode &ore) {
  if (ore.kind() == Parser::ORExprKind::NO_OR) {
    TypeThing left = xor_type(ctx, ore.no_or().left());
    ore.user_data = new Userdata{left};
    return left;
  } else {
    TypeThing left = or_type(ctx, ore._or().left());
    TypeThing right = xor_type(ctx, ore._or().right());

    assert_type(left.t, "Expected boolean or int", ANY_INT);
    assert_type(right.t, "Expected boolean or int", ANY_INT);
    assert_type(left.t, right.t, "Type mismatch");

    left.is_lvalue = false;

    ore.user_data = new Userdata{left};

    return left;
  }
}

TypeThing land_type(TCContext &ctx, Parser::LANDExprNode &land) {
  if (land.kind() == Parser::LANDExprKind::NO_LAND) {
    TypeThing left = or_type(ctx, land.no_land().left());
    land.user_data = new Userdata{left};
    return left;
  } else {
    TypeThing left = land_type(ctx, land.land().left());
    TypeThing right = or_type(ctx, land.land().right());

    assert_type(left.t, "Expected boolean", Type::Kind::Boolean);
    assert_type(right.t, "Expected boolean", Type::Kind::Boolean);

    left.is_lvalue = false;

    land.user_data = new Userdata{left};

    return left;
  }
}

TypeThing lor_type(TCContext &ctx, Parser::LORExprNode &lor) {
  if (lor.kind() == Parser::LORExprKind::NO_LOR) {
    TypeThing left = land_type(ctx, lor.no_lor().left());
    lor.user_data = new Userdata{left};
    return left;
  } else {
    TypeThing left = lor_type(ctx, lor.lor().left());
    TypeThing right = land_type(ctx, lor.lor().right());

    assert_type(left.t, "Expected boolean", Type::Kind::Boolean);
    assert_type(right.t, "Expected boolean", Type::Kind::Boolean);

    left.is_lvalue = false;

    lor.user_data = new Userdata{left};

    return left;
  }
}

TypeThing cond_type(TCContext &ctx, Parser::CondExprNode &cond) {
  if (cond.kind() == Parser::CondExprKind::NO_TERNARY) {
    TypeThing left = lor_type(ctx, cond.no_ternary().left());
    cond.user_data = new Userdata{left};
    return left;
  } else {
    upgrade_types(cond.ternary()._true(), cond.ternary()._false());

    TypeThing condition = lor_type(ctx, cond.ternary().cond());
    TypeThing left = expr_type(ctx, cond.ternary()._true());
    /*TypeThing right = */ cond_type(ctx, cond.ternary()._false());

    assert_type(condition.t, "Ternary condition must be boolean",
                Type::Kind::Boolean);

    TypeThing out = to_tthing(left.t);
    cond.user_data = new Userdata{out};
    return left;
  }
}

TypeThing expr_type(TCContext &ctx, Parser::ExprNode &expr) {
  if (expr.kind() == Parser::ExprKind::NO_EXPR) {
    TypeThing left = cond_type(ctx, expr.no_expr().left());
    expr.user_data = new Userdata{left};
    return left;
  } else {
    TypeThing left = postfix_type(ctx, expr.expr().left());
    upgrade_type(expr.expr().right(), left.t->kind);

    /*TypeThing right = */ expr_type(ctx, expr.expr().right());

    if (!left.is_lvalue) {
      throw std::runtime_error("Assignment LHS must be a lvalue");
    }

    expr.user_data = new Userdata{left};
    return left;
  }
}

void check_code(TCContext &ctx, Parser::CodeNode *code) {
  if (auto *expr = code->try_as<Parser::Code_expressionNode>()) {
    expr_type(ctx, expr->get());
  }
}

void check_block(TCContext &ctx, Parser::BlockNode &block) {
  std::vector<Parser::CodeNode *> codes;

  Parser::CodesNode *codes_node = &block.codes();

  while (codes_node->kind() != Parser::CodesKind::EPSILON) {
    codes.push_back(&codes_node->has().code());
    codes_node = &codes_node->has().more();
  }

  ctx.push_scope();

  for (size_t i = codes.size() - 1; i >= 0; --i) {
    check_code(ctx, codes[i]);
  }

  ctx.pop_scope();
}

void check_function(Module &mod, Parser::FunctionNode &func_node) {
  TCContext ctx = {mod};
  if (func_node.kind() == Parser::FunctionKind::NORMAL) {
    check_block(ctx, func_node.normal().codes());
  } else {
    check_block(ctx, func_node.with_mods().codes());
  }
}