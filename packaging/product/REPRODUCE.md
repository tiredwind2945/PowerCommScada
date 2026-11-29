# 已部署程序归档与源码重建

2026-11-29 的 18080 程序包为 `0.1.0-b22b08410bd8-20261129T082127Z-domain-route-composition`，包含 Forward 和 SCADA 两个组件。本记录对应这个包号及其上一版。

| 项目 | 固定值 |
| --- | --- |
| 当前 PowerCommSCADA 源码及打包工具 | `7cdbba8e839164a1423a43a397afabe25904f449` |
| 上一版 Web 与原服务源码 | `c2ec3ab4a86f6b280234af74f6720b50abf98eb4` |
| PowerCommFramework 源码 | `49faf5da31f6c9be116d537f791d1eb7bd5753c0` |
| 构建环境 | Ubuntu 24.04.5 x86_64，glibc 2.39，GCC 13.3.0，Qt 6.10.0 |
| 构建工具 | CMake 3.28.3，Ninja 1.11.1，Node 22.23.3，npm 11.12.0，Python 3.12.3 |
| 构建配置 | Release，`QT6_LIBIEC61850` |
| 安装清单 SHA-256 | `258f3ef8e76b2b6514011e450da89ff07c114ecfe26d35842bf7875d7234ba53` |
| 归档 SHA-256 | `8f8b8b0d5be4a676bac1b36e215db4795a8889777c1ce4632a73eb47b5589e36` |
| Web 资源清单 SHA-256 | `3965a3a2d00d6547d8976e1cff2f85d44ce4eb4cd7fd690716a5bb6ddd11851f` |

## 归档当前程序

从安装记录选定具体包号对应的 `releases/<packageId>` 并设为 `RELEASE_DIR`，将 `ARTIFACT_DIR` 设为现有输出目录。归档命令校验原清单，仅打包程序文件及原清单。归档固定文件顺序、时间和属主元数据，在同一工具环境中重复导出可得到相同的 tar.gz。

```bash
python3 packaging/product/archive_installed_release.py \
  --release-dir "$RELEASE_DIR" \
  --output "$ARTIFACT_DIR/live-program.tar.gz"
python3 packaging/product/deploy.py verify --package "$ARTIFACT_DIR/live-program.tar.gz"
sha256sum "$ARTIFACT_DIR/live-program.tar.gz"
```

归档范围为程序、运行库和随包资源。工程数据、数据库、账号、配置及凭据由原安装记录指向各自存储。程序恢复使用既有 `deploy.py update`。 [原地更新说明](ONE-CLICK.md#运行维护)

上一版 `0.1.0-b22b08410bd8-20261129T081759Z-shared-single-node-publication` 的归档 SHA-256 为 `dae732c67cc63ca1435c133d74e2eb84ed014e4aff1c7460a58f3e12217ac234`。两版使用同一份 Web 资源。

## 从固定源码重建

在仓库根目录运行。设置 `FRAMEWORK_REPO` 为 Framework 仓库位置，`QT_ROOT` 为 Qt 安装根目录，`REBUILD_DIR` 为全新的绝对路径。将 `POWERCOMM_PDF_WHEELHOUSE` 指向上节归档解包后的 `share/powercomm/pdf/wheels`，以使用原包的 PDF 依赖。

```bash
git worktree add --detach "$REBUILD_DIR/product" 7cdbba8e839164a1423a43a397afabe25904f449
git -C "$FRAMEWORK_REPO" worktree add --detach "$REBUILD_DIR/framework" 49faf5da31f6c9be116d537f791d1eb7bd5753c0
export SOURCE_DATE_EPOCH=1795941004
cmake -S "$REBUILD_DIR/product" -B "$REBUILD_DIR/native" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DQt6_ROOT="$QT_ROOT" \
  -DPOWERCOMMFRAMEWORK_SOURCE_DIR="$REBUILD_DIR/framework" \
  -DPOWERCOMM_BUILD_PROFILE=QT6_LIBIEC61850 -DPOWERCOMMSCADA_BUILD_TESTS=OFF
python3 "$REBUILD_DIR/product/packaging/product/build_linux_package.py" \
  --build-dir "$REBUILD_DIR/native" --output-dir "$REBUILD_DIR/artifacts" \
  --development-evidence --parallel 8
sha256sum "$REBUILD_DIR/native/web/scada/web-build.json"
```

`SOURCE_DATE_EPOCH` 固定包号内时间、清单时间和压缩归档元数据。使用同一套编译产物和依赖打包两次，得到以下相同的 SHA-256。

| 重建产物 | SHA-256 |
| --- | --- |
| `powercommscada-0.1.0-7cdbba8e8391-20261129T083004Z-x86_64.tar.gz` | `d45a5ec05452214afa95ebce342c03ec28c00442eda20ca1cd705d08db770fb8` |
| `powercommscada-installer-0.1.0-7cdbba8e8391-20261129T083004Z-x86_64.pyz` | `e34e313ef7346674708612e600aba860a697c0d8e1398ce08093bdb07332d21b` |

重建的 Web 资源清单与现网一致。重建包内的 SCADA 和 Forward 可执行文件摘要与已安装程序有差异。要按原包号逐字节恢复本次现网程序，使用上节校验过的归档。

## 正式入口回归

从包含回归脚本的检出运行以下命令。浏览器夹具使用回环 HTTP 和模拟回执。覆盖三种业务的保存并生效、进入对应运行点表、点位详情、实时更新、断线重连及切页清理。

```bash
npm ci --prefix web
npm ci --prefix tests/e2e
npm --prefix tests/e2e run test:workspace
node --test web/tests/publication-recovery.test.mjs
```

浏览器默认使用 `/usr/bin/google-chrome`，可用 `CHROME_PATH` 指定。真实设备和 MySQL 的完整闭环使用既有隔离验收流程。 [验收入口](../../tests/e2e/README.md)
