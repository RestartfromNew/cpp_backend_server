#pragma once
#include "databases/DatabasePool.h"
#include <array>
#include <boost/uuid/uuid.hpp>

class ApnsRepository {
public:
    explicit ApnsRepository(DatabasePool& pool);
    // 仅接收 SHA-256 原始摘要，不接收安装 secret 原文。
    void createInstallation(const boost::uuids::uuid& installation_id,
        const std::array<unsigned char, 32>& secret_hash);
private:
    DatabasePool& pool_;
};
