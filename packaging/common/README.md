# 公共交付检查

`build_support.py` 提供来源指纹、已提交输入、兼容检查调用、发布资格、CMake 缓存和 Linux 依赖收集。现行统一打包器、旧 v1 工具、依赖核验和源码候选直接引用这里，不互相加载 CLI 或替换 `sys.modules`。本模块不安装、启停、建库或迁移。

包内安装控制器仍自包含于 `share/powercomm/product`，无需源码仓中的公共构建模块。
