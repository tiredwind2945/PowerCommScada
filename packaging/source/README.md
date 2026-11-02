# 源码候选

```sh
python3 packaging/source/export_source_candidate.py --output .build/delivery-artifacts/source-candidate.tar.gz
python3 packaging/source/freeze_release_candidate.py --output .build/release-candidate/source
```

复用 `packaging/common/build_support.py` 核验来源。导出保留两个源码仓的 HEAD、非忽略工作树、摘要；冻结只在隔离目录建立候选提交，不修改/提交/推送原仓。候选始终不是正式发布批准。依赖锁使用 `packaging/dependencies/dependencies.lock.json`；冻结仍保留原锁变更证据和兼容核验。
