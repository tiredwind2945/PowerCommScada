#!/usr/bin/env bash
set -eu
cd /home/epacs/Code/powercommscada
src=docs/verification/evidence/capacity200k-scope-20261116/formal-mixed-receiver-smoke
qt=/home/epacs/Qt/6.10.0/gcc_64
work=$(mktemp -d /tmp/formal-mixed-receiver-XXXXXX)
compile() {
  c++ -std=c++17 -fPIC "$src/$1.cpp" -Itests/support -I/home/epacs/Code/powercommframework/core/include \
    -I"$qt/include" -I"$qt/include/QtCore" -I"$qt/include/QtNetwork" \
    .build/linux/framework/core/libpowercomm_iec104.a -L"$qt/lib" -lQt6Network \
    .build/linux/framework/core/libpowercomm_iec104_transport.a .build/linux/framework/core/libpowercomm_common.a \
    -lQt6Core .build/linux/framework/core/3rdparty/lib60870/src/liblib60870.a \
    .build/linux/framework/core/3rdparty/libiec61850/src/libiec61850.a -lm \
    .build/linux/framework/core/3rdparty/libiec61850/hal/libhal.a -lpthread -lrt \
    -Wl,-rpath,"$qt/lib" -o "$work/$1"
}
compile receiver-smoke
compile receiver-negative
QT_LOGGING_RULES='powercomm.comm*=false' "$work/receiver-smoke"
set +e
QT_LOGGING_RULES='powercomm.comm*=false' "$work/receiver-negative"
status=$?
set -e
printf 'Negative test exit status: %s (expected 4)\n' "$status"
[ "$status" -eq 4 ]
