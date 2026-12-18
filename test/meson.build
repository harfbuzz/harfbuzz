cmake = find_program('cmake', required: false)
if cmake.found()
  test('cmake-version', cmake,
    args: [
      '-DVERSION_FILE=' + cmake_version_path,
      '-DHB_VERSION=' + meson.project_version(),
      '-DPOINTER_SIZE=' + cpp.sizeof('void *').to_string(),
      '-P', files('cmake-version.cmake'),
    ],
    suite: 'cmake',
  )

  # Exercise package discovery without installing or running a target compiler.
  cmake_test_config = configuration_data()
  cmake_test_config.merge_from(cmake_config)
  cmake_test_config.set('PACKAGE_INCLUDE_INSTALL_DIR', '${CMAKE_CURRENT_LIST_DIR}')
  configure_file(input: '../src/harfbuzz-config.cmake.in',
    output: 'harfbuzz-config.cmake', configuration: cmake_test_config)
  configure_file(input: '../src/harfbuzz-config-helpers.cmake',
    output: 'harfbuzz-config-helpers.cmake', copy: true)
  expected = []
  foreach feature : features
    if is_variable('libharfbuzz_' + feature.to_lower())
      expected += [feature.to_lower()]
    endif
  endforeach
  test('cmake-targets', cmake,
    args: [
      '-S', meson.current_source_dir() / 'cmake',
      '-B', meson.current_build_dir() / 'cmake',
      '-Dharfbuzz_DIR=' + meson.current_build_dir(),
      '-DEXPECTED=' + ';'.join(expected),
    ],
    suite: 'cmake',
  )
endif

subdir('api')
subdir('fuzzing')
subdir('threads')
if not get_option('utilities').disabled()
subdir('subset')
subdir('shape')
subdir('vector')
endif
