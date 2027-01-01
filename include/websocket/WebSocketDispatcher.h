/**
 * @file
 * @brief Route authenticated WebSocket messages to business tasks and callbacks.
 * @note 从 type 找 switch 分支，再跟踪解析、业务任务和 reply。调用 Pool 的回调在 Worker 中传入。
 */
//
// Created by yangb on 2026/9/30.
//

#ifndef CPP_BACKEND_SERVER_WEBSOCKETDISPATCHER_H
#define CPP_BACKEND_SERVER_WEBSOCKETDISPATCHER_H
#include <functional>
#include <nlohmann/json_fwd.hpp>
#include <nlohmann/json.hpp>
#include <http/AuthMiddleWare.h>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <cstdint>
#include <vector>
#include <service/ChatService.h>
#include <domain/SyncEnvelopeRequest.h>
#include "service/SessionIdentityService.h"
#include "domain/AvatarErrorCode.h"
#include "domain/Call.h"
class ServiceThreadPool;


/** @brief 边界解析后的发送设备与业务请求；格式正确不代表拥有发送权限，事务内仍要校验。 */
struct ParsedNewMessage {
    boost::uuids::uuid sender_device_id;
    NewTextMessageRequest request;
};

struct ParsedDeleteMessage {
    boost::uuids::uuid request_id{};
    boost::uuids::uuid device_id{};
    boost::uuids::uuid target_message_id{};
};

// 主叫身份来自认证结果；被叫及请求编号来自 payload，主叫设备须匹配 Session。
struct ParsedCallRequest {
    boost::uuids::uuid caller_id;
    boost::uuids::uuid receiver_id;
    boost::uuids::uuid caller_device_id;
    boost::uuids::uuid request_id;
    std::string call_type = "audio";
};

// B的账号来自认证；设备字段还须与当前WebSocket Session一致。
struct ParsedCallAnswer {
    boost::uuids::uuid request_id{};
    boost::uuids::uuid call_id{};
    boost::uuids::uuid receiver_id{};
    boost::uuids::uuid receiver_device_id{};
};

// 结束操作的用户身份来自认证，device_id必须匹配当前Session。
struct ParsedCallEnd {
    boost::uuids::uuid request_id{};
    boost::uuids::uuid call_id{};
    boost::uuids::uuid sender_id{};
    boost::uuids::uuid sender_device_id{};
};

// 重连后查询通话状态，用户身份来自认证结果。
struct ParsedCallState {
    boost::uuids::uuid request_id{};
    boost::uuids::uuid call_id{};
    boost::uuids::uuid sender_id{};
    boost::uuids::uuid sender_device_id{};
};

// 媒体状态上报；report_seq为正整数，当前支持disconnected。
struct ParsedCallMediaState {
    boost::uuids::uuid request_id{};
    boost::uuids::uuid call_id{};
    boost::uuids::uuid sender_id{};
    boost::uuids::uuid sender_device_id{};
    std::uint64_t report_seq{};
    std::string media_state;
    std::optional<std::uint64_t> probe_id;
};

// Noise消息由客户端密码库生成；服务端仅解析身份、通话编号和握手字节。
struct ParsedCallHandshake {
    boost::uuids::uuid request_id{};
    boost::uuids::uuid call_id{};
    boost::uuids::uuid sender_id{};
    boost::uuids::uuid sender_device_id{};
    std::vector<std::uint8_t> packet;
};

// offer/answer是SDP协商，ice是候选地址；packet是客户端加密后的信令。
struct ParsedCallSignal {
    boost::uuids::uuid request_id{};
    boost::uuids::uuid call_id{};
    boost::uuids::uuid sender_id{};
    boost::uuids::uuid sender_device_id{};
    std::string signal_type;
    std::vector<std::uint8_t> packet;
};

// 只有客户端本机WebRTC连接成功后才发送，ok必须为true。
struct ParsedCallConnected {
    boost::uuids::uuid request_id{};
    boost::uuids::uuid call_id{};
    boost::uuids::uuid sender_id{};
    boost::uuids::uuid sender_device_id{};
};

/** @brief 业务 JSON 路由/格式及 Session 绑定检查，构造 Task 和 Reply；没有 Session map 所有权，保持 switch 路由结构。 */
class WebSocketDispatcher {
    public:
    using Task=std::function<void()>;
    using Reply = std::function<void(nlohmann::json)>;
    using CreateCall = std::function<void(const CallRecord&, std::vector<CallReceiverDevice>)>;
    // main提供调用ApnsService的入口；不让Dispatcher拥有服务或私钥。
    using AlertPush = std::function<void(const boost::uuids::uuid&)>;
    using AvatarUpload = std::function<std::variant<boost::uuids::uuid, AvatarErrorCode>(const boost::uuids::uuid&, std::string_view)>;
    //这个东西负责协调两个池
    using AnswerCall = std::function<bool(const boost::uuids::uuid&,  // call_id
    const boost::uuids::uuid&,  // receiver_id
    const boost::uuids::uuid&   // receiver_device_id

)>;
    using HandshakeCall = std::function<bool(const boost::uuids::uuid&,
        const boost::uuids::uuid&, const boost::uuids::uuid&, const std::string&)>;
    using SignalCall = std::function<bool(const boost::uuids::uuid&,
        const boost::uuids::uuid&, const boost::uuids::uuid&, const std::string&, const std::string&)>;
    using ConnectedCall = std::function<CallConnectedStatus(const boost::uuids::uuid&,
        const boost::uuids::uuid&, const boost::uuids::uuid&)>;
    using QueryCallState = std::function<void(const boost::uuids::uuid&,
        const boost::uuids::uuid&, const boost::uuids::uuid&)>;
    using ReportMediaState = std::function<void(const boost::uuids::uuid&,
        const boost::uuids::uuid&, const boost::uuids::uuid&, const std::uint64_t&, std::optional<std::uint64_t>, bool)>;
    using EndCall = std::function<bool(const boost::uuids::uuid&,const boost::uuids::uuid&,const boost::uuids::uuid&)>;
    explicit WebSocketDispatcher(ServiceThreadPool &threadPool,AuthMiddleWare &AuthMiddleWare,SessionIdentityService &sessionIdentityService, AvatarUpload avatarUpload = {}, AlertPush alertPush = {});
    /// @brief Route a frame using the identity and callbacks supplied by its worker.
    /// @note 排查请求先找对应 case，再沿任务捕获的回调回到 Worker 或 Pool。业务线程不能直接操作会话表。
    void dispatch(const boost::uuids::uuid &session_device_id,const boost::uuids::uuid &session_user_id,nlohmann::json frame,Reply reply, CreateCall createCall = {}, AnswerCall answerCall = {}, EndCall endCall = {}, HandshakeCall handshakeCall = {}, SignalCall signalCall = {}, ConnectedCall connectedCall = {}, ReportMediaState reportMediaState = {}, QueryCallState queryCallState = {});
private:
    std::optional<ParsedCallConnected> parseCallConnected(const nlohmann::json& payload,
        const boost::uuids::uuid& sender_id, const Reply& reply) const;
    std::optional<ParsedCallSignal> parseCallSignal(const nlohmann::json& payload,
        const boost::uuids::uuid& sender_id, const Reply& reply) const;
    std::optional<ParsedCallHandshake> parseCallHandshake(const nlohmann::json& payload,
        const boost::uuids::uuid& sender_id, const Reply& reply) const;
    /// @brief Decode a state query from a returning participant.
    /// @note 查询旨在确认能否继续原通话，无需再发接听请求。
    std::optional<ParsedCallState> parseCallState(const nlohmann::json& payload,
        const boost::uuids::uuid& sender_id, const Reply& reply) const;
    /// @brief Parse a participant’s media report and its ordering information.
    /// @note 区分客户端主动报告的序号和服务端发起的探测编号。
    std::optional<ParsedCallMediaState> parseCallMediaState(const nlohmann::json& payload,
        const boost::uuids::uuid& sender_id, const Reply& reply) const;
    std::optional<ParsedCallEnd> parseCallEnd(const nlohmann::json& payload,
        const boost::uuids::uuid& sender_id, const Reply& reply) const;
    std::optional<ParsedCallAnswer> parseCallAnswer(const nlohmann::json& payload,
        const boost::uuids::uuid& receiver_id, const Reply& reply) const;
    std::optional<ParsedCallRequest> parseCallRequest(const nlohmann::json& payload,
        const boost::uuids::uuid& caller_id, const Reply& reply) const;
    /// @brief Extract the target message for a recall operation.
    /// @note 目标消息 ID 指向原消息，撤回事件由数据库另行分配 ID。
    std::optional<ParsedDeleteMessage> parseDeleteMessage(const nlohmann::json& payload, const Reply& reply) const;
    /// @brief Decode an encrypted delivery request and report malformed input to the caller.
    /// @note 解析失败已通过 reply 回应。后续仍要在存储事务里检查收发权限。
    std::optional<ParsedNewMessage> parseNewMessage(const nlohmann::json& payload,const Reply& reply) const;
    std::optional<SyncEnvelopeRequest> parseSyncEnvelope(
        const nlohmann::json& payload, const Reply& reply) const;
    std::optional<AckEnvelopeRequest> parseAckEnvelope(
        const nlohmann::json& payload, const Reply& reply) const;
    /// @brief Compare request credentials and device identity with the active session.
    /// @note 握手成功后仍需核对本次请求，避免在已有连接上冒用其他账号或设备。
    bool validateSessionRequest(const AuthResult& authResult,const boost::uuids::uuid& session_user_id,
    const boost::uuids::uuid& session_device_id,const nlohmann::json& payload,const Reply& reply) const;


    ServiceThreadPool &threadPool_;
    AuthMiddleWare &AuthMiddleWare_;
    SessionIdentityService &sessionIdentityService_;
    AvatarUpload avatarUpload_;
    AlertPush alertPush_;

};


#endif //CPP_BACKEND_SERVER_WEBSOCKETDISPATCHER_H
