/**
 * @file
 * @brief Own PostgreSQL result storage and expose cell views.
 * @note value 借用查询结果的内存。跨作用域保存字段时复制为字符串，空值先用 isNull 判断。
 */
//
// Created by yangb on 2026/9/4.
//

#ifndef CPP_BACKEND_SERVER_DATABASERESULTS_H
#define CPP_BACKEND_SERVER_DATABASERESULTS_H


#include <cstddef>
#include <memory>
#include <string_view>
#include <libpq-fe.h>
/**
 * @brief Manage a Database execution result
 *
 * @note DatabaseResult owns the underlying PGconn resource and releases it.
 * automatically when the object is destroyed.
 *
 * The connection is non-copyable or movable.
 */

/** @brief 独占 PGresult（不是 PGconn）；可移动不可复制。value 返回借用视图，不得超过本对象生命周期。 */
class DatabaseResult {
public:
    explicit DatabaseResult(PGresult* result);
    // 查询结果独占底层内存，禁止复制，允许移动。

    DatabaseResult(const DatabaseResult&) = delete;
    DatabaseResult& operator=(const DatabaseResult&) = delete;

    DatabaseResult(DatabaseResult&&) noexcept = default;
    DatabaseResult& operator=(DatabaseResult&&) noexcept = default;

    /**
     *
     * @return The number of result rows.
     */
    [[nodiscard]]
    std::size_t rowCount() const noexcept;

    [[nodiscard]]
    std::size_t columnCount() const noexcept;

    [[nodiscard]]
    bool isNull(
        std::size_t row,
        std::size_t column
    ) const;

    [[nodiscard]]

    /**
     * @brief Borrow a cell view valid only while the result storage is alive.
     */
    std::string_view value(
        std::size_t row,
        std::size_t column
    ) const;

private:
    struct Deleter {
        void operator()(PGresult* result) const noexcept;
    };

    std::unique_ptr<PGresult, Deleter> result_;
};


#endif //CPP_BACKEND_SERVER_DATABASERESULTS_H
