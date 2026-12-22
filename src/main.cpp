#include "compiler.hpp"

#include <filesystem>

int main() {
  std::filesystem::path dir = ".";
  std::filesystem::path source = dir / "test.hur";
  Compiler::schedule(source);

  Compiler::start();

  return 0;
}
