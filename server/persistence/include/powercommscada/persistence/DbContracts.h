#pragma once

#include <QString>
#include <QStringView>

#include <memory>
#include <utility>
#include <variant>

namespace powercommscada::persistence {

enum class DatabaseEngine
{
    MySql,
    KingbaseEs,
    Dameng,
};

/// 实际探测到的运行环境，发布支持矩阵不能仅由 DatabaseEngine 推断。
struct DbRuntimeIdentity
{
    DatabaseEngine engine = DatabaseEngine::MySql;
    QString serverVersion;
    QString compatibilityMode;
    QString charset;
    QString driverName;
    QString driverVersion;
    QString qtVersion;
    QString operatingSystem;
    QString cpuArchitecture;
};

/// 由适配器对当前数据库/驱动组合实测或探测后给出，不提供按厂商名猜测的默认值。
struct DbCapabilities
{
    bool preparedStatements = false;
    bool transactions = false;
    bool consistentSnapshot = false;
    bool nativeBatch = false;
    bool largeObjects = false;
    bool transactionalDdl = false;
    bool atomicDdl = false;
    bool nativeUpsert = false;
    bool keysetPagination = false;
    bool partitioning = false;
    qsizetype maximumBatchItems = 0;
};

enum class DbErrorCode
{
    NotFound,
    Conflict,
    Timeout,
    Unavailable,
    PermissionDenied,
    InvalidData,
    CapacityExceeded,
    CommitResultUnknown,
    ThreadViolation,
    Internal,
};

/// userMessage 可进入业务错误；diagnosticCode 只保存脱敏后的驱动分类码。
struct DbError
{
    DbErrorCode code = DbErrorCode::Internal;
    QString userMessage;
    QString diagnosticCode;
    bool retryable = false;
};

template<typename T>
class DbResult
{
public:
    static DbResult success(T value)
    {
        return DbResult(std::in_place_index<0>, std::move(value));
    }

    static DbResult failure(DbError error)
    {
        return DbResult(std::in_place_index<1>, std::move(error));
    }

    bool hasValue() const { return m_value.index() == 0; }
    explicit operator bool() const { return hasValue(); }

    const T &value() const { return std::get<0>(m_value); }
    T takeValue() { return std::get<0>(std::move(m_value)); }
    const DbError &error() const { return std::get<1>(m_value); }

private:
    template<std::size_t Index, typename Value>
    DbResult(std::in_place_index_t<Index> index, Value &&value)
        : m_value(index, std::forward<Value>(value))
    {
    }

    std::variant<T, DbError> m_value;
};

template<>
class DbResult<void>
{
public:
    static DbResult success() { return DbResult(true, {}); }
    static DbResult failure(DbError error) { return DbResult(false, std::move(error)); }

    bool hasValue() const { return m_succeeded; }
    explicit operator bool() const { return hasValue(); }
    const DbError &error() const { return m_error; }

private:
    DbResult(bool succeeded, DbError error)
        : m_succeeded(succeeded)
        , m_error(std::move(error))
    {
    }

    bool m_succeeded = false;
    DbError m_error;
};

enum class CommitState
{
    Committed,
    RolledBack,
    /// 连接在提交期间中断，调用方必须按 operationId 查证，不能直接重放非幂等写入。
    Unknown,
};

class IUnitOfWork
{
public:
    virtual ~IUnitOfWork() = default;

    virtual QString operationId() const = 0;
    virtual DbResult<CommitState> commit() = 0;
    virtual DbResult<void> rollback() = 0;
};

/// 适配器负责连接和事务边界，但不向业务模块暴露 SQL、QSqlQuery 或数据库句柄。
class IDbAdapter
{
public:
    virtual ~IDbAdapter() = default;

    virtual DbRuntimeIdentity runtimeIdentity() const = 0;
    virtual DbCapabilities capabilities() const = 0;
    virtual DbResult<std::unique_ptr<IUnitOfWork>> beginUnitOfWork(
        QStringView operationId) = 0;
};

/// SQL 方言只供仓储实现使用；identifier 必须来自仓储白名单元数据。
class ISqlDialect
{
public:
    virtual ~ISqlDialect() = default;

    virtual QString id() const = 0;
    virtual QString placeholder(qsizetype oneBasedIndex) const = 0;
    virtual QString quoteWhitelistedIdentifier(QStringView identifier) const = 0;
};

}  // namespace powercommscada::persistence
