#pragma once

#include "parser.h"
#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using Symbol = uint32_t;
using LocalDeclId = uint32_t;

#define GLOBAL_DECL 31415926

struct DeclId {
  uint32_t mod;
  LocalDeclId local;

  constexpr uint64_t value() const { return (uint64_t(mod) << 32) | local; }

  static constexpr DeclId from(uint64_t value) {
    return {.mod = uint32_t(value >> 32), .local = LocalDeclId(value)};
  }

  bool operator==(const DeclId &) const = default;
};

class StringInterner {
  std::shared_mutex mu;
  std::unordered_map<std::string_view, Symbol> map;
  std::deque<std::string> storage;
  std::vector<std::string_view> by_id;

public:
  Symbol intern(std::string_view s);
  std::string_view get(Symbol s);
};

struct Type {
  enum class Kind : uint8_t {
    IntLiteral,
    FloatLiteral,
    Pointer,
    Reference,
    MetaType,
    TypeVar,
    Struct,
    Enum,
    Array,
    Slice,
    Nullable,
    Boolean,
    Error,
    GenericFunc,
    Func,
    I8,
    I16,
    I32,
    I64,
    U8,
    U16,
    U32,
    U64,
    F32,
    F64,
    Void,
  };

  Kind kind;
  uint64_t payload = 0;
  const Type *inner = nullptr;
  std::span<const Type *const> params{};
  bool is_intrinsic = false;

  bool is(Kind k) const { return kind == k; }
};

using TypeRef = const Type *;

struct TypeThing {
  TypeRef t;
  bool is_lvalue;
};

inline TypeThing to_tthing(TypeRef t, bool lvalue = false) {
  return {t, lvalue};
}

namespace detail {
constexpr uint64_t P1 = 0x9E3779B185EBCA87ULL;
constexpr uint64_t P2 = 0xC2B2AE3D27D4EB4FULL;
constexpr uint64_t P3 = 0x165667B19E3779F9ULL;
constexpr uint64_t P4 = 0x85EBCA77C2B2AE63ULL;
constexpr uint64_t P5 = 0x27D4EB2F165667C5ULL;

inline uint64_t rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }

inline uint64_t round64(uint64_t acc, uint64_t input) {
  acc += input * P2;
  acc = rotl(acc, 31);
  return acc * P1;
}

inline uint64_t merge(uint64_t acc, uint64_t val) {
  acc ^= round64(0, val);
  return acc * P1 + P4;
}

inline uint64_t avalanche(uint64_t h) {
  h ^= h >> 33;
  h *= P2;
  h ^= h >> 29;
  h *= P3;
  h ^= h >> 32;
  return h;
}

inline uint64_t hash_type(const Type &t) {
  uint64_t h = P5;
  h = merge(h, static_cast<uint64_t>(t.kind));
  h = merge(h, t.payload);
  h = merge(h, reinterpret_cast<uintptr_t>(t.inner));
  for (const Type *p : t.params)
    h = merge(h, reinterpret_cast<uintptr_t>(p));
  h += 8 * (2 + t.params.size());
  return avalanche(h);
}

inline bool type_eq(const Type &a, const Type &b) {
  return a.kind == b.kind && a.payload == b.payload && a.inner == b.inner &&
         std::equal(a.params.begin(), a.params.end(), b.params.begin(),
                    b.params.end());
}

struct PtrHash {
  size_t operator()(const Type *t) const { return hash_type(*t); }
};
struct PtrEq {
  bool operator()(const Type *a, const Type *b) const {
    return type_eq(*a, *b);
  }
};

} // namespace detail

enum class Intrinsic : uint64_t { ptrcast, bitcast, trunc, cast };

class TypeInterner {
  static constexpr size_t kShards = 64; // power of 2

  struct Node {
    Type type;
    std::unique_ptr<const Type *[]> params_storage;
  };

  struct Shard {
    std::shared_mutex mutex;
    std::unordered_set<const Type *, detail::PtrHash, detail::PtrEq> set;
    std::deque<Node> nodes;
  };

  std::array<Shard, kShards> shards;

  TypeRef intern(const Type &candidate);

public:
  TypeRef make_primitive(Type::Kind k);

  TypeRef make_nullable(TypeRef inner);

  TypeRef make_pointer(TypeRef inner);

  TypeRef make_reference(TypeRef inner);

  TypeRef make_slice(TypeRef elem);

  TypeRef make_array(TypeRef elem, uint64_t len);

  TypeRef make_func(TypeRef ret, std::span<const Type *const> params);

  TypeRef make_generic_func(TypeRef ret,
                            std::span<const Type *const> generic_params,
                            std::span<const Type *const> params);

  TypeRef make_intrinsic(Intrinsic intrinsic, TypeRef ret,
                         std::span<const Type *const> params);

  TypeRef make_generic_intrinsic(Intrinsic intrinsic, TypeRef ret,
                                 std::span<const Type *const> generic_params,
                                 std::span<const Type *const> params);

  TypeRef make_meta(TypeRef inner);

  TypeRef make_var(Symbol symbol);

  TypeRef make_struct(DeclId id,
                      std::span<const Type *const> generic_args = {});

  TypeRef make_enum(DeclId id);
};

TypeRef parse_type(const Parser::TypeNode &node);

struct Field {
  Symbol name;
  TypeRef type;
  uint32_t offset;
  bool is_public;
};

struct Method {
  Symbol name;
  int mods;
  TypeRef return_type;
  std::vector<Symbol> return_errors;
  std::vector<TypeRef> param_types;
  std::vector<Symbol> param_names;
  bool is_vararg;
  bool is_public;
  TypeRef type;
};

struct UserTypeDecl {
  enum class Kind : uint8_t { Struct, Enum } kind;
  Symbol name;
  std::vector<Field> fields = {};
  std::vector<Method> methods = {};
  std::vector<Symbol> generic_params = {};
  bool complete = false;
  uint64_t size = 0, align = 0;
};

class DeclTable {
  std::shared_mutex mu;
  std::unordered_map<uint32_t, std::deque<UserTypeDecl>> decls;
  std::unordered_multimap<Symbol, DeclId> by_name;

public:
  DeclTable() = default;

  DeclTable(const DeclTable &) = delete;
  DeclTable &operator=(const DeclTable &) = delete;

  DeclTable(DeclTable &&other) noexcept {
    std::unique_lock lock(other.mu);

    decls = std::move(other.decls);
    by_name = std::move(other.by_name);
  }

  DeclId declare(uint32_t module_id, UserTypeDecl::Kind k, Symbol name);
  DeclId find(uint32_t module_id, Symbol name);
  UserTypeDecl &get(DeclId id);
};

inline TypeInterner &types() {
  static TypeInterner *inst = new TypeInterner;
  return *inst;
}

inline DeclTable &decls() {
  static DeclTable *inst = new DeclTable;
  return *inst;
}

inline StringInterner &strings() {
  static StringInterner *inst = new StringInterner;
  return *inst;
}
