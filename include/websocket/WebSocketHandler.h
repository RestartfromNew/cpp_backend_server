/**
 * @file
 * @brief Process WebSocket frames and separate control traffic from application data.
 * @note Ping、Pong 和 Close 在协议层处理，完整业务消息才交给 Dispatcher。
 */
#ifndef CPP_BACKEND_SERVER_WEBSOCKETHANDLER_H
#define CPP_BACKEND_SERVER_WEBSOCKETHANDLER_H

#include <cstdint>
#include <vector>

#include "websocket/WebSocketSession.h"

enum class WebSocketHandleStatus {
    MessagesReady,
    NeedMoreData,
    PeerClosed,
    ProtocolError,
    IoError
};

/** @brief 协议读取结果和完整业务帧集合；output_queued 提示 Worker 开启可写事件。 */
struct WebSocketHandleResult {
    WebSocketHandleStatus status;
    std::vector<Frame> frames;
    bool output_queued = false;
};

/** @brief 处理单 Session 的协议读写及控制帧；业务 JSON 由 Dispatcher 处理，不在此访问业务数据库。 */
class WebSocketMessageHandler {
public:
    WebSocketHandleResult handleReadable(WebSocketSession& session);

private:
    /// @brief Dispatch control frames separately from application data.
    /// @note 控制帧可能需要立即排队回复，业务报文则继续向上交给 Dispatcher。
    bool handleFrame(
        WebSocketSession& session,
        Frame&& frame,
        WebSocketHandleResult& result
    );
};

#endif
