#!/usr/bin/env bash
# Cross-compile osal.c with arm-none-eabi-gcc for several Cortex-M cores and
# configurations, each once under the static analyzer (-Og -fanalyzer) and
# once optimized (-O2, which enables -Warray-bounds and similar flow-based
# warnings), and the Cortex-M example once per core, using the example's
# osal_port_user.h (generic CMSIS port) and a minimal device header. Also
# compile the example ring buffer (C11) once per core and check that its
# atomics need no libatomic call.
#
# Usage: tests/cross/check.sh <CMSIS Core Include dir>
#   e.g. tests/cross/check.sh CMSIS_6/CMSIS/Core/Include
set -euo pipefail

cmsis=${1:?usage: $0 <CMSIS Core Include dir>}
root=$(cd "$(dirname "$0")/../.." && pwd)
here="$root/tests/cross"
example="$root/examples/cortex-m"
cc=${CC:-arm-none-eabi-gcc}
nm=${NM:-${cc%gcc}nm}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# -Wno-cpp silences the CMSIS "#warning ... using default" notes of the
# minimal device header; #error still fails the build.
warn="-Wall -Wextra -Wformat=2 -Wshadow -Wconversion -Wno-sign-conversion -Wno-cpp -Werror"

# core header | -mcpu and float options | cycle counter (DWT) available
cores=(
  "core_cm0plus.h|-mcpu=cortex-m0plus|0"
  "core_cm3.h|-mcpu=cortex-m3|1"
  "core_cm4.h|-mcpu=cortex-m4 -mfloat-abi=hard -mfpu=fpv4-sp-d16|1"
  "core_cm7.h|-mcpu=cortex-m7 -mfloat-abi=hard -mfpu=fpv5-d16|1"
  "core_cm33.h|-mcpu=cortex-m33 -mfloat-abi=hard|1"
  "core_cm55.h|-mcpu=cortex-m55 -mfloat-abi=hard|1"
)
configs=(
  ""
  "-DOSAL_ASSERT_ENABLE=0"
  "-DOSAL_SUBSCRIBE_ENABLE=0 -DOSAL_TIMER_ENABLE=0"
  "-DOSAL_STATISTIC_ENABLE=1"
  "-DMAX_OSAL_SUB_TASK=1 -DMAX_SWI_TCB=1"
)
# optimization and analysis passes for osal.c
passes=(
  "-Og -fanalyzer"
  "-O2"
)

fail=0
count=0
for entry in "${cores[@]}"; do
  IFS='|' read -r header cpu dwt <<<"$entry"
  inc=("-DCROSS_CORE_HEADER=\"$header\"" -I"$example" -I"$here" -I"$root" -I"$cmsis")
  count=$((count + 1))
  # shellcheck disable=SC2086
  if ! "$cc" -mthumb $cpu -std=c99 $warn "${inc[@]}" \
      -DAPP_SWI_IRQn=Swi0_IRQn -DAPP_SWI_IRQHandler=Swi0_IRQHandler \
      -c "$example/main.c" -o /dev/null; then
    echo "FAIL: example $header"
    fail=1
  fi
  for cfg in "${configs[@]}"; do
    if [[ $cfg == *STATISTIC_ENABLE=1* && $dwt == 0 ]]; then
      continue
    fi
    for pass in "${passes[@]}"; do
      count=$((count + 1))
      # shellcheck disable=SC2086
      if ! "$cc" -mthumb $cpu -std=c99 $pass $warn $cfg "${inc[@]}" \
          -c "$root/osal.c" -o /dev/null; then
        echo "FAIL: $header $pass $cfg"
        fail=1
      fi
    done
  done
  count=$((count + 1))
  # shellcheck disable=SC2086
  if ! "$cc" -mthumb $cpu -std=c11 -O2 $warn -I"$root/examples/common" \
      -c "$here/cbuf_check.c" -o "$tmp/cbuf.o"; then
    echo "FAIL: cbuf $header"
    fail=1
  elif "$nm" -u "$tmp/cbuf.o" | grep -q __atomic; then
    echo "FAIL: cbuf $header calls libatomic"
    fail=1
  fi
done

echo "cross-compile: $count builds, $([[ $fail == 0 ]] && echo passed || echo FAILED)"
exit $fail
