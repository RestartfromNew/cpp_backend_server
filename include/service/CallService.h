/**
 * @file
 * @brief Validate call operations before accessing call history and routing data.
 * @note 通话开始时查被叫设备，结束时保存快照。WebSocketPool 管理的是这两次落库之间的实时状态。
 */
//
// Created by yangb on 2026/11/25.
//

#ifndef CPP_BACKEND_SERVER_CALLSERVICE_H
#define CPP_BACKEND_SERVER_CALLSERVICE_H

#include "repository/CallRepository.h"

#include "domain/Call.h"

class CallService {
public:
    explicit CallService(CallRepository& repository);
    boost::uuids::uuid createCallRecord(const boost::uuids::uuid& caller_id,
        const boost::uuids::uuid& receiver_id, const std::string& call_type);

    std::vector<CallReceiverDevice> findReceiverDevices(const boost::uuids::uuid& user_id);
    std::optional<CallStateResult> queryEndedCall(const boost::uuids::uuid& call_id,
        const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id);
    bool finishCall(const CallEndRecord& record);
private:
    CallRepository& repository_;
};


#endif //CPP_BACKEND_SERVER_CALLSERVICE_H
