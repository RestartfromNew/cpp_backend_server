/**
 * @file
 * @brief Represent per-device delivery data and synchronization pages.
 * @note message_id 串起同一条消息的多份投递，envelope_id 用于逐条确认。撤回事件另有目标消息 ID。
 */
//
// Created by yangb on 2026/10/13.
//

#ifndef CPP_BACKEND_SERVER_ENVELOPE_H
#define CPP_BACKEND_SERVER_ENVELOPE_H
#include <boost/uuid/uuid.hpp>
#include <vector>
#include <string>
#include <cstdint>
/** @brief 已存储信封：message_id 用于客户端重试，envelope_id 是记录 ID，seq 是无向设备对内序号，packet 为不透明字节。 */
struct Envelope {
    boost::uuids::uuid envelope_id;
    boost::uuids::uuid message_id;
    boost::uuids::uuid sender_device_id;
    boost::uuids::uuid recipient_device_id;
    std::string protocol_version;
    std::vector<std::uint8_t> packet;
    std::int64_t seq;
    std::int64_t created_at_ms{}; // 数据库创建时间，Unix 毫秒。
    std::vector<boost::uuids::uuid> attachment_ids;
    // 先判断事件类型。revoke 按目标 ID 处理，不走普通消息的密文解码分支。
    std::string event_type = "message";
    boost::uuids::uuid target_message_id{}; // 仅 revoke 使用。

};
/** @brief 同步分页结果；空列表是合法成功，has_more 指示继续按游标拉取，不能当作身份拒绝。 */
struct EnvelopePage {
    std::vector<Envelope> envelopes;
    bool has_more = false;
};
#endif //CPP_BACKEND_SERVER_ENVELOPE_H
