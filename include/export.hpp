#pragma once

#include "parser.h"
#include "type.hpp"
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#define MOD_EXTERN 1
#define MOD_OPERATOR 2

class Module;

struct FunctionExport {
  std::string name;
  int mods;
  TypeRef return_type;
  std::vector<std::string> return_errors;
  std::vector<TypeRef> param_types;
  std::vector<std::string> param_names;
  bool is_vararg;
  bool is_public;

  FunctionExport(Module &mod, const Parser::FunctionNode &fn_node);
};

struct StructExport {
  struct Var {
    TypeRef type;
    std::string name;
    bool is_readonly;
    bool is_public;
  };

  std::string name;
  std::vector<Var> vars;
  std::vector<FunctionExport> functions;
  bool visible;
};

struct EnumExport {
  std::string name;
  std::vector<std::string> names;
};

struct Export {
  enum class Kind : uint8_t {
    Function,
    Struct,
    Enum,
  };

  Kind kind;
  std::variant<FunctionExport, StructExport, EnumExport> data;

  Export(Kind k, std::variant<FunctionExport, StructExport, EnumExport> d)
      : kind(k), data(std::move(d)) {}
};
