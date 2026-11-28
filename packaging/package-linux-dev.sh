#!/usr/bin/env bash
set -euo pipefail

root_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
cd "$root_dir"

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    cat <<'EOF'
用法：packaging/package-linux-dev.sh

配置并构建 Linux Release 开发包，不运行测试、不安装或启动服务。
输出为 .build/delivery-artifacts/powercommscada-linux-dev.tar.gz 和单文件安装器
.build/delivery-artifacts/powercommscada-linux-dev.pyz，不保留单独的校验文件。
环境变量：
  QT_ROOT                         Qt 6.10 安装目录；未设置时尝试复用 .build/linux 的 Qt 配置
  POWERCOMMSCADA_QT_SQL_PLUGIN_PATH  Qt SQL 插件目录，按需指定
  POWERCOMM_PACKAGE_JOBS          并行构建数，默认 2
  POWERCOMM_PDF_WHEELHOUSE        可选的 PDF 离线 wheel 目录；缺省在构建阶段下载锁定依赖
EOF
    exit 0
fi
if (( $# != 0 )); then
    printf '不支持的参数：%s\n请使用 --help 查看用法。\n' "$*" >&2
    exit 2
fi
if [[ $(uname -s) != Linux ]]; then
    printf '此脚本只能在 Linux 上运行。\n' >&2
    exit 1
fi

jobs=${POWERCOMM_PACKAGE_JOBS:-2}
if [[ ! $jobs =~ ^[1-9][0-9]*$ ]]; then
    printf 'POWERCOMM_PACKAGE_JOBS 必须为正整数。\n' >&2
    exit 2
fi

# A previously configured development build is a useful local Qt hint. An
# explicit QT_ROOT always takes precedence and no configuration is changed.
if [[ -z ${QT_ROOT:-} && -f .build/linux/CMakeCache.txt ]]; then
    qt_dir=$(sed -n 's/^Qt6_DIR:PATH=//p' .build/linux/CMakeCache.txt | head -n 1)
    if [[ -n $qt_dir && -f $qt_dir/Qt6Config.cmake ]]; then
        QT_ROOT=$(cd -- "$qt_dir/../../.." && pwd -P)
        export QT_ROOT
    fi
fi
if [[ -z ${QT_ROOT:-} || ! -f $QT_ROOT/lib/cmake/Qt6/Qt6Config.cmake ]]; then
    printf '请设置 QT_ROOT，指向包含 lib/cmake/Qt6/Qt6Config.cmake 的 Qt 6.10 安装目录。\n' >&2
    exit 1
fi

build_dir="$root_dir/.build/linux-package"
output_file="$root_dir/.build/delivery-artifacts/powercommscada-linux-dev.tar.gz"
printf 'Qt: %s\n构建目录: %s\n输出文件: %s\n' "$QT_ROOT" "$build_dir" "$output_file"
cmake --preset linux -B "$build_dir" -DCMAKE_BUILD_TYPE=Release -DPOWERCOMMSCADA_BUILD_TESTS=OFF
temporary_dir=$(mktemp -d "$build_dir/package-output.XXXXXXXX")
trap 'rm -rf -- "$temporary_dir"' EXIT
python3 "$root_dir/packaging/product/build_linux_package.py" \
    --build-dir "$build_dir" --output-dir "$temporary_dir" \
    --parallel "$jobs" --development-evidence
shopt -s nullglob
packages=("$temporary_dir"/*.tar.gz)
installers=("$temporary_dir"/*.pyz)
if (( ${#packages[@]} != 1 || ${#installers[@]} != 1 )); then
    printf '打包器未生成唯一的开发包及单文件安装器。\n' >&2
    exit 1
fi
mkdir -p -- "$(dirname -- "$output_file")"
mv -f -- "${packages[0]}" "$output_file"
mv -f -- "${installers[0]}" "$root_dir/.build/delivery-artifacts/powercommscada-linux-dev.pyz"
printf '开发包生成完成：%s\n未运行测试，不能作为正式发布包。\n' "$output_file"
printf '单文件安装器：%s\n' "$root_dir/.build/delivery-artifacts/powercommscada-linux-dev.pyz"
