#pragma once

#include <cstdint>
#include <string_view>

#include "compiler.hpp"
#include "parser.h"
#include "type.hpp"


template <typename M, typename N>
constexpr inline std::string_view substr(M &mod, N &&node) {
  const auto &n = [&]() -> decltype(auto) {
    if constexpr (std::is_pointer_v<std::remove_reference_t<N>>) {
      return *node;
    } else {
      return node;
    }
  }();

  return std::string_view{mod.tokens_ptr[n.start_token],
                          mod.tokens_len[n.start_token]};
}

constexpr inline uint64_t parse_u64(std::string_view s);

TypeRef parse_type(Module &mod, const Parser::TypeNode &node);