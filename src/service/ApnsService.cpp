//
// Created by yangb on 2026/11/29.
//

#include "service/ApnsService.h"
#include <array>
#include <boost/uuid/random_generator.hpp>
#include <openssl/crypto.h>
#include <openssl/rand.h>
namespace {

    std::string requiredEnv(const char* name) {
        const char* value = std::getenv(name);
        if (value == nullptr || value[0] == '\0') {
            throw std::runtime_error(
                std::string{"Missing or empty environment variable: "} + name);
        }
        return value; // 复制到 string，避免保存 getenv 的裸指针。
    }

} // namespace

ApnsService::ApnsService(ApnsRepository& repository) : repository_(repository) {
    try {
        team_id_ = requiredEnv("APNS_TEAM_ID");
        key_id_ = requiredEnv("APNS_KEY_ID");
        bundle_id_ = requiredEnv("APNS_BUNDLE_ID");
        environment_ = requiredEnv("APNS_ENVIRONMENT");
        const auto key_path = requiredEnv("APNS_PRIVATE_KEY_PATH");

        if (environment_ != "sandbox" && environment_ != "production") {
            throw std::runtime_error(
                "APNS_ENVIRONMENT must be sandbox or production");
        }

        using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;
        Bio file{BIO_new_file(key_path.c_str(), "rb"), BIO_free};

        if (!file) {
            throw std::runtime_error("Unable to open APNs private key file");
        }

        // 最后一个参数传入空密码，避免意外遇到加密文件时交互式等待密码。
        private_key_.reset(
            PEM_read_bio_PrivateKey(file.get(), nullptr, nullptr,
                                    const_cast<char*>("")));

        if (!private_key_) {
            throw std::runtime_error("Unable to parse APNs private key");
        }

        backend::logging::Logger::write(
            backend::logging::Level::Info,
            "ApnsService",
            "apns_config_loaded");
    } catch (const std::exception& error) {
        backend::logging::Logger::write(
            backend::logging::Level::Error,
            "ApnsService",
            "apns_config_failed",
            {{"reason", error.what()}});
        throw;
    }
}

InstallationCredentials ApnsService::registerInstallation() {
    backend::logging::Scope operationLog{"ApnsService", "registerInstallation"};
    InstallationCredentials credentials{boost::uuids::random_generator{}(), {}};
    std::array<unsigned char, 32> random_bytes{};
    if (RAND_bytes(random_bytes.data(), static_cast<int>(random_bytes.size())) != 1) {
        OPENSSL_cleanse(random_bytes.data(), random_bytes.size());
        throw std::runtime_error("Unable to generate installation secret");
    }
    // 32 字节随机数编码为 64 个小写 hex 字符；后续验证对这个字符串做 SHA-256。
    constexpr char hex[] = "0123456789abcdef";
    std::array<char, 64> encoded{};
    for (std::size_t i = 0; i < random_bytes.size(); ++i) {
        encoded[2 * i] = hex[random_bytes[i] >> 4];
        encoded[2 * i + 1] = hex[random_bytes[i] & 15];
    }
    OPENSSL_cleanse(random_bytes.data(), random_bytes.size());
    try {
        credentials.installation_secret.assign(encoded.data(), encoded.size());
    } catch (...) {
        OPENSSL_cleanse(encoded.data(), encoded.size());
        throw;
    }
    OPENSSL_cleanse(encoded.data(), encoded.size());
    try {
        std::array<unsigned char, 32> digest{};
        unsigned int digest_size = 0;
        if (EVP_Digest(credentials.installation_secret.data(), credentials.installation_secret.size(),
            digest.data(), &digest_size, EVP_sha256(), nullptr) != 1 || digest_size != digest.size()) {
            throw std::runtime_error("Unable to hash installation secret");
        }
        repository_.createInstallation(credentials.installation_id, digest);
        return credentials; // INSERT 成功提交后，才将原文交给客户端。
    } catch (...) {
        OPENSSL_cleanse(credentials.installation_secret.data(), credentials.installation_secret.size());
        throw;
    }
}
