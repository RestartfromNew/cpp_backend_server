//
// Created by yangb on 2026/11/29.
//

#include "service/ApnsService.h"
#include "common/ApnsBindingParser.h"
#include <array>
#include <curl/curl.h>
#include <jwt-cpp/jwt.h>
#include <nlohmann/json.hpp>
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
    std::optional<BindingRecord> previous_binding;

    try {
        const auto before_write = [&](const std::optional<BindingRecord>& previous, bool ownership_changed) {
            // TODO(APNS-REDIS-PAUSE): 第一步，告诉其他进程“这条绑定正在修改，先别拿它发推送”。
            // 要开发：生成本次操作的编号operation_id，在Redis记录暂停状态updating及这个编号。
            //保存旧设备的信息
            previous_binding = previous;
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
            const auto publish = [&](const BindingRecord& binding, bool setDeviceSetRecord) {
                const std::string environment = binding.environment == Environment::sandbox ? "sandbox" : "production";
                const std::string push_kind = binding.push_kind == PushKind::alert ? "alert" : "voip";
                const std::string key = "push:binding:" + boost::uuids::to_string(binding.installation_id) +
                    ":" + environment + ":" + push_kind;
                //device_key不包括环境
                const std::string device_key="push:device:" + boost::uuids::to_string(binding.device_id) +
                    ":"  + push_kind;
                const auto updated_at = std::chrono::duration_cast<std::chrono::seconds>(
                    binding.updated_at.time_since_epoch()).count();
                const std::unordered_map<std::string, std::string> fields{
                    {"installation_id", boost::uuids::to_string(binding.installation_id)},
                    {"binding_id", boost::uuids::to_string(binding.binding_id)},
                    {"user_id", boost::uuids::to_string(binding.user_id)},
                    {"device_id", boost::uuids::to_string(binding.device_id)},
                    {"environment", environment}, {"push_kind", push_kind},
                    {"token", binding.apns_token}, {"state", transferState(binding.state)},
                    {"installation_state", binding.installation_state == InstallationState::active ? "active" : "revoked"},
                    {"revision", std::to_string(binding.revision)},
                    {"updated_at", std::to_string(updated_at)}
                };
                if (!redis_client_.publishHashIfCurrent(key, flagKey, operation_id, fields, cache_ttl))
                    throw std::runtime_error("Cache publication rejected by operation or revision check");
                if (setDeviceSetRecord) {
                    redis_client_.setSetValue(device_key,key, cache_ttl);
                }
                else {
                    redis_client_.deleteSetValue(device_key,key);
                }


            };
            // 此时repository_.bindToken已经成功返回，数据库已提交。
            //如果之前的绑定设备不是更新后的设备，就要删除这条映射

            if (previous_binding &&previous_binding->device_id != write.binding.device_id) {
                const auto& old = *previous_binding;
                const std::string environment =old.environment == Environment::sandbox? "sandbox" : "production";
                const std::string push_kind =old.push_kind == PushKind::alert? "alert" : "voip";
                const std::string old_device_key ="push:device:" +boost::uuids::to_string(old.device_id) +":" + push_kind;
                const std::string binding_key ="push:binding:" +boost::uuids::to_string(old.installation_id) +":" + environment + ":" + push_kind;
                redis_client_.deleteSetValue(old_device_key, binding_key);
                }
            publish(write.binding,true);

            for (const auto& disabled : write.disabled_bindings) publish(disabled,false);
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
void ApnsService::PublishBinding(const BindingRecord &binding,const std::string &device_key) {
    constexpr auto cache_ttl = std::chrono::seconds{300};
    const std::string environment = binding.environment == Environment::sandbox ? "sandbox" : "production";
    const std::string push_kind = binding.push_kind == PushKind::alert ? "alert" : "voip";
    const std::string key = "push:binding:" + boost::uuids::to_string(binding.installation_id) +
        ":" + environment + ":" + push_kind;
    // device_key不包括环境
    const auto updated_at = std::chrono::duration_cast<std::chrono::seconds>(
        binding.updated_at.time_since_epoch()).count();
    const std::unordered_map<std::string, std::string> fields{
        {"installation_id", boost::uuids::to_string(binding.installation_id)},
        {"binding_id", boost::uuids::to_string(binding.binding_id)},
        {"user_id", boost::uuids::to_string(binding.user_id)},
        {"device_id", boost::uuids::to_string(binding.device_id)},
        {"environment", environment}, {"push_kind", push_kind},
        {"token", binding.apns_token}, {"state", transferState(binding.state)},
        {"installation_state", binding.installation_state == InstallationState::active ? "active" : "revoked"},
        {"revision", std::to_string(binding.revision)},
        {"updated_at", std::to_string(updated_at)}
    };
    const std::string pause_key = "push:updating:" + boost::uuids::to_string(binding.installation_id);
    // 空操作编号表示查库回填：没有暂停标记、版本不过时才写入。
    if (!redis_client_.publishHashIfCurrent(key, pause_key, "", fields, cache_ttl)) return;
    redis_client_.setSetValue(device_key, key, cache_ttl);
}
void ApnsService::pushApnsAlert(const std::string& device_id) {
    backend::logging::Scope operationLog{"ApnsService", "pushApnsAlert"};
    // 输入先解析成UUID，再统一转成标准字符串，避免大小写造成索引查不到。
    boost::uuids::uuid target_device;
    target_device = boost::uuids::string_generator{}(device_id);
    const std::string device_key = "push:device:" + boost::uuids::to_string(target_device) + ":alert";
    auto binding_keys = redis_client_.getSet(device_key);
    bool queried_database = false;
    if (binding_keys.empty()) {
        // 缓存未命中时先回填，不能直接拿查库结果发送：回填可能因暂停/版本检查被拒绝。
        auto databaseResult = repository_.findBindingByDeviceId(target_device, PushKind::alert);
        for (const auto& binding : databaseResult) {
            PublishBinding(binding, device_key);
        }
        backend::logging::Logger::write(backend::logging::Level::Debug, "ApnsService", "binding_index_cache_miss");
        queried_database = true;
        binding_keys = redis_client_.getSet(device_key);
        if (binding_keys.empty()) return;
    }
    for (const auto& binding_key : binding_keys) {
        // 索引只应指向binding Hash，不能拿任意Redis key读取。
        if (!binding_key.starts_with("push:binding:")) continue;
        const auto fields = redis_client_.getHash(binding_key);
        auto binding = backend::apns::parseBindingHash(fields);
        if (!binding) {
            if (!queried_database) {
                const auto records = repository_.findBindingByDeviceId(target_device, PushKind::alert);
                //查库并进行新的发布
                for (const auto& record : records) {PublishBinding(record, device_key);}
                queried_database = true;
            }
            binding = backend::apns::parseBindingHash(redis_client_.getHash(binding_key));
            if (!binding) {
                continue; // 数据库无有效绑定、回填被拒绝或再次过期，跳过
            }
        }
        const auto& record = *binding; // 已解析出的domain对象：BindingRecord。
        const std::string environment = record.environment == Environment::sandbox ? "sandbox" : "production";
        const std::string expected_key = "push:binding:" + boost::uuids::to_string(record.installation_id) +
            ":" + environment + ":alert";
        if (record.device_id != target_device || record.push_kind != PushKind::alert ||binding_key != expected_key || record.state != bindingState::active ||record.installation_state != InstallationState::active) continue;
        if (redis_client_.exists("push:updating:" + boost::uuids::to_string(record.installation_id))) continue;
        // 真正接入发送前，还须处理账号/设备撤销、预期接收用户及并发切号的最终授权检查。
        const std::string checkUpdating="push:updating:"+boost::uuids::to_string(record.installation_id);
        bool isUpdating=redis_client_.exists(checkUpdating);
        if (isUpdating) continue;
        const std::string token=record.apns_token;
        try {
            sendApnsAlert(token, record.environment);
        } catch (...) {
            // 单条绑定发送失败只记日志，继续尝试其他绑定；不记录token或认证信息。
            backend::logging::Logger::write(backend::logging::Level::Warn, "ApnsService",
                "apns_binding_send_failed",
                {{"binding_id", boost::uuids::to_string(record.binding_id)},
                 {"environment", environment}});
        }

    }
}

void ApnsService::sendApnsAlert(const std::string& token, Environment environment) {
    // 2. iOS从App的Localizable.strings按当前语言取文案，后端不用保存手机语言。
    // mutable-content启用客户端Notification Service Extension；角标数量由客户端扩展维护。
    const std::string body = nlohmann::json{
        {"aps", {
            {"alert", {
                {"title-loc-key", "APNS_NEW_MESSAGE_TITLE"},
                {"loc-key", "APNS_NEW_MESSAGE_BODY"}
            }},
            {"sound", "default"},
            {"mutable-content", 1}
        }}
    }.dump();

    sendNotification(token, environment, body, false);
}

void ApnsService::sendNotification(const std::string& token, Environment environment,
    const std::string& body, bool voip) {
    backend::logging::Scope operationLog{"ApnsService", voip ? "sendVoIP" : "sendApnsAlert"};
    // 1. 检查输入，明确选择环境；不根据token猜测，也不在失败后改环境重发。
    if (token.empty() || token.size() > 1024 || token.size() % 2 != 0 ||
        token.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        throw std::invalid_argument("Invalid APNs device token");
    if (environment != Environment::sandbox && environment != Environment::production)
        throw std::invalid_argument("Invalid APNs environment");
    if (bundle_id_.empty() || bundle_id_.find_first_of("\r\n") != std::string::npos)
        throw std::runtime_error("Invalid APNs bundle configuration");
    const auto* curl_features = curl_version_info(CURLVERSION_NOW);
    if (!curl_features || !(curl_features->features & CURL_VERSION_HTTP2))
        throw std::runtime_error("libcurl must support HTTP/2 for APNs");
    const std::string url = std::string{environment == Environment::sandbox
        ? "https://api.sandbox.push.apple.com/3/device/"
        : "https://api.push.apple.com/3/device/"} + token;

    // 3. 用已有.p8私钥签服务器认证JWT；缓存40分钟，避免每条通知重新生成。
    std::string authorization;
    {
        std::lock_guard lock{provider_token_mutex_};
        const auto now = std::chrono::system_clock::now();
        bool regenerated = false;
        if (provider_token_.empty() || now < provider_token_created_at_ ||
            now - provider_token_created_at_ >= std::chrono::minutes{40}) {
            using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;
            Bio memory{BIO_new(BIO_s_mem()), BIO_free};
            if (!memory || PEM_write_bio_PrivateKey(memory.get(), private_key_.get(),
                nullptr, nullptr, 0, nullptr, nullptr) != 1)
                throw std::runtime_error("Unable to prepare APNs signing key");
            char* data = nullptr;
            const auto length = BIO_get_mem_data(memory.get(), &data);
            if (length <= 0 || !data) throw std::runtime_error("Invalid APNs signing key");
            std::string pem{data, static_cast<std::size_t>(length)};
            try {
                provider_token_ = jwt::create().set_type("JWT").set_key_id(key_id_)
                    .set_issuer(team_id_).set_issued_at(now)
                    .sign(jwt::algorithm::es256{"", pem});
            } catch (...) {
                OPENSSL_cleanse(pem.data(), pem.size());
                OPENSSL_cleanse(data, static_cast<std::size_t>(length));
                throw;
            }
            OPENSSL_cleanse(pem.data(), pem.size());
            OPENSSL_cleanse(data, static_cast<std::size_t>(length));
            provider_token_created_at_ = now;
            regenerated = true;
        }
        // 诊断实际签出的iat，不打印JWT、私钥、账号或手机token。
        // 日志失败不改变原发送流程；decode仅检查本机刚生成的JWT，不作为外部身份验证。
        try {
            const auto decoded = jwt::decode(provider_token_);
            const auto claims = nlohmann::json::parse(decoded.get_payload());
            const auto issued_at = claims.at("iat").get<std::int64_t>();
            const auto current_seconds = std::chrono::duration_cast<std::chrono::seconds>(
                now.time_since_epoch()).count();
            const auto cache_seconds = std::chrono::duration_cast<std::chrono::seconds>(
                now - provider_token_created_at_).count();
            backend::logging::Logger::write(backend::logging::Level::Info,
                "ApnsService", "apns_provider_time",
                {{"now_unix", current_seconds}, {"iat_unix", issued_at},
                 {"cache_age_seconds", cache_seconds}, {"regenerated", regenerated},
                 {"kind", voip ? "voip" : "alert"}});
        } catch (const std::exception&) {
            backend::logging::Logger::write(backend::logging::Level::Warn,
                "ApnsService", "apns_provider_time_decode_failed");
        }
        authorization = "authorization: bearer " + provider_token_;
    }

    // 4. 发送HTTP/2 POST。main已有curl_global_init；资源离开函数时自动释放。
    using Curl = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
    using Headers = std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)>;
    Curl curl{curl_easy_init(), curl_easy_cleanup};
    Headers headers{nullptr, curl_slist_free_all};
    if (!curl) throw std::runtime_error("Unable to initialize APNs HTTP request");
    const auto add_header = [&](const std::string& value) {
        auto* updated = curl_slist_append(headers.get(), value.c_str());
        if (!updated) throw std::runtime_error("Unable to allocate APNs headers");
        (void)headers.release();
        headers.reset(updated);
    };
    add_header(authorization);
    add_header("apns-topic: " + bundle_id_ + (voip ? ".voip" : ""));
    add_header(voip ? "apns-push-type: voip" : "apns-push-type: alert");
    add_header("apns-priority: 10");
    add_header("apns-expiration: 0"); // 本例不要求APNs离线保存这条提醒。
    add_header("content-type: application/json");
    std::string response;
    const auto receive = +[](char* data, std::size_t size, std::size_t count, void* context) noexcept -> std::size_t {
        auto& output = *static_cast<std::string*>(context);
        if (size && count > (4096 - output.size()) / size) return 0;
        try { output.append(data, size * count); } catch (...) { return 0; }
        return size * count;
    };
    const auto option = [&](CURLoption name, auto value) {
        if (curl_easy_setopt(curl.get(), name, value) != CURLE_OK)
            throw std::runtime_error("Unable to configure APNs HTTP request");
    };
    option(CURLOPT_URL, url.c_str());
    option(CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_2TLS));
    option(CURLOPT_HTTPHEADER, headers.get());
    option(CURLOPT_POST, 1L);
    option(CURLOPT_POSTFIELDS, body.c_str());
    option(CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    option(CURLOPT_WRITEFUNCTION, receive);
    option(CURLOPT_WRITEDATA, &response);
    option(CURLOPT_CONNECTTIMEOUT, 5L);
    option(CURLOPT_TIMEOUT, 10L);
    option(CURLOPT_NOSIGNAL, 1L);
    option(CURLOPT_SSL_VERIFYPEER, 1L);
    option(CURLOPT_SSL_VERIFYHOST, 2L);
    option(CURLOPT_FOLLOWLOCATION, 0L);
    const auto sent = curl_easy_perform(curl.get());
    if (sent != CURLE_OK) {
        backend::logging::Logger::write(backend::logging::Level::Error, "ApnsService",
            "apns_transport_failed", {{"curl_code", static_cast<int>(sent)}});
        throw std::runtime_error("APNs transport failed"); // 不暴露含token的URL。
    }
    long status = 0, version = 0;
    if (curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status) != CURLE_OK ||
        curl_easy_getinfo(curl.get(), CURLINFO_HTTP_VERSION, &version) != CURLE_OK ||
        version != CURL_HTTP_VERSION_2_0)
        throw std::runtime_error("APNs HTTP/2 response was not confirmed");
    if (status != 200) {
        const auto result = nlohmann::json::parse(response, nullptr, false);
        std::string reason = "unknown";
        if (result.is_object()) {
            const auto field = result.find("reason");
            if (field != result.end() && field->is_string()) {
                const auto& text = field->get_ref<const std::string&>();
                if (!text.empty() && text.size() <= 80 &&
                    text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos)
                    reason = text;
            }
        }
        backend::logging::Logger::write(backend::logging::Level::Error, "ApnsService",
            "apns_rejected", {{"status", status}, {"reason", reason}});
        throw std::runtime_error("APNs rejected notification");
    }
    backend::logging::Logger::write(backend::logging::Level::Info, "ApnsService",
        "apns_accepted", {{"environment", environment == Environment::sandbox ? "sandbox" : "production"},
            {"push_kind", voip ? "voip" : "alert"}});
    // APNs接受不等于手机已展示；本函数不做重试、不自动禁用token。
}

void ApnsService::sendVoIP(const std::string& token, Environment environment, const CallRecord& call) {
    if (call.call_id.is_nil() || call.caller_id.is_nil() ||
        call.caller_device_id.is_nil() || call.receiver_id.is_nil())
        throw std::invalid_argument("Invalid VoIP call identity");
    if (call.call_state != CallState::Ringing ||
        std::chrono::steady_clock::now() >= call.ring_deadline)
        throw std::invalid_argument("VoIP call is no longer ringing");
    // PushKit收到后由客户端向CallKit报告来电，不使用普通alert弹窗。
    // 与WebSocket使用相同call_id；不要将绑定secret、token或SDP放进通知。
    const std::string body = nlohmann::json{
        {"aps", nlohmann::json::object()},
        {"type", "call.incoming"},
        {"payload", {
            {"call_id", boost::uuids::to_string(call.call_id)},
            {"caller_id", boost::uuids::to_string(call.caller_id)},
            {"caller_device_id", boost::uuids::to_string(call.caller_device_id)},
            {"receiver_id", boost::uuids::to_string(call.receiver_id)}
        }}
    }.dump();
    // 这里只检查传入快照，调用方发送前仍须确认Pool里的通话尚未被接听或取消。
    sendNotification(token, environment, body, true);
}