#include "parse_data.h"

#include <cstdint>
#include <string_view>

constexpr inline uint64_t parse_u64(std::string_view s) {
  uint64_t value = 0;

  for (char c : s) {
    const uint64_t digit = c - '0';

    if (digit > 9 || value > (UINT64_MAX - digit) / 10) {
      return 0;
    }

    value = value * 10 + digit;
  }

  return value;
}

TypeRef parse_type(Module &mod, const Parser::TypeNode &node) {
  if (auto *normal = node.try_as<Parser::Type_normalNode>()) {
    TypeRef t;
    if (auto *builtin = normal->base().try_as<Parser::TypeBase_builtinNode>()) {
      std::string_view s = substr(mod, builtin->get());
      if (s == "u8") {
        t = types().make_primitive(Type::Kind::U8);
      } else if (s == "u16") {
        t = types().make_primitive(Type::Kind::U16);
      } else if (s == "u32") {
        t = types().make_primitive(Type::Kind::U32);
      } else if (s == "u64") {
        t = types().make_primitive(Type::Kind::U64);
      } else if (s == "i8") {
        t = types().make_primitive(Type::Kind::I8);
      } else if (s == "i16") {
        t = types().make_primitive(Type::Kind::I16);
      } else if (s == "i32") {
        t = types().make_primitive(Type::Kind::I32);
      } else if (s == "i64") {
        t = types().make_primitive(Type::Kind::I64);
      } else if (s == "f32") {
        t = types().make_primitive(Type::Kind::F32);
      } else if (s == "f64") {
        t = types().make_primitive(Type::Kind::F64);
      } else if (s == "bool") {
        t = types().make_primitive(Type::Kind::Boolean);
      } else {
        throw std::runtime_error("Void not handled.");
      }
    } else if (auto *usertype =
                   normal->base().try_as<Parser::TypeBase_usertypeNode>()) {
      types().make_user(
          {.mod = mod.id,
           .local = mod.decls.find(strings().intern(substr(mod, usertype)))});
    }
    const Parser::TypeSuffixNode *suffix = &normal->suffix();
    while (suffix != nullptr &&
           suffix->kind() != Parser::TypeSuffixKind::EPSILON) {
      if (auto *ptr = suffix->try_as<Parser::TypeSuffix_ptr_typeNode>()) {
        t = types().make_pointer(t);
        suffix = &ptr->next();
      } else if (auto *ref =
                     suffix->try_as<Parser::TypeSuffix_ref_typeNode>()) {
        t = types().make_reference(t);
        suffix = &ref->next();
      } else if (suffix->try_as<Parser::TypeSuffix_slice_typeNode>()) {
        t = types().make_slice(t);
        suffix = &ref->next();
      } else if (auto *array =
                     suffix->try_as<Parser::TypeSuffix_array_typeNode>()) {
        t = types().make_array(t, parse_u64(substr(mod, array->size())));
        suffix = &ref->next();
      } else if (suffix->kind() == Parser::TypeSuffixKind::NULLABLE_TYPE) {
        t = types().make_nullable(t);
        suffix = nullptr;
      }
    }
    return t;
  } else {
    throw std::runtime_error("Generic types are not yet supported.");
  }
}