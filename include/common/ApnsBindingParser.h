/**
 * @file
 * @brief Decode cached APNs hash fields into a binding snapshot.
 * @note Redis 字段是字符串。解析成功后还要检查设备、渠道、绑定状态和更新标记。
 */
#pragma once
#include "domain/ApnsBinding.h"
#include <boost/uuid/string_generator.hpp>
#include <charconv>
#include <optional>
#include <stdexcept>
#include <unordered_map>

namespace backend::apns {
// 将Redis Hash转换成domain对象；不访问Redis/数据库，也不代表已经取得发送授权。
// 空Hash、缺字段或格式错误返回nullopt，调用方应按缓存缺失/损坏处理。
inline std::optional<BindingRecord> parseBindingHash(
    const std::unordered_map<std::string, std::string>& fields) {
    const auto field = [&](const char* name) -> const std::string* {
        const auto it = fields.find(name);
        return it == fields.end() ? nullptr : &it->second;
    };
    BindingRecord record{};
    const auto uuid = [&](const char* name, boost::uuids::uuid& output) {
        const auto text = field(name);
        if (!text || text->size() != 36 || (*text)[8] != '-' || (*text)[13] != '-' ||
            (*text)[18] != '-' || (*text)[23] != '-') return false;
        try {
            output = boost::uuids::string_generator{}(*text);
            return !output.is_nil();
        } catch (const std::invalid_argument&) { return false; }
          catch (const std::runtime_error&) { return false; }
    };
    if (!uuid("installation_id", record.installation_id) || !uuid("binding_id", record.binding_id) ||
        !uuid("user_id", record.user_id) || !uuid("device_id", record.device_id)) return std::nullopt;
    const auto environment = field("environment");
    if (!environment) return std::nullopt;
    if (*environment == "sandbox") record.environment = Environment::sandbox;
    else if (*environment == "production") record.environment = Environment::production;
    else return std::nullopt;
    const auto kind = field("push_kind");
    if (!kind) return std::nullopt;
    if (*kind == "alert") record.push_kind = PushKind::alert;
    else if (*kind == "voip") record.push_kind = PushKind::voip;
    else return std::nullopt;
    const auto state = field("state");
    if (!state) return std::nullopt;
    if (*state == "active") record.state = bindingState::active;
    else if (*state == "disabled") record.state = bindingState::disabled;
    else if (*state == "invalid") record.state = bindingState::invalid;
    else return std::nullopt;
    const auto installation_state = field("installation_state");
    // 老缓存没有此字段时不猜测active；调用方需要回查数据库或等待重新发布。
    if (!installation_state) return std::nullopt;
    if (*installation_state == "active") record.installation_state = InstallationState::active;
    else if (*installation_state == "revoked") record.installation_state = InstallationState::revoked;
    else return std::nullopt;
    const auto token = field("token");
    if (!token || token->empty() || token->size() > 1024 || token->size() % 2 != 0 ||
        token->find_first_not_of("0123456789abcdef") != std::string::npos) return std::nullopt;
    record.apns_token = *token;
    const auto number = [&](const char* name, std::int64_t& output) {
        const auto text = field(name);
        if (!text || text->empty() || text->find_first_not_of("0123456789") != std::string::npos) return false;
        const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), output);
        return error == std::errc{} && end == text->data() + text->size();
    };
    std::int64_t seconds{};
    if (!number("revision", record.revision) || record.revision <= 0 || !number("updated_at", seconds))
        return std::nullopt;
    // 缓存保存Unix秒，先检查范围再转换，避免chrono乘法溢出。
    const auto maximum = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::duration::max()).count();
    if (seconds > maximum) return std::nullopt;
    record.updated_at = std::chrono::system_clock::time_point{
        std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::seconds{seconds})};
    return record;
}
} // namespace backend::apns
