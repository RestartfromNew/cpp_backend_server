//
// Created by yangb on 2026/12/7.
//

#ifndef CPP_BACKEND_SERVER_CALL_H
#define CPP_BACKEND_SERVER_CALL_H
#include <boost/uuid/uuid.hpp>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "domain/ApnsBinding.h"

// 有效设备即使没有VoIP绑定也保留，仍可通过WebSocket通知。
struct CallReceiverDevice {
    boost::uuids::uuid device_id{};
    std::vector<BindingRecord> voip_bindings;
};
// 结束时复制出的数据库任务数据；使用实际日期时间，不传steady_clock时间点。
struct CallEndRecord {
    boost::uuids::uuid call_id{};
    boost::uuids::uuid caller_id{};
    boost::uuids::uuid receiver_id{};
    std::optional<std::chrono::system_clock::time_point> connected_at;
    std::chrono::system_clock::time_point ended_at{};
    std::chrono::seconds duration{0};
    std::string end_reason; // cancelled / refused / hangup
};

enum class  CallState {
    Ringing,Connecting, CallEnded,Calling
};
// 就绪上报的业务结果；Waiting也表示本次已成功接收。
enum class CallConnectedStatus { Unavailable, Waiting, Connected };
// 通话状态查询结果，与下方Pool运行时的CallRecord分开。
// 查询接口用optional<CallStateResult>表达未找到；无权限的记录也不能对外返回。
struct CallStateResult {
    // true表示当前仍允许恢复；false不等于已结束，还需核对call_state/ended_at。
    // Map中已结束或已超过恢复期限的记录不能设置为true。
    bool reconnecting = false;
    boost::uuids::uuid call_id{};
    boost::uuids::uuid caller_id{};
    boost::uuids::uuid receiver_id{};
    std::string call_type; // audio / video；内存未保存时不要猜测。
    CallState call_state = CallState::CallEnded;

    // 数据库timestamptz使用system_clock；内存未提供的时间保持为空。
    std::optional<std::chrono::system_clock::time_point> started_at;
    std::optional<std::chrono::system_clock::time_point> connected_at;
    std::optional<std::chrono::system_clock::time_point> ended_at;
    std::chrono::seconds duration{0}; // 对应duration_seconds。
    std::string end_reason; // 未结束或数据库为NULL时为空。
};

struct CallRecord {
    boost::uuids::uuid caller_id;
    boost::uuids::uuid receiver_id;
    boost::uuids::uuid request_id;
    boost::uuids::uuid call_id;
    boost::uuids::uuid caller_device_id;
    boost::uuids::uuid receiver_device_id;
    CallState call_state;
    std::uint64_t caller_report_seq = 0;
    std::uint64_t receiver_report_seq = 0;
    std::uint64_t prod_id=0;
    unsigned int detection_misses = 0;
    boost::uuids::uuid detection_target_device_id{};
    //signaling表示用户的websocket连接是否在
    bool caller_signaling=false;
    bool receiver_signaling=false;
    //在断线恢复中使用这个字段
    bool reconnect=false;
    //在断线恢复中也使用这两个字段
    bool caller_connected = false;
    bool receiver_connected = false;
    std::vector<CallReceiverDevice> receiver_devices; // 查询结果，随后交给Pool管理。
    std::chrono::steady_clock::time_point ring_deadline;
    // 尚未接通时为空；媒体连接成功后设置。
    std::chrono::steady_clock::time_point ringing_start_time;
    std::optional<std::chrono::steady_clock::time_point> connected_at;
    std::optional<std::chrono::steady_clock::time_point> reconnect_time_end;
    std::chrono::steady_clock::time_point callEnded_time;
    std::chrono::seconds duration{0};
    std::optional<std::chrono::steady_clock::time_point> detection_response_deadline;
    std::optional<std::chrono::steady_clock::time_point> next_detection;
};
#endif //CPP_BACKEND_SERVER_CALL_H
