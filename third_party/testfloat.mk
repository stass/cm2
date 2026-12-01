# SPDX-License-Identifier: BSD-2-Clause
#
# The Berkeley TestFloat 3e objects cm2 builds: the test library (OBJS_LIB
# with the lists it includes) of the distribution's
# build/Linux-x86_64-GCC/Makefile, and the programs testsoftfloat and
# testfloat_gen. That makefile is never run: the top-level Makefile
# compiles these files from third_party/testfloat/source with its own flags
# and third_party/testfloat-cm2/platform.h. testfloat, testfloat_ver and
# timesoftfloat are not built; cm2 needs no test of the host's FPU.

TESTFLOAT_LIB_NAMES = \
	uint128_inline \
	uint128 \
	fail \
	functions_common \
	functionInfos \
	standardFunctionInfos \
	random \
	genCases_common \
	genCases_writeTestsTotal \
	verCases_inline \
	verCases_common \
	verCases_writeFunctionName \
	readHex \
	writeHex \
	testLoops_common \
	genCases_ui32 \
	genCases_ui64 \
	genCases_i32 \
	genCases_i64 \
	genCases_f16 \
	genCases_f32 \
	genCases_f64 \
	genCases_extF80 \
	genCases_f128 \
	writeCase_a_ui32 \
	writeCase_a_ui64 \
	writeCase_a_f16 \
	writeCase_ab_f16 \
	writeCase_abc_f16 \
	writeCase_a_f32 \
	writeCase_ab_f32 \
	writeCase_abc_f32 \
	writeCase_a_f64 \
	writeCase_ab_f64 \
	writeCase_abc_f64 \
	writeCase_a_extF80M \
	writeCase_ab_extF80M \
	writeCase_a_f128M \
	writeCase_ab_f128M \
	writeCase_abc_f128M \
	writeCase_z_bool \
	writeCase_z_ui32 \
	writeCase_z_ui64 \
	writeCase_z_f16 \
	writeCase_z_f32 \
	writeCase_z_f64 \
	writeCase_z_extF80M \
	writeCase_z_f128M \
	test_a_ui32_z_f16 \
	test_a_ui32_z_f32 \
	test_a_ui32_z_f64 \
	test_a_ui32_z_extF80 \
	test_a_ui32_z_f128 \
	test_a_ui64_z_f16 \
	test_a_ui64_z_f32 \
	test_a_ui64_z_f64 \
	test_a_ui64_z_extF80 \
	test_a_ui64_z_f128 \
	test_a_i32_z_f16 \
	test_a_i32_z_f32 \
	test_a_i32_z_f64 \
	test_a_i32_z_extF80 \
	test_a_i32_z_f128 \
	test_a_i64_z_f16 \
	test_a_i64_z_f32 \
	test_a_i64_z_f64 \
	test_a_i64_z_extF80 \
	test_a_i64_z_f128 \
	test_a_f16_z_ui32_rx \
	test_a_f16_z_ui64_rx \
	test_a_f16_z_i32_rx \
	test_a_f16_z_i64_rx \
	test_a_f16_z_ui32_x \
	test_a_f16_z_ui64_x \
	test_a_f16_z_i32_x \
	test_a_f16_z_i64_x \
	test_a_f16_z_f32 \
	test_a_f16_z_f64 \
	test_a_f16_z_extF80 \
	test_a_f16_z_f128 \
	test_az_f16 \
	test_az_f16_rx \
	test_abz_f16 \
	test_abcz_f16 \
	test_ab_f16_z_bool \
	test_a_f32_z_ui32_rx \
	test_a_f32_z_ui64_rx \
	test_a_f32_z_i32_rx \
	test_a_f32_z_i64_rx \
	test_a_f32_z_ui32_x \
	test_a_f32_z_ui64_x \
	test_a_f32_z_i32_x \
	test_a_f32_z_i64_x \
	test_a_f32_z_f16 \
	test_a_f32_z_f64 \
	test_a_f32_z_extF80 \
	test_a_f32_z_f128 \
	test_az_f32 \
	test_az_f32_rx \
	test_abz_f32 \
	test_abcz_f32 \
	test_ab_f32_z_bool \
	test_a_f64_z_ui32_rx \
	test_a_f64_z_ui64_rx \
	test_a_f64_z_i32_rx \
	test_a_f64_z_i64_rx \
	test_a_f64_z_ui32_x \
	test_a_f64_z_ui64_x \
	test_a_f64_z_i32_x \
	test_a_f64_z_i64_x \
	test_a_f64_z_f16 \
	test_a_f64_z_f32 \
	test_a_f64_z_extF80 \
	test_a_f64_z_f128 \
	test_az_f64 \
	test_az_f64_rx \
	test_abz_f64 \
	test_abcz_f64 \
	test_ab_f64_z_bool \
	test_a_extF80_z_ui32_rx \
	test_a_extF80_z_ui64_rx \
	test_a_extF80_z_i32_rx \
	test_a_extF80_z_i64_rx \
	test_a_extF80_z_ui32_x \
	test_a_extF80_z_ui64_x \
	test_a_extF80_z_i32_x \
	test_a_extF80_z_i64_x \
	test_a_extF80_z_f16 \
	test_a_extF80_z_f32 \
	test_a_extF80_z_f64 \
	test_a_extF80_z_f128 \
	test_az_extF80 \
	test_az_extF80_rx \
	test_abz_extF80 \
	test_ab_extF80_z_bool \
	test_a_f128_z_ui32_rx \
	test_a_f128_z_ui64_rx \
	test_a_f128_z_i32_rx \
	test_a_f128_z_i64_rx \
	test_a_f128_z_ui32_x \
	test_a_f128_z_ui64_x \
	test_a_f128_z_i32_x \
	test_a_f128_z_i64_x \
	test_a_f128_z_f16 \
	test_a_f128_z_f32 \
	test_a_f128_z_f64 \
	test_a_f128_z_extF80 \
	test_az_f128 \
	test_az_f128_rx \
	test_abz_f128 \
	test_abcz_f128 \
	test_ab_f128_z_bool

# Programs: each is its main object plus one helper object.
TESTSOFTFLOAT_NAMES = slowfloat testsoftfloat
TESTFLOAT_GEN_NAMES = genLoops testfloat_gen
