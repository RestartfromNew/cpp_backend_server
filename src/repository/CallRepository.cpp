//
// Created by yangb on 2026/11/25.
//

#include "repository/CallRepository.h"
#include "common/Logger.h"
#include "databases/ConnectionLease.h"
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <stdexcept>

CallRepository::CallRepository(DatabasePool& pool) : pool_(pool) {}

boost::uuids::uuid CallRepository::createCallRecord(const boost::uuids::uuid& caller_id,
    const boost::uuids::uuid& receiver_id, const std::string& call_type) {
    backend::logging::Scope operationLog{"CallRepository", "createCallRecord"};
    const auto call_id = boost::uuids::random_generator{}();
    const std::string parameters[] = {boost::uuids::to_string(call_id),
        boost::uuids::to_string(caller_id), boost::uuids::to_string(receiver_id), call_type};
    ConnectionLease lease{pool_};
    // 单条 INSERT 使用数据库自动提交；结束时间、接通时间保持 NULL，时长使用表默认值。
    auto result = lease.connection().execute(R"(
        INSERT INTO app.call_records (call_id, caller_id, receiver_id, call_type)
        VALUES ($1::uuid, $2::uuid, $3::uuid, $4::text)
        RETURNING call_id
    )", parameters);
    if (result.rowCount() != 1) throw std::runtime_error("Call record insert failed");
    return boost::uuids::string_generator{}(std::string{result.value(0, 0)});
}
