# repositories

业务 Repository 与 UnitOfWork 的接口边界。当前仅建立目录和模块生命周期骨架；在 D4 持久化语义评审完成前，不定义 SQL 接口或实体表结构。

新增持久化实体时必须同时补 Repository、三库迁移、工程包参与器、引用重写及往返测试。
