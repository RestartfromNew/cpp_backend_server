#pragma once
#include <boost/uuid/uuid.hpp>
#include <string>

// 安装登记成功后返回客户端的凭据。secret 原文禁止写入日志或数据库。
struct InstallationCredentials {
    boost::uuids::uuid installation_id;
    std::string installation_secret;
};
