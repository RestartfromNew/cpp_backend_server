/**
 * @file
 * @brief Describe file storage metadata used by the transfer layer.
 * @note 业务侧使用附件 ID，磁盘侧使用存储键。客户端下载前还需要通过权限检查。
 */
#pragma once

#include <cstdint>
#include <string>

struct FileStorageInfo {
    std::string storage_key;
    std::uint64_t size_bytes = 0;
};