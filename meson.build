project(
  'hura',
  'c',
  'cpp',
  version: '0.1',
  meson_version: '>= 1.1',
  default_options: [
    'c_std=c11',
    'cpp_std=c++23',
    'warning_level=2',
  ],
)

inc = include_directories('include')
gen_inc = include_directories('.')

# ---------------------------------------------------------------------------
# LLVM
# ---------------------------------------------------------------------------
llvm_dep = dependency(
  'llvm',
  version: '>= 17',
  modules: ['core', 'support', 'irreader', 'passes', 'target', 'mc', 'native'],
  static: false,
)

llvm_inc_link = llvm_dep.partial_dependency(
  includes: true,
  link_args: true,
  links: true,
  compile_args: false,
)

llvm_args = [
  '-D__STDC_CONSTANT_MACROS',
  '-D__STDC_FORMAT_MACROS',
  '-D__STDC_LIMIT_MACROS',
]

vulkan_dep = dependency('vulkan', required: get_option('vulkan'))

lexer_builder = executable(
  'lexer_builder',
  'tools/lexer_builder.cpp',
  include_directories: inc,
  dependencies: llvm_inc_link,
  cpp_args: llvm_args,
  native: true,
)

parser_builder = executable(
  'parser_builder',
  'tools/parser_builder.cpp',
  include_directories: inc,
  dependencies: llvm_inc_link,
  cpp_args: llvm_args,
  native: true,
)

# Outputs: [0] = .ll (LLVM IR), [1] = .h
lexer_gen = custom_target(
  'lexer_gen',
  input: 'specs/lexer.def',
  output: ['lexer.ll', 'lexer.h'],
  command: [lexer_builder, '@INPUT@', '@OUTPUT1@', '@OUTPUT0@'],
)

parser_gen = custom_target(
  'parser_gen',
  input: ['specs/lexer.def', 'specs/parser.def'],
  output: ['parser.ll', 'parser.h'],
  command: [
    parser_builder,
    '@INPUT0@',
    '@INPUT1@',
    '@OUTPUT1@',
    '@OUTPUT0@',
  ],
  depend_files: files('include/error.hpp'),
)

clang = find_program('clang')
obj_ext = host_machine.system() == 'windows' ? 'obj' : 'o'

lexer_obj = custom_target(
  'lexer_obj',
  input: lexer_gen[0],
  output: 'lexer.' + obj_ext,
  command: [clang, '-c', '-O2', '@INPUT@', '-o', '@OUTPUT@'],
)

parser_obj = custom_target(
  'parser_obj',
  input: parser_gen[0],
  output: 'parser.' + obj_ext,
  command: [clang, '-c', '-O2', '@INPUT@', '-o', '@OUTPUT@'],
)

proj_dep = declare_dependency(
  include_directories: [inc, gen_inc],
  sources: [lexer_gen[1], parser_gen[1]],
)

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
app_sources = files(
  'src/compiler.cpp',
  'src/error.cpp',
  'src/main.cpp',
  'src/type.cpp',
  'src/parse_data.cpp',
  'src/export.cpp',
)

app_deps = [proj_dep, llvm_inc_link, dependency('mio')]
app_args = llvm_args

if host_machine.system() == 'windows'
  app_deps += dependency('nowide')
endif

if vulkan_dep.found()
  app_deps += vulkan_dep
  app_args += '-DUSE_VULKAN=1'
endif

executable(
  'app',
  app_sources,
  lexer_obj,
  parser_obj,
  dependencies: app_deps,
  cpp_args: app_args,
)
