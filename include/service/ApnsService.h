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
#include "domain/Installation.h"
#include "repository/ApnsRepository.h"

class ApnsService {
public:
    explicit ApnsService(ApnsRepository& repository);
    InstallationCredentials registerInstallation();
    

private:
    ApnsRepository& repository_;
    std::string team_id_;
    std::string key_id_;
    std::string bundle_id_;
    std::string environment_;
    using PrivateKey = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
    PrivateKey private_key_{nullptr, EVP_PKEY_free};
};


#endif //CPP_BACKEND_SERVER_APNSSERVICE_H
