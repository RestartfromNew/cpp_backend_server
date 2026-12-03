//
// Created by yangb on 2026/11/29.
//

#ifndef CPP_BACKEND_SERVER_APNSSERVICE_H
#define CPP_BACKEND_SERVER_APNSSERVICE_H

#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>

#include <openssl/evp.h>
#include <openssl/pem.h>

#include "common/Logger.h"
#include "databases/RedisClient.h"
#include "domain/Installation.h"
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
    

private:
    ApnsRepository& repository_;
    RedisClient& redis_client_; // 借用 main 中的客户端，不复制、不负责销毁。
    std::string team_id_;
    std::string key_id_;
    std::string bundle_id_;
    std::string environment_;
    using PrivateKey = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
    PrivateKey private_key_{nullptr, EVP_PKEY_free};
};


#endif //CPP_BACKEND_SERVER_APNSSERVICE_H
