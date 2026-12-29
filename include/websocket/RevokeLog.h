#pragma once

#include "common/Logger.h"
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace backend::logging {
// 仅关联同一进程中的投递日志，不将内部跟踪字段放进客户端报文。
inline void logRevokeDelivery(const nlohmann::json& frame, const char* outcome,
                              std::string_view operation = {}, Level level = Level::Info) noexcept {
    const auto envelope = frame.find("envelope");
    if (envelope == frame.end()) return;
    const auto type = envelope->find("event_type");
    if (type == envelope->end() || *type != "revoke") return;
    const auto id = envelope->find("envelope_id");
    if (id == envelope->end() || !id->is_string()) return;
    const auto delivery = std::hash<std::string_view>{}(id->get_ref<const std::string&>());
    Logger::write(level, "websocket", "revoke_delivery",
        {{"operation_id", operation}, {"outcome", outcome}, {"code", delivery}});
}
}
