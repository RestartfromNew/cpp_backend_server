//
// Created by yangb on 2026/11/25.
//

#ifndef CPP_BACKEND_SERVER_CALLSERVICE_H
#define CPP_BACKEND_SERVER_CALLSERVICE_H

#include "repository/CallRepository.h"

class CallService {
public:
    explicit CallService(CallRepository& repository);
    boost::uuids::uuid createCallRecord(const boost::uuids::uuid& caller_id,
        const boost::uuids::uuid& receiver_id, const std::string& call_type);
private:
    CallRepository& repository_;
};


#endif //CPP_BACKEND_SERVER_CALLSERVICE_H
