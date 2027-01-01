/**
 * @file
 * @brief Execute parameterized SQL and control transaction boundaries.
 * @note 执行回调正常返回就提交，即使返回 false 也是如此。需要撤销已经执行的写入时必须让异常传出回调。
 */
//
// Created by yangb on 2026/9/2.
//

#ifndef CPP_BACKEND_SERVER_DATABASECONNECTION_H
#define CPP_BACKEND_SERVER_DATABASECONNECTION_H
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <libpq-fe.h>
#include "databases/DatabaseResult.h"
#include <functional>
#include <type_traits>
#include <utility>
#include <chrono>
/**
 * @brief Manages a PostgreSQL database connection.
 *
 * @note DatabaseConnection owns the underlying PGconn resource and releases it
 * automatically when the object is destroyed.
 *
 * The connection is non-copyable or movable.
 */

/** @brief 独占一个 PGconn，可移动不可复制；同一租约内串行使用，事务失败回滚并保留原始异常。 */
class DatabaseConnection {
public:
    /**
 * @brief Establishes a PostgreSQL connection.
 *
 * @param connectionString PostgreSQL connection string used to connect
 *        to the database.
 * Example:host=127.0.0.1 port=5432 dbname=psql_username user=cpp_backend_app password=password
 */


    //不允许copy
    explicit DatabaseConnection(const std::string& connectionString);
    DatabaseConnection(const DatabaseConnection&) = delete;
    DatabaseConnection& operator=(const DatabaseConnection&) = delete;

    //可以转移所有权
    DatabaseConnection(DatabaseConnection&& connection) noexcept=default;
    DatabaseConnection& operator=(DatabaseConnection&& other) noexcept=default;

    [[nodiscard]] bool isAlive() const noexcept;
    bool reset();
    void close();
    std::string getErrorMsg();
    std::chrono::steady_clock::time_point getLastActiveTime();
    void setLastActiveTime();


    [[nodiscard]]
    /**
 * @brief Executes a parameterized SQL statement.
 *
 * @param sql SQL statement to execute.
 * @param parameters Parameters bound to the SQL statement.
 *
 * @return DatabaseResult containing the result returned by PostgreSQL.
 *
 * @throws std::runtime_error If the query execution fails.
 */
    DatabaseResult execute(std::string_view sql,std::span<const std::string> parameters = {});
    /**
     * @brief Execute a callback within one transaction on this connection.
     * @param operation Callback that performs all queries through this connection.
     * @return The callback result after commit, or void for a void callback.
     * @throws DatabaseError If a transaction command fails.
     * @note 回调抛异常时尝试回滚并保留原始异常。返回 false 或空结果仍然会提交。
     */
    template <typename Function> auto withTransaction(Function&& operation)-> std::invoke_result_t<Function&&>
    {
        using Result = std::invoke_result_t<Function&&>;
        // 不允许返回引用，避免结果依赖回调内部的局部对象。
        static_assert(!std::is_reference_v<Result>,"Transaction callback must return a value or void");
        // 减少提交成功后，移动返回值却抛异常的风险。
        static_assert(std::is_void_v<Result> ||std::is_nothrow_move_constructible_v<Result>,"Transaction result must be nothrow movable");
        //从这里开始执行
        beginTransaction();
        try {
            if constexpr (std::is_void_v<Result>) {
                //调用传入的函数
                std::invoke(std::forward<Function>(operation));
                commitTransaction();
                //提交
            } else {
                Result result =std::invoke(std::forward<Function>(operation));
                commitTransaction();
                return result;
            }
        }
        catch (...) {
            rollbackTransactionNoThrow();
            // 原始错误继续交给业务层处理。
            throw;
        }
    }

private:
    struct Deleter {
        void operator()(PGconn* connection) const noexcept;
    };
    std::unique_ptr<PGconn, Deleter> connection_;

    void beginTransaction();
    void commitTransaction();
    void rollbackTransactionNoThrow() noexcept;
    void requireConnection(std::string_view operation);

    std::string error_msg;
    std::chrono::steady_clock::time_point last_active_time_{}; //最后活动时间



};



#endif //CPP_BACKEND_SERVER_DATABASECONNECTION_H
