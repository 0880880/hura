#include "type.hpp"
#include "compiler.hpp"
#include "parse_data.h"
#include "parser.h"

#include <mutex>

Symbol StringInterner::intern(std::string_view s) {
  {
    std::shared_lock l(mu);
    if (auto it = map.find(s); it != map.end())
      return it->second;
  }
  std::unique_lock l(mu);
  if (auto it = map.find(s); it != map.end())
    return it->second;
  auto &str = storage.emplace_back(s);
  Symbol id = by_id.size();
  by_id.push_back(str);
  map.emplace(str, id);
  return id;
}

std::string_view StringInterner::get(Symbol s) {
  std::shared_lock l(mu);
  return by_id[s];
}

TypeRef TypeInterner::intern(const Type &candidate) {
  const uint64_t h = detail::hash_type(candidate);
  Shard &sh = shards[h >> 58];

  {
    std::shared_lock lock(sh.mutex);
    if (auto it = sh.set.find(&candidate); it != sh.set.end())
      return *it;
  }

  std::unique_lock lock(sh.mutex);
  if (auto it = sh.set.find(&candidate); it != sh.set.end()) {
    return *it;
  }

  Node &n = sh.nodes.emplace_back();
  n.type = candidate;

  if (!candidate.params.empty()) {
    n.params_storage =
        std::make_unique<const Type *[]>(candidate.params.size());
    std::copy(candidate.params.begin(), candidate.params.end(),
              n.params_storage.get());
    n.type.params = {n.params_storage.get(), candidate.params.size()};
  }

  sh.set.insert(&n.type);
  return &n.type;
}

TypeRef TypeInterner::make_primitive(Type::Kind k) {
  return intern({.kind = k});
}
TypeRef TypeInterner::make_nullable(TypeRef inner) {
  return intern({.kind = Type::Kind::Nullable, .inner = inner});
}

TypeRef TypeInterner::make_pointer(TypeRef inner) {
  return intern({.kind = Type::Kind::Pointer, .inner = inner});
}

TypeRef TypeInterner::make_reference(TypeRef inner) {
  return intern({.kind = Type::Kind::Reference, .inner = inner});
}

TypeRef TypeInterner::make_slice(TypeRef elem) {
  return intern({.kind = Type::Kind::Slice, .inner = elem});
}

TypeRef TypeInterner::make_array(TypeRef elem, uint64_t len) {
  return intern({.kind = Type::Kind::Array, .payload = len, .inner = elem});
}

TypeRef TypeInterner::make_func(TypeRef ret,
                                std::span<const Type *const> params) {
  return intern({.kind = Type::Kind::Func, .inner = ret, .params = params});
}

TypeRef
TypeInterner::make_generic_func(TypeRef ret,
                                std::span<const Type *const> generic_params,
                                std::span<const Type *const> params) {
  std::vector<const Type *> out;
  out.reserve(generic_params.size() + params.size());
  out.insert(out.end(), generic_params.begin(), generic_params.end());
  out.insert(out.end(), params.begin(), params.end());
  std::span<const Type *const> p = {out};
  return intern({.kind = Type::Kind::GenericFunc,
                 .payload = generic_params.size(),
                 .inner = ret,
                 .params = p});
}

TypeRef TypeInterner::make_intrinsic(Intrinsic i, TypeRef ret,
                                     std::span<const Type *const> params) {
  return intern({.kind = Type::Kind::Func,
                 .payload = static_cast<uint64_t>(i),
                 .inner = ret,
                 .params = params});
}

TypeRef TypeInterner::make_generic_intrinsic(
    Intrinsic i, TypeRef ret, std::span<const Type *const> generic_params,
    std::span<const Type *const> params) {
  std::vector<const Type *> out;
  out.reserve(generic_params.size() + params.size());
  out.insert(out.end(), generic_params.begin(), generic_params.end());
  out.insert(out.end(), params.begin(), params.end());
  std::span<const Type *const> p = {out};
  return intern({.kind = Type::Kind::GenericFunc,
                 .payload = static_cast<uint64_t>(i),
                 .inner = ret,
                 .params = p});
}

TypeRef TypeInterner::make_meta(TypeRef inner) {
  return intern({.kind = Type::Kind::MetaType, .inner = inner});
}

TypeRef TypeInterner::make_var(Symbol symbol) {
  return intern({.kind = Type::Kind::TypeVar, .payload = symbol});
}

TypeRef TypeInterner::make_struct(DeclId id,
                                  std::span<const Type *const> generic_args) {
  return intern({.kind = Type::Kind::Struct,
                 .payload = id.value(),
                 .params = generic_args});
}

TypeRef TypeInterner::make_enum(DeclId id) {
  return intern({.kind = Type::Kind::Enum, .payload = id.value()});
}

DeclId DeclTable::declare(uint32_t module_id, UserTypeDecl::Kind k,
                          Symbol name) {
  std::unique_lock l(mu);

  auto [first, last] = by_name.equal_range(name);

  for (auto it = first; it != last; ++it) {
    if (it->second.mod == module_id) {
    return it->second;
    }
  }

  DeclId id{module_id, static_cast<LocalDeclId>(decls.size())};
  decls[module_id].emplace_back(UserTypeDecl{
      .kind = k,
      .name = name,
  });

  by_name.emplace(name, id);
  return id;
}

DeclId DeclTable::find(uint32_t module_id, Symbol name) {
  std::shared_lock l(mu);

  auto [first, last] = by_name.equal_range(name);

  for (auto it = first; it != last; ++it) {
    if (it->second.mod == module_id) {
      return it->second;
    }
  }

    throw std::runtime_error("Unknown type declaration");
  }

UserTypeDecl &DeclTable::get(DeclId id) {
  std::shared_lock l(mu);
  return decls[id.mod][id.local];
}
