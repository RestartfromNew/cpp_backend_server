/**
 * @file
 * @brief Maintain connection identity, frame processing and heartbeat state.
 * @note fd 可被系统复用。跨线程回来的任务需要同时核对会话编号和设备 ID。
 */
//
// Created by yangb on 2026/9/28.
//

#ifndef CPP_BACKEND_SERVER_WEBSOCKETSESSION_H
#define CPP_BACKEND_SERVER_WEBSOCKETSESSION_H
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>
#include <boost/uuid/uuid.hpp>
#include <nlohmann/json_fwd.hpp>
#include "nlohmann/json.hpp"
#include "server/Connection.h"
enum class Opcode : std::uint8_t {
    Continuation = 0x0,
    Text         = 0x1,
    Binary       = 0x2,
    Close        = 0x8,
    Ping         = 0x9,
    Pong         = 0xA
};

/** @brief 协议帧的数据表示；payload 可能包含 Token 或密文，日志只记录长度及 opcode。 */
struct Frame {
    //一个websocket帧的结构
    //Fin
    bool fin = false;
    //类型
    Opcode opcode = Opcode::Continuation;
    // Already unmasked payload bytes.
    //可以把uint8——t转化为文本，图片等
    std::vector<std::uint8_t> payload;
};
enum class FrameParseStatus {
    Success, Error,NeedMoreData
};
/** @brief 帧解析状态、消费长度及解析结果；数据不完整应等待更多字节，不能当作完整消息执行业务。 */
struct FrameParseResult {
    FrameParseStatus status;
    std::size_t consumed;
    std::vector<Frame> frames;
};

/** @brief 单连接帧解析、缓冲与身份状态；只由所属 Worker 操作，session_id 防止 fd 重用造成误投。 */
class WebSocketSession {
public:
    using Clock = std::chrono::steady_clock;
    WebSocketSession(std::uint64_t id, const boost::uuids::uuid &user_id
        ,const boost::uuids::uuid & device_id,Connection&& connection) noexcept;
    [[nodiscard]] std::uint64_t id() const noexcept;
    Connection& connection() noexcept;
    //frame解析器
    /// @brief Decode an incoming WebSocket frame from buffered data.
    /// @note 协议头和负载可能分多次读到，先判断是否收齐。
    FrameParseResult FrameParse(std::string_view bytes);
    //frame编码器
    /// @brief Serialize a WebSocket frame for the connection output buffer.
    /// @note 编码只生成待发送字节，实际发送进度在 Worker 的可写事件中处理。
    std::vector<std::uint8_t> FrameEncoder(const Frame &frame);
    nlohmann::json ApplicationParse(const Frame& frame) const;
    void recordActivity() noexcept;
    void handlePong() noexcept;
    int getFd();
    const boost::uuids::uuid& deviceId() const noexcept { return device_id_; }
    //留下心跳检测机制
    bool shouldSendPing(Clock::time_point now,std::chrono::seconds ping_interval) ;
    bool PongTimeout(Clock::time_point now,std::chrono::seconds pong_timeout) ;
    /// @brief Record the start of a heartbeat response window.
    /// @note 发送探测和收到 Pong 是两个时点，超时判断要知道从何时开始等。
    void markPingSent(Clock::time_point now);
    std::uint64_t getFdByDeviceId(const boost::uuids::uuid &device_id);
    boost::uuids::uuid getDeviceId();
    std::uint64_t getSessionId();
    boost::uuids::uuid getUserId();


private:
    boost::uuids::uuid user_id_;
    boost::uuids::uuid device_id_;
    std::uint64_t id_;
    Connection connection_;
    //最后一次接收到客户端消息,包括pong和message
    Clock::time_point last_activity_{
        Clock::now()
    };
    //最近一次发送ping之间
    Clock::time_point ping_sent_at_{};
    //是否正在等待pong
    bool waiting_for_pong_ = false;
    //ping的id
    std::uint64_t ping_id_ = 0;
};


#endif //CPP_BACKEND_SERVER_WEBSOCKETSESSION_H
