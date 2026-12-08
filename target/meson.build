# SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
# SPDX-License-Identifier: MIT
# This file is licensed under the terms of the LICENSE.md file.

project('hxtest_target', ['c', 'cpp'])

libhatchet = subproject('libhatchet')
hxwarning_args = libhatchet.get_variable('hxwarning_args')
test_target_source = 'test_target.cpp'

if libhatchet.get_variable('hxbuild_module')
	# -DHX_USE_MACROS_WITH_MODULE=1 allows accessing macros from certain headers.
	test_target_source = custom_target('hxtest_target_obj',
		input : 'test_target.cpp',
		output : 'test_target.cpp.o',
		depends : libhatchet.get_variable('libhatchet_module'),
		command : meson.get_compiler('cpp').cmd_array() + get_option('cpp_args') + hxwarning_args
			+ libhatchet.get_variable('hxm32_arg') + libhatchet.get_variable('hxmodule_consumer_args')
			+ [ '-DHX_USE_MACROS_WITH_MODULE=1', '-c', '@INPUT@', '-o', '@OUTPUT@', ],
	)
endif

executable('hxtest_target', test_target_source,
	dependencies : libhatchet.get_variable('libhatchet_dep'),
	cpp_args : hxwarning_args,
	link_language : 'cpp',
)
