# 交付依赖锁

`dependencies.lock.json` 是产品与外部 Framework 的唯一交付锁；版本、修订和兼容摘要保持原值，不因路径整理升级发布资格。

```sh
python3 packaging/dependencies/verify_dependencies.py --framework-dir /absolute/path/to/powercommframework
```

验证要求已提交的产品输入、干净来源、精确 Framework 修订和 reviewed 基线；开发候选不能通过修改一个发布标记绕过这些检查。
