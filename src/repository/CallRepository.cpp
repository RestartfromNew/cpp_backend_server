//
// Created by yangb on 2026/11/25.
//

#include "repository/CallRepository.h"
#include "common/Logger.h"
#include "databases/ConnectionLease.h"
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <stdexcept>

CallRepository::CallRepository(DatabasePool& pool) : pool_(pool) {}

boost::uuids::uuid CallRepository::createCallRecord(const boost::uuids::uuid& caller_id,
    const boost::uuids::uuid& receiver_id, const std::string& call_type) {
    backend::logging::Scope operationLog{"CallRepository", "createCallRecord"};
    const auto call_id = boost::uuids::random_generator{}();
    const std::string parameters[] = {boost::uuids::to_string(call_id),
        boost::uuids::to_string(caller_id), boost::uuids::to_string(receiver_id), call_type};
    ConnectionLease lease{pool_};
    // 单条 INSERT 使用数据库自动提交；结束时间、接通时间保持 NULL，时长使用表默认值。
    auto result = lease.connection().execute(R"(
        INSERT INTO app.call_records (call_id, caller_id, receiver_id, call_type)
        VALUES ($1::uuid, $2::uuid, $3::uuid, $4::text)
        RETURNING call_id
    )", parameters);
    if (result.rowCount() != 1) throw std::runtime_error("Call record insert failed");
    return boost::uuids::string_generator{}(std::string{result.value(0, 0)});
}

// 一台设备可能对应多条安装绑定。设备级的 WebSocket 路由和安装级的 VoIP 路由粒度不同。
std::vector<CallReceiverDevice> CallRepository::findReceiverDevices(const boost::uuids::uuid& user_id) {
    backend::logging::Scope operationLog{"CallRepository", "findReceiverDevices"};
    if (user_id.is_nil()) throw std::invalid_argument("Receiver must be a non-nil UUID");
    const std::string parameters[] = {boost::uuids::to_string(user_id)};
    ConnectionLease lease{pool_};
    // LEFT JOIN保留没有有效VoIP绑定的设备；两种环境均返回。
    const auto result = lease.connection().execute(R"(
        SELECT d.device_id, b.installation_id, b.binding_id, b.environment,
               b.token, b.revision,
               floor(EXTRACT(EPOCH FROM b.updated_at) * 1000000)::bigint
        FROM app.user_devices AS d
        JOIN app.users AS u ON u.id = d.user_id
        LEFT JOIN (
            app.push_bindings AS b
            JOIN app.installations AS i
              ON i.installation_id = b.installation_id AND i.state = 'active'
        ) ON b.device_id = d.device_id AND b.user_id = d.user_id
             AND b.push_kind = 'voip' AND b.state = 'active'
        WHERE d.user_id = $1::uuid AND d.status = 'active' AND u.is_active = TRUE
        ORDER BY d.device_id, b.installation_id, b.environment
    )", parameters);
    std::vector<CallReceiverDevice> devices;
    for (std::size_t row = 0; row < result.rowCount(); ++row) {
        const auto device_id = boost::uuids::string_generator{}(std::string{result.value(row, 0)});
        if (devices.empty() || devices.back().device_id != device_id)
            devices.push_back(CallReceiverDevice{device_id, {}});
        if (result.isNull(row, 1)) continue; // 该设备没有有效绑定。
        BindingRecord binding{};
        binding.device_id = device_id;
        binding.user_id = user_id;
        binding.installation_id = boost::uuids::string_generator{}(std::string{result.value(row, 1)});
        binding.binding_id = boost::uuids::string_generator{}(std::string{result.value(row, 2)});
        const auto environment = result.value(row, 3);
        if (environment == "sandbox") binding.environment = Environment::sandbox;
        else if (environment == "production") binding.environment = Environment::production;
        else throw std::runtime_error("Invalid binding database environment");
        binding.apns_token = std::string{result.value(row, 4)};
        binding.revision = std::stoll(std::string{result.value(row, 5)});
        binding.updated_at = std::chrono::system_clock::time_point{
            std::chrono::duration_cast<std::chrono::system_clock::duration>(
                std::chrono::microseconds{std::stoll(std::string{result.value(row, 6)})})};
        binding.push_kind = PushKind::voip;
        binding.state = bindingState::active;
        binding.installation_state = InstallationState::active;
        devices.back().voip_bindings.push_back(std::move(binding));
    }
    return devices; // 没有有效设备返回空列表；数据库错误继续抛出。
}

bool CallRepository::finishCall(const CallEndRecord& record) {
    backend::logging::Scope operationLog{"CallRepository", "finishCall"};
    const auto ended_us = std::chrono::duration_cast<std::chrono::microseconds>(
        record.ended_at.time_since_epoch()).count();
    std::string connected_us;
    if (record.connected_at) {
        connected_us = std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
            record.connected_at->time_since_epoch()).count());
    }
    const std::string parameters[] = {
        boost::uuids::to_string(record.call_id), boost::uuids::to_string(record.caller_id),
        boost::uuids::to_string(record.receiver_id), std::to_string(ended_us),
        connected_us, std::to_string(record.duration.count()), record.end_reason};
    ConnectionLease lease{pool_};
    // 参数化单条UPDATE自动提交；相同任务重试可成功，不覆盖另一份已保存的结束结果。
    const auto result = lease.connection().execute(R"(
        UPDATE app.call_records
        SET ended_at = TIMESTAMPTZ 'epoch' + $4::bigint * INTERVAL '1 microsecond',
            connected_at = COALESCE(connected_at,
                TIMESTAMPTZ 'epoch' + NULLIF($5::text, '')::bigint * INTERVAL '1 microsecond'),
            duration_seconds = $6::bigint,
            end_reason = $7::text
        WHERE call_id = $1::uuid AND caller_id = $2::uuid AND receiver_id = $3::uuid
          AND (ended_at IS NULL OR (
              ended_at = TIMESTAMPTZ 'epoch' + $4::bigint * INTERVAL '1 microsecond'
              AND duration_seconds = $6::bigint AND end_reason = $7::text))
        RETURNING call_id
    )", parameters);
    return result.rowCount() == 1;
}

std::optional<CallStateResult> CallRepository::queryEndedCall(const boost::uuids::uuid& call_id,
    const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id) {
    backend::logging::Scope operationLog{"CallRepository", "queryEndedCall"};
    const std::string parameters[] = {boost::uuids::to_string(call_id),
        boost::uuids::to_string(user_id), boost::uuids::to_string(device_id)};
    ConnectionLease lease{pool_};
    const auto result = lease.connection().execute(R"(
        SELECT c.call_id, c.caller_id, c.receiver_id, c.call_type,
               floor(EXTRACT(EPOCH FROM c.started_at) * 1000000)::bigint,
               floor(EXTRACT(EPOCH FROM c.connected_at) * 1000000)::bigint,
               floor(EXTRACT(EPOCH FROM c.ended_at) * 1000000)::bigint,
               c.duration_seconds, c.end_reason
        FROM app.call_records c
        WHERE c.call_id = $1::uuid AND c.ended_at IS NOT NULL
          AND (c.caller_id = $2::uuid OR c.receiver_id = $2::uuid)
          AND EXISTS (
              SELECT 1 FROM app.user_devices d JOIN app.users u ON u.id = d.user_id
              WHERE d.device_id = $3::uuid AND d.user_id = $2::uuid
                AND d.status = 'active' AND u.is_active = TRUE
          )
    )", parameters);
    if (result.rowCount() == 0) return std::nullopt;
    CallStateResult record{};
    record.call_id = boost::uuids::string_generator{}(std::string{result.value(0, 0)});
    record.caller_id = boost::uuids::string_generator{}(std::string{result.value(0, 1)});
    record.receiver_id = boost::uuids::string_generator{}(std::string{result.value(0, 2)});
    record.call_type = std::string{result.value(0, 3)};
    record.call_state = CallState::CallEnded;
    record.reconnecting = false;
    record.started_at = std::chrono::system_clock::time_point{
        std::chrono::duration_cast<std::chrono::system_clock::duration>(
            std::chrono::microseconds{std::stoll(std::string{result.value(0, 4)})})};
    if (!result.isNull(0, 5)) {
        record.connected_at = std::chrono::system_clock::time_point{
            std::chrono::duration_cast<std::chrono::system_clock::duration>(
                std::chrono::microseconds{std::stoll(std::string{result.value(0, 5)})})};
    }
    record.ended_at = std::chrono::system_clock::time_point{
        std::chrono::duration_cast<std::chrono::system_clock::duration>(
            std::chrono::microseconds{std::stoll(std::string{result.value(0, 6)})})};
    record.duration = std::chrono::seconds{std::stoll(std::string{result.value(0, 7)})};
    if (!result.isNull(0, 8)) record.end_reason = std::string{result.value(0, 8)};
    return record;
}
