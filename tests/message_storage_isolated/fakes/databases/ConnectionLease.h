/** @file
 * @brief Expose the fixture connection through the production lease interface.
 * @note 只模拟取连接的调用方式，不覆盖真实连接池的等待和回收。
 */
#pragma once
#include "DatabasePool.h"
class ConnectionLease {DatabasePool& pool_;public:explicit ConnectionLease(DatabasePool& p):pool_(p){}FakeConnection& connection(){return pool_.connection;}};
