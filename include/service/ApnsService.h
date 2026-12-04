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
    ApnsBindingResult bindIOSToken(const ApnsBindingRequest& request);
    void pushApnsAlert(const std::string &device_id);
    // 同步发送一条通用新消息通知；APNs接受后正常返回，失败抛异常。
    // token必须是普通APNs token，environment来自该绑定记录。
    void sendApnsAlert(const std::string& token, Environment environment);
    // 使用PushKit token发送真实来电；通话编号必须沿用现有记录，不在这里生成。
    void sendVoIP(const std::string& token, Environment environment, const CallRecord& call);
    

private:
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
    void PublishBinding(const BindingRecord &binding,const std::string &device_key);
};


#endif //CPP_BACKEND_SERVER_APNSSERVICE_H
