#include <algorithm>
#include <cstddef>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Transforms/Utils/Mem2Reg.h"
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/TargetParser.h>
#include <llvm/Transforms/InstCombine/InstCombine.h>
#include <llvm/Transforms/Scalar/GVN.h>
#include <llvm/Transforms/Scalar/JumpThreading.h>
#include <llvm/Transforms/Scalar/SCCP.h>
#include <llvm/Transforms/Scalar/SimplifyCFG.h>

#include "base.h"
#include "error.hpp"

struct Production {
  bool is_terminal;
  bool is_epsilon;
  std::string value;
  uint8_t token_kind;

  static Production terminal(uint8_t kind) { return {true, false, "", kind}; }

  static Production nonterminal(std::string name) {
    return {false, false, name, 0};
  }

  static Production epsilon() { return {false, true, "", 0}; }

  std::string
  to_string(const std::function<std::string(uint8_t)> &mapper) const {
    return is_epsilon ? "ε" : (is_terminal ? mapper(token_kind) : value);
  }

  constexpr bool operator==(const Production &other) const {
    return is_terminal == other.is_terminal && token_kind == other.token_kind &&
           value == other.value && is_epsilon == other.is_epsilon;
  }

  auto operator<=>(const Production &other) const {
    if (is_terminal != other.is_terminal) {
      return is_terminal <=> other.is_terminal;
    }
    if (is_epsilon != other.is_epsilon) {
      return is_epsilon <=> other.is_epsilon;
    }
    if (token_kind != other.token_kind) {
      return token_kind <=> other.token_kind;
    }
    return value <=> other.value;
  }
};

struct GrammarDefinition {
  std::string name;
  std::string alternate_name;
  std::string from;
  std::vector<Production> g;
  std::vector<std::optional<std::string>> names;
  bool has_alternates;

  constexpr size_t real_size() const {
    return (g.size() == 1 && g[0].is_epsilon) ? 0 : g.size();
  }

  bool operator==(const GrammarDefinition &) const = default;
};

struct LRItem {
  std::string from;
  std::vector<Production> prods;
  std::set<Production> lookaheads;
  size_t cursor = 0;

  constexpr bool eof(int offset) const {
    return cursor + offset == prods.size() ||
           (prods.size() == 1 && prods[0].is_epsilon);
  }

  constexpr bool eof() const { return eof(0); }

  constexpr Production get() const { return prods[cursor]; }

  constexpr size_t real_size() const {
    return (prods.size() == 1 && prods[0].is_epsilon) ? 0 : prods.size();
  }

  std::string
  to_string(const std::function<std::string(uint8_t)> &mapper) const {
    std::string gs;
    for (size_t i = 0; i < prods.size(); ++i) {
      const Production &prod = prods[i];
      if (i == cursor) {
        gs += "·";
      }
      gs += " ";
      gs += prod.to_string(mapper);
    }
    if (prods.size() == cursor) {
      gs += "·";
    }
    if (!lookaheads.empty()) {
      for (const Production &la : lookaheads) {
        gs += ", ";
        gs += la.to_string(mapper);
      }
    }
    return from + " -> " + gs;
  }

  std::string
  to_label(const std::function<std::string(uint8_t)> &mapper) const {
    std::string gs;
    for (size_t i = 0; i < prods.size(); ++i) {
      const Production &prod = prods[i];
      gs += "_";
      gs += prod.to_string(mapper);
    }
    if (!lookaheads.empty()) {
      for (const Production &la : lookaheads) {
        gs += "__";
        gs += la.to_string(mapper);
      }
    }
    return from + "_to_" + gs;
  }

  constexpr bool lalr_equals(const LRItem &other) const {
    return from == other.from && prods == other.prods && cursor == other.cursor;
  }

  auto operator<=>(const LRItem &) const = default;
};

struct DFAState {
  std::set<LRItem> kernel;
  std::set<LRItem> closures;
  std::map<Production, int> transitions;
  std::string mode = "";
  bool worked_on = false;

  std::string to_string(const std::function<std::string(uint8_t)> &mapper,
                        bool escape = false) const {
    std::string newline = escape ? "\\n" : "\n";
    std::string sb;
    if (kernel.empty()) {
      return mode;
    }
    for (const LRItem &d : kernel) {
      sb += d.to_string(mapper);
      sb += newline;
    }
    if (!closures.empty()) {
      sb += "~~~~" + newline;
      for (const LRItem &d : closures) {
        sb += d.to_string(mapper);
        sb += newline;
      }
    }
    return sb;
  }

  auto operator<=>(const DFAState &) const = default;
};

struct LALRKeyItem {
  std::string from;
  std::vector<Production> prods;
  size_t cursor = 0;

  auto operator<=>(const LALRKeyItem &) const = default;
};

struct LALRKey {
  std::set<LALRKeyItem> kernel;
  std::set<LALRKeyItem> closures;
  bool worked_on = false;

  LALRKey(const DFAState &state) {
    for (const LRItem &i : state.kernel) {
      kernel.insert({i.from, i.prods, i.cursor});
    }
    for (const LRItem &i : state.closures) {
      closures.insert({i.from, i.prods, i.cursor});
    }
    worked_on = state.worked_on;
  }

  auto operator<=>(const LALRKey &) const = default;
};

struct StateIRData {
  llvm::BasicBlock *start_bb;
};

constexpr inline uint32_t pack(uint8_t shifted, uint16_t stack_index) {
  return (static_cast<uint32_t>(shifted) << 16) | stack_index;
}

static std::vector<std::string> split_by_string(const std::string &str,
                                                const std::string &delimiter) {
  std::vector<std::string> tokens;
  size_t start = 0;
  size_t end = str.find(delimiter);

  while (end != std::string::npos) {
    tokens.push_back(str.substr(start, end - start));
    start = end + delimiter.length();
    end = str.find(delimiter, start);
  }

  tokens.push_back(str.substr(start));

  return tokens;
}

struct Rule {
  std::string from;
  size_t pop_count;
};

class ParserBuilder {
private:
  std::vector<GrammarDefinition> grammar_definitions;
  std::vector<Rule> rules;
  std::string start;
  std::deque<DFAState> states;
  std::deque<StateIRData> states_data;
  std::map<std::vector<Production>, std::set<Production>> first_table;

  std::map<std::string, uint8_t> nonterminal_id_map;
  std::map<std::string, uint8_t> token_id_map;
  std::map<uint8_t, std::string> id_token_map;

  std::vector<std::vector<int>> GOTO_table;

  std::map<size_t, llvm::BasicBlock *> reduce_bb_map;

  std::unique_ptr<llvm::LLVMContext> context;
  std::unique_ptr<llvm::Module> mod;
  std::map<std::string, uint8_t> token_kind_map;
  llvm::Function *function;
  llvm::IntegerType *i1_type;
  llvm::IntegerType *i8_type;
  llvm::IntegerType *i32_type;
  llvm::IntegerType *size_type;
  llvm::PointerType *ptr_type;
  llvm::Type *void_type;
  llvm::StructType *node_type;
  llvm::StructType *storage_type;

  llvm::Value *stack_alloca;
  llvm::Value *i_alloca;

  llvm::Value *fn_param_out;
  llvm::Value *fn_param_tokens;
  llvm::Value *fn_param_len;

  void reserve_storage(llvm::IRBuilder<> &builder, llvm::Type *inner_type,
                       llvm::Value *storage, size_t reserved) {
    llvm::Value *sp_ptr =
        builder.CreateStructGEP(storage_type, storage, 0, "get_ptr");
    llvm::Value *len_ptr =
        builder.CreateStructGEP(storage_type, storage, 1, "get_len");
    llvm::Value *cap_ptr =
        builder.CreateStructGEP(storage_type, storage, 2, "get_cap");

    llvm::FunctionCallee malloc_fn =
        mod->getOrInsertFunction("malloc", ptr_type, size_type);
    const llvm::DataLayout &DL = mod->getDataLayout();

    llvm::Value *heap = builder.CreateCall(
        malloc_fn, llvm::ConstantInt::get(
                       size_type, DL.getTypeAllocSize(inner_type) * reserved));
    builder.CreateStore(heap, sp_ptr);
    builder.CreateStore(llvm::ConstantInt::get(size_type, reserved), cap_ptr);
    builder.CreateStore(llvm::ConstantInt::get(size_type, 0), len_ptr);
  }

  void push_storage(llvm::IRBuilder<> &builder, llvm::Type *inner_type,
                    llvm::Value *storage, llvm::Value *val) {

    llvm::Value *len_ptr =
        builder.CreateStructGEP(storage_type, storage, 1, "get_len");
    llvm::Value *len = builder.CreateLoad(size_type, len_ptr);
    llvm::Value *cap_ptr =
        builder.CreateStructGEP(storage_type, storage, 2, "get_cap");
    llvm::Value *cap = builder.CreateLoad(size_type, cap_ptr);
    llvm::Value *should_realloc = builder.CreateICmpUGE(len, cap);

    llvm::BasicBlock *realloc_br =
        llvm::BasicBlock::Create(*context, "realloc_br", function);
    llvm::BasicBlock *resume_br =
        llvm::BasicBlock::Create(*context, "resume_br", function);

    builder.CreateCondBr(should_realloc, realloc_br, resume_br);

    builder.SetInsertPoint(realloc_br);
    {
      llvm::FunctionCallee realloc_fn =
          mod->getOrInsertFunction("realloc", ptr_type, ptr_type, size_type);
      const llvm::DataLayout &DL = mod->getDataLayout();

      llvm::Value *sp_ptr =
          builder.CreateStructGEP(storage_type, storage, 0, "get_ptr");
      llvm::Value *sp = builder.CreateLoad(ptr_type, sp_ptr);
      llvm::Value *new_cap =
          builder.CreateShl(cap, llvm::ConstantInt::get(size_type, 1));
      builder.CreateStore(new_cap, cap_ptr);
      llvm::Value *new_size = builder.CreateMul(
          new_cap,
          llvm::ConstantInt::get(size_type, DL.getTypeAllocSize(inner_type)));
      llvm::Value *new_ptr =
          builder.CreateCall(realloc_fn, {sp, new_size}, "realloc_storage");
      builder.CreateStore(new_ptr, sp_ptr);
      builder.CreateBr(resume_br);
    }

    builder.SetInsertPoint(resume_br);
    llvm::Value *sp_ptr =
        builder.CreateStructGEP(storage_type, storage, 0, "get_ptr");
    llvm::Value *sp = builder.CreateLoad(ptr_type, sp_ptr);
    sp = builder.CreateLoad(ptr_type, sp_ptr);

    llvm::Value *back_ptr =
        builder.CreateInBoundsGEP(inner_type, sp, len, "storage_back");
    builder.CreateStore(val, back_ptr);

    llvm::Value *new_len =
        builder.CreateAdd(len, llvm::ConstantInt::get(size_type, 1));
    builder.CreateStore(new_len, len_ptr);
  }

  void pop_storage(llvm::IRBuilder<> &builder, llvm::Value *storage, int N) {
    llvm::Value *len_ptr =
        builder.CreateStructGEP(storage_type, storage, 1, "get_len");
    llvm::Value *len = builder.CreateLoad(size_type, len_ptr);
    llvm::Value *new_len =
        builder.CreateSub(len, llvm::ConstantInt::get(size_type, N));
    builder.CreateStore(new_len, len_ptr);
  }

  llvm::Value *back_storage(llvm::IRBuilder<> &builder, llvm::Type *inner_type,
                            llvm::Value *storage) {
    llvm::Value *sp_ptr =
        builder.CreateStructGEP(storage_type, storage, 0, "get_ptr");
    llvm::Value *sp = builder.CreateLoad(ptr_type, sp_ptr);
    llvm::Value *len_ptr =
        builder.CreateStructGEP(storage_type, storage, 1, "get_len");
    llvm::Value *len = builder.CreateLoad(size_type, len_ptr);

    llvm::Value *end =
        builder.CreateSub(len, llvm::ConstantInt::get(size_type, 1));
    return builder.CreateInBoundsGEP(inner_type, sp, end);
  }

  llvm::Value *peek_storage(llvm::IRBuilder<> &builder, llvm::Type *inner_type,
                            llvm::Value *storage) {
    return builder.CreateLoad(inner_type,
                              back_storage(builder, inner_type, storage));
  }

  void free_storage(llvm::IRBuilder<> &builder, llvm::Value *storage) {
    llvm::FunctionCallee free_fn =
        mod->getOrInsertFunction("free", void_type, ptr_type);
    llvm::Value *sp_ptr =
        builder.CreateStructGEP(storage_type, storage, 0, "get_ptr");
    builder.CreateCall(free_fn, builder.CreateLoad(ptr_type, sp_ptr));
  }

  void write_header(std::string filename) {

    std::ofstream header_file(filename);

    if (!header_file.is_open()) {
      std::cerr << "Error: Could not open file " << filename << std::endl;
      return;
    }

    header_file << "#pragma once\n\n";
    header_file << "#include <stdint.h>\n";
    header_file << "#include \"lexer.h\"\n";

    for (auto const &[name, id] : nonterminal_id_map) {
      header_file << "#define NONTERMINAL_ID_" << name << " "
                  << (static_cast<int>(id) + 128) << "\n";
    }

    header_file << "#ifdef __cplusplus\n#include <type_traits>\nextern \"C\" "
                   "{\n#endif\n";

    header_file << "static const char *kind_name(uint8_t kind) {\n";
    header_file << "switch(kind) {\n";
    for (auto const &[name, id] : nonterminal_id_map) {
      header_file << "case " << (static_cast<int>(id) + 128) << ": return "
                  << "\"" << name << "\";\n";
    }
    for (auto const &[id, token_name] : id_token_map) {
      header_file << "case " << static_cast<int>(id) << ": return "
                  << "\"" << token_name << "\";\n";
    }
    header_file << "default: return \"?\";\n";
    header_file << "}\n";
    header_file << "}\n\n";

    header_file
        << "\n"
           "struct Node {\n"
           "  size_t start_token;\n"
           "  size_t end_token;\n"
           "  void *user_data;\n"
           "  uint32_t subtree_size;\n"
           "  uint8_t kind;\n"
           "  uint8_t alt_idx;\n"
           "  uint8_t children_count;\n"
           "#ifdef __cplusplus\n"
           "  bool is_empty() const {return children_count == 0;}\n"
           "  const Node &operator [](size_t idx) const {\n"
           "    const Node *i = this-1;\n"
           "    for (size_t j = 0; j < idx; ++j) {i -= i->subtree_size;}\n"
           "    return *i;\n"
           "  }\n"
           "#endif\n"
           "};\n"
           "#ifdef "
           "__cplusplus\nstatic_assert(std::is_standard_layout_v<Node>);\n#"
           "endif\n";

    header_file << "\n"
                   "typedef struct Nodes {\n"
                   "  Node *nodes;\n"
                   "  size_t len;\n"
                   "  size_t cap;\n"
                   "} Nodes;\n";

    header_file
        << "void parse(Nodes *out_nodes, uint8_t* tokens, size_t len);\n";

    header_file << "#ifdef __cplusplus\n}\n";

    header_file << "\nnamespace Parser {\n";

    header_file
        << "template<class T, class... Ts>\n"
           "constexpr bool is_child_type = (std::is_same_v<T, Ts> || ...);\n";

    header_file
        << "template <class Derived>\n"
           "struct View : Node {\n"
           "    View()                       = delete;\n"
           "    View(const View&)            = delete;\n"
           "    View& operator=(const View&) = delete;\n"
           "    ~View()                      = delete;\n"
           "    static Derived& from(Node& n) noexcept { check(); "
           "return static_cast<Derived&>(n); }\n"
           "    static const Derived& from(const Node& n) noexcept { check(); "
           "return static_cast<const Derived&>(n); }\n"
           "    static Derived *from(Node *n) noexcept { check(); "
           "return static_cast<Derived*>(n); }\n"
           "    Node&       raw()       noexcept { return *this; }\n"
           "    const Node& raw() const noexcept { return *this; }\n"
           "private:\n"
           "    static constexpr void check() {\n"
           "        static_assert(sizeof(Derived) == sizeof(Node),   "
           "\" view must not add data members \");\n"
           "        static_assert(alignof(Derived) == alignof(Node), "
           "\" view must not change alignment \");\n"
           "        static_assert(std::is_standard_layout_v<Derived>, "
           "\" view must stay standard layout \");\n"
           "        static_assert(!std::is_polymorphic_v<Derived>,    "
           "\" view must not be virtual \");\n"
           "    }\n"
           "};\n";

    header_file
        << "template <class D>\n"
           "D& as(Node& n) noexcept { return D::from(n); }\n"
           "template <class D>\n"
           "const D& as(const Node& n) noexcept { return D::from(n); }\n";

    header_file << "\nstruct TokenNode : View<TokenNode> {\n};";

    std::set<std::string> multi_set;
    for (const GrammarDefinition &def : grammar_definitions) {
      if (def.from == start || def.real_size() == 0) {
        continue;
      }
      header_file << "\nstruct " << def.name << "_" << def.alternate_name
                  << "Node;\n";
      if (!multi_set.contains(def.from)) {
        multi_set.insert(def.from);
      } else {
        continue;
      }
      header_file << "\nstruct " << def.name << "Node;\n";
    }
    multi_set.clear();
    for (const GrammarDefinition &def : grammar_definitions) {
      if (def.from == start || def.real_size() == 0) {
        continue;
      }
      if (!multi_set.contains(def.from)) {
        multi_set.insert(def.from);
      } else {
        continue;
      }
      header_file << "enum class " << def.name << "Kind : uint8_t {\n";
      bool first = true;
      {
        size_t i = 0;
        for (const GrammarDefinition &o : grammar_definitions) {
          if (o.from == def.from) {
            if (!first) {
              header_file << ",\n";
            }
            first = false;
            std::string up = o.real_size() == 0 ? "EPSILON" : o.alternate_name;
            for (size_t j = 0; j < up.length() && o.real_size() > 0; ++j) {
              up[j] = std::toupper(o.alternate_name[j]);
            }
            header_file << "    " << up << " = " << i;
            ++i;
          }
        }
      }
      header_file << "\n};\n\n";
      header_file << "\nstruct " << def.name << "Node : View<" << def.name
                  << "Node> {\n";
      if (def.has_alternates) {
        header_file << "    [[gnu::pure]] [[clang::always_inline]]\n";
        header_file << "    " << def.name << "Kind kind() const noexcept;\n\n";
        std::string allowed_types = "";
        for (const GrammarDefinition &o : grammar_definitions) {
          if (o.from == def.from && o.real_size() > 0) {
            header_file << "    [[gnu::pure]] [[clang::always_inline]]\n";
            header_file << "    const " << def.name << "_" << o.alternate_name
                        << "Node &" << o.alternate_name
                        << "() const noexcept;\n";
            header_file << "    [[gnu::pure]] [[clang::always_inline]]\n";
            header_file << "    " << def.name << "_" << o.alternate_name
                        << "Node &" << o.alternate_name << "() noexcept;\n";
            allowed_types += ", " + def.name + "_" + o.alternate_name + "Node";
          }
        }

        header_file << "    template<class T>\n"
                       "    [[gnu::pure]] [[clang::always_inline]]\n"
                       "    const T* try_as() const noexcept {\n"
                       "        static_assert(is_child_type<T"
                    << allowed_types
                    << ">);"
                       "        if (alt_idx != T::KIND) {\n"
                       "            return nullptr;\n"
                       "        }\n"
                       "        return static_cast<const T*>(static_cast<const "
                       "Node *>(this));\n"
                       "    }\n";

        header_file << "    template<class T>\n"
                       "    [[gnu::pure]] [[clang::always_inline]]\n"
                       "    T* try_as() noexcept {\n"
                       "        static_assert(is_child_type<T"
                    << allowed_types
                    << ">);"
                       "        if (alt_idx != T::KIND) {\n"
                       "            return nullptr;\n"
                       "        }\n"
                       "        return static_cast<const T*>(static_cast<const "
                       "Node *>(this));\n"
                       "    }\n";
      } else {
        for (size_t i = 0; i < def.names.size(); i++) {
          if (def.names[i]) {
            const std::string &name = def.names[i].value();
            std::string target = "TokenNode";
            if (!def.g[i].is_terminal && !def.g[i].is_epsilon) {
              for (const GrammarDefinition &o : grammar_definitions) {
                if (o.from == def.g[i].value) {
                  target = o.name + "Node";
                  break;
                }
              }
            }
            header_file << "    [[gnu::pure]] [[clang::always_inline]]\n";
            header_file << "    const " << target << " &" << name
                        << "() const noexcept;\n";
            header_file << "    [[gnu::pure]] [[clang::always_inline]]\n";
            header_file << "    " << target << " &" << name << "() noexcept;\n";
          }
        }
      }
      header_file << "};\n";
    }

    for (const GrammarDefinition &def : grammar_definitions) {
      if (def.from == start || def.real_size() == 0) {
        continue;
      }
      if (!def.has_alternates) {
        continue;
      }
      header_file << "\nstruct " << def.name << "_" << def.alternate_name
                  << "Node : View<" << def.name << "_" << def.alternate_name
                  << "Node> {\n";
      std::string up = def.alternate_name;
      for (size_t j = 0; j < up.length(); ++j) {
        up[j] = std::toupper(def.alternate_name[j]);
      }
      header_file << "\nstatic constexpr uint8_t KIND = "
                  << "static_cast<uint8_t>(" << def.name << "Kind::" << up
                  << ");\n";
      for (size_t i = 0; i < def.names.size(); i++) {
        if (def.names[i]) {
          const std::string &name = def.names[i].value();
          std::string target = "TokenNode";
          if (!def.g[i].is_terminal && !def.g[i].is_epsilon) {
            for (const GrammarDefinition &o : grammar_definitions) {
              if (o.from == def.g[i].value) {
                target = o.name + "Node";
                break;
              }
            }
          }
          header_file << "    [[gnu::pure]] [[clang::always_inline]]\n";
          header_file << "    const " << target << " &" << name
                      << "() const noexcept;\n";
          header_file << "    [[gnu::pure]] [[clang::always_inline]]\n";
          header_file << "    " << target << " &" << name << "() noexcept;\n";
        }
      }
      header_file << "};\n";
    }

    multi_set.clear();
    for (const GrammarDefinition &def : grammar_definitions) {
      if (def.from == start || def.real_size() == 0) {
        continue;
      }
      if (!multi_set.contains(def.from)) {
        multi_set.insert(def.from);
      } else {
        continue;
      }
      if (def.has_alternates) {
        header_file << "inline " << def.name << "Kind " << def.name
                    << "Node::kind() const noexcept {\n";
        header_file << "    return static_cast<" << def.name
                    << "Kind>(alt_idx);\n";
        header_file << "}\n\n";
        for (const GrammarDefinition &o : grammar_definitions) {
          if (o.from == def.from && o.real_size() > 0) {
            std::string up = o.real_size() == 0 ? "EPSILON" : o.alternate_name;
            for (size_t i = 0; i < up.length() && o.real_size() > 0; ++i) {
              up[i] = std::toupper(o.alternate_name[i]);
            }
            header_file << "inline const " << o.name << "_" << o.alternate_name
                        << "Node &" << def.name << "Node::" << o.alternate_name
                        << "() const noexcept {\n";
            header_file << "#ifdef CHECK_NODE_KIND\n";
            header_file << "    if (kind() != " << o.name << "Kind::" << up
                        << ") [[unlikely]] {\n";
            header_file << "throw std::runtime_error(\"kind() != " << o.name
                        << "Kind::" << up << "\");\n}\n";
            header_file << "#endif\n";
            header_file << "    return as<" << o.name << "_" << o.alternate_name
                        << "Node>(*this);\n";
            header_file << "}\n\n";
            header_file << "inline " << o.name << "_" << o.alternate_name
                        << "Node &" << def.name << "Node::" << o.alternate_name
                        << "() noexcept {\n";
            header_file << "#ifdef CHECK_NODE_KIND\n";
            header_file << "    if (kind() != " << o.name << "Kind::" << up
                        << ") [[unlikely]] {\n";
            header_file << "throw std::runtime_error(\"kind() != " << o.name
                        << "Kind::" << up << "\");\n}\n";
            header_file << "#endif\n";
            header_file << "    return as<" << o.name << "_" << o.alternate_name
                        << "Node>(*this);\n";
            header_file << "}\n\n";
          }
        }
        for (const GrammarDefinition &o : grammar_definitions) {
          if (o.from != def.from || o.real_size() == 0) {
            continue;
          }
          for (size_t i = 0; i < o.names.size(); i++) {
            if (o.names[i]) {
              const std::string &name = o.names[i].value();
              std::string target = "TokenNode";
              if (!o.g[i].is_terminal && !o.g[i].is_epsilon) {
                for (const GrammarDefinition &other : grammar_definitions) {
                  if (other.from == o.g[i].value) {
                    target = other.name + "Node";
                    break;
                  }
                }
              }
              header_file << "inline const " << target << " &" << def.name
                          << "_" << o.alternate_name << "Node::" << name
                          << "() const noexcept {\n";
              header_file << "    const " << o.name << "_" << o.alternate_name
                          << "Node *i = this-1;\n";
              for (size_t j = 0; j + 1 + i < o.g.size(); j++) {
                header_file << "    i -= i->subtree_size;\n";
              }
              header_file << "    return *static_cast<const " << target
                          << " *>(static_cast<const Node *>(i));";
              header_file << "\n}\n\n";
              header_file << "inline " << target << " &" << def.name << "_"
                          << o.alternate_name << "Node::" << name
                          << "() noexcept {\n";
              header_file << "    " << o.name << "_" << o.alternate_name
                          << "Node *i = this-1;\n";
              for (size_t j = 0; j + 1 + i < o.g.size(); j++) {
                header_file << "    i -= i->subtree_size;\n";
              }
              header_file << "    return *static_cast<" << target
                          << " *>(static_cast<Node *>(i));";
              header_file << "\n}\n\n";
            }
          }
        }
      } else {
        for (size_t i = 0; i < def.names.size(); i++) {
          if (def.names[i]) {
            const std::string &name = def.names[i].value();
            std::string target = "TokenNode";
            if (!def.g[i].is_terminal && !def.g[i].is_epsilon) {
              for (const GrammarDefinition &o : grammar_definitions) {
                if (o.from == def.g[i].value) {
                  target = o.name + "Node";
                  break;
                }
              }
            }
            header_file << "inline const " << target << " &" << def.name
                        << "Node::" << name << "() const noexcept {\n";
            header_file << "    const " << def.name << "Node *i = this-1;\n";
            for (size_t j = 0; j + 1 + i < def.g.size(); j++) {
              header_file << "    i -= i->subtree_size;\n";
            }
            header_file << "    return *static_cast<const " << target
                        << " *>(static_cast<const Node *>(i));";
            header_file << "\n}\n\n";
            header_file << "inline " << target << " &" << def.name
                        << "Node::" << name << "() noexcept {\n";
            header_file << "    " << def.name << "Node *i = this-1;\n";
            for (size_t j = 0; j + 1 + i < def.g.size(); j++) {
              header_file << "    i -= i->subtree_size;\n";
            }
            header_file << "    return *static_cast<" << target
                        << " *>(static_cast<Node *>(i));";
            header_file << "\n}\n\n";
          }
        }
      }
    }
    header_file << "} // namespace Parser\n";

    header_file << "#endif";

    header_file << std::endl;
  }

  void emit_ir(std::string filename) {
    context = std::make_unique<llvm::LLVMContext>();

    mod = std::make_unique<llvm::Module>("parser", *context);

    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();

    std::string err;
    std::string triple_str = llvm::sys::getDefaultTargetTriple();
    llvm::Triple triple(triple_str);
    auto *target = llvm::TargetRegistry::lookupTarget(triple, err);
    if (!target) {
      std::cerr << err << std::endl;
    }
    llvm::TargetMachine *tm =
        target->createTargetMachine(triple, "generic", "", {}, std::nullopt);
    mod->setDataLayout(tm->createDataLayout());
    mod->setTargetTriple(triple);

    llvm::IRBuilder<> builder(*context);

    i1_type = llvm::Type::getInt1Ty(*context);
    i8_type = llvm::Type::getInt8Ty(*context);
    i32_type = llvm::Type::getInt32Ty(*context);
    size_type = builder.getIntPtrTy(mod->getDataLayout());
    ptr_type = llvm::PointerType::get(*context, 0);
    void_type = llvm::Type::getVoidTy(*context);

    // Node {
    // size start;
    // size end;
    // ptr user_data;
    // ui32 subtree_size;
    // ui8 kind;
    // ui8 alt_idx
    // ui8 children_count;
    // }
    std::vector<llvm::Type *> node_body = {
        size_type, size_type, ptr_type, i32_type, i8_type, i8_type, i8_type};
    node_type = llvm::StructType::create(*context, "Node");
    node_type->setBody(node_body);

    // Storage {
    // ptr storage;
    // size len;
    // size cap;
    // }
    std::vector<llvm::Type *> storage_body = {ptr_type, size_type, size_type};
    storage_type = llvm::StructType::create(*context, "Stack");
    storage_type->setBody(storage_body);

    std::vector<llvm::Type *> param_types = {ptr_type, ptr_type,
                                             size_type}; // input tokens (i8*)
    llvm::FunctionType *func_type =
        llvm::FunctionType::get(void_type, param_types, false);

    function = llvm::Function::Create(
        func_type, llvm::Function::ExternalLinkage, "parse", mod.get());

    llvm::BasicBlock *entry =
        llvm::BasicBlock::Create(*context, "entry", function);

    for (size_t i = 0; i < states.size(); ++i) {
      const DFAState &state = states[i];
      setup_state(i, state, builder);
    }

    builder.SetInsertPoint(entry);

    fn_param_out = function->getArg(0);
    fn_param_tokens = function->getArg(1);
    fn_param_len = function->getArg(2);

    stack_alloca = builder.CreateAlloca(storage_type);

    i_alloca = builder.CreateAlloca(size_type);
    builder.CreateStore(llvm::ConstantInt::get(size_type, 0), i_alloca);

    reserve_storage(builder, i32_type, stack_alloca, 100);
    reserve_storage(builder, node_type, fn_param_out, 1000);
    push_storage(builder, i32_type, stack_alloca,
                 llvm::ConstantInt::get(i32_type, 0));

    builder.CreateBr(states_data[0].start_bb);

    for (size_t i = 0; i < states.size(); ++i) {
      const DFAState &state = states[i];
      emit_state(i, state, builder);
    }

    if (llvm::verifyFunction(*function, &llvm::errs())) {
      std::cerr << "Function verification failed!\n";
      exit(1);
    }

    llvm::LoopAnalysisManager LAM;
    llvm::FunctionAnalysisManager FAM;
    llvm::CGSCCAnalysisManager CGAM;
    llvm::ModuleAnalysisManager MAM;

    llvm::PassBuilder PB;
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

    llvm::FunctionPassManager FPM;
    FPM.addPass(llvm::PromotePass());
    FPM.addPass(llvm::SimplifyCFGPass());
    FPM.addPass(llvm::JumpThreadingPass());
    FPM.addPass(llvm::SCCPPass());
    FPM.addPass(llvm::GVNPass());

    llvm::ModulePassManager MPM =
        PB.buildPerModuleDefaultPipeline(llvm::OptimizationLevel::O3);
    MPM.addPass(llvm::createModuleToFunctionPassAdaptor(std::move(FPM)));

    MPM.run(*mod, MAM);

    std::error_code EC;
    llvm::raw_fd_ostream dest(filename, EC);

    if (EC) {
      llvm::errs() << "Could not open file: " << EC.message() << "\n";
      return;
    }

    mod->print(dest, nullptr);
  }

  void setup_state(size_t idx, const DFAState & /* unused */,
                   llvm::IRBuilder<> &builder) {

    StateIRData data;

    data.start_bb = llvm::BasicBlock::Create(
        *context, "state_start_" + std::to_string(idx), function);

    builder.SetInsertPoint(data.start_bb);

    states_data.push_back(data);
  }

  llvm::BasicBlock *get_reduce_bb(llvm::IRBuilder<> &builder,
                                  const LRItem &item, size_t rule_idx) {
    if (reduce_bb_map.contains(rule_idx)) {
      return reduce_bb_map[rule_idx];
    }
    llvm::BasicBlock *case_bb = llvm::BasicBlock::Create(
        *context,
        "case_reduce_" +
            item.to_label(([this](uint8_t id) { return this->map_id(id); })),
        function);

    auto saved = builder.saveIP();

    llvm::BasicBlock *error_handler =
        llvm::BasicBlock::Create(*context, "error", function);
    {
      builder.SetInsertPoint(error_handler);

      builder.CreateUnreachable();

      //       llvm::FunctionCallee throw_fn =
      //           mod->getOrInsertFunction("parser_throw", void_type, i8_type,
      //           size_type,
      //                                    i8_type, ptr_type, size_type);
      //
      //       llvm::Value *i = builder.CreateLoad(size_type, i_alloca);
      //
      //       llvm::Value *kind_ptr = builder.CreateInBoundsGEP(i8_type,
      //       fn_param_tokens, i); llvm::Value *kind =
      //       builder.CreateLoad(i8_type, kind_ptr);
      //
      //       builder.CreateCall(
      //           throw_fn, {llvm::ConstantInt::get(
      //                          i8_type,
      //                          static_cast<uint8_t>(ParserErrorKind::OTHER)),
      //                      i, kind, llvm::ConstantPointerNull::get(ptr_type),
      //                      llvm::ConstantInt::get(size_type, 0)});
      //
      //       free_storage(builder, stack_alloca);
      //       free_storage(builder, nodes_alloca);
      //
      //       builder.CreateRet(llvm::Constant::getNullValue(storage_type));
    }

    builder.SetInsertPoint(case_bb);
    // pop
    pop_storage(builder, stack_alloca, rules[rule_idx].pop_count);
    // push new state;

    llvm::Value *top = peek_storage(builder, i32_type, stack_alloca);

    int goto_cases = 0;

    for (const std::vector<int> &g : GOTO_table) {
      if (g[nonterminal_id_map[rules[rule_idx].from]] != -1) {
        ++goto_cases;
      }
    }

    llvm::Value *i = builder.CreateLoad(size_type, i_alloca);

    llvm::Value *kind_ptr =
        builder.CreateInBoundsGEP(i8_type, fn_param_tokens, i);
    {
      llvm::Value *len = builder.CreateLoad(
          size_type, builder.CreateStructGEP(storage_type, fn_param_out, 1),
          "nodes.len");
      llvm::Value *idx =
          builder.CreateSub(len, llvm::ConstantInt::get(size_type, 1));
      llvm::Value *sp = builder.CreateLoad(
          ptr_type, builder.CreateStructGEP(storage_type, fn_param_out, 0));
      for (size_t i = 0; i < rules[rule_idx].pop_count; ++i) {
        llvm::Value *child =
            builder.CreateInBoundsGEP(node_type, sp, idx, "nodes.idx");
        llvm::Value *subtree_size = builder.CreateLoad(
            i32_type,
            builder.CreateStructGEP(node_type, child, 5, "peek.subtree.ptr"));
        idx = builder.CreateSub(
            idx, builder.CreateZExt(subtree_size, size_type, "extend_subtree"));
      }
      llvm::Value *parent = llvm::UndefValue::get(node_type);

      parent = builder.CreateInsertValue(
          parent,
          rules[rule_idx].pop_count > 0
              ? (builder.CreateLoad(
                    size_type,
                    builder.CreateStructGEP(
                        node_type,
                        builder.CreateInBoundsGEP(
                            node_type,
                            builder.CreateLoad(ptr_type,
                                               builder.CreateStructGEP(
                                                   storage_type, fn_param_out,
                                                   0, "get_out_ptr")),
                            builder.CreateAdd(
                                idx, llvm::ConstantInt::get(size_type, 1))),
                        0, "nodes[idx].start_token")))
              : (builder.CreateSub(
                    builder.CreatePtrToInt(kind_ptr, size_type),
                    builder.CreatePtrToInt(fn_param_tokens, size_type),
                    "kind_ptrdiff")),
          0, "node.start_token");
      parent = builder.CreateInsertValue(
          parent,
          rules[rule_idx].pop_count > 0
              ? (builder.CreateLoad(
                    size_type,
                    builder.CreateStructGEP(
                        node_type,
                        builder.CreateInBoundsGEP(
                            node_type,
                            builder.CreateLoad(
                                ptr_type, builder.CreateStructGEP(
                                              storage_type, fn_param_out, 0)),
                            builder.CreateSub(
                                len, llvm::ConstantInt::get(size_type, 1))),
                        1, "nodes[len-1].end_token")))
              : (builder.CreateSub(
                    builder.CreatePtrToInt(kind_ptr, size_type),
                    builder.CreatePtrToInt(fn_param_tokens, size_type),
                    "kind_ptrdiff")),
          1, "node.end_token");
      parent = builder.CreateInsertValue(
          parent, llvm::Constant::getNullValue(ptr_type), 2, "node.user_data");
      parent = builder.CreateInsertValue(
          parent, builder.CreateTrunc(builder.CreateSub(len, idx), i32_type), 3,
          "node.subtree_size");
      parent = builder.CreateInsertValue(
          parent,
          llvm::ConstantInt::get(
              i8_type, nonterminal_id_map[rules[rule_idx].from] + 128),
          4, "node.kind");
      uint8_t alt_idx = 0;
      const GrammarDefinition &target_def = grammar_definitions[rule_idx];
      for (const GrammarDefinition &def : grammar_definitions) {
        if (&def == &target_def) {
          break;
        }
        if (def.from == target_def.from) {
          ++alt_idx;
        }
      }
      parent = builder.CreateInsertValue(
          parent, llvm::ConstantInt::get(i8_type, alt_idx), 5, "node.alt_idx");
      parent = builder.CreateInsertValue(
          parent, llvm::ConstantInt::get(i8_type, rules[rule_idx].pop_count), 6,
          "node.children_count");

      push_storage(builder, node_type, fn_param_out, parent);
    }

    llvm::SwitchInst *goto_sw =
        builder.CreateSwitch(top, error_handler, goto_cases);

    for (size_t goto_state_idx = 0; goto_state_idx < GOTO_table.size();
         ++goto_state_idx) {
      const std::vector<int> &g = GOTO_table[goto_state_idx];
      int dest = g[nonterminal_id_map[rules[rule_idx].from]];

      if (dest != -1) {
        llvm::BasicBlock *goto_case_bb = llvm::BasicBlock::Create(
            *context, "goto_case_" + std::to_string(dest), function);

        builder.SetInsertPoint(goto_case_bb);

        push_storage(builder, i32_type, stack_alloca,
                     llvm::ConstantInt::get(i32_type, dest));

        builder.CreateBr(states_data[dest].start_bb);

        goto_sw->addCase(
            llvm::ConstantInt::get(i32_type, goto_state_idx, false, true),
            goto_case_bb);
      }
    }

    builder.restoreIP(saved);

    return reduce_bb_map[rule_idx] = case_bb;
  }

  void emit_state(size_t idx, const DFAState &state,
                  llvm::IRBuilder<> &builder) {

    builder.SetInsertPoint(states_data[idx].start_bb);

    llvm::Value *i = builder.CreateLoad(size_type, i_alloca);

    llvm::Value *kind_ptr =
        builder.CreateInBoundsGEP(i8_type, fn_param_tokens, i);
    llvm::Value *kind = builder.CreateLoad(i8_type, kind_ptr);

    int num_cases = 0;

    for (auto const &[k, v] : state.transitions) {
      if (!k.is_terminal) {
        continue;
      }
      ++num_cases;
    }

    for (const LRItem &item : state.kernel) {
      if (!item.eof()) {
        continue;
      }
      num_cases += item.lookaheads.size();
    }

    for (const LRItem &item : state.closures) {
      if (!item.eof()) {
        continue;
      }
      num_cases += item.lookaheads.size();
    }

    llvm::BasicBlock *error_handler =
        llvm::BasicBlock::Create(*context, "error", function);
    {

      builder.SetInsertPoint(error_handler);

      std::vector<uint8_t> expected(state.transitions.size());
      int idx = 0;
      for (auto const &[k, v] : state.transitions) {
        if (k.is_epsilon) {
          continue;
        }
        expected[idx++] =
            k.is_terminal ? k.token_kind : nonterminal_id_map[k.value];
      }

      llvm::Constant *init = llvm::ConstantDataArray::get(*context, expected);

      auto *set_global = new llvm::GlobalVariable(
          *mod, init->getType(),
          /*isConstant=*/true, llvm::GlobalValue::PrivateLinkage, init,
          "expected_" + std::to_string(idx));

      llvm::FunctionCallee throw_fn =
          mod->getOrInsertFunction("parser_throw", void_type, i8_type,
                                   size_type, i8_type, ptr_type, size_type);

      llvm::Value *i = builder.CreateLoad(size_type, i_alloca);

      llvm::Value *kind_ptr =
          builder.CreateInBoundsGEP(i8_type, fn_param_tokens, i);
      llvm::Value *kind = builder.CreateLoad(i8_type, kind_ptr);

      builder.CreateCall(
          throw_fn,
          {llvm::ConstantInt::get(
               i8_type, static_cast<uint8_t>(ParserErrorKind::UNEXPECTED)),
           i, kind, set_global,
           llvm::ConstantInt::get(size_type, state.transitions.size())});

      free_storage(builder, stack_alloca);
      free_storage(builder, fn_param_out);
      builder.CreateStore(llvm::Constant::getNullValue(storage_type),
                          fn_param_out);
      builder.CreateRetVoid();
    }

    builder.SetInsertPoint(states_data[idx].start_bb);

    llvm::SwitchInst *sw = builder.CreateSwitch(kind, error_handler, num_cases);

    for (auto const &[k, v] : state.transitions) {
      if (!k.is_terminal) {
        continue;
      }
      llvm::BasicBlock *case_bb = llvm::BasicBlock::Create(
          *context, "case_shift_" + k.to_string([this](uint8_t id) {
            return this->map_id(id);
          }) + "_to_" + std::to_string(v),
          function);

      builder.SetInsertPoint(case_bb);
      push_storage(builder, i32_type, stack_alloca,
                   llvm::ConstantInt::get(i32_type, v, false));
      llvm::Value *increment =
          builder.CreateAdd(i, llvm::ConstantInt::get(size_type, 1));
      builder.CreateStore(increment, i_alloca);

      llvm::Value *node = llvm::UndefValue::get(node_type);

      node = builder.CreateInsertValue(
          node,
          (builder.CreateSub(builder.CreatePtrToInt(kind_ptr, size_type),
                             builder.CreatePtrToInt(fn_param_tokens, size_type),
                             "kind_ptrdiff")),
          0, "node.insert.start_token");
      node = builder.CreateInsertValue(node, increment, 1,
                                       "node.insert.end_token");
      node = builder.CreateInsertValue(node,
                                       llvm::Constant::getNullValue(ptr_type),
                                       2, "node.insert.user_data");
      node =
          builder.CreateInsertValue(node, llvm::ConstantInt::get(i32_type, 1),
                                    3, "node.insert.subtree_size");
      node = builder.CreateInsertValue(
          node, llvm::ConstantInt::get(i8_type, k.token_kind), 4,
          "node.insert.kind");
      node = builder.CreateInsertValue(node, llvm::ConstantInt::get(i8_type, 0),
                                       5, "node.insert.alt_idx");
      node = builder.CreateInsertValue(node, llvm::ConstantInt::get(i8_type, 0),
                                       6, "node.insert.children_count");
      push_storage(builder, node_type, fn_param_out, node);
      builder.CreateBr(states_data[v].start_bb);
      sw->addCase(llvm::ConstantInt::get(i8_type, k.token_kind, false, true),
                  case_bb);
    }

    std::vector<LRItem> reduce_cases;
    reduce_cases.reserve(state.kernel.size() + state.closures.size());
    reduce_cases.insert(reduce_cases.end(), state.kernel.begin(),
                        state.kernel.end());
    reduce_cases.insert(reduce_cases.end(), state.closures.begin(),
                        state.closures.end());

    std::map<uint8_t, size_t> reduce_by_token;

    for (const LRItem &item : reduce_cases) {
      if (!item.eof()) {
        continue;
      }
      if (item.from == start) {
        if (!reduce_by_token.contains(TOKEN_KIND_EOF)) {
          reduce_by_token[TOKEN_KIND_EOF] = SIZE_MAX;
          llvm::BasicBlock *case_bb =
              llvm::BasicBlock::Create(*context, "case_accept", function);
          builder.SetInsertPoint(case_bb);

          builder.CreateRetVoid();

          sw->addCase(
              llvm::ConstantInt::get(i8_type, TOKEN_KIND_EOF, false, true),
              case_bb);
        }
        continue;
      }
      size_t rule = find_rule(item);
      for (const Production &p : item.lookaheads) {
        auto [it, inserted] = reduce_by_token.try_emplace(p.token_kind, rule);
        if (!inserted) {
          if (it->second != rule) {
            throw std::runtime_error("reduce/reduce conflict in state " +
                                     std::to_string(idx) + " " +
                                     states[idx].to_string([this](uint8_t id) {
                                       return this->map_id(id);
                                     }));
          }
          continue;
        }
        sw->addCase(llvm::ConstantInt::get(i8_type, p.token_kind, false, true),
                    get_reduce_bb(builder, item, rule));
      }
    }
  }

  void load_lexer_definition(const std::string source = "language.tex") {

    std::ifstream file(source);

    if (!file.is_open()) {
      std::cerr << "Error: Could not open file." << std::endl;
      return;
    }

    std::string line;
    while (std::getline(file, line)) {
      if (line.empty()) {
        continue;
      }

      std::vector<std::string> parts = split_by_string(line, ": ");

      if (parts.size() != 2) {
        std::cerr << "Error: Invalid lexer file." << std::endl;
        return;
      }

      token_id_map[parts[0]] = token_id_map.size() + 2;
      id_token_map[id_token_map.size() + 2] = parts[0];
    }

    token_id_map["$"] = TOKEN_KIND_EOF;
    id_token_map[TOKEN_KIND_EOF] = "$";

    file.close();
  }

  std::vector<GrammarDefinition> find(const std::string name) {
    std::vector<GrammarDefinition> out;
    out.reserve(1);
    for (GrammarDefinition &def : grammar_definitions) {
      if (def.from == name) {
        out.push_back(def);
      }
    }
    return out;
  }

  void closure(const LRItem &i, std::set<LRItem> &out) {
    if (i.eof() || i.get().is_epsilon || i.get().is_terminal) {
      return;
    }
    std::vector<Production> follow_ups(i.prods.begin() + i.cursor + 1,
                                       i.prods.end());
    std::set<Production> lookaheads = FIRST(follow_ups);
    if (lookaheads.contains(Production::epsilon())) {
      lookaheads.erase(Production::epsilon());
      lookaheads.insert(i.lookaheads.begin(), i.lookaheads.end());
    }
    for (const GrammarDefinition &d : find(i.get().value)) {
      out.insert(LRItem{d.from, d.g, lookaheads});
    }
  }

  template <std::ranges::input_range R>
    requires std::same_as<std::ranges::range_value_t<R>, LRItem>
  void closure(R &&r, std::set<LRItem> &out) {
    size_t last = out.size() + 1;
    while (last != out.size()) {
      last = out.size();
      for (const LRItem &def : r) {
        closure(def, out);
      }
      for (const LRItem &def : out) {
        closure(def, out);
      }
    }
  }

  std::set<Production> FIRST(const std::vector<Production> &productions) {
    std::set<Production> result;
    for (const Production &p : productions) {
      if (p.is_terminal) {
        result.insert(p);
        return result;
      }
      if (p.is_epsilon) {
        continue;
      }
      bool nullable = false;
      for (const Production &op : first_table[std::vector<Production>{p}]) {
        if (op.is_epsilon) {
          nullable = true;
          continue;
        }
        result.insert(op);
      }
      if (!nullable) {
        return result;
      }
    }
    result.insert(Production::epsilon());
    return result;
  }

  DFAState &GOTO(DFAState &state, const Production X) {
    DFAState next;
    std::vector<LRItem> dotBefore;
    dotBefore.reserve(state.kernel.size() + state.closures.size());
    for (const LRItem &i : state.kernel) {
      if (i.eof() || i.get() != X) {
        continue;
      }
      dotBefore.push_back(LRItem{i});
    }
    for (const LRItem &i : state.closures) {
      if (i.eof() || i.get() != X) {
        continue;
      }
      dotBefore.push_back(LRItem{i});
    }
    std::set<LRItem> kernel;
    std::set<LRItem> closures;
    for (LRItem &i : dotBefore) {
      ++i.cursor;
      kernel.insert(i);
      closure(i, closures);
    }
    for (const LRItem &i : kernel) {
      LRItem ni = LRItem{i};
      next.kernel.insert(ni);
    }
    for (const LRItem &i : closures) {
      LRItem ni = LRItem{i};
      next.closures.insert(ni);
    }
    int idx = -1;
    for (size_t j = 0; j < states.size(); ++j) {
      if (states[j].kernel == next.kernel) {
        idx = j;
        break;
      }
    }
    if (idx == -1) {
      idx = states.size();
      states.push_back(next);
    }
    state.transitions[X] = idx;
    return states[idx];
  }

  void build_transitions(DFAState &state) {
    std::set<Production> covered_items;
    for (const LRItem &i : state.kernel) {
      if (i.eof() || i.get().is_epsilon || covered_items.contains(i.get())) {
        continue;
      }
      covered_items.insert(i.get());
      DFAState &ns = GOTO(state, i.get());
      closure(ns.kernel, ns.closures);
    }
    for (const LRItem &i : state.closures) {
      if (i.eof() || i.get().is_epsilon || covered_items.contains(i.get())) {
        continue;
      }
      covered_items.insert(i.get());
      DFAState &ns = GOTO(state, i.get());
      closure(ns.kernel, ns.closures);
    }
  }

  void lalr1() {
    std::map<LALRKey, std::vector<size_t>> LALR1_groups;

    for (size_t i = 0; i < states.size(); ++i) {
      LALR1_groups[LALRKey{states[i]}].push_back(i);
    }

    std::vector<size_t> old_index_map(states.size());

    std::deque<DFAState> LALR1_states;
    std::deque<size_t> original_indices;
    for (auto &[_, group] : LALR1_groups) {
      if (group.empty()) {
        continue;
      }
      const DFAState &first = states[group[0]];
      DFAState lalr1 = {};
      lalr1.kernel = first.kernel;
      lalr1.closures = first.closures;
      lalr1.transitions = first.transitions;
      lalr1.worked_on = first.worked_on;
      size_t original_index = states.size();

      for (size_t state_idx : group) {
        const DFAState &S = states[state_idx];
        original_index = std::min(original_index, state_idx);
        old_index_map[state_idx] = LALR1_states.size();

        for (const auto &[sym, target_idx] : S.transitions) {
          lalr1.transitions[sym] = target_idx;
        }

        for (LRItem k : S.kernel) {
          auto it = std::find_if(
              lalr1.kernel.begin(), lalr1.kernel.end(),
              [&](const LRItem &item) { return item.lalr_equals(k); });
          LRItem i = *it;
          i.lookaheads.insert(k.lookaheads.begin(), k.lookaheads.end());
          lalr1.kernel.erase(it);
          lalr1.kernel.insert(i);
        }
        for (LRItem k : S.closures) {
          auto it = std::find_if(
              lalr1.closures.begin(), lalr1.closures.end(),
              [&](const LRItem &item) { return item.lalr_equals(k); });
          LRItem i = *it;
          i.lookaheads.insert(k.lookaheads.begin(), k.lookaheads.end());
          lalr1.closures.erase(it);
          lalr1.closures.insert(i);
        }
      }
      LALR1_states.push_back(lalr1);
      original_indices.push_back(original_index);
    }

    std::vector<size_t> indices(LALR1_states.size());
    std::iota(indices.begin(), indices.end(), 0);

    std::sort(indices.begin(), indices.end(), [&](size_t i, size_t j) {
      return original_indices[i] < original_indices[j];
    });

    std::vector<size_t> pre_to_final(LALR1_states.size());
    for (size_t i = 0; i < indices.size(); ++i) {
      pre_to_final[indices[i]] = i;
    }

    std::vector<size_t> old_to_final(states.size());
    for (size_t i = 0; i < old_to_final.size(); ++i) {
      old_to_final[i] = pre_to_final[old_index_map[i]];
    }

    std::deque<DFAState> sorted_LALR1(LALR1_states.size());
    for (size_t i = 0; i < LALR1_states.size(); ++i) {
      sorted_LALR1[i] = std::move(LALR1_states[indices[i]]);
    }

    states = std::move(sorted_LALR1);

    for (DFAState &S : states) {
      for (auto const &[p, i] : S.transitions) {
        S.transitions[p] = old_to_final[i];
      }
    }
  }

  size_t find_rule(const LRItem &item) {
    for (size_t i = 0; i < grammar_definitions.size(); ++i) {
      const GrammarDefinition &def = grammar_definitions[i];
      if (def.from == item.from && def.g == item.prods) {
        return i;
      }
    }
    throw std::runtime_error("Unknown rule");
  }

public:
  void add(const GrammarDefinition def) {
    grammar_definitions.push_back(GrammarDefinition(def));
    rules.push_back(Rule{def.from, def.real_size()});
    if (!nonterminal_id_map.contains(def.from)) {
      nonterminal_id_map[def.from] = nonterminal_id_map.size();
    }
  }

  void set_start(const std::string start) { this->start = start; }

  void augment() {
    GrammarDefinition def;
    def.from = start + "_p";
    def.g.emplace_back(false, false, start, 0);
    add(def);
    start = start + "_p";
  }

  void build(std::string out_header, std::string out_ir, bool LALR1 = true) {
    {
      bool changed = true;
      while (changed) {
        changed = false;
        for (const GrammarDefinition &def : grammar_definitions) {
          bool natural_end = true;
          for (const Production &p : def.g) {
            std::set<Production> &pf = first_table[std::vector<Production>{p}];
            if (p.is_terminal) {
              size_t last_size = pf.size();
              pf.insert(p);
              if (last_size != pf.size()) {
                changed = true;
              }
            }
            if (p.is_epsilon) {
              size_t last_size = pf.size();
              pf.insert(Production::epsilon());
              if (last_size != pf.size()) {
                changed = true;
              }
            }
            bool has_epsilon = false;
            for (const Production &op : pf) {
              if (op.is_epsilon) {
                has_epsilon = true;
                continue;
              }
              std::set<Production> &s =
                  first_table[{Production{false, false, def.from, 0}}];
              size_t last_size = s.size();
              s.insert(op);
              if (last_size != s.size()) {
                changed = true;
              }
            }
            if (!has_epsilon) {
              natural_end = false;
              break;
            }
          }
          if (natural_end) {
            std::set<Production> &s =
                first_table[{Production{false, false, def.from, 0}}];
            size_t last_size = s.size();
            s.insert(Production::epsilon());
            if (last_size != s.size()) {
              changed = true;
            }
          }
        }
      }
    }

    states.push_back({});
    DFAState &state = states.back();
    for (const GrammarDefinition &def : find(start)) {
      state.kernel.insert(
          LRItem{def.from, def.g, {Production::terminal(TOKEN_KIND_EOF)}});
    }
    closure(state.kernel, state.closures);
    bool found_something = true;
    while (found_something) {
      found_something = false;
      for (size_t i = 0; i < states.size(); ++i) {
        DFAState &S = states[i];
        if (!S.worked_on) {
          S.worked_on = true;
          found_something = true;
          build_transitions(S);
        }
      }
    }

    if (LALR1) {
      lalr1();
    }

    create_GOTO();

    write_header(out_header);

    emit_ir(out_ir);
  }

  void write_mermaid(const std::string out = "parser.mmd") {
    std::ofstream ofs(out);
    ofs << "flowchart TD" << std::endl;

    for (size_t i = 0; i < states.size(); ++i) {
      const DFAState &S = states[i];
      ofs << "I" << i << "(I" << i << "\\n"
          << S.to_string([this](uint8_t id) { return this->map_id(id); }, true)
          << ")" << std::endl;
      for (auto const &[k, v] : S.transitions) {
        ofs << "I" << i << "(I" << i << "\\n"
            << S.to_string([this](uint8_t id) { return this->map_id(id); },
                           true)
            << ") -->|"
            << k.to_string([this](uint8_t id) { return this->map_id(id); })
            << "| I" << v << std::endl;
      }
    }

    ofs.close();
  }

  void load(const std::string lexer = "language.lex",
            const std::string grammar = "language.grammar") {
    load_lexer_definition(lexer);

    std::ifstream file(grammar);

    if (!file.is_open()) {
      std::cerr << "Error: Could not open file." << std::endl;
      return;
    }

    std::string line;
    while (std::getline(file, line)) {
      if (line.empty()) {
        continue;
      }

      std::vector<std::string> parts = split_by_string(line, " -> ");

      if (parts.size() != 2) {
        std::cerr << "Error: Invalid grammar file." << std::endl;
        return;
      }

      std::vector<std::string> ors = split_by_string(parts[1], " | ");
      std::vector<std::string> def_name = split_by_string(parts[0], ":");
      int alt_idx = 0;
      for (const std::string &s : ors) {
        std::string alt_name = "";
        size_t offset = 0;
        if (!s.empty() && s[0] == '%') {
          size_t end = s.find('%', 1);
          if (end != std::string::npos) {
            alt_name = s.substr(1, end - 1);
            offset = end + 1;
          }
        }
        if (alt_name == "") {
          alt_name = "alt" + std::to_string(alt_idx);
          ++alt_idx;
        }
        GrammarDefinition def{};
        def.from = def_name[0];
        def.name = def_name.size() == 2 ? def_name[1] : def_name[0];
        def.alternate_name = alt_name;
        def.has_alternates = ors.size() > 1;
        std::vector<std::string> prods = split_by_string(s.substr(offset), " ");
        for (const std::string &p : prods) {
          if (p.empty()) {
            continue;
          }
          std::vector<std::string> names = split_by_string(p, ":");
          if (s == "ε") {
            def.g.push_back(Production::epsilon());
          } else if (token_id_map.contains(names[0])) {
            def.g.push_back(Production::terminal(token_id_map[names[0]]));
          } else {
            def.g.push_back(Production::nonterminal(names[0]));
          }
          if (names.size() == 1) {
            def.names.push_back(std::nullopt);
          } else if (s != "ε" && names.size() == 2) {
            def.names.push_back(names[1]);
          } else {
            throw std::runtime_error("Invalid : use");
          }
        }
        add(def);
      }
    }

    set_start(grammar_definitions[0].from);

    for (const GrammarDefinition &def : grammar_definitions) {
      for (const Production &p : def.g) {
        if (p.is_terminal || p.is_epsilon) {
          continue;
        }
        if (!nonterminal_id_map.contains(p.value)) {
          throw std::runtime_error("Undefined nonterminal '" + p.value +
                                   "' used in rule for " + def.from);
        }
      }
    }

    file.close();
  }

  uint8_t map_token(const std::string &token_name) {
    return token_id_map[token_name];
  }

  std::string map_id(uint8_t token_id) { return id_token_map[token_id]; }

  void validate() {
    std::vector<std::vector<std::string>> ACTION_table(states.size());

    for (size_t i = 0; i < states.size(); ++i) {
      ACTION_table[i].resize(token_id_map.size() + 1);
      for (auto const &[k, v] : states[i].transitions) {
        if (k.is_terminal) {
          ACTION_table[i][k.token_kind] = "s" + std::to_string(v);
        }
      }
      for (const LRItem &item : states[i].kernel) {
        if (item.eof()) {
          if (item.from == start) {
            ACTION_table[i][TOKEN_KIND_EOF] = "a";
            continue;
          }
          for (const Production &p : item.lookaheads) {
            if (ACTION_table[i][p.token_kind] != "" &&
                ACTION_table[i][p.token_kind] !=
                    ("r" + std::to_string(find_rule(item)))) {
              throw std::runtime_error("ACTION table conflic at (" +
                                       std::to_string(i) + ", " +
                                       std::to_string(p.token_kind) + ")");
            }
            ACTION_table[i][p.token_kind] =
                ("r" + std::to_string(find_rule(item)));
          }
        }
      }
      for (const LRItem &item : states[i].closures) {
        if (item.eof()) {
          for (const Production &p : item.lookaheads) {
            if (ACTION_table[i][p.token_kind] != "" &&
                ACTION_table[i][p.token_kind] !=
                    ("r" + std::to_string(find_rule(item)))) {
              throw std::runtime_error("ACTION table conflic at (" +
                                       std::to_string(i) + ", " +
                                       std::to_string(p.token_kind) + ")");
            }
            ACTION_table[i][p.token_kind] =
                ("r" + std::to_string(find_rule(item)));
          }
        }
      }
    }
  }

  void create_GOTO() {
    GOTO_table.resize(states.size());

    for (size_t i = 0; i < states.size(); ++i) {
      GOTO_table[i].resize(nonterminal_id_map.size());
      for (size_t j = 0; j < nonterminal_id_map.size(); ++j) {
        GOTO_table[i][j] = -1;
      }
      for (auto const &[k, v] : states[i].transitions) {
        if (!k.is_terminal) {
          GOTO_table[i][nonterminal_id_map[k.value]] = v;
        }
      }
    }
  }

  void simulate(std::vector<uint8_t> tokens) {

    std::vector<std::vector<std::pair<char, uint32_t>>> ACTION_table(
        states.size());

    for (size_t i = 0; i < states.size(); ++i) {
      ACTION_table[i].resize(token_id_map.size() + 1);
      for (auto const &[k, v] : states[i].transitions) {
        if (k.is_terminal) {
          ACTION_table[i][k.token_kind] = std::make_pair('s', v);
        }
      }
      for (const LRItem &item : states[i].kernel) {
        if (item.eof()) {
          if (item.from == start) {
            ACTION_table[i][TOKEN_KIND_EOF] = std::make_pair('a', 0);
            continue;
          }
          for (const Production &p : item.lookaheads) {
            if (ACTION_table[i][p.token_kind] != std::pair<char, uint32_t>{} &&
                ACTION_table[i][p.token_kind] !=
                    std::make_pair('r', find_rule(item))) {
              throw std::runtime_error("ACTION table conflic at (" +
                                       std::to_string(i) + ", " +
                                       std::to_string(p.token_kind) + ")");
            }
            ACTION_table[i][p.token_kind] =
                std::make_pair('r', find_rule(item));
          }
        }
      }
      for (const LRItem &item : states[i].closures) {
        if (item.eof()) {
          for (const Production &p : item.lookaheads) {
            if (ACTION_table[i][p.token_kind] != std::pair<char, uint32_t>{} &&
                ACTION_table[i][p.token_kind] !=
                    std::make_pair('r', find_rule(item))) {
              throw std::runtime_error("ACTION table conflic at (" +
                                       std::to_string(i) + ", " +
                                       std::to_string(p.token_kind) + ")");
            }
            ACTION_table[i][p.token_kind] =
                std::make_pair('r', find_rule(item));
          }
        }
      }
    }

    std::cout << "| State |";
    for (auto const &[k, v] : token_id_map) {
      std::cout << " " << k << " |";
    }
    std::cout << std::endl << "|---|";
    for (size_t ignored = 0; ignored < token_id_map.size(); ++ignored) {
      std::cout << "---|";
    }
    std::cout << std::endl;

    for (size_t i = 0; i < states.size(); ++i) {
      std::cout << "| " << i << " |";
      for (auto const &[k, v] : token_id_map) {
        if (ACTION_table[i][v] != std::pair<char, uint32_t>{}) {
          std::pair<char, uint32_t> act = ACTION_table[i][v];
          std::cout << " " << act.first << act.second << " |";
        } else {
          std::cout << "  |";
        }
      }
      std::cout << std::endl;
    }

    std::cout << "| State |";
    for (auto const &[k, v] : nonterminal_id_map) {
      std::cout << " " << k << " |";
    }
    std::cout << std::endl << "|---|";
    for (size_t ignored = 0; ignored < nonterminal_id_map.size(); ++ignored) {
      std::cout << "---|";
    }
    std::cout << std::endl;

    for (size_t i = 0; i < states.size(); ++i) {
      std::cout << "| " << i << " |";
      for (auto const &[k, v] : nonterminal_id_map) {
        if (GOTO_table[i][v] != -1) {
          int gt = GOTO_table[i][v];
          std::cout << " " << gt << " |";
        } else {
          std::cout << "  |";
        }
      }
      std::cout << std::endl;
    }

    int i = 0;
    std::vector<int> stack = {0};

    while (true) {
      int state = stack.back();
      std::cout << "i=" << i << ":" << id_token_map[tokens[i]]
                << "   state=" << state;
      auto [cmd, arg] = ACTION_table[state][tokens[i]];
      std::cout << " cmd=" << cmd << std::endl;
      switch (cmd) {
      case 's':
        stack.push_back(arg);
        ++i;
        continue;
      case 'r':
        for (size_t i = 0; i < rules[arg].pop_count; ++i) {
          stack.pop_back();
        }
        stack.push_back(
            GOTO_table[stack.back()][nonterminal_id_map[rules[arg].from]]);
        std::cout << "Reduced " << rules[arg].from << std::endl;
        continue;
      case 'a':
        std::cout << "Accepted" << std::endl;
        return;
      }
    }

    // Simulate
  }
};

int main(int argc, char *argv[]) {

  if (argc != 5 && argc != 6) {
    exit(1);
  }

  ParserBuilder pb;

  pb.load(argv[1], argv[2]);
  pb.augment();
  pb.build(argv[3], argv[4], true);

  if (argc == 6) {
    pb.write_mermaid(argv[5]);
  }

  return 0;
}
