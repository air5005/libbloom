project(
  'cbloom',
  'c',
  version: '0.1.0',
  license: 'MIT',
  default_options: [
    'c_std=c11',
    'warning_level=3',
    'buildtype=release',
    'default_library=both',
  ],
  meson_version: '>=0.56.0',
)

cc = meson.get_compiler('c')
threads_dep = dependency('threads')
m_dep = cc.find_library('m', required: true)

public_inc = include_directories('include')
private_inc = include_directories('src')

cbloom_sources = files(
  'src/cbloom.c',
  'src/cbloom_scalar.c',
  'src/cbloom_x86.c',
  'src/cbloom_arm.c',
)

library_c_args = ['-DCBLOOM_BUILDING_LIBRARY']
test_library_c_args = [
  '-DCBLOOM_BUILDING_LIBRARY',
  '-DCBLOOM_TESTING',
]
test_c_args = ['-DCBLOOM_TESTING']
production_override_options = []
if get_option('b_coverage')
  # Coverage is collected from the private, test-hook-enabled library below.
  # Do not emit a second set of gcov notes for the differently compiled
  # installed library, because coverage tools cannot safely merge the two.
  production_override_options += ['b_coverage=false']
endif

# A coverage build exercises the native AVX2 backend and uses test-only
# dispatch injection for AVX-512 decisions. Keeping AVX-512 out of x86
# coverage binaries makes the strict report reproducible regardless of the
# Docker host CPU. Normal release builds retain the real AVX-512 backend.
if get_option('b_coverage') and host_machine.cpu_family() == 'x86_64'
  library_c_args += ['-fprofile-update=atomic']
  test_library_c_args += ['-fprofile-update=atomic']
  test_c_args += ['-fprofile-update=atomic']
  library_c_args += ['-DCBLOOM_DISABLE_AVX512']
  test_library_c_args += ['-DCBLOOM_DISABLE_AVX512']
  test_c_args += ['-DCBLOOM_DISABLE_AVX512']
endif

cbloom_lib = library(
  'cbloom',
  cbloom_sources,
  include_directories: [public_inc, private_inc],
  dependencies: [m_dep],
  c_args: library_c_args,
  gnu_symbol_visibility: 'hidden',
  override_options: production_override_options,
  version: meson.project_version(),
  soversion: '0',
  install: true,
)

cbloom_dep = declare_dependency(
  link_with: cbloom_lib,
  include_directories: public_inc,
  dependencies: [m_dep],
)

install_headers('include/cbloom.h')

pkgconfig = import('pkgconfig')
pkgconfig.generate(
  cbloom_lib,
  name: 'cbloom',
  filebase: 'cbloom',
  description: 'Cache-line blocked Bloom filter with SIMD batch APIs',
  subdirs: 'cbloom',
)

if get_option('tests')
  cmocka_project = subproject(
    'cmocka',
    default_options: ['unit_testing=false'],
  )
  cmocka_dep = cmocka_project.get_variable('cmocka_dep')

  cbloom_test_lib = static_library(
    'cbloom_test',
    cbloom_sources,
    include_directories: [public_inc, private_inc],
    dependencies: [m_dep],
    c_args: test_library_c_args,
    install: false,
  )

  cbloom_tests = executable(
    'cbloom_tests',
    'tests/test_cbloom.c',
    include_directories: [public_inc, private_inc],
    link_with: cbloom_test_lib,
    dependencies: [m_dep, cmocka_dep, threads_dep],
    c_args: test_c_args,
  )

  test(
    'cbloom-unit',
    cbloom_tests,
    timeout: 120,
    protocol: 'exitcode',
  )

  if get_option('b_coverage')
    gcovr_program = find_program('gcovr', required: true)
    custom_target(
      'coverage-strict',
      output: 'cbloom-coverage.html',
      command: [
        gcovr_program,
        '--root', meson.current_source_dir(),
        '--filter', join_paths(meson.current_source_dir(), 'src/'),
        '--exclude', join_paths(meson.current_source_dir(), 'subprojects/'),
        '--gcov-executable', 'gcov',
        '--exclude-unreachable-branches',
        '--exclude-throw-branches',
        '--txt',
        '--html-details', '@OUTPUT@',
        '--fail-under-line', '100',
        '--fail-under-function', '100',
        '--fail-under-branch', '100',
        join_paths(meson.current_build_dir(), 'libcbloom_test.a.p'),
      ],
      depends: cbloom_tests,
      build_by_default: false,
    )
  endif
endif

if get_option('examples')
  executable(
    'cbloom_batch_example',
    'examples/batch_example.c',
    include_directories: public_inc,
    dependencies: cbloom_dep,
  )
endif

if get_option('benchmarks')
  executable(
    'cbloom_bench',
    'bench/bench_cbloom.c',
    include_directories: public_inc,
    dependencies: cbloom_dep,
  )
endif
