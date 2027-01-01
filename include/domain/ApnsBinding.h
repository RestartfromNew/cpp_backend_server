/**
 * @file
 * @brief Describe an installation channel and its current delivery authorization.
 * @note 安装标识定位应用实例，设备标识对应登录设备。切号时两者的关系可能改变。
 */
//
// Created by yangb on 2026/12/1.
//

#ifndef CPP_BACKEND_SERVER_APNSBINDING_H
#define CPP_BACKEND_SERVER_APNSBINDING_H
#include <boost/uuid/uuid.hpp>
#include <chrono>
#include <cstdint>
#include <string>
enum class bindingState {
    active,disabled,invalid
};
enum class InstallationState {
    active,revoked
};
enum class Environment {
    sandbox,production
};
enum class PushKind {
    alert,voip
};
struct BindingRecord {
    boost::uuids::uuid installation_id{};
    boost::uuids::uuid binding_id{};
    bindingState state = bindingState::disabled;
    InstallationState installation_state = InstallationState::revoked;
    boost::uuids::uuid user_id{};
    boost::uuids::uuid device_id{};
    Environment environment = Environment::sandbox;
    PushKind push_kind = PushKind::alert;
    std::string apns_token;
    std::int64_t revision = 0;
    std::chrono::system_clock::time_point updated_at{};
};
#endif //CPP_BACKEND_SERVER_APNSBINDING_H
