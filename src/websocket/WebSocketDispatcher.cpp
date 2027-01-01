#include "common/Logger.h"
#include "websocket/RevokeLog.h"
//
// Created by yangb on 2026/9/30.
//

#include "websocket/WebSocketDispatcher.h"

#include <sodium/utils.h>
#include <charconv>
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <stdexcept>
#include "databases/DatabaseError.h"
#include <limits>
#include <set>
#include <utility>

#include "domain/Call.h"
#include "service/ServiceThreadPool.h"
#include "domain/UploadPermission.h"
namespace {
nlohmann::json serializeRevokeEnvelope(const Envelope& envelope) {
    return {
        {"envelope_id", boost::uuids::to_string(envelope.envelope_id)},
        {"message_id", boost::uuids::to_string(envelope.message_id)},
        {"sender_device_id", boost::uuids::to_string(envelope.sender_device_id)},
        {"recipient_device_id", boost::uuids::to_string(envelope.recipient_device_id)},
        {"event_type", "revoke"},
        {"target_message_id", boost::uuids::to_string(envelope.target_message_id)},
        {"seq", envelope.seq},
        {"created_at", envelope.created_at_ms}
    };
}


nlohmann::json serializeAttachmentIds(const Envelope& envelope) {
    auto ids = nlohmann::json::array();
    for (const auto& id : envelope.attachment_ids) ids.push_back(boost::uuids::to_string(id));
    return ids;
}

std::string encodePacketBase64(const std::vector<std::uint8_t>& bytes) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    encoded.reserve(4 * ((bytes.size() + 2) / 3));
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const auto remaining = bytes.size() - i;
        const std::uint32_t value = (static_cast<std::uint32_t>(bytes[i]) << 16U) |
            (remaining > 1 ? static_cast<std::uint32_t>(bytes[i + 1]) << 8U : 0U) |
            (remaining > 2 ? bytes[i + 2] : 0U);
        encoded.push_back(alphabet[(value >> 18U) & 63U]);
        encoded.push_back(alphabet[(value >> 12U) & 63U]);
        encoded.push_back(remaining > 1 ? alphabet[(value >> 6U) & 63U] : '=');
        encoded.push_back(remaining > 2 ? alphabet[value & 63U] : '=');
    }
    return encoded;
}

const std::string& requireString(
    const nlohmann::json& body,
    const char* field
) {
    const auto value = body.find(field);

    if (value == body.end() || !value->is_string() ||
        value->get_ref<const std::string&>().empty()) {
        throw std::invalid_argument(
            std::string{field} + " must be a non-empty string"
        );
    }

    return value->get_ref<const std::string&>();
}

boost::uuids::uuid requireUuid(
    const nlohmann::json& body,
    const char* field
) {
    const auto& text = requireString(body, field);

    if (text.size() != 36 ||
        text[8] != '-' || text[13] != '-' ||
        text[18] != '-' || text[23] != '-') {
        throw std::invalid_argument(
            std::string{field} + " must be a UUID"
        );
    }

    try {
        return boost::uuids::string_generator{}(text);
    } catch (const std::exception&) {
        throw std::invalid_argument(
            std::string{field} + " must be a UUID"
        );
    }
}

nlohmann::json serializeUploadPermissionResponse(const UploadPermissionResponse& response) {
    const auto* granted = std::get_if<UploadPermissionGranted>(&response.result);
    nlohmann::json json{{"type", "file.upload.request.result"}, {"success", granted != nullptr}};
    if (response.request_id) json["request_id"] = boost::uuids::to_string(*response.request_id);
    if (!granted) {
        const auto& error = std::get<UploadPermissionError>(response.result);
        json["error"] = {{"code", error.code}, {"message", error.message}};
        return json;
    }

    json["attachment_id"] = boost::uuids::to_string(granted->attachment_id);
    json["upload_id"] = boost::uuids::to_string(granted->upload_id);
    json["upload_state"] = granted->upload_state;
    json["expires_at"] = granted->expires_at;
    if (granted->requires_renew) json["requires_renew"] = true;
    if (const auto& credentials = granted->credentials) {
        json["upload_url"] = credentials->upload_url;
        json["upload_token"] = credentials->upload_token;
        json["credential_version"] = credentials->credential_version;
        json["method"] = "PUT";
        json["required_headers"] = {{"Content-Type", "application/octet-stream"}};
    }
    return json;
}

std::optional<UploadPermissionRequest> parseUploadPermission(
    const nlohmann::json& payload, const WebSocketDispatcher::Reply& reply) {
    UploadPermissionRequest parsed;
    try {
        parsed.client_request_id = requireUuid(payload, "request_id");
        if (parsed.client_request_id.is_nil()) throw std::invalid_argument("request_id must be a non-nil UUID");

        const auto size = payload.find("size_bytes");
        if (size == payload.end() || !size->is_number_integer() ||
            (size->is_number_unsigned() && size->get<std::uint64_t>() > std::numeric_limits<std::int64_t>::max()) ||
            size->get<std::int64_t>() <= 0) {
            throw std::invalid_argument("size_bytes must be a positive integer within BIGINT range");
        }
        parsed.expected_size_bytes = size->get<std::int64_t>();

        if (payload.contains("sha256_hex")) {
            const auto& hex = requireString(payload, "sha256_hex");
            if (hex.size() != 64) throw std::invalid_argument("sha256_hex must contain 64 hexadecimal characters");
            auto& digest = parsed.expected_sha256.emplace();
            for (std::size_t i = 0; i < digest.size(); ++i) {
                const char* first = hex.data() + i * 2;
                const auto result = std::from_chars(first, first + 2, digest[i], 16);
                if (result.ec != std::errc{} || result.ptr != first + 2) {
                    throw std::invalid_argument("sha256_hex must contain 64 hexadecimal characters");
                }
            }
        }
        return parsed;
    } catch (const std::invalid_argument& error) {
        UploadPermissionResponse response{std::nullopt, UploadPermissionError{"invalid_request", error.what()}};
        if (!parsed.client_request_id.is_nil()) response.request_id = parsed.client_request_id;
        reply(serializeUploadPermissionResponse(response));
        return std::nullopt;
    }
}

std::vector<std::uint8_t> requirePacket(
    const nlohmann::json& body
) {
    const auto& encoded = requireString(body, "packet_base64");

    constexpr std::size_t maxPacketBytes = 64 * 1024;
    constexpr std::size_t maxEncodedBytes =
        4 * ((maxPacketBytes + 2) / 3);

    if (encoded.size() > maxEncodedBytes ||
        encoded.size() % 4 != 0) {
        throw std::invalid_argument(
            "packet_base64 is invalid or exceeds 64 KiB"
        );
    }

    std::vector<std::uint8_t> packet(maxPacketBytes);
    std::size_t decodedLength = 0;
    const char* end = nullptr;

    const int result = sodium_base642bin(
        packet.data(),
        packet.size(),
        encoded.data(),
        encoded.size(),
        nullptr,             // 不忽略空格等字符
        &decodedLength,
        &end,
        sodium_base64_VARIANT_ORIGINAL
    );

    if (result != 0 ||
        end != encoded.data() + encoded.size() ||
        decodedLength == 0) {
        throw std::invalid_argument(
            "packet_base64 must contain valid non-empty Base64"
        );
    }

    packet.resize(decodedLength);
    return packet;
}

const char* avatarErrorCode(AvatarErrorCode error) {
    switch (error) {
        case AvatarErrorCode::InvalidSize: return "invalid_avatar_dimensions";
        case AvatarErrorCode::ParseFailed: return "invalid_avatar_jpeg";
        case AvatarErrorCode::DataBaseError: return "avatar_save_failed";
        case AvatarErrorCode::DatabaseUnavailable: return "database_unavailable";
        case AvatarErrorCode::DecoderUnavailable: return "avatar_decoder_unavailable";
        case AvatarErrorCode::StorageFailed: return "avatar_storage_failed";
        case AvatarErrorCode::UserUnavailable: return "avatar_user_unavailable";

    }
    return "internal_server_error";
}

nlohmann::json avatarUploadError(const char* code) {
    return {{"type", "user.upload_avatar.result"}, {"success", false}, {"error", {{"code", code}}}};
}

}
enum class WebsocketRouter {
    //发一条新消息
    NewTextMessageTest,
    NewTextMessage,
    SyncEnvelope,
    AckEnvelope,
    UploadAvatar,
    RequestUploadPermission,
    UnKnown,
    RequestCall,
    AnswerCall,
    EndCall,
    NoiseHandshake,
    CallSignal,
    CallConnected,
    ReportMediaState,
    ConfirmCallState,
    DeleteMessage
};
WebsocketRouter parseType(const std::string& type) {
    if (type == "call.requestCall")
        return WebsocketRouter::RequestCall;
    if (type == "chat.newTextMessage_Test")
        return WebsocketRouter::NewTextMessageTest;
    if (type == "chat.newTextMessage")
        return WebsocketRouter::NewTextMessage;
    if (type=="chat.sync.envelope")
        return WebsocketRouter::SyncEnvelope;
    if (type == "chat.envelopes.ack")
        return WebsocketRouter::AckEnvelope;
    if (type == "user.upload_avatar")
        return WebsocketRouter::UploadAvatar;
    if (type == "call.endCall")
        return WebsocketRouter::EndCall;
    if (type == "call.answerCall")
        return WebsocketRouter::AnswerCall;
    if (type == "file.upload.request" || type == "file.upload.permission")
        return WebsocketRouter::RequestUploadPermission;
    if (type == "call.connected")
        return WebsocketRouter::CallConnected;
    if (type == "call.signal")
        return WebsocketRouter::CallSignal;
    if (type == "call.handshake")
        return WebsocketRouter::NoiseHandshake;
    if (type == "call.mediaState")
        return WebsocketRouter::ReportMediaState;
    if (type == "call.callState")
        return WebsocketRouter::ConfirmCallState;
    if (type == "chat.deleteMessage")
        return WebsocketRouter::DeleteMessage;
    return WebsocketRouter::UnKnown;
}
WebSocketDispatcher::WebSocketDispatcher(ServiceThreadPool& threadPool, AuthMiddleWare& authMiddleWare, SessionIdentityService& session_identity_service, AvatarUpload avatarUpload, AlertPush alertPush)
    : threadPool_(threadPool), AuthMiddleWare_(authMiddleWare), sessionIdentityService_(session_identity_service), avatarUpload_(std::move(avatarUpload)), alertPush_(std::move(alertPush)) {}
void WebSocketDispatcher::dispatch(const boost::uuids::uuid &session_device_id,const boost::uuids::uuid &session_user_id,nlohmann::json frame,Reply reply, CreateCall createCall, AnswerCall answerCall, EndCall endCall, HandshakeCall handshakeCall, SignalCall signalCall, ConnectedCall connectedCall, ReportMediaState reportMediaState, QueryCallState queryCallState) {

    nlohmann::json payload=std::move(frame["payload"]);
    if (!payload.is_object()) {
        reply(nlohmann::json{
            {"type", "error"},
            {"error", {{"code", "invalid_payload"}}}
        });
        return;
    }

    // 媒体状态上报和重连查询使用外层type + 内层payload格式。
    const auto outer_type = payload.find("type");
    if (outer_type != payload.end() && outer_type->is_string() &&
        (*outer_type == "call.mediaState" || *outer_type == "call.callState")) {
        const auto request_type = outer_type->get<std::string>();
        const auto inner = payload.find("payload");
        if (inner == payload.end() || !inner->is_object()) {
            reply(nlohmann::json{{"type", request_type + ".result"}, {"success", false},
                {"error", {{"code", "invalid_request"}, {"message", "payload must be a JSON object"}}}});
            return;
        }
        nlohmann::json media_payload = *inner;
        media_payload["type"] = request_type;
        payload = std::move(media_payload);
    }

    std::string revokeId;
    if (payload.contains("type") && payload.at("type") == "chat.deleteMessage") {
        using namespace backend::logging;
        try {
            revokeId = boost::uuids::to_string(requireUuid(payload, "request_id"));
        } catch (const std::invalid_argument&) {
            revokeId = "invalid_request_id";
        }
        Logger::write(Level::Info, "dispatcher", "revoke_received", {{"operation_id", revokeId}});
        // 统一覆盖鉴权、设备检查、解析、入队和业务失败，仅读取服务端生成的错误码。
        reply = [send = std::move(reply), revokeId](nlohmann::json response) {
            const auto error = response.find("error");
            if (error != response.end()) {
                Logger::write(Level::Warn, "dispatcher", "revoke_failed",
                    {{"operation_id", revokeId}, {"code", error->value("code", "unknown")}});
            } else if (response.value("type", "") == "Online_Sync") {
                logRevokeDelivery(response, "dispatch", revokeId);
            }
            const bool success = response.value("type", "") == "chat.deleteMessage.result"
                && response.value("success", false);
            send(std::move(response));
            if (success) Logger::write(Level::Info, "dispatcher", "revoke_result_queued", {{"operation_id", revokeId}});
        };
    }
    auto authorization = payload.find("authorization");
    if (authorization == payload.end()) {
        authorization=payload.find("Authorization");
    }
    if (authorization == payload.end() ||
        !authorization->is_string()) {
        reply(nlohmann::json{
            {"type", "error"},
            {"error", {{"code", "missing_authorization"}}}
        });
        return;
        }
    // JWT 本地验证留在入队前；设备关系查库位于各 Task 的 validateSessionRequest 中。
    const auto authResult=AuthMiddleWare_.authenticate(authorization->get_ref<const std::string&>());
    // 认证失败：保存的是 AuthError
    if (std::holds_alternative<AuthError>(authResult.result)) {
        const auto error = std::get<AuthError>(authResult.result);
        reply(nlohmann::json{
            {"type", "error"},
            {"error", {
                {"code", error == AuthError::Expired
                    ? "access_token_expired"
                    : "invalid_access_token"}
            }}
        });
        return;
    }
    // 认证成功：保存的是用户 UUID
    const auto userId =std::get<boost::uuids::uuid>(authResult.result);
    if (userId!=session_user_id) {
        reply(nlohmann::json{
            {"type", "error"},
            {"error", {
                {"code", "accessToken_do_not_match_session"}
            }}
        });
        return;
    }

    nlohmann::json header=frame["header"];
    std::string payload_format= frame["payload_format"];
    // std::string device_id=payload["device_id"];
    // std::string receiver_device_id=payload["receiver_device_id"];
    const auto typeField = payload.find("type");
    if (typeField == payload.end() || !typeField->is_string()) {
        reply(nlohmann::json{{"type", "error"}, {"error", {{"code", "invalid_request"}}}});
        return;
    }
    const auto type = typeField->get<std::string>();
    switch (parseType(type)) {
        case WebsocketRouter::NewTextMessageTest: {
            //这里task是整个函数体，并没有执行函数
            Task task=[this,payload=std::move(payload),header=std::move(header),
                authResult,session_user_id,session_device_id,reply]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const std::string id=payload["id"];
                const std::string message=payload["message"];
                threadPool_.chatService.printId(id,message);
                nlohmann::json response{
                    {"type", "newTextMessage.result"},
                    {"success", true},
                    {"id", id}
                };
                //reply是一个需要json作为参数的函数，它定义在worker的dispatch中。
                reply(std::move(response));
            };
            //这里将Task交给线程池
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "newTextMessage.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }
        case  WebsocketRouter::RequestCall : {
            Task task=[this,payload=std::move(payload),
               authResult,session_user_id,session_device_id,reply,createCall]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseCallRequest(payload,
                    std::get<boost::uuids::uuid>(authResult.result), reply);
                if (!parsed) return; // 解析失败已回复，不能继续创建通话。
                CallRecord call_record{};
                call_record.caller_id=parsed->caller_id;
                call_record.caller_device_id=parsed->caller_device_id;
                call_record.receiver_id=parsed->receiver_id;
                call_record.request_id=parsed->request_id;

                nlohmann::json response{{"type", "call.requestCall.result"}, {"success", false},
                    {"request_id", boost::uuids::to_string(parsed->request_id)}};
                try {
                    const auto call_id = threadPool_.callService.createCallRecord(parsed->caller_id, parsed->receiver_id, parsed->call_type);
                    auto receiver_devices =threadPool_.callService.findReceiverDevices(parsed->receiver_id);
                    call_record.call_state=CallState::Ringing;
                    call_record.call_id=call_id;
                    call_record.ringing_start_time = std::chrono::steady_clock::now();
                    call_record.ring_deadline = call_record.ringing_start_time + std::chrono::seconds{30};
                    // 调用Worker传入的回调：在当前业务线程进入Pool，加锁保存后才返回成功。
                    if (!createCall) throw std::logic_error("Call pool callback is not configured");
                    createCall(call_record, std::move(receiver_devices));
                    response["success"] = true;
                    response["call_id"] = boost::uuids::to_string(call_id);

                } catch (const DatabaseError& error) {
                    const char* code = "call_create_failed";
                    if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08"))
                        code = "database_unavailable";
                    else if (error.code() == "40001" || error.code() == "40P01") code = "retry_later";
                    else if (error.code() == "23503") code = "call_participant_unavailable";
                    response["error"] = {{"code", code}, {"message", "Unable to create call record"}};
                } catch (const std::invalid_argument& error) {
                    response["error"] = {{"code", "invalid_request"}, {"message", error.what()}};
                } catch (const std::exception&) {
                    response["error"] = {{"code", "call_create_failed"}, {"message", "Unable to create call record"}};
                }
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "call.requestCall.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return; // 不能落入聊天消息分支。
        }
        case WebsocketRouter::ReportMediaState: {
            Task task=[this,payload=std::move(payload),
                authResult,session_user_id,session_device_id,reply,reportMediaState]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseCallMediaState(payload,
                    std::get<boost::uuids::uuid>(authResult.result), reply);
                if (!parsed) return;
                backend::logging::Logger::write(backend::logging::Level::Info, "dispatcher",
                    "call_media_state_received", {{"operation_id", boost::uuids::to_string(parsed->call_id)}});
                nlohmann::json response{{"type", "call.mediaState.result"}, {"success", false},
                    {"request_id", boost::uuids::to_string(parsed->request_id)},
                    {"call_id", boost::uuids::to_string(parsed->call_id)}};
                try {
                    if (!reportMediaState) throw std::logic_error("Media state callback is not configured");
                    reportMediaState(parsed->call_id, parsed->sender_id,parsed->sender_device_id, parsed->report_seq, parsed->probe_id,
                        parsed->media_state == "connected");
                    // void接口正常返回仅表示调用完成，不代表重连或通话恢复成功。
                    response["success"] = true;
                } catch (const std::exception&) {
                    response["error"] = {{"code", "call_media_state_failed"},
                        {"message", "Unable to process media state report"}};
                }
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "call.mediaState.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }

        case WebsocketRouter::ConfirmCallState: {
            Task task=[this,payload=std::move(payload),
                authResult,session_user_id,session_device_id,reply,queryCallState]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseCallState(payload,
                    std::get<boost::uuids::uuid>(authResult.result), reply);
                if (!parsed) return;
                backend::logging::Logger::write(backend::logging::Level::Info, "dispatcher",
                    "call_state_query_received", {{"operation_id", boost::uuids::to_string(parsed->call_id)}});
                try {
                    if (!queryCallState) throw std::logic_error("Call state query callback is not configured");
                    // Pool负责返回状态；void回调本身不提供查询结果，不伪造成功状态。
                    queryCallState(parsed->call_id, parsed->sender_id, parsed->sender_device_id);
                } catch (const std::exception&) {
                    reply(nlohmann::json{{"type", "call.callState.result"}, {"success", false},
                        {"request_id", boost::uuids::to_string(parsed->request_id)},
                        {"call_id", boost::uuids::to_string(parsed->call_id)},
                        {"error", {{"code", "call_state_query_failed"},
                            {"message", "Unable to query call state"}}}});
                }
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "call.callState.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }
        case WebsocketRouter::AnswerCall: {
            Task task=[this,payload=std::move(payload),
                authResult,session_user_id,session_device_id,reply,answerCall]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseCallAnswer(payload,
                    std::get<boost::uuids::uuid>(authResult.result), reply);
                if (!parsed) return; // 解析错误已回复，不创建新的通话记录。

                nlohmann::json response{{"type", "call.answerCall.result"}, {"success", false},
                    {"request_id", boost::uuids::to_string(parsed->request_id)},
                    {"call_id", boost::uuids::to_string(parsed->call_id)}};
                try {
                    if (!answerCall) throw std::logic_error("Call answer callback is not configured");
                    // Worker提供回调，在当前业务线程调用Pool的逐条加锁抢接接口。
                    const bool accepted = answerCall(parsed->call_id,parsed->receiver_id, parsed->receiver_device_id);
                    response["success"] = accepted;
                    if (!accepted) {
                        response["error"] = {{"code", "call_answer_unavailable"},
                            {"message", "Call cannot be answered"}};
                    }
                } catch (const std::exception&) {
                    response["error"] = {{"code", "call_answer_failed"},
                        {"message", "Unable to process call answer"}};
                }
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "call.answerCall.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }
        case WebsocketRouter::NoiseHandshake: {
            Task task=[this,payload=std::move(payload),
                authResult,session_user_id,session_device_id,reply,handshakeCall]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseCallHandshake(payload,
                    std::get<boost::uuids::uuid>(authResult.result), reply);
                if (!parsed) return;

                nlohmann::json response{{"type", "call.handshake.result"}, {"success", false},
                    {"request_id", boost::uuids::to_string(parsed->request_id)},
                    {"call_id", boost::uuids::to_string(parsed->call_id)}};
                try {
                    if (!handshakeCall) throw std::logic_error("Call handshake callback is not configured");
                    // Parse已验证并解码Base64；转发原字符串，不把authorization带给对方。
                    const bool forwarded = handshakeCall(parsed->call_id, parsed->sender_id,
                        parsed->sender_device_id, payload.at("packet_base64").get_ref<const std::string&>());
                    response["success"] = forwarded;
                    if (!forwarded) {
                        response["error"] = {{"code", "call_handshake_unavailable"},
                            {"message", "Call handshake cannot be forwarded"}};
                    }
                } catch (const std::exception&) {
                    response["error"] = {{"code", "call_handshake_failed"},
                        {"message", "Unable to forward call handshake"}};
                }
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "call.handshake.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }

        case WebsocketRouter::CallSignal: {
            Task task=[this,payload=std::move(payload),
                authResult,session_user_id,session_device_id,reply,signalCall]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseCallSignal(payload,
                    std::get<boost::uuids::uuid>(authResult.result), reply);
                if (!parsed) return;

                nlohmann::json response{{"type", "call.signal.result"}, {"success", false},
                    {"request_id", boost::uuids::to_string(parsed->request_id)},
                    {"call_id", boost::uuids::to_string(parsed->call_id)}};
                try {
                    if (!signalCall) throw std::logic_error("Call signal callback is not configured");
                    // Parse已验证并解码Base64；转发原字符串，不把authorization带给对方。
                    const bool forwarded = signalCall(parsed->call_id, parsed->sender_id,
                        parsed->sender_device_id, parsed->signal_type, payload.at("packet_base64").get_ref<const std::string&>());
                    backend::logging::Logger::write(backend::logging::Level::Info, "dispatcher",
                        "call_signal_result", {{"operation_id", boost::uuids::to_string(parsed->call_id)},
                            {"kind", parsed->signal_type}, {"success", forwarded}});
                    response["success"] = forwarded;
                    if (!forwarded) {
                        response["error"] = {{"code", "call_signal_unavailable"},
                            {"message", "Call signal cannot be forwarded"}};
                    }
                } catch (const std::exception&) {
                    response["error"] = {{"code", "call_signal_failed"},
                        {"message", "Unable to forward call signal"}};
                }
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "call.signal.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }

        // 单端就绪只表示该设备已完成媒体准备。由 Pool 汇总双方状态，再决定等待或广播。
        case WebsocketRouter::CallConnected: {
            Task task=[this,payload=std::move(payload),
                authResult,session_user_id,session_device_id,reply,connectedCall]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseCallConnected(payload,
                    std::get<boost::uuids::uuid>(authResult.result), reply);
                if (!parsed) return;
                nlohmann::json response{{"type", "call.connected.result"}, {"success", false},
                    {"request_id", boost::uuids::to_string(parsed->request_id)},
                    {"call_id", boost::uuids::to_string(parsed->call_id)}};
                try {
                    if (!connectedCall) throw std::logic_error("Call connected callback is not configured");
                    const auto status = connectedCall(parsed->call_id, parsed->sender_id, parsed->sender_device_id);
                    if (status == CallConnectedStatus::Unavailable) {
                        response["error"] = {{"code", "call_connected_unavailable"},
                            {"message", "Call cannot accept connection readiness"}};
                    } else {
                        response["success"] = true;
                        response["waiting_for_peer"] = status == CallConnectedStatus::Waiting;
                        response["state"] = status == CallConnectedStatus::Waiting ? "connecting" : "calling";
                    }
                } catch (const std::exception&) {
                    response["error"] = {{"code", "call_connected_failed"},
                        {"message", "Unable to process connection readiness"}};
                }
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "call.connected.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }

        case WebsocketRouter::EndCall: {
            Task task=[this,payload=std::move(payload),
                authResult,session_user_id,session_device_id,reply,endCall]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseCallEnd(payload,
                    std::get<boost::uuids::uuid>(authResult.result), reply);
                if (!parsed) return;
                nlohmann::json response{{"type", "call.endCall.result"}, {"success", false},
                    {"request_id", boost::uuids::to_string(parsed->request_id)},
                    {"call_id", boost::uuids::to_string(parsed->call_id)}};
                try {
                    if (!endCall) throw std::logic_error("Call end callback is not configured");
                    backend::logging::Logger::write(backend::logging::Level::Info, "dispatcher",
                        "call_end_requested", {{"operation_id", boost::uuids::to_string(parsed->call_id)}});
                    const bool ended = endCall(parsed->call_id, parsed->sender_id, parsed->sender_device_id);
                    backend::logging::Logger::write(backend::logging::Level::Info, "dispatcher",
                        "call_end_result", {{"operation_id", boost::uuids::to_string(parsed->call_id)}, {"success", ended}});
                    response["success"] = ended;
                    if (!ended) {
                        response["error"] = {{"code", "call_end_unavailable"},
                            {"message", "Call cannot be ended"}};
                    }
                } catch (const std::exception&) {
                    response["error"] = {{"code", "call_end_failed"},
                        {"message", "Unable to process call end"}};
                }
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "call.endCall.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }

        // 撤回产生的新信封同时服务在线通知与离线补拉。发送目标来自仓库返回的投递记录。
        case WebsocketRouter::DeleteMessage: {
            using namespace backend::logging;
            Task task = [this, payload = std::move(payload), userId, authResult, revokeId,
                         session_user_id, session_device_id, reply]() mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseDeleteMessage(payload, reply);
                if (!parsed) return;
                nlohmann::json response{
                    {"type", "chat.deleteMessage.result"}, {"success", false},
                    {"request_id", boost::uuids::to_string(parsed->request_id)},
                    {"target_message_id", boost::uuids::to_string(parsed->target_message_id)}
                };
                std::optional<std::vector<Envelope>> events;
                try {
                    Logger::write(Level::Info, "dispatcher", "revoke_validated", {{"operation_id", revokeId}});
                    events = threadPool_.chatService.deleteEnvelope(userId, parsed->device_id, parsed->target_message_id, revokeId);
                } catch (const std::exception&) {
                    response["error"] = {{"code", "internal_server_error"}, {"message", "Unable to revoke message"}};
                    reply(std::move(response));
                    return;
                }
                if (!events) {
                    response["error"] = {{"code", "message_unavailable"}, {"message", "Message unavailable"}};
                    reply(std::move(response));
                    return;
                }
                // 事务已经提交。单个设备推送失败不影响其他设备，离线时通过同步补拉。
                Logger::write(Level::Info, "dispatcher", "revoke_committed",
                    {{"operation_id", revokeId}, {"count", events->size()},
                     {"outcome", events->empty() ? "duplicate" : "created"}});
                for (const auto& envelope : *events) {
                    try {
                        reply(nlohmann::json{
                            {"type", "Online_Sync"}, {"success", true}, {"duplicate", false},
                            {"recipientDeviceId", boost::uuids::to_string(envelope.recipient_device_id)},
                            {"seq", envelope.seq}, {"created_at", envelope.created_at_ms},
                            {"envelope", serializeRevokeEnvelope(envelope)}
                        });
                    } catch (const std::exception&) {
                        backend::logging::Logger::write(backend::logging::Level::Warn,
                            "dispatcher", "revoke_push_failed", {{"operation_id", revokeId}, {"reason", "worker_enqueue"}});
                    }
                }
                response["success"] = true;
                response["duplicate"] = events->empty();
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "chat.deleteMessage.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }
        // 按请求解析、会话检查、信封落库和投递四段阅读。数据库结果与推送结果需要分别判断。
        case WebsocketRouter::NewTextMessage: {
            Task task=[this,payload=std::move(payload),header=std::move(header),userId,
                authResult,session_user_id,session_device_id,reply]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseNewMessage(payload, reply);
                if (!parsed) {
                    return; // 解析函数已经回复错误
                }
                const auto& senderDeviceId = parsed->sender_device_id;
                const auto& request = parsed->request;
                nlohmann::json response{
                    {"type", "newTextMessage.result"},
                    {"success", false}
                };
                const auto setError = [&](const char* code, const char* message) {
                    response["error"] = {{"code", code}, {"message", message}};
                };
                try {
                    const auto result = threadPool_.chatService.newTextMessage(
                        userId, senderDeviceId, request);
                    backend::logging::Logger::write(backend::logging::Level::Debug, "dispatcher", "send_result", {{"status", static_cast<int>(result.status)}});
                    switch (result.status) {
                        case NewTextMessageStatus::Success: {

                            if (!result.envelope) {
                                setError("internal_server_error", "Missing storage result");
                                break;
                            }
                            auto envelope=*(result.envelope);
                            response["success"] = true;
                            response["duplicate"] = false;
                            response["type"] = "newTextMessage.result";
                            response["message_id"] = boost::uuids::to_string(envelope.message_id);
                            response["envelope_id"] = boost::uuids::to_string(envelope.envelope_id);
                            nlohmann::json envelope_body{
                                {"message_id", boost::uuids::to_string(envelope.message_id)},
                                {"envelope_id", boost::uuids::to_string(envelope.envelope_id)},
                                {"sender_device_id",
                                    boost::uuids::to_string(envelope.sender_device_id)},
                                {"recipient_device_id",
                                    boost::uuids::to_string(envelope.recipient_device_id)},
                                {"protocol_version", envelope.protocol_version},
                                {"packet_base64", encodePacketBase64(envelope.packet)},
                                {"attachment_ids", serializeAttachmentIds(envelope)},
                                {"seq", envelope.seq},
                                {"created_at", envelope.created_at_ms}
                            };
                            response["seq"] = result.envelope->seq;
                            response["created_at"] = result.envelope->created_at_ms;
                            nlohmann::json push{
                                {"type", "Online_Sync"},
                                {"success", true},
                                {"duplicate", false},
                                {"recipientDeviceId", boost::uuids::to_string(envelope.recipient_device_id)},
                                {"seq", envelope.seq},
                                {"created_at", envelope.created_at_ms},
                                {"envelope", std::move(envelope_body)}
                            };
                            try {
                                reply(std::move(push));
                            } catch (const std::exception&) {
                                // Storage already committed; synchronization can recover delivery.
                            }
                            // 只有首次落库成功触发；重复请求不再弹窗。
                            // 另投递业务任务，消息响应不等待Redis/APNs网络请求。
                            if (alertPush_) {
                                try {
                                    threadPool_.receiveTask([sendAlert = alertPush_,
                                        recipient = envelope.recipient_device_id] {
                                        try {
                                            sendAlert(recipient);
                                        } catch (...) {
                                            backend::logging::Logger::write(backend::logging::Level::Warn,
                                                "dispatcher", "message_apns_failed",
                                                {{"recipient_device_id", boost::uuids::to_string(recipient)}});
                                        }
                                    });
                                } catch (...) {
                                    backend::logging::Logger::write(backend::logging::Level::Warn,
                                        "dispatcher", "message_apns_enqueue_failed");
                                }
                            }
                            break;
                        }
                        case NewTextMessageStatus::Duplicate_request:
                            if (!result.envelope) {
                                setError("internal_server_error", "Missing storage result");
                                break;
                            }
                            response["success"] = true;
                            response["duplicate"] = result.status == NewTextMessageStatus::Duplicate_request;
                            response["message_id"] = boost::uuids::to_string(result.envelope->message_id);
                            response["envelope_id"] = boost::uuids::to_string(result.envelope->envelope_id);
                            response["seq"] = result.envelope->seq;
                            response["created_at"] = result.envelope->created_at_ms;
                            break;
                        case NewTextMessageStatus::InvalidRequest:
                            setError("invalid_request", "Invalid message fields");
                            break;
                        case NewTextMessageStatus::PermissionDenied:
                            setError("send_permission_denied", "Sender or recipient is not permitted");
                            break;
                        case NewTextMessageStatus::Conflict:
                            setError("envelope_conflict", "Message identifier already exists with different content");
                            break;
                        case NewTextMessageStatus::DatabaseUnavailable:
                            setError("database_unavailable", "Retry later with the same message identifier and packet");
                            break;
                        case NewTextMessageStatus::RetryLater:
                            setError("retry_later", "Retry later with the same message identifier and packet");
                            break;
                        case NewTextMessageStatus::InternalError:
                        default:
                            setError("internal_server_error", "Unable to save message");
                            break;
                    }
                } catch (const std::exception&) {
                    response = {
                        {"type", "newTextMessage.result"}, {"success", false},
                        {"error", {{"code", "internal_server_error"},
                                   {"message", "Unable to process message"}}}
                    };
                }
                // 与测试路由相同：构造响应，再交回原 Worker。
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{
                    {"type", "newTextMessage.result"}, {"success", false},
                    {"error", {{"code", "server_busy"},
                               {"message", "Service task was not queued"}}}
                });
            }
            return;
        }
        case WebsocketRouter::RequestUploadPermission: {
            const auto parsed = parseUploadPermission(payload, reply);
            if (!parsed) return;

            try {
                threadPool_.receiveTask([this, payload = std::move(payload), request = *parsed,
                    authResult, session_user_id, session_device_id, reply] {
                    if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                    nlohmann::json response;
                    try {
                        auto result = threadPool_.fileService.createUploadCredentials(session_user_id, session_device_id, request);
                        response = serializeUploadPermissionResponse({request.client_request_id, std::move(result)});
                    } catch (const std::exception&) {
                        backend::logging::Logger::write(backend::logging::Level::Error, "dispatcher", "upload_permission_failed");
                        response = serializeUploadPermissionResponse({
                            request.client_request_id,
                            UploadPermissionError{"internal_server_error", "Unable to create upload permission"}
                        });
                    }
                    reply(std::move(response));
                });
            } catch (const std::exception&) {
                reply(serializeUploadPermissionResponse({
                    parsed->client_request_id,
                    UploadPermissionError{"server_busy", "Service task was not queued"}
                }));
            }
            return;
        }
        case WebsocketRouter::SyncEnvelope: {
            Task task=[this,payload=std::move(payload),header=std::move(header),userId,
                authResult,session_user_id,session_device_id,reply]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseSyncEnvelope(payload, reply);
                if (!parsed) {
                    return; // 私有解析函数已经回复格式错误。
                }
                nlohmann::json response{
                    {"type", "chat.sync.envelope.result"},
                    {"success", false}
                };
                const auto setError = [&](const char* code, const char* message) {
                    response["error"] = {{"code", code}, {"message", message}};
                };
                try {
                    const auto page = threadPool_.chatService.syncEnvelopePage(userId, *parsed);
                    backend::logging::Logger::write(backend::logging::Level::Debug, "dispatcher", "sync_result", {{"success", page.has_value()}, {"count", page ? page->envelopes.size() : 0}});
                    if (!page) {
                        setError("sync_permission_denied", "Device must belong to the authenticated user and be active");
                    } else {
                        auto envelopes = nlohmann::json::array();
                        for (const auto& envelope : page->envelopes) {
                            if (envelope.event_type == "revoke") {
                                envelopes.push_back(serializeRevokeEnvelope(envelope));
                                backend::logging::Logger::write(backend::logging::Level::Info, "dispatcher", "revoke_sync_item",
                                    {{"code", std::hash<std::string_view>{}(boost::uuids::to_string(envelope.envelope_id))}});
                                continue;
                            }
                            envelopes.push_back({
                                {"envelope_id", boost::uuids::to_string(envelope.envelope_id)},
                                {"message_id", boost::uuids::to_string(envelope.message_id)},
                                {"sender_device_id", boost::uuids::to_string(envelope.sender_device_id)},
                                {"recipient_device_id", boost::uuids::to_string(envelope.recipient_device_id)},
                                {"protocol_version", envelope.protocol_version},
                                {"packet_base64", encodePacketBase64(envelope.packet)},
                                {"attachment_ids", serializeAttachmentIds(envelope)},
                                {"seq", envelope.seq},
                                {"created_at", envelope.created_at_ms}
                            });
                        }
                        response["success"] = true;
                        response["device_id"] = boost::uuids::to_string(parsed->device_id);
                        response["count"] = page->envelopes.size();
                        response["has_more"] = page->has_more;
                        response["envelopes"] = std::move(envelopes);
                    }
                } catch (const std::invalid_argument&) {
                    setError("invalid_request", "Invalid synchronization request");
                } catch (const DatabaseError& error) {
                    if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08")) {
                        setError("database_unavailable", "Service temporarily unavailable");
                    } else if (error.code() == "40001" || error.code() == "40P01") {
                        setError("retry_later", "Retry synchronization with the same cursors");
                    } else {
                        setError("internal_server_error", "Unable to synchronize envelopes");
                    }
                } catch (const std::exception&) {
                    response = {
                        {"type", "chat.sync.envelope.result"}, {"success", false},
                        {"error", {{"code", "internal_server_error"},
                                   {"message", "Unable to synchronize envelopes"}}}
                    };
                }
                reply(std::move(response));
            };
            try {

                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{
                    {"type", "chat.sync.envelope.result"}, {"success", false},
                    {"error", {{"code", "server_busy"},
                               {"message", "Service task was not queued"}}}
                });
            }
            return;
        }
        case WebsocketRouter::AckEnvelope: {
            Task task=[this,payload=std::move(payload),userId,
                authResult,session_user_id,session_device_id,reply]()mutable {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                const auto parsed = parseAckEnvelope(payload, reply);
                if (!parsed) return;
                nlohmann::json response{{"type", "chat.envelopes.ack.result"}, {"success", false}};
                const auto setError = [&](const char* code, const char* message) {
                    response["error"] = {{"code", code}, {"message", message}};
                };
                try {
                    const auto result = threadPool_.chatService.ackEnvelopes(userId, *parsed);
                    backend::logging::Logger::write(backend::logging::Level::Debug, "dispatcher", "ack_result", {{"success", result.has_value()}, {"count", result ? result->size() : 0}});
                    if (!result) {
                        setError("ack_permission_denied", "Device must belong to the authenticated user and be active");
                    } else {
                        auto ids = nlohmann::json::array();
                        for (const auto& id : *result) ids.push_back(boost::uuids::to_string(id));
                        response["device_id"] = boost::uuids::to_string(parsed->device_id);
                        response["acknowledged_ids"] = std::move(ids);
                        response["count"] = result->size();
                        response["success"] = true;
                    }
                } catch (const std::invalid_argument&) {
                    setError("invalid_request", "Invalid acknowledgment request");
                } catch (const DatabaseError& error) {
                    if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08"))
                        setError("database_unavailable", "Retry acknowledgment with the same identifiers");
                    else if (error.code() == "40001" || error.code() == "40P01")
                        setError("retry_later", "Retry acknowledgment with the same identifiers");
                    else setError("internal_server_error", "Unable to acknowledge envelopes");
                } catch (const std::exception&) {
                    response = {{"type", "chat.envelopes.ack.result"}, {"success", false},
                        {"error", {{"code", "internal_server_error"}, {"message", "Unable to acknowledge envelopes"}}}};
                }
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(nlohmann::json{{"type", "chat.envelopes.ack.result"}, {"success", false},
                    {"error", {{"code", "server_busy"}, {"message", "Service task was not queued"}}}});
            }
            return;
        }
        case WebsocketRouter::UploadAvatar: {
            const auto field = payload.find("jpeg_base64");
            if (field == payload.end() || !field->is_string() || field->get_ref<const std::string&>().empty()) {
                reply(avatarUploadError("invalid_avatar_base64"));
                return;
            }
            constexpr std::size_t maxAvatarBytes = 256 * 1024;
            const auto& encoded = field->get_ref<const std::string&>();
            if (encoded.size() > 4 * ((maxAvatarBytes + 2) / 3)) {
                reply(avatarUploadError("avatar_too_large"));
                return;
            }
            if (encoded.size() % 4 != 0) {
                reply(avatarUploadError("invalid_avatar_base64"));
                return;
            }
            const std::size_t padding = encoded.ends_with("==") ? 2 : (encoded.ends_with('=') ? 1 : 0);
            const std::size_t decodedSize = encoded.size() / 4 * 3 - padding;
            if (decodedSize > maxAvatarBytes) {
                reply(avatarUploadError("avatar_too_large"));
                return;
            }

            Task task = [this, payload = std::move(payload), authResult, session_user_id, session_device_id, decodedSize, reply] {
                if (!validateSessionRequest(authResult, session_user_id, session_device_id, payload, reply)) return;
                nlohmann::json response;
                try {
                    const auto& base64 = payload.at("jpeg_base64").get_ref<const std::string&>();
                    std::string jpeg(decodedSize, '\0');
                    std::size_t written = 0;
                    const char* end = nullptr;
                    const int status = sodium_base642bin(reinterpret_cast<unsigned char*>(jpeg.data()), jpeg.size(),
                        base64.data(), base64.size(), nullptr, &written, &end, sodium_base64_VARIANT_ORIGINAL);
                    if (status != 0 || written != decodedSize || end != base64.data() + base64.size()) {
                        response = avatarUploadError("invalid_avatar_base64");
                    } else if (!avatarUpload_) {
                        response = avatarUploadError("internal_server_error");
                    } else {
                        const auto result = avatarUpload_(session_user_id, jpeg);
                        if (const auto* error = std::get_if<AvatarErrorCode>(&result)) {
                            response = avatarUploadError(avatarErrorCode(*error));
                        } else {
                            response = {{"type", "user.upload_avatar.result"}, {"success", true},
                                {"avatar", {{"id", boost::uuids::to_string(std::get<boost::uuids::uuid>(result))}, {"size_bytes", written}}}};
                        }
                    }
                } catch (const std::exception&) {
                    response = avatarUploadError("internal_server_error");
                }
                reply(std::move(response));
            };
            try {
                threadPool_.receiveTask(std::move(task));
            } catch (const std::exception&) {
                reply(avatarUploadError("server_busy"));
            }
            return;
        }
        case WebsocketRouter::UnKnown: {
            // 未知类型不进入业务路由。
            return;
        }


    }




}
std::optional<ParsedCallConnected> WebSocketDispatcher::parseCallConnected(
    const nlohmann::json& payload, const boost::uuids::uuid& sender_id, const Reply& reply) const {
    ParsedCallConnected parsed{};
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        parsed.sender_id = sender_id;
        parsed.request_id = requireUuid(payload, "request_id");
        parsed.call_id = requireUuid(payload, "call_id");
        parsed.sender_device_id = requireUuid(payload, "device_id");
        if (parsed.sender_id.is_nil() || parsed.request_id.is_nil() ||
            parsed.call_id.is_nil() || parsed.sender_device_id.is_nil())
            throw std::invalid_argument("Call connected identifiers must be non-nil UUIDs");
        const auto ok = payload.find("ok");
        if (ok == payload.end() || !ok->is_boolean() || !ok->get<bool>())
            throw std::invalid_argument("ok must be boolean true");
        return parsed;
    } catch (const std::invalid_argument& error) {
        nlohmann::json response{{"type", "call.connected.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}};
        if (!parsed.request_id.is_nil()) response["request_id"] = boost::uuids::to_string(parsed.request_id);
        reply(std::move(response));
        return std::nullopt;
    }
}

std::optional<ParsedCallHandshake> WebSocketDispatcher::parseCallHandshake(
    const nlohmann::json& payload, const boost::uuids::uuid& sender_id, const Reply& reply) const {
    ParsedCallHandshake parsed{};
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        parsed.sender_id = sender_id;
        parsed.request_id = requireUuid(payload, "request_id");
        parsed.call_id = requireUuid(payload, "call_id");
        parsed.sender_device_id = requireUuid(payload, "device_id");
        if (parsed.sender_id.is_nil() || parsed.request_id.is_nil() ||
            parsed.call_id.is_nil() || parsed.sender_device_id.is_nil())
            throw std::invalid_argument("Call handshake identifiers must be non-nil UUIDs");
        // 复用现有严格Base64解码：非空、标准带padding格式、解码后最多64KiB。
        parsed.packet = requirePacket(payload);
        return parsed;
    } catch (const std::invalid_argument& error) {
        nlohmann::json response{{"type", "call.handshake.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}};
        if (!parsed.request_id.is_nil()) response["request_id"] = boost::uuids::to_string(parsed.request_id);
        reply(std::move(response));
        return std::nullopt;
    }
}

std::optional<ParsedCallSignal> WebSocketDispatcher::parseCallSignal(
    const nlohmann::json& payload, const boost::uuids::uuid& sender_id, const Reply& reply) const {
    ParsedCallSignal parsed{};
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        parsed.sender_id = sender_id;
        parsed.request_id = requireUuid(payload, "request_id");
        parsed.call_id = requireUuid(payload, "call_id");
        parsed.sender_device_id = requireUuid(payload, "device_id");
        if (parsed.sender_id.is_nil() || parsed.request_id.is_nil() ||
            parsed.call_id.is_nil() || parsed.sender_device_id.is_nil())
            throw std::invalid_argument("Call signal identifiers must be non-nil UUIDs");
        // 复用现有严格Base64解码：非空、标准带padding格式、解码后最多64KiB。
        parsed.signal_type = requireString(payload, "signal_type");
        if (parsed.signal_type != "offer" && parsed.signal_type != "answer" && parsed.signal_type != "ice")
            throw std::invalid_argument("signal_type must be offer, answer or ice");
        parsed.packet = requirePacket(payload);
        return parsed;
    } catch (const std::invalid_argument& error) {
        nlohmann::json response{{"type", "call.signal.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}};
        if (!parsed.request_id.is_nil()) response["request_id"] = boost::uuids::to_string(parsed.request_id);
        reply(std::move(response));
        return std::nullopt;
    }
}

std::optional<ParsedCallMediaState> WebSocketDispatcher::parseCallMediaState(
    const nlohmann::json& payload, const boost::uuids::uuid& sender_id, const Reply& reply) const {
    ParsedCallMediaState parsed{};
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        parsed.sender_id = sender_id; // 不使用客户端提供的用户身份。
        parsed.request_id = requireUuid(payload, "request_id");
        parsed.call_id = requireUuid(payload, "call_id");
        parsed.sender_device_id = requireUuid(payload, "device_id");
        if (parsed.sender_id.is_nil() || parsed.request_id.is_nil() ||
            parsed.call_id.is_nil() || parsed.sender_device_id.is_nil())
            throw std::invalid_argument("RTC disconnect identifiers must be non-nil UUIDs");
        const auto state = payload.find("media_state");
        if (state == payload.end() || !state->is_string())
            throw std::invalid_argument("media_state must be a string");
        parsed.media_state = state->get<std::string>();
        if (parsed.media_state != "connected" && parsed.media_state != "disconnected")
            throw std::invalid_argument("media_state must be connected or disconnected");
        const auto probe = payload.find("probe_id");
        if (parsed.media_state == "connected" || probe != payload.end()) {
            if (probe == payload.end() || !probe->is_number_unsigned() ||
                probe->get<std::uint64_t>() == 0)
                throw std::invalid_argument("probe_id must be a positive integer");
            parsed.probe_id = probe->get<std::uint64_t>();
            return parsed;
        }
        const auto seq = payload.find("report_seq");
        if (seq == payload.end() ||
            !(seq->is_number_unsigned() || seq->is_number_integer()) ||
            (seq->is_number_unsigned() ? seq->get<std::uint64_t>() == 0 : seq->get<std::int64_t>() <= 0))
            throw std::invalid_argument("report_seq must be a positive integer");
        parsed.report_seq = seq->get<std::uint64_t>();
        return parsed;
    } catch (const std::invalid_argument& error) {
        nlohmann::json response{{"type", "call.mediaState.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}};
        if (!parsed.request_id.is_nil()) response["request_id"] = boost::uuids::to_string(parsed.request_id);
        reply(std::move(response));
        return std::nullopt;
    }
}

std::optional<ParsedCallState> WebSocketDispatcher::parseCallState(
    const nlohmann::json& payload, const boost::uuids::uuid& sender_id, const Reply& reply) const {
    ParsedCallState parsed{};
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        parsed.sender_id = sender_id; // 不使用客户端提供的用户身份。
        parsed.request_id = requireUuid(payload, "request_id");
        parsed.call_id = requireUuid(payload, "call_id");
        parsed.sender_device_id = requireUuid(payload, "device_id");
        if (parsed.sender_id.is_nil() || parsed.request_id.is_nil() ||
            parsed.call_id.is_nil() || parsed.sender_device_id.is_nil())
            throw std::invalid_argument("Call state identifiers must be non-nil UUIDs");
        return parsed;
    } catch (const std::invalid_argument& error) {
        nlohmann::json response{{"type", "call.callState.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}};
        if (!parsed.request_id.is_nil()) response["request_id"] = boost::uuids::to_string(parsed.request_id);
        reply(std::move(response));
        return std::nullopt;
    }
}

std::optional<ParsedCallEnd> WebSocketDispatcher::parseCallEnd(
    const nlohmann::json& payload, const boost::uuids::uuid& sender_id, const Reply& reply) const {
    ParsedCallEnd parsed{};
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        parsed.sender_id = sender_id; // 不使用客户端提供的用户身份。
        parsed.request_id = requireUuid(payload, "request_id");
        parsed.call_id = requireUuid(payload, "call_id");
        parsed.sender_device_id = requireUuid(payload, "device_id");
        if (parsed.sender_id.is_nil() || parsed.request_id.is_nil() ||
            parsed.call_id.is_nil() || parsed.sender_device_id.is_nil())
            throw std::invalid_argument("Call end identifiers must be non-nil UUIDs");
        return parsed;
    } catch (const std::invalid_argument& error) {
        nlohmann::json response{{"type", "call.endCall.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}};
        if (!parsed.request_id.is_nil()) response["request_id"] = boost::uuids::to_string(parsed.request_id);
        reply(std::move(response));
        return std::nullopt;
    }
}

std::optional<ParsedCallAnswer> WebSocketDispatcher::parseCallAnswer(
    const nlohmann::json& payload, const boost::uuids::uuid& receiver_id, const Reply& reply) const {
    ParsedCallAnswer parsed{};
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        parsed.receiver_id = receiver_id; // 不信任客户端传入的用户身份。
        parsed.request_id = requireUuid(payload, "request_id");
        parsed.call_id = requireUuid(payload, "call_id");
        parsed.receiver_device_id = requireUuid(payload, "receiver_device_id");
        if (parsed.receiver_id.is_nil() || parsed.request_id.is_nil() ||
            parsed.call_id.is_nil() || parsed.receiver_device_id.is_nil())
            throw std::invalid_argument("Call answer identifiers must be non-nil UUIDs");
        return parsed;
    } catch (const std::invalid_argument& error) {
        nlohmann::json response{{"type", "call.answerCall.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}};
        if (!parsed.request_id.is_nil()) response["request_id"] = boost::uuids::to_string(parsed.request_id);
        reply(std::move(response));
        return std::nullopt;
    }
}

std::optional<ParsedCallRequest> WebSocketDispatcher::parseCallRequest(
    const nlohmann::json& payload, const boost::uuids::uuid& caller_id, const Reply& reply) const {
    ParsedCallRequest parsed{};
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        parsed.caller_id = caller_id; // 不读取客户端传入的 caller_id。
        parsed.request_id = requireUuid(payload, "request_id");
        parsed.receiver_id = requireUuid(payload, "receiver_id");
        parsed.caller_device_id = requireUuid(payload, "caller_device_id");
        if (payload.contains("call_type")) parsed.call_type = requireString(payload, "call_type");
        if (parsed.call_type != "audio" && parsed.call_type != "video")
            throw std::invalid_argument("call_type must be audio or video");
        if (parsed.caller_id.is_nil() || parsed.request_id.is_nil() ||
            parsed.receiver_id.is_nil() || parsed.caller_device_id.is_nil()) {
            throw std::invalid_argument("Call identifiers must be non-nil UUIDs");
        }
        return parsed;
    } catch (const std::invalid_argument& error) {
        nlohmann::json response{{"type", "call.requestCall.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}};
        if (!parsed.request_id.is_nil()) response["request_id"] = boost::uuids::to_string(parsed.request_id);
        reply(std::move(response));
        return std::nullopt;
    }
}

std::optional<ParsedDeleteMessage> WebSocketDispatcher::parseDeleteMessage(
    const nlohmann::json& payload, const Reply& reply) const {
    ParsedDeleteMessage parsed{};
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        parsed.request_id = requireUuid(payload, "request_id");
        parsed.device_id = requireUuid(payload, "device_id");
        parsed.target_message_id = requireUuid(payload, "target_message_id");
        if (parsed.request_id.is_nil() || parsed.device_id.is_nil() || parsed.target_message_id.is_nil())
            throw std::invalid_argument("Delete message identifiers must be non-nil UUIDs");
        return parsed;
    } catch (const std::invalid_argument& error) {
        backend::logging::Logger::write(backend::logging::Level::Warn, "dispatcher", "revoke_invalid_request",
            {{"operation_id", parsed.request_id.is_nil() ? "invalid_request_id" : boost::uuids::to_string(parsed.request_id)},
             {"reason", parsed.request_id.is_nil() ? "request_id" : parsed.device_id.is_nil() ? "device_id" : "target_message_id"}});
        nlohmann::json response{{"type", "chat.deleteMessage.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}};
        if (!parsed.request_id.is_nil()) response["request_id"] = boost::uuids::to_string(parsed.request_id);
        reply(std::move(response));
        return std::nullopt;
    }
}

std::optional<ParsedNewMessage>WebSocketDispatcher::parseNewMessage(const nlohmann::json& payload,const Reply& reply) const {
    try {
        if (!payload.is_object()) {
            throw std::invalid_argument(
                "Payload must be a JSON object"
            );
        }

        ParsedNewMessage parsed;
        parsed.sender_device_id =requireUuid(payload, "sender_device_id");
        parsed.request.message_id =requireUuid(payload, "message_id");
        parsed.request.recipient_device_id =requireUuid(payload, "recipient_device_id");
        parsed.request.protocol_version =requireString(payload, "protocol_version");
        const auto& version = parsed.request.protocol_version;
        if (version.size() > 128 ||
            version.find_first_not_of(" \t\r\n") ==
                std::string::npos) {
            throw std::invalid_argument(
                "protocol_version is invalid"
            );
                }

        parsed.request.packet = requirePacket(payload);
        if (const auto ids = payload.find("attachment_ids"); ids != payload.end()) {
            if (!ids->is_array() || ids->size() > 16) {
                throw std::invalid_argument("attachment_ids must be an array of at most 16 UUIDs");
            }
            std::set<std::string> unique_ids;
            for (const auto& value : *ids) {
                const auto id = requireUuid(nlohmann::json{{"id", value}}, "id");
                if (id.is_nil() || !unique_ids.insert(boost::uuids::to_string(id)).second) {
                    throw std::invalid_argument("attachment_ids must contain unique non-nil UUIDs");
                }
                parsed.request.attachment_ids.push_back(id);
            }
        }
        return parsed;
    } catch (const std::invalid_argument& error) {
        reply(nlohmann::json{
            {"type", "newTextMessage.result"},
            {"success", false},
            {"error", {
                {"code", "invalid_request"},
                {"message", error.what()}
            }}
        });
    } catch (const std::exception&) {
        reply(nlohmann::json{
            {"type", "newTextMessage.result"},
            {"success", false},
            {"error", {
                {"code", "internal_server_error"},
                {"message", "Unable to parse message"}
            }}
        });
    }

    return std::nullopt;
}

std::optional<SyncEnvelopeRequest> WebSocketDispatcher::parseSyncEnvelope(
    const nlohmann::json& payload, const Reply& reply) const {
    try {
        if (!payload.is_object()) {
            throw std::invalid_argument("Payload must be a JSON object");
        }
        SyncEnvelopeRequest parsed;
        parsed.device_id = requireUuid(payload, "device_id");
        if (parsed.device_id.is_nil()) {
            throw std::invalid_argument("device_id must not be a nil UUID");
        }
        const auto cursors = payload.find("cursors");
        if (cursors == payload.end() || !cursors->is_array()) {
            throw std::invalid_argument("cursors must be an array; use [] for first synchronization");
        }
        if (cursors->size() > 1000) {
            throw std::invalid_argument("cursors must contain at most 1000 entries");
        }
        parsed.cursors.reserve(cursors->size());
        std::set<std::string> seenDevices;
        for (const auto& entry : *cursors) {
            if (!entry.is_object()) {
                throw std::invalid_argument("Each cursor must be an object");
            }
            const auto peerId = requireUuid(entry, "peer_device_id");
            if (peerId.is_nil() || peerId == parsed.device_id) {
                throw std::invalid_argument("peer_device_id must be non-nil and different from device_id");
            }
            if (!seenDevices.insert(boost::uuids::to_string(peerId)).second) {
                throw std::invalid_argument("peer_device_id must be unique within cursors");
            }
            const auto seq = entry.find("after_seq");
            if (seq == entry.end() || !seq->is_number_integer()) {
                throw std::invalid_argument("after_seq must be a non-negative BIGINT integer");
            }
            std::int64_t afterSeq;
            if (seq->is_number_unsigned()) {
                const auto value = seq->get<std::uint64_t>();
                if (value > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                    throw std::invalid_argument("after_seq exceeds BIGINT range");
                }
                afterSeq = static_cast<std::int64_t>(value);
            } else {
                afterSeq = seq->get<std::int64_t>();
                if (afterSeq < 0) {
                    throw std::invalid_argument("after_seq must not be negative");
                }
            }
            parsed.cursors.push_back(EnvelopeSyncCursor{
                .peer_device_id = peerId,
                .after_seq = afterSeq
            });
        }
        return parsed;
    } catch (const std::invalid_argument& error) {
        reply(nlohmann::json{
            {"type", "chat.sync.envelope.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}
        });
    } catch (const std::exception&) {
        reply(nlohmann::json{
            {"type", "chat.sync.envelope.result"}, {"success", false},
            {"error", {{"code", "internal_server_error"},
                       {"message", "Unable to parse synchronization request"}}}
        });
    }
    return std::nullopt;
}

std::optional<AckEnvelopeRequest> WebSocketDispatcher::parseAckEnvelope(
    const nlohmann::json& payload, const Reply& reply) const {
    try {
        if (!payload.is_object()) throw std::invalid_argument("Payload must be a JSON object");
        AckEnvelopeRequest parsed;
        parsed.device_id = requireUuid(payload, "device_id");
        if (parsed.device_id.is_nil()) throw std::invalid_argument("device_id must not be nil");
        const auto ids = payload.find("envelope_ids");
        if (ids == payload.end() || !ids->is_array() || ids->empty() || ids->size() > 100)
            throw std::invalid_argument("envelope_ids must be an array of 1 to 100 UUIDs");
        std::set<std::string> seen;
        for (const auto& value : *ids) {
            const auto id = requireUuid(nlohmann::json{{"envelope_id", value}}, "envelope_id");
            if (id.is_nil() || !seen.insert(boost::uuids::to_string(id)).second)
                throw std::invalid_argument("envelope_ids must contain unique non-nil UUIDs");
            parsed.envelope_ids.push_back(id);
        }
        return parsed;
    } catch (const std::invalid_argument& error) {
        reply(nlohmann::json{{"type", "chat.envelopes.ack.result"}, {"success", false},
            {"error", {{"code", "invalid_request"}, {"message", error.what()}}}});
    } catch (const std::exception&) {
        reply(nlohmann::json{{"type", "chat.envelopes.ack.result"}, {"success", false},
            {"error", {{"code", "internal_server_error"}, {"message", "Unable to parse acknowledgment request"}}}});
    }
    return std::nullopt;
}
bool WebSocketDispatcher::validateSessionRequest(
    const AuthResult& authResult,
    const boost::uuids::uuid& session_user_id,
    const boost::uuids::uuid& session_device_id,
    const nlohmann::json& payload,
    const Reply& reply
) const {
    backend::logging::Scope operationLog{"WebSocketDispatcher", "validateSessionRequest"};
    const auto replyError = [&](const char* code) {
        backend::logging::Logger::write(backend::logging::Level::Warn, "dispatcher", "session_request_rejected", {{"code", code}});
        reply(nlohmann::json{
            {"type", "error"},
            {"error", {{"code", code}}}
        });
    };

    // 1. Access Token 验证结果。
    if (std::holds_alternative<AuthError>(authResult.result)) {
        const auto error = std::get<AuthError>(authResult.result);

        replyError(
            error == AuthError::Expired
                ? "access_token_expired"
                : "invalid_access_token"
        );
        return false;
    }

    // 2. Token 用户必须与连接绑定的用户一致。
    const auto& userId =
        std::get<boost::uuids::uuid>(authResult.result);

    if (userId != session_user_id) {
        replyError("accessToken_do_not_match_session");
        return false;
    }

    // 3. 设备归属及状态验证：这里仍会查询数据库。
    IdentityState identityResult;
    try {
        identityResult = sessionIdentityService_.verifySessionIdentity(userId, session_device_id);
    } catch (const DatabaseError& error) {
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08"))
            replyError("database_unavailable");
        else if (error.code() == "40001" || error.code() == "40P01")
            replyError("retry_later");
        else
            replyError("internal_server_error");
        return false;
    } catch (const std::exception&) {
        replyError("internal_server_error");
        return false;
    }

    if (identityResult != IdentityState::Success) {
        replyError("device_do_not_match_session");
        return false;
    }

    const auto typeField = payload.find("type");
    if (typeField == payload.end() || !typeField->is_string()) {
        replyError("invalid_request");
        return false;
    }

    const auto& type = typeField->get_ref<const std::string&>();

    const char* deviceField = nullptr;
    const char* responseType = nullptr;

    if (type == "call.requestCall") {
        deviceField = "caller_device_id";
        responseType = "call.requestCall.result";
    } else if (type == "call.callState") {
        deviceField = "device_id";
        responseType = "call.callState.result";
    } else if (type == "call.mediaState") {
        deviceField = "device_id";
        responseType = "call.mediaState.result";
    } else if (type == "call.connected") {
        deviceField = "device_id";
        responseType = "call.connected.result";
    } else if (type == "call.signal") {
        deviceField = "device_id";
        responseType = "call.signal.result";
    } else if (type == "call.handshake") {
        deviceField = "device_id";
        responseType = "call.handshake.result";
    } else if (type == "call.endCall") {
        deviceField = "device_id";
        responseType = "call.endCall.result";
    } else if (type == "call.answerCall") {
        deviceField = "receiver_device_id";
        responseType = "call.answerCall.result";
    } else if (type == "chat.deleteMessage") {
        deviceField = "device_id";
        responseType = "chat.deleteMessage.result";
    } else if (type == "chat.newTextMessage") {
        deviceField = "sender_device_id";
        responseType = "newTextMessage.result";
    } else if (type == "chat.sync.envelope") {
        deviceField = "device_id";
        responseType = "chat.sync.envelope.result";
    } else if (type == "chat.envelopes.ack") {
        deviceField = "device_id";
        responseType = "chat.envelopes.ack.result";
    } else if (type == "user.upload_avatar") {
        deviceField = "device_id";
        responseType = "user.upload_avatar.result";
    }

    if (deviceField == nullptr) {
        return true; // 其他类型仍交给原来的路由判断。
    }

    boost::uuids::uuid requestDeviceId;
    try {
        requestDeviceId = requireUuid(payload, deviceField);
    } catch (const std::invalid_argument&) {
        reply(nlohmann::json{
            {"type", responseType},
            {"success", false},
            {"error", {
                {"code", "invalid_request"},
                {"message", "A valid session device UUID is required"}
            }}
        });
        return false;
    }

    if (requestDeviceId != session_device_id) {
        reply(nlohmann::json{
            {"type", responseType},
            {"success", false},
            {"error", {
                {"code", "session_device_mismatch"},
                {"message",
                 "Request device must match this WebSocket session"}
            }}
        });
        return false;
    }

    return true;
}
