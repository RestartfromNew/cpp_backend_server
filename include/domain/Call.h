//
// Created by yangb on 2026/12/7.
//

#ifndef CPP_BACKEND_SERVER_CALL_H
#define CPP_BACKEND_SERVER_CALL_H
#include <boost/uuid/uuid.hpp>
#include <chrono>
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

struct CallRecord {
    boost::uuids::uuid caller_id;
    boost::uuids::uuid receiver_id;
    boost::uuids::uuid request_id;
    boost::uuids::uuid call_id;
    boost::uuids::uuid caller_device_id;
    boost::uuids::uuid receiver_device_id;
    CallState call_state;
    bool caller_connected = false;
    bool receiver_connected = false;
    std::vector<CallReceiverDevice> receiver_devices; // 查询结果，随后交给Pool管理。
    std::chrono::steady_clock::time_point ring_deadline;
    // 尚未接通时为空；媒体连接成功后设置。
    std::chrono::steady_clock::time_point ringing_start_time;
    std::optional<std::chrono::steady_clock::time_point> connected_at;
    std::chrono::steady_clock::time_point callEnded_time;
    std::chrono::seconds duration{0};
};
#endif //CPP_BACKEND_SERVER_CALL_H
