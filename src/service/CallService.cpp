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
