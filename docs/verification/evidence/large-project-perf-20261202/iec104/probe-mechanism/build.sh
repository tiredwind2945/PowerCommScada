#!/usr/bin/env bash
set -eu
base=$(cd -- "$(dirname -- "$0")" && pwd)
root=$(git -C "$base" rev-parse --show-toplevel)
build=${1:-/tmp/powercomm-perf-delivery-0kRV6T/build}
framework=$(sed -n 's/^POWERCOMMFRAMEWORK_SOURCE_DIR:PATH=//p' "$build/CMakeCache.txt")
qtcmake=$(sed -n 's/^Qt6_DIR:PATH=//p' "$build/CMakeCache.txt")
qt=$(cd -- "$qtcmake/../../.." && pwd)
cxx=$(sed -n 's/^CMAKE_CXX_COMPILER:FILEPATH=//p' "$build/CMakeCache.txt")
core="$build/framework/core"
"$cxx" -O3 -DNDEBUG -fPIC -std=c++17 -pthread -DQT_CORE_LIB -DQT_NETWORK_LIB -DQT_NO_DEBUG \
  -I"$root/tests/support" -I"$framework/core/include" -I"$qt/include" -I"$qt/include/QtCore" -I"$qt/include/QtNetwork" \
  "$base/fixture.cpp" "$core/libpowercomm_iec104.a" "$core/libpowercomm_iec104_transport.a" \
  -Wl,--start-group "$core/3rdparty/lib60870/src/liblib60870.a" "$core/3rdparty/libiec61850/hal/libhal.a" "$core/3rdparty/libiec61850/src/libiec61850.a" -Wl,--end-group "$core/libpowercomm_common.a" \
  -L"$qt/lib" -Wl,-rpath,"$qt/lib" -lQt6Network -lQt6Core -o "$base/fixture"
