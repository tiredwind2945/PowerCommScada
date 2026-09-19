# SCADA 后端模块（需求文档 §18）。
# 约定：模块之间只能通过各自的公开接口调用；transport 与 app 之外的业务模块
# 在对应增量落地时再登记，不提前建立空壳目标。
add_subdirectory(transport)
add_subdirectory(app)
