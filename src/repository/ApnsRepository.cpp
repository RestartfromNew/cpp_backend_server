#include "repository/ApnsRepository.h"
#include "common/Logger.h"
#include "databases/ConnectionLease.h"
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <stdexcept>
#include <string>
#include <charconv>
#include <span>
#include <utility>
#include <openssl/crypto.h>

namespace {

std::int64_t bindingInteger(std::string_view text) {
    std::int64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size())
        throw std::runtime_error("Invalid binding database number");
    return value;
}

// 先还原32字节摘要，再恒定时间比较；不把输入secret送入SQL。
bool matchesSecret(std::string_view stored_hex, const std::array<unsigned char, 32>& supplied) {
    if (stored_hex.size() != 64) throw std::runtime_error("Invalid installation digest length");
    std::array<unsigned char, 32> stored{};
    const auto digit = [](char ch) -> unsigned char {
        if (ch >= '0' && ch <= '9') return static_cast<unsigned char>(ch - '0');
        if (ch >= 'a' && ch <= 'f') return static_cast<unsigned char>(ch - 'a' + 10);
        throw std::runtime_error("Invalid installation digest encoding");
    };
    for (std::size_t i = 0; i < stored.size(); ++i)
        stored[i] = static_cast<unsigned char>((digit(stored_hex[2 * i]) << 4) | digit(stored_hex[2 * i + 1]));
    return CRYPTO_memcmp(stored.data(), supplied.data(), stored.size()) == 0;
}

template<class Rows>
BindingRecord readBinding(const Rows& rows, std::size_t row) {
    const auto uuid = [&](std::size_t column) {
        return boost::uuids::string_generator{}(std::string{rows.value(row, column)});
    };
    BindingRecord record{};
    record.installation_id = uuid(0);
    record.user_id = uuid(1);
    record.device_id = uuid(2);
    const auto environment = rows.value(row, 3);
    if (environment == "sandbox") record.environment = Environment::sandbox;
    else if (environment == "production") record.environment = Environment::production;
    else throw std::runtime_error("Invalid binding database environment");
    const auto kind = rows.value(row, 4);
    if (kind == "alert") record.push_kind = PushKind::alert;
    else if (kind == "voip") record.push_kind = PushKind::voip;
    else throw std::runtime_error("Invalid binding database push kind");
    record.apns_token = std::string{rows.value(row, 5)};
    record.binding_id = uuid(6);
    const auto state = rows.value(row, 7);
    if (state == "active") record.state = bindingState::active;
    else if (state == "disabled") record.state = bindingState::disabled;
    else if (state == "invalid") record.state = bindingState::invalid;
    else throw std::runtime_error("Invalid binding database state");
    record.revision = bindingInteger(rows.value(row, 8));
    record.updated_at = std::chrono::system_clock::time_point{
        std::chrono::duration_cast<std::chrono::system_clock::duration>(
            std::chrono::microseconds{bindingInteger(rows.value(row, 9))})};
    record.installation_state = InstallationState::active; // 调用方的SQL已确认安装有效。
    return record;
}

} // namespace

ApnsRepository::ApnsRepository(DatabasePool& pool) : pool_(pool) {}

void ApnsRepository::createInstallation(const boost::uuids::uuid& installation_id,
    const std::array<unsigned char, 32>& secret_hash) {
    backend::logging::Scope operationLog{"ApnsRepository", "createInstallation"};
    constexpr char hex[] = "0123456789abcdef";
    std::string digest_hex(secret_hash.size() * 2, '0');
    for (std::size_t i = 0; i < secret_hash.size(); ++i) {
        digest_hex[2 * i] = hex[secret_hash[i] >> 4];
        digest_hex[2 * i + 1] = hex[secret_hash[i] & 15];
    }
    const std::string parameters[] = {boost::uuids::to_string(installation_id), digest_hex};
    ConnectionLease lease{pool_};
    auto result = lease.connection().execute(R"(
        INSERT INTO app.installations
            (installation_id, secret_hash, state, revision, created_at, last_seen_at)
        VALUES ($1::uuid, decode($2::text, 'hex'), 'active', 0,
                clock_timestamp(), clock_timestamp())
        RETURNING installation_id
    )", parameters);
    if (result.rowCount() != 1 ||
        boost::uuids::string_generator{}(std::string{result.value(0, 0)}) != installation_id) {
        throw std::runtime_error("Installation insert result is invalid");
    }
}

ApnsBindingResult ApnsRepository::bindToken(const BindingRecord& candidate,
    const std::array<unsigned char, 32>& secret_hash, const BeforeBindingWrite& before_write) {
    backend::logging::Scope operationLog{"ApnsRepository", "bindToken"};
    const std::string installation[] = {boost::uuids::to_string(candidate.installation_id)};
    const std::string owner[] = {boost::uuids::to_string(candidate.user_id), boost::uuids::to_string(candidate.device_id)};
    const std::string environment = candidate.environment == Environment::sandbox ? "sandbox" : "production";
    const std::string kind = candidate.push_kind == PushKind::alert ? "alert" : "voip";
    ConnectionLease lease{pool_};
    auto& db = lease.connection();
    return db.withTransaction([&]() -> ApnsBindingResult {
        (void)db.execute("SET TRANSACTION ISOLATION LEVEL READ COMMITTED");
        // 安装行同时覆盖尚不存在的binding，串行化同一安装的跨进程登记/切号。
        const auto identity = db.execute(R"(
            SELECT encode(secret_hash, 'hex'), state FROM app.installations
            WHERE installation_id = $1::uuid FOR UPDATE
        )", installation);
        if (identity.rowCount() == 0 || !matchesSecret(identity.value(0, 0), secret_hash))
            return {ApnsBindingStatus::InvalidInstallation};
        if (identity.value(0, 1) == "revoked") return {ApnsBindingStatus::InstallationRevoked};
        if (identity.value(0, 1) != "active") throw std::runtime_error("Invalid installation state");

        const auto device = db.execute(R"(
            SELECT ud.device_id FROM app.user_devices AS ud
            JOIN app.users AS u ON u.id = ud.user_id
            WHERE ud.user_id = $1::uuid AND ud.device_id = $2::uuid
              AND ud.status = 'active' AND u.is_active = TRUE
            FOR SHARE OF ud, u
        )", owner);
        if (device.rowCount() != 1) return {ApnsBindingStatus::DeviceUnavailable};

        const std::string address[] = {environment, kind, candidate.apns_token};
        // 同一投递地址跨安装竞争时也串行；唯一索引作为最终防线。
        (void)db.execute(R"(
            SELECT pg_advisory_xact_lock(hashtextextended(
                'apns-token-v1:' || $1::text || ':' || $2::text || ':' || $3::text, 0))
        )", address);
        const std::string conflict_parameters[] = {installation[0], environment, kind, candidate.apns_token};
        const auto conflict = db.execute(R"(
            SELECT installation_id FROM app.push_bindings
            WHERE installation_id <> $1::uuid AND environment = $2::text
              AND push_kind = $3::text AND token = $4::text AND state = 'active'
            LIMIT 1
        )", conflict_parameters);
        if (conflict.rowCount() != 0) return {ApnsBindingStatus::TokenConflict};

        const auto existing = db.execute(R"(
            SELECT installation_id, user_id, device_id, environment, push_kind, token,
                   binding_id, state, revision,
                   floor(EXTRACT(EPOCH FROM updated_at) * 1000000)::bigint
            FROM app.push_bindings WHERE installation_id = $1::uuid
            ORDER BY environment, push_kind FOR UPDATE
        )", installation);
        std::optional<BindingRecord> previous;
        bool ownership_changed = false;
        for (std::size_t row = 0; row < existing.rowCount(); ++row) {
            auto record = readBinding(existing, row);
            const bool same_owner = record.user_id == candidate.user_id && record.device_id == candidate.device_id;
            if (record.state == bindingState::active && !same_owner) ownership_changed = true;
            if (record.environment == candidate.environment && record.push_kind == candidate.push_kind) {
                previous = std::move(record);
                if (!same_owner) ownership_changed = true;
            }
        }
        const bool changed = !previous || previous->state != bindingState::active ||
            previous->user_id != candidate.user_id || previous->device_id != candidate.device_id ||
            previous->apns_token != candidate.apns_token || ownership_changed;

        // TODO(APNS-BINDING-VERSION): 请求增加预期revision/幂等字段后，在这里拒绝迟到旧请求。
        // 当前行锁只保证串行化，不保证后来到达的请求在业务上较新。
        // 精确的Redis暂停入口：凭据/设备已验证、旧行已锁定，尚未修改任何记录。
        // 回调由Service实现；实际Redis接入时必须有超时，不能在此调用APNs。
        // 此时安装与旧绑定已经锁定。只有绑定变化才走这个回调，重复登记要单独看版本和更新时间。
        if (changed && before_write) before_write(previous, ownership_changed);

        const auto version = db.execute(R"(
            UPDATE app.installations
            SET revision = revision + 1, last_seen_at = clock_timestamp()
            WHERE installation_id = $1::uuid AND state = 'active'
            RETURNING revision
        )", installation);
        if (version.rowCount() != 1) throw std::runtime_error("Installation update failed");
        const auto revision = bindingInteger(version.value(0, 0));
        ApnsBindingWrite write{};
        write.created = !previous;
        write.changed = changed;
        write.ownership_changed = ownership_changed;

        if (ownership_changed) {
            const std::string disable_parameters[] = {installation[0], owner[0], owner[1], std::to_string(revision)};
            const auto disabled = db.execute(R"(
                UPDATE app.push_bindings SET state = 'disabled', revision = $4::bigint,
                    updated_at = clock_timestamp()
                WHERE installation_id = $1::uuid AND state = 'active'
                  AND (user_id <> $2::uuid OR device_id <> $3::uuid)
                RETURNING installation_id, user_id, device_id, environment, push_kind, token,
                          binding_id, state, revision,
                          floor(EXTRACT(EPOCH FROM updated_at) * 1000000)::bigint
            )", disable_parameters);
            for (std::size_t row = 0; row < disabled.rowCount(); ++row) {
                auto record = readBinding(disabled, row);
                // 当前渠道随后会被upsert为active，只发布最终快照，不能又被旧disabled覆盖。
                if (record.environment != candidate.environment || record.push_kind != candidate.push_kind)
                    write.disabled_bindings.push_back(std::move(record));
            }
        }

        const auto binding_id = !changed ? previous->binding_id : candidate.binding_id;
        const std::string parameters[] = {installation[0], environment, kind, owner[0], owner[1],
            candidate.apns_token, boost::uuids::to_string(binding_id), std::to_string(revision)};
        const auto saved = db.execute(R"(
            INSERT INTO app.push_bindings
                (installation_id, environment, push_kind, user_id, device_id, token,
                 binding_id, revision, state, created_at, updated_at, token_registered_at)
            VALUES ($1::uuid, $2::text, $3::text, $4::uuid, $5::uuid, $6::text,
                    $7::uuid, $8::bigint, 'active', clock_timestamp(), clock_timestamp(), clock_timestamp())
            ON CONFLICT (installation_id, environment, push_kind) DO UPDATE SET
                user_id = EXCLUDED.user_id, device_id = EXCLUDED.device_id,
                token = EXCLUDED.token, binding_id = EXCLUDED.binding_id,
                revision = EXCLUDED.revision, state = 'active',
                updated_at = EXCLUDED.updated_at, token_registered_at = EXCLUDED.token_registered_at
            RETURNING installation_id, user_id, device_id, environment, push_kind, token,
                      binding_id, state, revision,
                      floor(EXTRACT(EPOCH FROM updated_at) * 1000000)::bigint
        )", parameters);
        if (saved.rowCount() != 1) throw std::runtime_error("Binding insert/update failed");
        write.binding = readBinding(saved, 0);
        // TODO(APNS-REDIS-OUTBOX): 在当前事务写入持久化同步事件，覆盖新快照和所有停用渠道。
        // 当前仅完成DB阶段；不要误认为返回成功代表Redis已同步。
        return {ApnsBindingStatus::Success, std::move(write)};
    }); // 提交失败同样抛出异常，所有绑定、revision和last_seen更新一起回滚。
}
std::vector<BindingRecord> ApnsRepository::findBindingByDeviceId(
    const boost::uuids::uuid& device_id, const PushKind& push_kind) {
    backend::logging::Scope operationLog{"ApnsRepository", "findBindingByDeviceId"};
    if (device_id.is_nil()) throw std::invalid_argument("Invalid binding device UUID");
    if (push_kind != PushKind::alert && push_kind != PushKind::voip)
        throw std::invalid_argument("Invalid binding push kind");
    const std::string parameters[] = {
        boost::uuids::to_string(device_id), push_kind == PushKind::alert ? "alert" : "voip"};
    ConnectionLease lease{pool_};
    // 不限定environment：同一目标设备的sandbox、production绑定都返回，由发送端选择地址。
    // 同一SQL快照内检查绑定、安装、账号及设备状态；只读，不延长授权或修改last_seen。
    const auto result = lease.connection().execute(R"(
        SELECT b.installation_id, b.user_id, b.device_id, b.environment, b.push_kind,
               b.token, b.binding_id, b.state, b.revision,
               floor(EXTRACT(EPOCH FROM b.updated_at) * 1000000)::bigint
        FROM app.push_bindings AS b
        JOIN app.installations AS i ON i.installation_id = b.installation_id
        JOIN app.user_devices AS d ON d.device_id = b.device_id AND d.user_id = b.user_id
        JOIN app.users AS u ON u.id = b.user_id
        WHERE b.device_id = $1::uuid AND b.push_kind = $2::text
          AND b.state = 'active' AND i.state = 'active'
          AND d.status = 'active' AND u.is_active = TRUE
        ORDER BY b.installation_id, b.environment
    )", parameters);
    std::vector<BindingRecord> bindings;
    bindings.reserve(result.rowCount());
    for (std::size_t row = 0; row < result.rowCount(); ++row)
        bindings.push_back(readBinding(result, row));
    return bindings; // 无有效绑定返回空vector；数据库错误继续抛给调用者。
}