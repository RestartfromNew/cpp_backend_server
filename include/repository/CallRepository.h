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
    std::vector<CallReceiverDevice> findReceiverDevices(const boost::uuids::uuid& user_id);
    std::optional<CallStateResult> queryEndedCall(const boost::uuids::uuid& call_id,
        const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id);
    bool finishCall(const CallEndRecord& record);
private:
    DatabasePool& pool_;
};


#endif //CPP_BACKEND_SERVER_CALLREPOSITORY_H
