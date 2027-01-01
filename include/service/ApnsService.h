/**
 * @file
 * @brief Coordinate APNs binding publication, cache lookup and notification delivery.
 * @note 先从设备索引找到绑定，再按安装、环境和推送渠道核对详情。APNs 接受请求仍不能证明手机已显示。
 */
//
// Created by yangb on 2026/11/29.
//

#ifndef CPP_BACKEND_SERVER_APNSSERVICE_H
#define CPP_BACKEND_SERVER_APNSSERVICE_H

#include <cstdlib>
#include <memory>
#include <mutex>
#include <chrono>
#include <stdexcept>
#include <string>

#include <openssl/evp.h>
#include <openssl/pem.h>

#include "common/Logger.h"
#include "databases/RedisClient.h"
#include "domain/Installation.h"
#include "domain/Call.h"
#include "domain/ApnsBindingRequest.h"
#include "domain/ApnsBindingResult.h"
#include "repository/ApnsRepository.h"
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>


class ApnsService {
public:
    explicit ApnsService(ApnsRepository& repository, RedisClient& redis_client);
    InstallationCredentials registerInstallation();
    /// @brief Validate installation proof and publish the committed binding snapshot.
    /// @note 认证、提交和缓存同步有不同失败语义。提交后以 write.binding 为准，不能用原始请求拼最终版本。
    ApnsBindingResult bindIOSToken(const ApnsBindingRequest& request);
    /// @brief Resolve device routes and deliver alerts for eligible cached bindings.
    /// @note 索引仍在时详情也可能过期。查库回填后重新解析并核对设备、渠道和暂停标记。
    void pushApnsAlert(const std::string &device_id);
    // 同步发送一条通用新消息通知；APNs接受后正常返回，失败抛异常。
    // token必须是普通APNs token，environment来自该绑定记录。
    void sendApnsAlert(const std::string& token, Environment environment);
    /// @brief Submit an incoming call to the PushKit endpoint for a registered installation.
    /// @param token The VoIP token, distinct from the alert token.
    /// @param environment APNs environment recorded with the binding.
    /// @param call Snapshot of the existing call used to construct the invitation.
    /// @note 客户端通过来电编号与后续 WebSocket 信令关联，不能在推送时生成新编号。
    void sendVoIP(const std::string& token, Environment environment, const CallRecord& call);
    

private:
    /// @brief Submit a provider-authenticated HTTP request to the selected APNs environment.
    /// @note provider JWT 用于认证服务器，设备 token 用于寻址。排查 403 时先区分这两种凭据。
    void sendNotification(const std::string& token, Environment environment,
        const std::string& body, bool voip);
    ApnsRepository& repository_;
    RedisClient& redis_client_; // 借用 main 中的客户端，不复制、不负责销毁。
    std::string team_id_;
    std::string key_id_;
    std::string bundle_id_;
    std::string environment_;
    // 这是服务器访问Apple的认证JWT，不是手机的APNs token。
    std::mutex provider_token_mutex_;
    std::string provider_token_;
    std::chrono::system_clock::time_point provider_token_created_at_{};
    using PrivateKey = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
    PrivateKey private_key_{nullptr, EVP_PKEY_free};
    /// @brief Backfill a binding snapshot and its device lookup entry.
    /// @note 回填没有更新操作编号。遇到正在改绑的安装时要让正在写入的一方先完成。
    void PublishBinding(const BindingRecord &binding,const std::string &device_key);
};


#endif //CPP_BACKEND_SERVER_APNSSERVICE_H
