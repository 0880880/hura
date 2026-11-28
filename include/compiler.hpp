#pragma once

#include "export.hpp"
#include <filesystem>
#include <stdint.h>
#include <string_view>
#include <vector>

#include <mio/mmap.hpp>

struct Import {
  std::string_view lib;
  std::string_view mod;
};

class Module {
private:
  std::vector<std::streamoff> starts;
  mio::mmap_source mm;

public:
  const uint32_t id;

  const std::filesystem::path path;
  std::string_view view;
  DeclTable decls;
  std::vector<Export> exports = {};
  std::vector<Import> imports = {};

  std::vector<uint8_t> tokens_kind;
  std::vector<const char *> tokens_ptr;
  std::vector<size_t> tokens_len;

  Module(const Module &) = delete;
  Module &operator=(const Module &) = delete;

  Module(Module &&other) noexcept
      : starts(std::move(other.starts)), mm(std::move(other.mm)), id(other.id),
        path(std::move(other.path)), view(other.view),
        decls(std::move(other.decls)), exports(std::move(other.exports)),
        imports(std::move(other.imports)),
        tokens_kind(std::move(other.tokens_kind)),
        tokens_ptr(std::move(other.tokens_ptr)),
        tokens_len(std::move(other.tokens_len)) {}

  Module(uint32_t id, std::filesystem::path &path) : id(id), path(path) {
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) == 0 && !ec) {
      return;
    }
    if (ec) {
      throw std::runtime_error("Failed to load file.");
    }
    mm.map(path.native(), ec);
    view = std::string_view(mm.data(), mm.size());

    if (!view.empty()) {
      starts.reserve(view.size() / 64);
    }

    for (size_t i = 0; i < view.size(); ++i) {
      if (view[i] == '\n') {
        starts.push_back(static_cast<std::streamoff>(i + 1));
      }
    }
    if (!starts.empty() &&
        starts.back() == static_cast<std::streamoff>(view.size())) {
      starts.pop_back();
    }
  }

  std::string_view get_line(size_t line) const;
};

namespace Compiler {

Module &get_module();

void schedule(std::filesystem::path &path);

void start();

}; // namespace Compiler
