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
  std::deque<std::vector<VarDecl>> scopes;

  void push_scope() { scopes.push_back({}); }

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
  TypeRef *ptr = &static_cast<Userdata *>(node.user_data)->type;
  TypeRef t = *ptr;

  if (!is_number(t->kind)) {
    if (t->kind != expected) {
      throw std::runtime_error("Unexpected type");
    }
    return;
  }

  if ((t->kind == Type::Kind::IntLiteral &&
       (is_int(expected) || is_float(expected))) ||
      (t->kind == Type::Kind::FloatLiteral && is_float(expected))) {
    *ptr = types().make_primitive(expected);
  } else {
    // error
    throw std::runtime_error("Unexpected type");
  }
}

void upgrade_types(Node &lnode, Node &rnode) {
  TypeRef *left_ptr = &static_cast<Userdata *>(lnode.user_data)->type;
  TypeRef *right_ptr = &static_cast<Userdata *>(rnode.user_data)->type;
  TypeRef left = *left_ptr;
  TypeRef right = *right_ptr;

  if (!is_number(left->kind) || !is_number(right->kind)) {
    // error
    throw std::runtime_error("Unexpected types");
  }

  if (left->kind == Type::Kind::IntLiteral &&
      right->kind == Type::Kind::FloatLiteral) {
    *left_ptr = types().make_primitive(Type::Kind::FloatLiteral);
  } else if (left->kind == Type::Kind::FloatLiteral &&
             right->kind == Type::Kind::IntLiteral) {
    *right_ptr = types().make_primitive(Type::Kind::FloatLiteral);
  } else {
    if ((left->kind == Type::Kind::IntLiteral &&
         (is_int(right->kind) || is_float(right->kind))) ||
        (left->kind == Type::Kind::FloatLiteral && is_float(right->kind))) {
      *left_ptr = right;
    } else if ((right->kind == Type::Kind::IntLiteral &&
                (is_int(left->kind) || is_float(left->kind))) ||
               (right->kind == Type::Kind::FloatLiteral &&
                is_float(left->kind))) {
      *right_ptr = left;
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

TypeRef expr_type(TCContext &ctx, Parser::ExprNode &expr);

TypeRef primary_type(TCContext &ctx, Parser::PrimaryNode &primary) {
  switch (primary.kind()) {
  case Parser::PrimaryKind::BOOLEAN: {
    TypeRef t = types().make_primitive(Type::Kind::Boolean);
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
    TypeRef t = types().make_primitive(is_float ? Type::Kind::FloatLiteral
                                                : Type::Kind::IntLiteral);
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::CH: {
    TypeRef t = types().make_primitive(Type::Kind::U8);
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::GROUP: {
    TypeRef t = expr_type(ctx, primary.group().expr());
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::IDENTIFIER: {
    const std::string_view id = substr(ctx.mod, primary.identifier());
    if (id == "ptrcast") {
      TypeRef T = types().make_var(strings().intern("T")),
              V = types().make_var(strings().intern("V"));
      TypeRef t = types().make_generic_intrinsic(
          Intrinsic::ptrcast, types().make_pointer(T), {{T, V}},
          {{types().make_pointer(V)}});
      primary.user_data = new Userdata{t};
      return t;
    } else if (id == "bitcast") {
      TypeRef T = types().make_var(strings().intern("T")),
              V = types().make_var(strings().intern("V"));
      TypeRef t = types().make_generic_intrinsic(Intrinsic::bitcast, T,
                                                 {{T, V}}, {{V}});
      primary.user_data = new Userdata{t};
      return t;
    } else if (id == "trunc") {
      TypeRef T = types().make_var(strings().intern("T")),
              V = types().make_var(strings().intern("V"));
      TypeRef t =
          types().make_generic_intrinsic(Intrinsic::trunc, T, {{T, V}}, {{V}});
      primary.user_data = new Userdata{t};
      return t;
    } else if (id == "cast") {
      TypeRef T = types().make_var(strings().intern("T")),
              V = types().make_var(strings().intern("V"));
      TypeRef t =
          types().make_generic_intrinsic(Intrinsic::cast, T, {{T, V}}, {{V}});
      primary.user_data = new Userdata{t};
      return t;
    }
    VarDecl var = ctx.find(id);
    primary.user_data = new Userdata{var.type};
    return var.type;
  }
  case Parser::PrimaryKind::_ERROR: {
    TypeRef t = types().make_primitive(Type::Kind::Error);
    primary.user_data = new Userdata{t};
    return t;
  }
  case Parser::PrimaryKind::STRING: {
    return;
  }
  }
}

TypeRef postfix_type(TCContext &ctx, Parser::PostfixExprNode &postfix) {
  if (auto *primary = postfix.try_as<Parser::PostfixExpr_primaryNode>()) {
    TypeRef t = primary_type(ctx, primary->get());
    postfix.user_data = new Userdata{t};
    return t;
  } else if (auto *pm = postfix.try_as<Parser::PostfixExpr_pmNode>()) {
    TypeRef struct_type = postfix_type(ctx, pm->expr());
    assert_type(struct_type, "PM LHS must be struct.", Type::Kind::Struct);
    UserTypeDecl &decl = ctx.mod.decls.get(DeclId(struct_type->payload).local);
    Symbol name = strings().intern(substr(ctx.mod, pm->name()));
    for (const Field &field : decl.fields) {
      if (field.name == name) { // check accessiblity
        postfix.user_data = new Userdata{field.type};
        return field.type;
      }
    }
    for (const Method &method : decl.methods) {
      if (method.name == name) { // check accessiblity
        postfix.user_data = new Userdata{method.type};
        return method.type;
      }
    }
    throw std::runtime_error("No member with name ...");
  } else if (auto *index = postfix.try_as<Parser::PostfixExpr_indexNode>()) {
    TypeRef t = postfix_type(ctx, index->expr());
    TypeRef idx_type = expr_type(ctx, index->idx());
    assert_type(t, "Can only index array, slice, or pointer", Type::Kind::Array,
                Type::Kind::Slice, Type::Kind::Pointer);
    assert_type(idx_type, "Index must be integer.", ANY_INT);
    postfix.user_data = new Userdata{t->inner};
    return t->inner;
  } else if (auto *slice_all =
                 postfix.try_as<Parser::PostfixExpr_slice_allNode>()) {
    TypeRef t = postfix_type(ctx, slice_all->expr());
    assert_type(t, "Can only slice pointer, array, or another slice.",
                Type::Kind::Pointer, Type::Kind::Array, Type::Kind::Slice);
    TypeRef slice_type = types().make_slice(t);
    postfix.user_data = new Userdata{slice_type};
    return slice_type;
  } else if (auto *slice_left =
                 postfix.try_as<Parser::PostfixExpr_slice_leftNode>()) {
    TypeRef t = postfix_type(ctx, slice_left->expr());
    assert_type(t, "Can only slice pointer, array, or another slice.",
                Type::Kind::Pointer, Type::Kind::Array, Type::Kind::Slice);
    TypeRef left = expr_type(ctx, slice_left->left());
    assert_type(left, "Slice index can only be int", ANY_INT);
    TypeRef slice_type = types().make_slice(t);
    postfix.user_data = new Userdata{slice_type};
    return slice_type;
  } else if (auto *slice_right =
                 postfix.try_as<Parser::PostfixExpr_slice_rightNode>()) {
    TypeRef t = postfix_type(ctx, slice_right->expr());
    assert_type(t, "Can only slice pointer, array, or another slice.",
                Type::Kind::Pointer, Type::Kind::Array, Type::Kind::Slice);
    TypeRef right = expr_type(ctx, slice_right->right());
    assert_type(right, "Slice index can only be int", ANY_INT);
    TypeRef slice_type = types().make_slice(t);
    postfix.user_data = new Userdata{slice_type};
    return slice_type;
  } else if (auto *slice = postfix.try_as<Parser::PostfixExpr_sliceNode>()) {
    TypeRef t = postfix_type(ctx, slice->expr());
    assert_type(t, "Can only slice pointer, array, or another slice.",
                Type::Kind::Pointer, Type::Kind::Array, Type::Kind::Slice);
    TypeRef left = expr_type(ctx, slice->left());
    assert_type(left, "Slice left index can only be int", ANY_INT);
    TypeRef right = expr_type(ctx, slice->right());
    assert_type(right, "Slice right index can only be int", ANY_INT);
    TypeRef slice_type = types().make_slice(t);
    postfix.user_data = new Userdata{slice_type};
    return slice_type;
  } else if (auto *call = postfix.try_as<Parser::PostfixExpr_callNode>()) {
    TypeRef func_type = postfix_type(ctx, call->expr());
    assert_type_ne(func_type, "Calling generic function without <>",
                   Type::Kind::GenericFunc);
    assert_type(func_type, "Expression is not a function", Type::Kind::Func);
    if (func_type->is_intrinsic) {
      throw std::runtime_error("Invalid call to intrinsic");
    }
    Parser::ArgsOptNode *args_opt = &call->args();
    std::vector<TypeRef> params;
    if (args_opt->kind() == Parser::ArgsOptKind::HAS) {
      Parser::ArgsNode *args = &args_opt->has().args();
      while (args != nullptr) {
        if (args->kind() == Parser::ArgsKind::MORE) {
          params.push_back(expr_type(ctx, args->more().last()));
          args = &args->more().rest();
        } else {
          params.push_back(expr_type(ctx, args->single().get()));
          args = nullptr;
        }
      }
    }
    if (func_type->params.size() != params.size()) {
      throw std::runtime_error(
          "Function call expected N arguments but got M instead.");
    }
    for (size_t i = 0, j = params.size() - 1; i < params.size(); ++i, --j) {
      if (params[j] != func_type->params[i]) {
        throw std::runtime_error("Type mismatch");
      }
    }
    postfix.user_data = new Userdata{func_type->inner};
    return func_type->inner;
  } else if (auto *generic =
                 postfix.try_as<Parser::PostfixExpr_genericNode>()) {
    TypeRef func_type = postfix_type(ctx, generic->expr());
    assert_type(func_type, "Cannot call function with <>", Type::Kind::Func);
    assert_type(func_type, "Expression is not a generic function",
                Type::Kind::GenericFunc);
    Parser::ArgsOptNode *args_opt = &call->args();
    std::vector<TypeRef> params;
    if (args_opt->kind() == Parser::ArgsOptKind::HAS) {
      Parser::ArgsNode *args = &args_opt->has().args();
      while (args != nullptr) {
        if (args->kind() == Parser::ArgsKind::MORE) {
          params.push_back(expr_type(ctx, args->more().last()));
          args = &args->more().rest();
        } else {
          params.push_back(expr_type(ctx, args->single().get()));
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
      bool inferred = unify(func_type->params[func_type->payload + j],
                            params[i], substitution_map);
      if (!inferred && !end) {
        end = true;
      } else if (inferred && end) {
        throw std::runtime_error("Mixing generics is not valid");
      }
    }
    if (func_type->payload != types.size() + substitution_map.size()) {
      throw std::runtime_error("Generic function call expected N generic "
                               "arguments but got M instead.");
    }
    if (func_type->params.size() != params.size() + types.size()) {
      throw std::runtime_error("Generic function call expected N "
                               "arguments but got M instead.");
    }
    for (size_t i = 0, j = types.size() - 1; i < types.size(); ++i, --j) {
      substitution_map[func_type->params[i]->payload] = types[j];
    }

    TypeRef ret_type = func_type->inner;
    if (ret_type->is(Type::Kind::TypeVar)) {
      if (!substitution_map.contains(ret_type->payload)) {
        std::unreachable();
      }
      ret_type = substitution_map[ret_type->payload];
    }

    if (func_type->is_intrinsic) {
      switch (func_type->payload) {
      case static_cast<uint64_t>(Intrinsic::ptrcast):
        break;
      case static_cast<uint64_t>(Intrinsic::bitcast): {
        assert_type(ret_type, "Return type must be a struct",
                    Type::Kind::Struct);
        assert_type(params[0], "Input type must be a struct",
                    Type::Kind::Struct);
        const UserTypeDecl &ret_decl =
            ctx.mod.decls.get(DeclId::from(ret_type->payload).local);
        const UserTypeDecl &param_decl =
            ctx.mod.decls.get(DeclId::from(params[0]->payload).local);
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

    postfix.user_data = new Userdata{ret_type};
    return ret_type;
  }
  std::unreachable();
}

TypeRef unary_type(TCContext &ctx, Parser::UnaryExprNode &unary) {
  switch (unary.kind()) {
  case Parser::UnaryExprKind::NO_UNARY: {
    TypeRef left = postfix_type(ctx, unary.no_unary().expr());
    unary.user_data = new Userdata{left};
    return left;
  }
  case Parser::UnaryExprKind::UNARY: {
    TypeRef left = unary_type(ctx, unary.unary().expr());
    switch (unary.unary().op().kind()) {
    case Parser::UnaryOpKind::AMPERSAND: {
      TypeRef t = types().make_pointer(left);
      unary.user_data = new Userdata{t};
      return t;
    }
    case Parser::UnaryOpKind::TIMES: {
      assert_type(left, "Type must be pointer or reference",
                  Type::Kind::Pointer, Type::Kind::Reference);
      TypeRef t = left->inner;
      unary.user_data = new Userdata{t};
      return t;
    }
    default:
      unary.user_data = new Userdata{left};
      return left;
    }
  }
  case Parser::UnaryExprKind::TRY_ABORT: {
    TypeRef left = unary_type(ctx, unary.try_abort().expr());
    unary.user_data = new Userdata{left};
    return left;
  }
  case Parser::UnaryExprKind::TRY_NULLABLE: {
    TypeRef left = unary_type(ctx, unary.try_nullable().expr());
    TypeRef t = types().make_nullable(left);
    unary.user_data = new Userdata{t};
    return t;
  }
  case Parser::UnaryExprKind::_COPY: {
    TypeRef left = unary_type(ctx, unary._copy().expr());
    assert_type(left, "copy expression must be a struct", Type::Kind::Struct);
    unary.user_data = new Userdata{left};
    return left;
  }
  case Parser::UnaryExprKind::_MOVE: {
    TypeRef left = unary_type(ctx, unary._move().expr());
    assert_type(left, "move expression must be a struct or a pointer",
                Type::Kind::Struct, Type::Kind::Pointer);
    unary.user_data = new Userdata{left};
    return left;
  }
  }
}

TypeRef mul_type(TCContext &ctx, Parser::MulExprNode &mul) {
  if (mul.kind() == Parser::MulExprKind::NO_MUL) {
    TypeRef left = unary_type(ctx, mul.no_mul().left());
    mul.user_data = new Userdata{left};
    return left;
  } else {
    upgrade_types(mul.mul().left(), mul.mul().right());

    TypeRef left = mul_type(ctx, mul.mul().left());
    TypeRef right = unary_type(ctx, mul.mul().right());

    assert_type(left, right, "Type mismatch");

    mul.user_data = new Userdata{left};

    return left;
  }
}

TypeRef add_type(TCContext &ctx, Parser::AddExprNode &add) {
  if (add.kind() == Parser::AddExprKind::NO_ADD) {
    TypeRef left = mul_type(ctx, add.no_add().left());
    return left;
  } else {
    upgrade_types(add.add().left(), add.add().right());

    TypeRef left = add_type(ctx, add.add().left());
    TypeRef right = mul_type(ctx, add.add().right());

    assert_type(left, right, "Type mismatch");

    add.user_data = new Userdata{left};

    return left;
  }
}

TypeRef shift_type(TCContext &ctx, Parser::ShiftExprNode &shift) {
  if (shift.kind() == Parser::ShiftExprKind::NO_SHIFT) {
    TypeRef left = add_type(ctx, shift.no_shift().left());
    shift.user_data = new Userdata{left};
    return left;
  } else {
    TypeRef left = shift_type(ctx, shift.shift().left());
    TypeRef right = add_type(ctx, shift.shift().right());

    assert_type(left, "LHS must be int", ANY_INT);
    assert_type(right, "RHS must be int", ANY_INT);

    shift.user_data = new Userdata{left};

    return left;
  }
}

TypeRef rel_type(TCContext &ctx, Parser::RelExprNode &rel) {
  if (rel.kind() == Parser::RelExprKind::NO_REL) {
    TypeRef left = shift_type(ctx, rel.no_rel().left());
    rel.user_data = new Userdata{left};
    return left;
  } else {
    upgrade_types(rel.rel().left(), rel.rel().right());

    TypeRef left = rel_type(ctx, rel.rel().left());
    TypeRef right = shift_type(ctx, rel.rel().right());

    assert_type(left, right, "Type mismatch");

    TypeRef t = types().make_primitive(Type::Kind::Boolean);

    rel.user_data = new Userdata{t};

    return t;
  }
}

TypeRef eq_type(TCContext &ctx, Parser::EQExprNode &eq) {
  if (eq.kind() == Parser::EQExprKind::NO_EQ) {
    TypeRef left = rel_type(ctx, eq.no_eq().left());
    eq.user_data = new Userdata{left};
    return left;
  } else {
    upgrade_types(eq.eq().left(), eq.eq().right());

    TypeRef left = eq_type(ctx, eq.eq().left());
    TypeRef right = rel_type(ctx, eq.eq().right());

    assert_type(left, right, "Type mismatch");

    TypeRef t = types().make_primitive(Type::Kind::Boolean);

    eq.user_data = new Userdata{t};

    return t;
  }
}

TypeRef and_type(TCContext &ctx, Parser::ANDExprNode &ande) {
  if (ande.kind() == Parser::ANDExprKind::NO_AND) {
    TypeRef left = eq_type(ctx, ande.no_and().left());
    ande.user_data = new Userdata{left};
    return left;
  } else {
    TypeRef left = and_type(ctx, ande._and().left());
    TypeRef right = eq_type(ctx, ande._and().right());

    assert_type(left, "Expected int", ANY_INT);
    assert_type(right, "Expected int", ANY_INT);
    assert_type(left, right, "Type mismatch");

    ande.user_data = new Userdata{left};

    return left;
  }
}

TypeRef xor_type(TCContext &ctx, Parser::XORExprNode &xore) {
  if (xore.kind() == Parser::XORExprKind::NO_XOR) {
    TypeRef left = and_type(ctx, xore.no_xor().left());
    xore.user_data = new Userdata{left};
    return left;
  } else {
    TypeRef left = xor_type(ctx, xore._xor().left());
    TypeRef right = and_type(ctx, xore._xor().right());

    assert_type(left, "Expected int", Type::Kind::Boolean, ANY_INT);
    assert_type(right, "Expected int", Type::Kind::Boolean, ANY_INT);
    assert_type(left, right, "Type mismatch");

    xore.user_data = new Userdata{left};

    return left;
  }
}

TypeRef or_type(TCContext &ctx, Parser::ORExprNode &ore) {
  if (ore.kind() == Parser::ORExprKind::NO_OR) {
    TypeRef left = xor_type(ctx, ore.no_or().left());
    ore.user_data = new Userdata{left};
    return left;
  } else {
    TypeRef left = or_type(ctx, ore._or().left());
    TypeRef right = xor_type(ctx, ore._or().right());

    assert_type(left, "Expected boolean or int", ANY_INT);
    assert_type(right, "Expected boolean or int", ANY_INT);
    assert_type(left, right, "Type mismatch");

    ore.user_data = new Userdata{left};

    return left;
  }
}

TypeRef land_type(TCContext &ctx, Parser::LANDExprNode &land) {
  if (land.kind() == Parser::LANDExprKind::NO_LAND) {
    TypeRef left = or_type(ctx, land.no_land().left());
    land.user_data = new Userdata{left};
    return left;
  } else {
    TypeRef left = land_type(ctx, land.land().left());
    TypeRef right = or_type(ctx, land.land().right());

    assert_type(left, "Expected boolean", Type::Kind::Boolean);
    assert_type(right, "Expected boolean", Type::Kind::Boolean);

    land.user_data = new Userdata{left};

    return left;
  }
}

TypeRef lor_type(TCContext &ctx, Parser::LORExprNode &lor) {
  if (lor.kind() == Parser::LORExprKind::NO_LOR) {
    TypeRef left = land_type(ctx, lor.no_lor().left());
    lor.user_data = new Userdata{left};
    return left;
  } else {
    TypeRef left = lor_type(ctx, lor.lor().left());
    TypeRef right = land_type(ctx, lor.lor().right());

    assert_type(left, "Expected boolean", Type::Kind::Boolean);
    assert_type(right, "Expected boolean", Type::Kind::Boolean);

    lor.user_data = new Userdata{left};

    return left;
  }
}

TypeRef cond_type(TCContext &ctx, Parser::CondExprNode &cond) {
  if (cond.kind() == Parser::CondExprKind::NO_TERNARY) {
    TypeRef left = lor_type(ctx, cond.no_ternary().left());
    cond.user_data = new Userdata{left};
    return left;
  } else {
  }
}

TypeRef expr_type(TCContext &ctx, Parser::ExprNode &expr) {
  if (expr.kind() == Parser::ExprKind::NO_EXPR) {
    TypeRef left = cond_type(ctx, expr.no_expr().left());
    expr.user_data = new Userdata{left};
    return left;
  } else {
    TypeRef left = postfix_type(ctx, expr.expr().left());
    TypeRef right = expr_type(ctx, expr.expr().right());
    // TODO resolve type
    if () {
    }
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

  for (size_t i = codes.size() - 1; i >= 0; --i) {
    check_code(ctx, codes[i]);
  }
}

void check_function(const Module &mod, Parser::FunctionNode &func_node) {
  TCContext ctx = {mod};
  if (func_node.kind() == Parser::FunctionKind::NORMAL) {
    check_block(ctx, func_node.normal().codes());
  } else {
    check_block(ctx, func_node.with_mods().codes());
  }
}