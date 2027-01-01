//
// Created by yangb on 2026/11/25.
//

#include "service/CallService.h"
#include "common/Logger.h"
#include <stdexcept>

CallService::CallService(CallRepository& repository) : repository_(repository) {}

boost::uuids::uuid CallService::createCallRecord(const boost::uuids::uuid& caller_id,
    const boost::uuids::uuid& receiver_id, const std::string& call_type) {
    backend::logging::Scope operationLog{"CallService", "createCallRecord"};
    if (caller_id.is_nil() || receiver_id.is_nil())
        throw std::invalid_argument("Call participants must be non-nil UUIDs");
    if (call_type != "audio" && call_type != "video")
        throw std::invalid_argument("call_type must be audio or video");
    return repository_.createCallRecord(caller_id, receiver_id, call_type);
}

std::vector<CallReceiverDevice> CallService::findReceiverDevices(const boost::uuids::uuid& user_id) {
    backend::logging::Scope operationLog{"CallService", "findReceiverDevices"};
    if (user_id.is_nil()) throw std::invalid_argument("Receiver must be a non-nil UUID");
    return repository_.findReceiverDevices(user_id);
}

// 此处检查的是最终落库快照。若新增结束原因，需同步核对允许值和数据库约束。
bool CallService::finishCall(const CallEndRecord& record) {
    backend::logging::Scope operationLog{"CallService", "finishCall"};
    if (record.call_id.is_nil() || record.caller_id.is_nil() || record.receiver_id.is_nil() ||
        record.duration.count() < 0 || record.ended_at.time_since_epoch().count() <= 0 ||
        (record.connected_at && *record.connected_at > record.ended_at) ||
        (record.end_reason != "cancelled" && record.end_reason != "refused" && record.end_reason != "hangup" &&
         record.end_reason != "timeout" && record.end_reason != "probe_timeout"))
        throw std::invalid_argument("Invalid call end record");
    return repository_.finishCall(record);
}

std::optional<CallStateResult> CallService::queryEndedCall(const boost::uuids::uuid& call_id,
    const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id) {
    backend::logging::Scope operationLog{"CallService", "queryEndedCall"};
    if (call_id.is_nil() || user_id.is_nil() || device_id.is_nil())
        throw std::invalid_argument("Call query identifiers must be non-nil UUIDs");
    return repository_.queryEndedCall(call_id, user_id, device_id);
}
