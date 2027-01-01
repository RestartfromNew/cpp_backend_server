/**
 * @file
 * @brief Persist call history and resolve eligible receiver devices.
 * @note 数据库记录通话起止与结果，实时抢接由 Pool 仲裁。被叫设备列表还可携带 VoIP 绑定。
 */
//
// Created by yangb on 2026/11/25.
//

#ifndef CPP_BACKEND_SERVER_CALLREPOSITORY_H
#define CPP_BACKEND_SERVER_CALLREPOSITORY_H

#include <boost/uuid/uuid.hpp>
#include <string>
#include "databases/DatabasePool.h"

#include "domain/Call.h"

class CallRepository {
public:
    explicit CallRepository(DatabasePool& pool);
    // 插入成功返回数据库确认的 call_id；数据库错误继续抛给边界处理。
    boost::uuids::uuid createCallRecord(const boost::uuids::uuid& caller_id,
        const boost::uuids::uuid& receiver_id, const std::string& call_type);
    /// @brief Load eligible receiver devices and their available VoIP bindings.
    /// @note 先确定被叫有哪些设备，再由 Pool 判断在线或离线。没有推送绑定也可能在线接听。
    std::vector<CallReceiverDevice> findReceiverDevices(const boost::uuids::uuid& user_id);
    std::optional<CallStateResult> queryEndedCall(const boost::uuids::uuid& call_id,
        const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id);
    /// @brief Persist the end time, duration and terminal reason for a call.
    /// @note 响铃超时没有媒体接通时间。接通后的时长按通话快照写入。
    bool finishCall(const CallEndRecord& record);
private:
    DatabasePool& pool_;
};


#endif //CPP_BACKEND_SERVER_CALLREPOSITORY_H
