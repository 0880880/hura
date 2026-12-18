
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
# LLVM 23
# ---------------------------------------------------------------------------
llvm_config = find_program('llvm-config-23')

llvm_version = run_command(
  llvm_config, '--version',
  check: true,
).stdout().strip()

if not llvm_version.version_compare('>= 23')
  error('LLVM >= 23 is required, found ' + llvm_version)
endif

llvm_cflags = run_command(
  llvm_config, '--cxxflags',
  check: true,
).stdout().strip().split()

filtered_llvm_cflags = []

foreach arg : llvm_cflags
  if not arg.startswith('-std=') and arg != '-fno-exceptions'
    filtered_llvm_cflags += arg
  endif
endforeach

llvm_cflags = filtered_llvm_cflags

llvm_ldflags = run_command(
  llvm_config, '--ldflags',
  check: true,
).stdout().strip().split()

llvm_libs = run_command(
  llvm_config,
  '--link-shared',
  '--libs',
  'core',
  'support',
  'irreader',
  'passes',
  'target',
  'mc',
  'native',
  check: true,
).stdout().strip().split()

llvm_system_libs = run_command(
  llvm_config, '--system-libs',
  check: true,
).stdout().strip().split()

llvm_dep = declare_dependency(
  compile_args: llvm_cflags,
  link_args: llvm_ldflags + llvm_libs + llvm_system_libs,
)

llvm_args = [
  '-D__STDC_CONSTANT_MACROS',
  '-D__STDC_FORMAT_MACROS',
  '-D__STDC_LIMIT_MACROS',
]

# ---------------------------------------------------------------------------
# Other dependencies
# ---------------------------------------------------------------------------
vulkan_dep = dependency('vulkan', required: get_option('vulkan'))
mio_dep = dependency('mio')

lexer_builder = executable(
  'lexer_builder',
  'tools/lexer_builder.cpp',
  include_directories: inc,
  dependencies: llvm_dep,
  cpp_args: llvm_args,
  native: true,
)

parser_builder = executable(
  'parser_builder',
  'tools/parser_builder.cpp',
  include_directories: inc,
  dependencies: llvm_dep,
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

clang = find_program('clang-23', 'clang')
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

app_deps = [proj_dep, llvm_dep, mio_dep]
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
