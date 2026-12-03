//
// Created by yangb on 2026/11/29.
//

#include "service/ApnsService.h"
#include <array>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/string_generator.hpp>
#include <openssl/crypto.h>
#include <openssl/rand.h>

#include <boost/uuid/uuid_io.hpp>

namespace {

    std::string requiredEnv(const char* name) {
        const char* value = std::getenv(name);
        if (value == nullptr || value[0] == '\0') {
            throw std::runtime_error(
                std::string{"Missing or empty environment variable: "} + name);
        }
        return value; // 复制到 string，避免保存 getenv 的裸指针。
    }
    std::string transferState(bindingState state) {
        switch (state) {
            case bindingState::active:   return "active";
            case bindingState::disabled: return "disabled";
            case bindingState::invalid:  return "invalid";
        }
        throw std::logic_error("Unknown binding state");
    }

} // namespace

ApnsService::ApnsService(ApnsRepository& repository, RedisClient& redis_client)
    : repository_(repository), redis_client_(redis_client) {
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

ApnsBindingResult ApnsService::bindIOSToken(const ApnsBindingRequest& request) {
    backend::logging::Scope operationLog{"ApnsService", "bindIOSToken"};
    if (request.installation_id.is_nil() || request.user_id.is_nil() || request.device_id.is_nil() ||
        request.secret.size() != 64 || request.secret.find_first_not_of("0123456789abcdef") != std::string::npos)
        throw std::invalid_argument("Invalid installation binding credentials");
    if ((request.environment != Environment::sandbox && request.environment != Environment::production) ||
        (request.push_kind != PushKind::alert && request.push_kind != PushKind::voip) ||
        request.token.empty() || request.token.size() > 1024 || request.token.size() % 2 != 0 ||
        request.token.find_first_not_of("0123456789abcdef") != std::string::npos)
        throw std::invalid_argument("Invalid push binding parameters");

    std::array<unsigned char, 32> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(request.secret.data(), request.secret.size(), digest.data(), &digest_size,
        EVP_sha256(), nullptr) != 1 || digest_size != digest.size())
        throw std::runtime_error("Unable to hash installation secret");


    BindingRecord candidate{};
    candidate.installation_id = request.installation_id;
    candidate.user_id = request.user_id;
    candidate.device_id = request.device_id;
    candidate.binding_id = boost::uuids::random_generator{}();
    candidate.environment = request.environment;
    candidate.push_kind = request.push_kind;
    candidate.apns_token = request.token;
    // 不把 request.secret 传到 Repository。所有最终授权检查位于同一数据库事务。

    // 本地记录是否已取得Redis暂停标记；用于提交后的同步与异常恢复。
    bool pause_prepared = false;
    std::string flagKey="push:updating:"+boost::uuids::to_string(candidate.installation_id) ;
    std::string operation_id=boost::uuids::to_string(boost::uuids::random_generator{}());
    try {
        const auto before_write = [&](const std::optional<BindingRecord>& previous, bool ownership_changed) {
            // TODO(APNS-REDIS-PAUSE): 第一步，告诉其他进程“这条绑定正在修改，先别拿它发推送”。
            // 要开发：生成本次操作的编号operation_id，在Redis记录暂停状态updating及这个编号。
            if (!redis_client_.setIfAbsent(flagKey, operation_id)) {
                throw std::runtime_error("Binding is already being updated");
            }
            pause_prepared = true; // 成功创建暂停标记之后再设置
            // 推送端和“缓存不存在时查库再写回Redis”的代码，都必须检查暂停状态才会有效。
            // previous是原绑定；为空也要建立暂停标记，防止其他进程把旧查询结果写回来。
            // ownership_changed=true表示换了账号/业务设备，要暂停该安装下相关的所有渠道。
            // 暂停状态要与数据库中的active/disabled区分，它只是暂时不允许使用缓存。
            // 此处由Repository在验证secret和设备、锁定记录之后、修改数据库之前调用。
            // 暂停失败就抛异常，让事务停止；不要在这里发送APNs，Redis操作也必须有超时。
            (void)previous;
            (void)ownership_changed;
        };
        // 上面只是定义回调，不会立即执行。下面的bindToken会在事务里的合适位置调用它。
        // bindToken成功返回时，数据库已经提交；之后Redis失败也不能撤销这次数据库提交。

        auto result = repository_.bindToken(candidate, digest, before_write);
        if (result.status != ApnsBindingStatus::Success) return result;
        if (!result.write) throw std::logic_error("Missing committed binding result");
        auto& write = *result.write;
        // 从这里起数据库已经提交。Redis失败只影响redis_synced，不再向Handler抛出。
        try {
            // 完全相同的重复登记不会调用before_write，在这里也取得同一个安装暂停标记。
            if (!pause_prepared) {
                if (!redis_client_.setIfAbsent(flagKey, operation_id))
                    throw std::runtime_error("Another binding operation owns the cache pause");
                pause_prepared = true;
            }
            constexpr auto cache_ttl = std::chrono::seconds{300}; // 5分钟，成功同步时刷新。
            const auto publish = [&](const BindingRecord& binding) {
                const std::string environment = binding.environment == Environment::sandbox ? "sandbox" : "production";
                const std::string push_kind = binding.push_kind == PushKind::alert ? "alert" : "voip";
                const std::string key = "push:binding:" + boost::uuids::to_string(binding.installation_id) +
                    ":" + environment + ":" + push_kind;
                const auto updated_at = std::chrono::duration_cast<std::chrono::seconds>(
                    binding.updated_at.time_since_epoch()).count();
                const std::unordered_map<std::string, std::string> fields{
                    {"installation_id", boost::uuids::to_string(binding.installation_id)},
                    {"binding_id", boost::uuids::to_string(binding.binding_id)},
                    {"user_id", boost::uuids::to_string(binding.user_id)},
                    {"device_id", boost::uuids::to_string(binding.device_id)},
                    {"environment", environment}, {"push_kind", push_kind},
                    {"token", binding.apns_token}, {"state", transferState(binding.state)},
                    {"revision", std::to_string(binding.revision)},
                    {"updated_at", std::to_string(updated_at)}
                };
                if (!redis_client_.publishHashIfCurrent(key, flagKey, operation_id, fields, cache_ttl))
                    throw std::runtime_error("Cache publication rejected by operation or revision check");
            };
            publish(write.binding);
            for (const auto& disabled : write.disabled_bindings) publish(disabled);
            // 全部受影响Hash同步成功后，才解除本次操作的暂停。
            write.redis_synced = redis_client_.removeIfValueMatches(flagKey, operation_id);
            if (!write.redis_synced)
                throw std::runtime_error("Cache pause was not released by this operation");
            backend::logging::Logger::write(backend::logging::Level::Info, "ApnsService",
                write.created ? "binding_created_cache_written" : "binding_updated_cache_written",
                {{"installation_id", boost::uuids::to_string(write.binding.installation_id)},
                 {"binding_id", boost::uuids::to_string(write.binding.binding_id)},
                 {"revision", write.binding.revision}});
        } catch (...) {
            // DB提交成功：向客户端返回成功；不强制清理暂停，不恢复旧绑定，也不记录token/secret。
            write.redis_synced = false;
            backend::logging::Logger::write(backend::logging::Level::Error, "ApnsService",
                "binding_committed_cache_sync_failed",
                {{"installation_id", boost::uuids::to_string(write.binding.installation_id)},
                 {"revision", write.binding.revision}, {"operation_id", operation_id}});
        }
        // TODO(APNS-REDIS-RETRY/OUTBOX): 提交后缓存失败需要持久化待办和后台恢复。
        // TODO(APNS-REDIS-INDEX): 以后接入用户/设备查询索引；redis_synced目前只代表受影响Hash及暂停处理成功。
        // TTL到期后缓存缺失应查权威数据库，不能把“没有缓存”当成“没有绑定”。
        return result;
    } catch (...) {
        if (pause_prepared) {
            // TODO(APNS-REDIS-RECOVER): 前面尝试暂停后发生异常，确认现在应该使用哪份数据。
            // 要开发：用operation_id识别本次暂停，再查询数据库里的最终绑定状态。
            // 若确认数据库回滚，用当前数据库数据修复缓存，再解除属于本次操作的暂停。
            // 若已提交，按新数据补做同步；若暂时不能确定，先不要允许使用这条绑定发送。
            // 不要直接把previous写回Redis：数据库可能已经提交，恢复旧账号会造成错误推送。
            // pause_prepared只表示进入过暂停步骤，实际暂停是否成功也必须核实。
        }
        throw;
    }
}
