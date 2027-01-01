#include "common/Logger.h"
#include "repository/EnvelopeRepository.h"
#include "databases/ConnectionLease.h"
#include "databases/DatabaseError.h"
#include <boost/uuid/uuid_io.hpp>
#include <boost/uuid/string_generator.hpp>
#include <charconv>
#include <functional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <nlohmann/json.hpp>
#include <set>
#include <utility>
#include <algorithm>
namespace {
// 同一账号的同一逻辑消息可能投递给多个设备。先锁消息，再锁设备对。
void lockMessage(ConnectionLease& lease, const std::string& userId, const std::string& messageId) {
    const std::string parameters[] = {userId, messageId};
    auto lock = lease.connection().execute(R"(
        SELECT pg_advisory_xact_lock(hashtextextended(
            'envelope-message-v1:' || $1::uuid::text || ':' || $2::uuid::text, 0))
    )", parameters);
}

bool wasRevoked(ConnectionLease& lease, const std::string& userId, const std::string& messageId) {
    const std::string parameters[] = {userId, messageId};
    auto result = lease.connection().execute(R"(
        SELECT 1 FROM app.message_envelopes e
        JOIN app.user_devices d ON d.device_id = e.sender_device_id
        WHERE d.user_id = $1::uuid AND e.target_message_id = $2::uuid
          AND e.event_type = 'revoke'
        LIMIT 1
    )", parameters);
    return result.rowCount() != 0;
}

void lockDevicePair(ConnectionLease& lease, const std::string& senderId, const std::string& recipientId) {
    // Same canonical device pair, including reversed direction, uses one lock.
    // Hash collisions merely serialize unrelated pairs; constraints remain authoritative.
    const std::string pairParameters[] = {senderId, recipientId};
    auto pairLock = lease.connection().execute(R"(
        SELECT pg_advisory_xact_lock(hashtextextended(
            'envelope-pair-v1:' || LEAST($1::uuid, $2::uuid)::text || ':' ||
            GREATEST($1::uuid, $2::uuid)::text, 0))
    )", pairParameters);
}

std::int64_t parseCreatedAt(std::string_view text) {
    std::int64_t milliseconds = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), milliseconds);
    if (error != std::errc{} || end != text.data() + text.size())
        throw DatabaseError(DatabaseErrorKind::DataConversion, "", "Invalid envelope creation time");
    return milliseconds;
}

std::int64_t parseSeq(std::string_view text) {
    std::int64_t seq = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seq);
    if (error != std::errc{} || end != text.data() + text.size() || seq <= 0) {
        throw DatabaseError(DatabaseErrorKind::DataConversion, "", "Invalid stored sequence");
    }
    return seq;
}

std::vector<std::uint8_t> decodePacketHex(std::string_view hex) {
    if (hex.empty() || hex.size() % 2 != 0 || hex.size() > 2 * 65536) {
        throw DatabaseError(DatabaseErrorKind::DataConversion, "", "Invalid stored packet length");
    }
    std::vector<std::uint8_t> bytes;
    bytes.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        unsigned int byte = 0;
        const auto [end, error] = std::from_chars(hex.data() + i, hex.data() + i + 2, byte, 16);
        if (error != std::errc{} || end != hex.data() + i + 2) {
            throw DatabaseError(DatabaseErrorKind::DataConversion, "", "Invalid stored packet encoding");
        }
        bytes.push_back(static_cast<std::uint8_t>(byte));
    }
    return bytes;
}
std::string encodeHex(const std::vector<std::uint8_t>& bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(bytes.size() * 2);
    for (const auto byte : bytes) {
        hex.push_back(digits[byte >> 4]);
        hex.push_back(digits[byte & 15]);
    }
    return hex;
}
}
EnvelopeRepository::EnvelopeRepository(DatabasePool& databasePool) : databasePool_(databasePool) {}
NewMessageResult EnvelopeRepository::saveNewMessage(
    const boost::uuids::uuid& user_id, const boost::uuids::uuid& sender_device_id,
    const NewTextMessageRequest& request) {
    backend::logging::Scope operationLog{"EnvelopeRepository", "saveNewMessage"};
    const std::string userId = boost::uuids::to_string(user_id);
    const std::string senderId = boost::uuids::to_string(sender_device_id);
    const std::string recipientId = boost::uuids::to_string(request.recipient_device_id);
    const std::string messageId = boost::uuids::to_string(request.message_id);
    const std::string packetHex = encodeHex(request.packet);
    // 附件描述由客户端在 packet 内加密；兼容响应中的外层列表统一为空。
    const std::vector<boost::uuids::uuid> attachmentIds;
    ConnectionLease lease(databasePool_);
    return lease.connection().withTransaction([&]() -> NewMessageResult {
        // 同一设备对的序号、幂等判定与 INSERT 必须共享事务锁；提交前不得发送在线通知。
        auto isolation = lease.connection().execute("SET TRANSACTION ISOLATION LEVEL READ COMMITTED");
        lockMessage(lease, userId, messageId);
        lockDevicePair(lease, senderId, recipientId);
        const std::string deviceParameters[] = {userId, senderId, recipientId};
        // Row locks hold account/device authorization valid until commit.
        auto devices = lease.connection().execute(R"(
            SELECT ud.device_id, ud.user_id
            FROM app.user_devices AS ud
            JOIN app.users AS u ON u.id = ud.user_id
            WHERE ud.device_id IN ($2::uuid, $3::uuid)
              AND ud.status = 'active' AND u.is_active = TRUE
              AND (ud.device_id <> $2::uuid OR ud.user_id = $1::uuid)
            ORDER BY ud.device_id
            FOR SHARE OF ud, u
        )", deviceParameters);
        if (devices.rowCount() != 2) {
            return {NewMessageStatus::PermissionDenied};
        }
        std::string recipientUserId;
        for (std::size_t i = 0; i < devices.rowCount(); ++i) {
            if (devices.value(i, 0) == recipientId) {
                recipientUserId = std::string{devices.value(i, 1)};
            }
        }
        if (recipientUserId.empty()) {
            return {NewMessageStatus::PermissionDenied};
        }
        // Different active devices of the same account need no friendship row.
        // Device ownership and account activity remain checked under row locks above.
        if (recipientUserId != userId) {
            const std::string friendshipParameters[] = {userId, recipientUserId};
            auto friendships = lease.connection().execute(R"(
            SELECT fr.user_id
            FROM app.friend_relation AS fr
            WHERE (fr.user_id = $1::uuid AND fr.friend_id = $2::uuid)
               OR (fr.user_id = $2::uuid AND fr.friend_id = $1::uuid)
            ORDER BY fr.user_id, fr.friend_id
            FOR SHARE OF fr
            )",  friendshipParameters);
            if (friendships.rowCount() != 2) {
                return {NewMessageStatus::PermissionDenied};
            }
        }
        // 撤回后即使原信封已删除，也不能让旧发送任务重新写入。
        if (wasRevoked(lease, userId, messageId)) return {NewMessageStatus::Conflict};
        const std::string lookupParameters[] = {senderId, recipientId, messageId};
        auto existing = lease.connection().execute(R"(
            SELECT envelope_id, seq, protocol_version, encode(packet, 'hex'),
                   floor(EXTRACT(EPOCH FROM created_at) * 1000)::bigint
            FROM app.message_envelopes
            WHERE sender_device_id = $1::uuid
              AND recipient_device_id = $2::uuid AND message_id = $3::uuid
        )", lookupParameters);
        if (existing.rowCount() != 0) {
            if (existing.value(0, 2) != request.protocol_version ||
                existing.value(0, 3) != packetHex) {
                return {NewMessageStatus::Conflict};
            }
            return {NewMessageStatus::Duplicate_request, Envelope{
                .envelope_id = boost::uuids::string_generator{}(std::string{existing.value(0, 0)}),
                .message_id = request.message_id,
                .sender_device_id = sender_device_id,
                .recipient_device_id = request.recipient_device_id,
                .protocol_version = request.protocol_version,
                .packet = request.packet,
                .seq = parseSeq(existing.value(0, 1)),
                .created_at_ms = parseCreatedAt(existing.value(0, 4)),
                .attachment_ids = attachmentIds
            }};
        }
        const std::string insertParameters[] = {
            senderId, recipientId, messageId, request.protocol_version, packetHex
        };
        auto inserted = lease.connection().execute(R"(
            INSERT INTO app.message_envelopes (
                message_id, sender_device_id, recipient_device_id,
                protocol_version, packet, seq
            )
            SELECT $3::uuid, $1::uuid, $2::uuid, $4::text,
                   decode($5::text, 'hex'), COALESCE(MAX(seq), 0) + 1
            FROM app.message_envelopes
            WHERE LEAST(sender_device_id, recipient_device_id) = LEAST($1::uuid, $2::uuid)
              AND GREATEST(sender_device_id, recipient_device_id) = GREATEST($1::uuid, $2::uuid)
            RETURNING envelope_id, seq, floor(EXTRACT(EPOCH FROM created_at) * 1000)::bigint
        )",  insertParameters);
        if (inserted.rowCount() != 1) {
            throw std::runtime_error("Insert returned unexpected row count");
        }
        return {NewMessageStatus::Success, Envelope{
            .envelope_id = boost::uuids::string_generator{}(std::string{inserted.value(0, 0)}),
            .message_id = request.message_id,
            .sender_device_id = sender_device_id,
            .recipient_device_id = request.recipient_device_id,
            .protocol_version = request.protocol_version,
            .packet = request.packet,
            .seq = parseSeq(inserted.value(0, 1)),
            .created_at_ms = parseCreatedAt(inserted.value(0, 2)),
            .attachment_ids = attachmentIds
        }};
    }); // withTransaction commits before returning the result to Service.
}

std::optional<EnvelopePage> EnvelopeRepository::syncEnvelopeRecord(
    const boost::uuids::uuid& user_id, const SyncEnvelopeRequest& request) {
    backend::logging::Scope operationLog{"EnvelopeRepository", "syncEnvelopeRecord"};
    if (user_id.is_nil() || request.device_id.is_nil() || request.cursors.size() > 1000) {
        throw std::invalid_argument("Invalid synchronization request");
    }
    auto cursors = nlohmann::json::array();
    std::set<std::string> seen;
    for (const auto& cursor : request.cursors) {
        const auto peer = boost::uuids::to_string(cursor.peer_device_id);
        if (cursor.peer_device_id.is_nil() || cursor.peer_device_id == request.device_id ||
            cursor.after_seq < 0 || !seen.insert(peer).second) {
            throw std::invalid_argument("Invalid or duplicate synchronization cursor");
        }
        cursors.push_back({{"peer_device_id", peer}, {"after_seq", cursor.after_seq}});
    }
    const auto deviceId = boost::uuids::to_string(request.device_id);
    ConnectionLease lease{databasePool_};
    return lease.connection().withTransaction([&]() -> std::optional<EnvelopePage> {
        const std::string deviceParameters[] = {boost::uuids::to_string(user_id), deviceId};
        auto device = lease.connection().execute(R"(
            SELECT ud.device_id
            FROM app.user_devices AS ud
            JOIN app.users AS u ON u.id = ud.user_id
            WHERE ud.user_id = $1::uuid AND ud.device_id = $2::uuid
              AND ud.status = 'active' AND u.is_active = TRUE
            FOR SHARE OF ud, u
        )", deviceParameters);
        if (device.rowCount() == 0) {
            return std::nullopt; // Authorization denied, distinct from an empty page.
        }
        // 游标为对端设备水位；无游标设备从 0 开始。分页还受编码后响应大小限制。
        constexpr std::size_t pageSize = 100;
        // Bound the eventual Base64 JSON reply, not just the number of records.
        constexpr std::size_t pageWireBudget = 512 * 1024;
        const std::string parameters[] = {deviceId, cursors.dump(), std::to_string(pageSize + 1)};
        auto result = lease.connection().execute(R"(
            WITH client_cursors AS (
                SELECT peer_device_id, after_seq
                FROM jsonb_to_recordset($2::jsonb)
                    AS cursor_record(peer_device_id uuid, after_seq bigint)
            )
            SELECT env.envelope_id, env.message_id, env.sender_device_id,
                   env.recipient_device_id, env.protocol_version,
                   encode(env.packet, 'hex') AS packet_hex, env.seq,
                   floor(EXTRACT(EPOCH FROM env.created_at) * 1000)::bigint,
                   COALESCE(env.event_type, 'message'), env.target_message_id
            FROM app.message_envelopes AS env
            LEFT JOIN client_cursors AS cursor
                ON cursor.peer_device_id = env.sender_device_id
            -- Same-account and friend envelopes share this device-scoped inbox.
            -- Never broaden this to a user-wide query: other devices have other keys.
            WHERE env.recipient_device_id = $1::uuid
              AND env.seq > COALESCE(cursor.after_seq, 0::bigint)
            ORDER BY env.sender_device_id, env.seq, env.envelope_id
            LIMIT $3::bigint
        )", parameters);
        EnvelopePage page;
        page.envelopes.reserve(std::min(result.rowCount(), pageSize));
        std::size_t estimatedWireBytes = 0;
        for (std::size_t row = 0; row < result.rowCount(); ++row) {
            if (page.envelopes.size() == pageSize) {
                page.has_more = true;
                break;
            }
            const bool revoke = result.value(row, 8) == "revoke";
            std::vector<std::uint8_t> packet;
            if (!revoke) packet = decodePacketHex(result.value(row, 5));
            const std::size_t estimatedRecordBytes = 4 * ((packet.size() + 2) / 3) + 2048;
            if (estimatedRecordBytes > pageWireBudget - estimatedWireBytes) {
                page.has_more = true;
                break;
            }
            std::vector<boost::uuids::uuid> attachmentIds;
            page.envelopes.push_back(Envelope{
                .envelope_id = boost::uuids::string_generator{}(std::string{result.value(row, 0)}),
                .message_id = boost::uuids::string_generator{}(std::string{result.value(row, 1)}),
                .sender_device_id = boost::uuids::string_generator{}(std::string{result.value(row, 2)}),
                .recipient_device_id = boost::uuids::string_generator{}(std::string{result.value(row, 3)}),
                .protocol_version = revoke ? std::string{} : std::string{result.value(row, 4)},
                .packet = std::move(packet),
                .seq = parseSeq(result.value(row, 6)),
                .created_at_ms = parseCreatedAt(result.value(row, 7)),
                .attachment_ids = std::move(attachmentIds),
                .event_type = revoke ? "revoke" : "message",
                .target_message_id = revoke
                    ? boost::uuids::string_generator{}(std::string{result.value(row, 9)})
                    : boost::uuids::uuid{}
            });
            estimatedWireBytes += estimatedRecordBytes;
        }
        return page;
    });
}

std::optional<std::vector<boost::uuids::uuid>> EnvelopeRepository::ackEnvelopes(
    const boost::uuids::uuid& user_id, const AckEnvelopeRequest& request) {
    backend::logging::Scope operationLog{"EnvelopeRepository", "ackEnvelopes"};
    if (user_id.is_nil() || request.device_id.is_nil() ||
        request.envelope_ids.empty() || request.envelope_ids.size() > 100) {
        throw std::invalid_argument("Invalid acknowledgment request");
    }
    std::set<std::string> seen;
    std::string ids = "{";
    for (const auto& id : request.envelope_ids) {
        const auto text = boost::uuids::to_string(id);
        if (id.is_nil() || !seen.insert(text).second)
            throw std::invalid_argument("Invalid or duplicate envelope identifier");
        if (ids.size() > 1) ids += ',';
        ids += text;
    }
    ids += '}';
    ConnectionLease lease{databasePool_};
    std::vector<std::size_t> revokeDeliveries;
    auto resultIds = lease.connection().withTransaction([&]() -> std::optional<std::vector<boost::uuids::uuid>> {
        const std::string deviceParameters[] = {
            boost::uuids::to_string(user_id), boost::uuids::to_string(request.device_id)};
        auto device = lease.connection().execute(R"(
            SELECT ud.device_id
            FROM app.user_devices AS ud
            JOIN app.users AS u ON u.id = ud.user_id
            WHERE ud.user_id = $1::uuid AND ud.device_id = $2::uuid
              AND ud.status = 'active' AND u.is_active = TRUE
            FOR SHARE OF ud, u
        )", deviceParameters);
        if (device.rowCount() == 0) return std::nullopt;
        const std::string parameters[] = {deviceParameters[1], ids};
        auto result = lease.connection().execute(R"(
            UPDATE app.message_envelopes
            SET received_at = COALESCE(received_at, CURRENT_TIMESTAMP)
            WHERE recipient_device_id = $1::uuid
              AND envelope_id = ANY($2::uuid[])
            RETURNING envelope_id, COALESCE(event_type, 'message')
        )", parameters);
        std::vector<boost::uuids::uuid> acknowledged;
        acknowledged.reserve(result.rowCount());
        for (std::size_t row = 0; row < result.rowCount(); ++row) {
            acknowledged.push_back(boost::uuids::string_generator{}(std::string{result.value(row, 0)}));
            if (result.value(row, 1) == "revoke")
                revokeDeliveries.push_back(std::hash<std::string_view>{}(result.value(row, 0)));
        }
        return acknowledged;
    }); // Reply only after commit; retries preserve the original received_at.
    for (const auto delivery : revokeDeliveries)
        backend::logging::Logger::write(backend::logging::Level::Info, "EnvelopeRepository",
            "revoke_ack_committed", {{"code", delivery}});
    return resultIds;
}

std::optional<std::vector<Envelope>> EnvelopeRepository::deleteEnvelope(const boost::uuids::uuid& user_id,
    const boost::uuids::uuid& sender_device_id, const boost::uuids::uuid& target_message_id,
    const std::string& operation_id) {
    using namespace backend::logging;
    backend::logging::Scope operationLog{"EnvelopeRepository", "deleteEnvelope"};
    if (user_id.is_nil() || sender_device_id.is_nil() || target_message_id.is_nil()) return std::nullopt;
    const auto userId = boost::uuids::to_string(user_id);
    const auto senderId = boost::uuids::to_string(sender_device_id);
    const auto targetId = boost::uuids::to_string(target_message_id);
    const char* stage = "connection";
    try {
        ConnectionLease lease(databasePool_);
        stage = "begin";
        return lease.connection().withTransaction([&]() -> std::optional<std::vector<Envelope>> {
            auto isolation = lease.connection().execute("SET TRANSACTION ISOLATION LEVEL READ COMMITTED");
            stage = "message_lock";
            lockMessage(lease, userId, targetId);
            stage = "device_check";
            const std::string deviceParams[] = {userId, senderId};
            auto device = lease.connection().execute(R"(
                SELECT 1 FROM app.user_devices d JOIN app.users u ON u.id = d.user_id
                WHERE d.user_id = $1::uuid AND d.device_id = $2::uuid
                  AND d.status = 'active' AND u.is_active
                FOR SHARE OF d, u
            )", deviceParams);
            if (device.rowCount() == 0) {
                Logger::write(Level::Warn, "EnvelopeRepository", "revoke_rejected",
                    {{"operation_id", operation_id}, {"reason", "device_unavailable"}});
                return std::nullopt;
            }
            stage = "duplicate_check";
            if (wasRevoked(lease, userId, targetId)) {
                stage = "commit";
                return std::vector<Envelope>{};
            }
            stage = "find_originals";

            // 只允许撤回本账号发出的普通消息，跨设备撤回时也通知原发送设备。
            const std::string params[] = {userId, targetId};
            auto originals = lease.connection().execute(R"(
                SELECT e.sender_device_id, e.recipient_device_id
                FROM app.message_envelopes e
                JOIN app.user_devices d ON d.device_id = e.sender_device_id
                WHERE d.user_id = $1::uuid AND e.message_id = $2::uuid
                  AND COALESCE(e.event_type, 'message') = 'message'
                ORDER BY e.envelope_id
                FOR UPDATE OF e
            )", params);
            if (originals.rowCount() == 0) {
                Logger::write(Level::Warn, "EnvelopeRepository", "revoke_rejected",
                    {{"operation_id", operation_id}, {"reason", "not_found_or_not_author"}});
                return std::nullopt;
            }
            stage = "pair_lock";
            // 沿原设备对追加事件，避免跨设备撤回后原设备对的 MAX(seq) 回退。
            std::set<std::pair<std::string, std::string>> routes;
            std::set<std::pair<std::string, std::string>> pairs;
            for (std::size_t i = 0; i < originals.rowCount(); ++i) {
                const std::string origin{originals.value(i, 0)};
                const std::string recipient{originals.value(i, 1)};
                routes.emplace(origin, recipient);
                if (origin != senderId) routes.emplace(senderId, origin);
            }
            // 按统一顺序锁设备对，避免两个跨设备撤回反向取锁。
            for (const auto& [from, to] : routes) pairs.emplace(std::minmax(from, to));
            // 撤回一次可能触及多对设备。按固定顺序获取设备对锁可减少两个并发撤回彼此等待的机会。
            for (const auto& [first, second] : pairs) lockDevicePair(lease, first, second);

            // 同一撤回事件共享 message_id，每条投递路径单独生成 envelope_id 和 seq。
            Logger::write(Level::Info, "EnvelopeRepository", "revoke_routes",
                {{"operation_id", operation_id}, {"rows", originals.rowCount()}, {"count", routes.size()}});
            stage = "event_id";
            auto event = lease.connection().execute("SELECT gen_random_uuid()");
            const std::string eventId{event.value(0, 0)};
            std::vector<Envelope> events;
            events.reserve(routes.size());
            for (const auto& [from, to] : routes) {
                const std::string eventParams[] = {from, to, eventId, targetId};
                // 保留原投递路径并分配新序号。即使客户端从未收到原文，也能用 target_message_id 处理撤回。
                stage = "insert_event";
                auto inserted = lease.connection().execute(R"(
                    INSERT INTO app.message_envelopes (
                        sender_device_id, recipient_device_id, message_id, target_message_id,
                        event_type, protocol_version, packet, seq
                    )
                    SELECT $1::uuid, $2::uuid, $3::uuid, $4::uuid,
                           'revoke', NULL, NULL, COALESCE(MAX(seq), 0) + 1
                    FROM app.message_envelopes
                    WHERE LEAST(sender_device_id, recipient_device_id) = LEAST($1::uuid, $2::uuid)
                      AND GREATEST(sender_device_id, recipient_device_id) = GREATEST($1::uuid, $2::uuid)
                    RETURNING envelope_id, seq, floor(EXTRACT(EPOCH FROM created_at) * 1000)::bigint
                )", eventParams);
                if (inserted.rowCount() != 1) throw std::runtime_error("Missing revoke envelope");
                stage = "read_event";
                auto& envelope = events.emplace_back();
                envelope.envelope_id = boost::uuids::string_generator{}(std::string{inserted.value(0, 0)});
                envelope.message_id = boost::uuids::string_generator{}(eventId);
                envelope.sender_device_id = boost::uuids::string_generator{}(from);
                envelope.recipient_device_id = boost::uuids::string_generator{}(to);
                envelope.seq = parseSeq(inserted.value(0, 1));
                envelope.created_at_ms = parseCreatedAt(inserted.value(0, 2));
                envelope.event_type = "revoke";
                envelope.target_message_id = target_message_id;
            }

            stage = "delete_originals";
            auto removed = lease.connection().execute(R"(
                DELETE FROM app.message_envelopes e USING app.user_devices d
                WHERE d.device_id = e.sender_device_id AND d.user_id = $1::uuid
                  AND e.message_id = $2::uuid AND COALESCE(e.event_type, 'message') = 'message'
                RETURNING e.envelope_id
            )", params);
            if (removed.rowCount() != originals.rowCount())
                throw std::runtime_error("Unexpected number of deleted envelopes");
            stage = "commit";
            return events;
        });
    } catch (const DatabaseError& error) {
        Logger::write(Level::Error, "EnvelopeRepository", "revoke_database_error",
            {{"operation_id", operation_id}, {"operation", stage}, {"code", error.code()},
             {"kind", static_cast<int>(error.kind())}});
        throw;
    } catch (...) {
        Logger::write(Level::Error, "EnvelopeRepository", "revoke_transaction_error",
            {{"operation_id", operation_id}, {"operation", stage}});
        throw;
    }
}
