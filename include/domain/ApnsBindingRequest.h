/**
 * @file
 * @brief Collect installation proof and channel registration input.
 * @note 请求里的 secret 只用于校验安装身份，发布缓存时使用数据库确认的绑定。
 */
#pragma once
#include "domain/ApnsBinding.h"

// 格式解析后的输入，不代表安装凭据和设备权限已验证；不得打印 secret/token。
struct ApnsBindingRequest {
    boost::uuids::uuid installation_id{};
    boost::uuids::uuid user_id{}; // 来自路由认证结果，不读取 body.user_id。
    boost::uuids::uuid device_id{};
    std::string secret;
    Environment environment = Environment::sandbox;
    PushKind push_kind = PushKind::alert;
    std::string token;
};
