/**
 * @file
 * @brief Carry credentials for an application installation.
 * @note 安装凭据与账号凭据生命周期不同。同一安装可能依次绑定不同账号。
 */
#pragma once
#include <boost/uuid/uuid.hpp>
#include <string>

// 安装登记成功后返回客户端的凭据。secret 原文禁止写入日志或数据库。
struct InstallationCredentials {
    boost::uuids::uuid installation_id;
    std::string installation_secret;
};
