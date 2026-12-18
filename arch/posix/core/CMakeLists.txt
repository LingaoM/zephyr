# SPDX-License-Identifier: Apache-2.0

zephyr_library()
zephyr_library_sources(
  cpuhalt.c
  fatal.c
  irq.c
  swap.c
  thread.c
)

if(CONFIG_ARCH_POSIX_USE_GUEST_STACK)
  target_sources(native_simulator INTERFACE dual_stack_host.c)
  target_compile_options(native_simulator INTERFACE
    "-I${CMAKE_CURRENT_SOURCE_DIR}/../include"
  )
  target_link_options(native_simulator INTERFACE
    "-Wl,--wrap=nce_halt_cpu"
    "-Wl,--wrap=nct_abort_thread"
    "-Wl,--wrap=nct_new_thread"
    "-Wl,--wrap=nct_swap_threads"
    "-Wl,--wrap=nct_thread_name_set"
    "-Wl,--wrap=nsi_exit"
    "-Wl,--wrap=nsi_vprint_error_and_exit"
    "-Wl,--wrap=nsi_vprint_trace"
    "-Wl,--wrap=nsi_vprint_warning"
  )
endif()

if(CONFIG_ARCH_POSIX_TRAP_ON_FATAL)
  target_sources(native_simulator INTERFACE fatal_trap.c)
endif()

zephyr_library_sources(
  posix_core_nsi.c
)
