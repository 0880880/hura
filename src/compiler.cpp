#include "compiler.hpp"

#include "base.h"
#include "lexer.h"
#include "parse_data.h"
#include "parser.h"
#include "type.hpp"

#include <assert.h>
#include <cstddef>
#include <iostream>
#include <latch>
#include <string_view>
#include <thread>
#include <vector>

std::string_view Module::get_line(size_t line) const {
  if (starts.empty() || line >= starts.size()) {
    throw std::out_of_range("Line index out of bounds");
  }

  size_t start = static_cast<size_t>(starts[line]);

  size_t end = (line + 1 < starts.size()) ? static_cast<size_t>(starts[line + 1]) : view.size();

  if (end > start && view[end - 1] == '\n') {
    end -= 1;
  }

  return view.substr(start, end - start);
}

static uint32_t mods = 0;
static thread_local size_t current_file;
static std::vector<Module> modules;

Module &Compiler::get_module() { return modules[current_file]; }

void Compiler::schedule(std::filesystem::path &path) { modules.push_back(Module(mods++, path)); }

inline void lex(std::vector<uint8_t> &tokens_kind, std::vector<const char*> &tokens_ptr,
                std::vector<size_t> &tokens_len) {

  Module &mod = Compiler::get_module();

  size_t pos = 0;
  while (true) {
    size_t token_start = 0, token_end = 0;

    uint8_t kind
        = next_token(mod.view.data() + pos, mod.view.size() - pos, &token_start, &token_end);

    const size_t abs_start = pos + token_start;

    if (kind == TOKEN_KIND_NULL) {
      std::cerr << "error: unexpected character '" << mod.view[abs_start] << "' at offset "
                << abs_start << "\n";
      pos = abs_start + 1;
      continue;
    }

    const size_t abs_end = pos + token_end;

    tokens_kind.push_back(kind);
    tokens_ptr.push_back(mod.view.data() + abs_start);
    tokens_len.push_back(abs_end - abs_start);

    std::cout << "token kind " << token_name(kind) << " [" << abs_start << ", " << abs_end << "): '"
              << mod.view.substr(abs_start, abs_end - abs_start) << "'\n";

    pos = abs_end;

    if (kind == TOKEN_KIND_EOF) {
      break;
    }
  }
}

void dump(const Nodes &n, std::vector<uint8_t> &tokens_kind, std::vector<const char*> &tokens_ptr,
          std::vector<size_t> &tokens_len, size_t i, int depth = 0) {
  const Node &node = n.nodes[i];
  printf("%*s", depth * 2, "");
  std::cout << kind_name(node.kind);
  if (node.kind < 128) {
    std::cout << ": \"";
    std::cout << std::string_view{tokens_ptr[node.start_token], tokens_len[node.start_token]};
    std::cout << "\"";
  }
  std::cout << "\n";

  std::vector<size_t> kids;
  size_t c = i - 1;
  for (int k = 0; k < node.children_count; k++) {
    kids.push_back(c);
    c -= n.nodes[c].subtree_size;
  }
  std::reverse(kids.begin(), kids.end());
  for (size_t kid : kids) {
    dump(n, tokens_kind, tokens_ptr, tokens_len, kid, depth + 1);
  }
}

void process(std::latch &sync) {

  Module &mod = Compiler::get_module();

  lex(mod.tokens_kind, mod.tokens_ptr, mod.tokens_len);

  Nodes nodes;

  parse(&nodes, mod.tokens_kind.data(), mod.tokens_kind.size());

  dump(nodes, mod.tokens_kind, mod.tokens_ptr, mod.tokens_len, nodes.len - 1);

  size_t i = nodes.len - 1;
  while (true) {
    if (nodes.nodes[i].kind == NONTERMINAL_ID_PROGRAM
        || nodes.nodes[i].kind == NONTERMINAL_ID_TL_STATEMENT) {
      i--;
      continue;
    } else if (nodes.nodes[i].kind == NONTERMINAL_ID_IMPORT_S) {
      const Node &lib_node = Parser::as<Parser::ImportNode>(nodes.nodes[i]).library();
      const Node &mod_node = Parser::as<Parser::ImportNode>(nodes.nodes[i]).mod();
      mod.imports.emplace_back(substr(mod, lib_node), substr(mod, mod_node));
    } else if (nodes.nodes[i].kind == NONTERMINAL_ID_STRUCT_S) {
      const Parser::StructNode &struct_node = Parser::as<Parser::StructNode>(nodes.nodes[i]);
      StructExport exp;
      switch (struct_node.name().kind()) {
      case Parser::StructNameKind::NORMAL:
        exp.name = substr(mod, struct_node.name().normal().name());
        break;
      case Parser::StructNameKind::GENERIC:
        throw std::runtime_error("[Export]: Generic struct not supported yet");
        break;
      }
      exp.visible = struct_node.visibility().kind() == Parser::VisibilityKind::_PUBLIC;
      const Parser::StructMembersNode* members = &struct_node.members();
      while (members->kind() == Parser::StructMembersKind::HAS) {
        const Parser::StructMemberNode &m = members->has().member();
        if (auto* func = m.try_as<Parser::StructMember_functionNode>()) {
          exp.functions.push_back(FunctionExport(mod, func->get()));
        } else if (auto* var = m.try_as<Parser::StructMember_variableNode>()) {
          exp.vars.push_back(StructExport::Var{
            parse_type(mod, var->type()), std::string(substr(mod, var->name())), false,
            var->visibility().kind() == Parser::VisibilityKind::_PUBLIC});
        } else if (auto* readonly_var = m.try_as<Parser::StructMember_readonly_variableNode>()) {
          exp.vars.push_back(StructExport::Var{
            parse_type(mod, readonly_var->type()), std::string(substr(mod, readonly_var->name())),
            false, readonly_var->visibility().kind() == Parser::VisibilityKind::_PUBLIC});
        }
        members = &members->has().members();
      }
      mod.exports.emplace_back(Export::Kind::Struct, exp);
    } else if (nodes.nodes[i].kind == NONTERMINAL_ID_FUNCTION) {
      mod.exports.emplace_back(
          Export::Kind::Function,
          FunctionExport(mod, Parser::as<Parser::FunctionNode>(nodes.nodes[i])));
    } else {
      std::cout << "Skipping " << kind_name(nodes.nodes[i].kind) << std::endl;
    }
    size_t sz = nodes.nodes[i].subtree_size;
    if (sz > i) {
      break;
    }
    i -= sz;
  }

  // type checker

  sync.arrive_and_wait();
  // IR codegen
}

void create_builtin_decls() {
  { // str
    DeclId id = decls().declare(GLOBAL_DECL, UserTypeDecl::Kind::Struct, strings().intern("str"));
    UserTypeDecl &str = decls().get(id);
    str.fields.push_back(Field{.name = strings().intern("buffer"),
                               .type = types().make_pointer(types().make_primitive(Type::Kind::U8)),
                               .offset = 0,
                               .is_public = false});
    str.fields.push_back(Field{.name = strings().intern("length"),
                               .type = types().make_primitive(Type::Kind::U64),
                               .offset = 8,
                               .is_public = true});
    str.size = 16;
    str.align = 16;
    str.complete = true;
  } // str
  { // string
    DeclId id
        = decls().declare(GLOBAL_DECL, UserTypeDecl::Kind::Struct, strings().intern("string"));
    UserTypeDecl &str = decls().get(id);
    str.fields.push_back(Field{.name = strings().intern("buffer"),
                               .type = types().make_pointer(types().make_primitive(Type::Kind::U8)),
                               .offset = 0,
                               .is_public = false});
    str.fields.push_back(Field{.name = strings().intern("length"),
                               .type = types().make_primitive(Type::Kind::U64),
                               .offset = 16,
                               .is_public = true});
    str.size = 16;
    str.align = 16;
    str.complete = true;
  } // string
}

void Compiler::start() {
  constexpr int num_threads = 1;

  std::latch sync(num_threads);
  std::vector<std::jthread> pool;

  create_builtin_decls();

  for (int i = 0; i < num_threads; ++i) {
    size_t from = 0, to = 1;

    pool.emplace_back([&sync, from, to] {
      for (size_t i = from; i < to; ++i) {
        current_file = i;
        process(sync);
      }
    });
  }
}
