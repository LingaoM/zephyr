# Copyright (c) 2023 Nordic Semiconductor ASA
# SPDX-License-Identifier: Apache-2.0

set(zephyr_build_path ${APPLICATION_BINARY_DIR}/zephyr)

target_link_options(native_simulator INTERFACE
  "-T ${ZEPHYR_BASE}/boards/native/common/natsim_linker_script.ld")

if(SYSROOT_DIR)
  message(NOTICE "Appending --sysroot=${SYSROOT_DIR} to native_simulator")
  target_compile_options(native_simulator INTERFACE "--sysroot=${SYSROOT_DIR}")
  target_link_options(native_simulator INTERFACE "--sysroot=${SYSROOT_DIR}")
endif()

if(CONFIG_NATIVE_SIMULATOR_STATIC_LINKING)
  target_link_options(native_simulator INTERFACE "-static")
endif()

list(JOIN CMAKE_C_COMPILER_LAUNCHER " " launcher)

if("${LINKER}" STREQUAL "lld")
  target_link_options(native_simulator INTERFACE "-fuse-ld=lld")
endif()

foreach(component NCE NCT)
  if(CONFIG_NATIVE_SIMULATOR_${component}_CUSTOM)
    set(nsi_${component} custom)
  elseif(CONFIG_NATIVE_SIMULATOR_${component}_COROUTINES)
    set(nsi_${component} coroutines)
  else()
    set(nsi_${component} pthreads)
  endif()
endforeach()

if(CONFIG_NATIVE_SIMULATOR_CORO_SIGLONGJMP)
  target_compile_options(native_simulator INTERFACE -DNSI_CORO_SIGLONGJMP)
  if(CONFIG_FPU_SHARING)
    target_compile_options(native_simulator INTERFACE -DNSI_CORO_FP_ENV)
  endif()
endif()

set(nsi_config_content
  ${nsi_config_content}
  "NSI_NCE:=${nsi_NCE}"
  "NSI_NCT:=${nsi_NCT}"
  "NSI_AR:=${CMAKE_AR}"
  "NSI_BUILD_OPTIONS:=$<JOIN:$<TARGET_PROPERTY:native_simulator,INTERFACE_COMPILE_OPTIONS>,\ >"
  "NSI_BUILD_PATH:=${zephyr_build_path}/NSI"
  "NSI_CC:=$<$<BOOL:${launcher}>:${launcher} >${CMAKE_C_COMPILER}"
  "NSI_OBJCOPY:=${CMAKE_OBJCOPY}"
  "NSI_EMBEDDED_CPU_SW:=${zephyr_build_path}/${KERNEL_ELF_NAME} ${CONFIG_NATIVE_SIMULATOR_EXTRA_IMAGE_PATHS}"
  "NSI_EXE:=${zephyr_build_path}/${KERNEL_EXE_NAME}"
  "NSI_EXTRA_SRCS:=$<JOIN:$<TARGET_PROPERTY:native_simulator,INTERFACE_SOURCES>,\ >"
  "NSI_LINK_OPTIONS:=$<JOIN:$<TARGET_PROPERTY:native_simulator,INTERFACE_LINK_OPTIONS>,\ >"
  "NSI_EXTRA_LIBS:=$<JOIN:$<TARGET_PROPERTY:native_simulator,RUNNER_LINK_LIBRARIES>,\ >"
  "NSI_PATH:=${NSI_DIR}/"
  "NSI_N_CPUS:=${CONFIG_NATIVE_SIMULATOR_NUMBER_MCUS}"
  "NSI_LOCALIZE_OPTIONS:=--localize-symbol=CONFIG_* $<JOIN:$<TARGET_PROPERTY:native_simulator,LOCALIZE_EXTRA_OPTIONS>,\ >"
)

if(CONFIG_ARCH_POSIX_USE_GUEST_STACK)
  list(APPEND nsi_config_content "NSI_GUEST_STACK:=1")
endif()

if(CONFIG_NATIVE_SIM_ASYNC_IRQ)
  if(NOT EXISTS "${NSI_DIR}/common/src/nsi_async_irq.c")
    message(FATAL_ERROR "Select a native simulator with asynchronous IRQ support via NSI_DIR")
  endif()
  list(APPEND nsi_config_content "NSI_ASYNC_IRQ:=1")
endif()

string(REPLACE ";" "\n" nsi_config_content "${nsi_config_content}")

file(GENERATE OUTPUT "${zephyr_build_path}/NSI/nsi_config"
  CONTENT "${nsi_config_content}"
)
