/** @file
 * @brief Expose the fixture connection through the production lease interface.
 * @note 只模拟取连接的调用方式，不覆盖真实连接池的等待和回收。
 */
#pragma once
#include "databases/DatabasePool.h"
struct ConnectionLease{DatabasePool& p;explicit ConnectionLease(DatabasePool& pool):p(pool){}DatabaseConnection& connection(){return p.connection;}};
