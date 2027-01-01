/**
 * @file
 * @brief Distinguish verification purposes, attempt outcomes and record identifiers.
 * @note 注册和重置密码复用发码逻辑，摘要与 SQL 都要使用同一个 purpose。
 */
//
// Created by yangb on 2026/11/18.
//

#ifndef CPP_BACKEND_SERVER_EMAILVERIFCATIONRESULT_H
#define CPP_BACKEND_SERVER_EMAILVERIFCATIONRESULT_H
#include <boost/uuid/uuid.hpp>
#include <stdexcept>
enum class EmailCodeType {
    Register,Reset
};

// SQL 和验证码摘要共用同一份用途映射。
inline const char* emailCodePurpose(EmailCodeType type) {
    switch (type) {
        case EmailCodeType::Register: return "register";
        case EmailCodeType::Reset: return "reset_password";
    }
    throw std::invalid_argument("Invalid email code type");
}

enum class GetVerificationEmailCodeResponse {
    EmailRegistered, ToMuchRequest, Send, UnknowError, EmailNotRegistered
};
enum class VerifyEmailCodeResponse {
  CodeDoNotMatch, CodeExpired,ToMuchTry,Verified
};
// Verified 时携带匹配记录的 ID，注册事务用它重新校验并消费。
struct EmailCodeVerificationResult {
    VerifyEmailCodeResponse status = VerifyEmailCodeResponse::CodeDoNotMatch;
    boost::uuids::uuid record_id{};
};
#endif //CPP_BACKEND_SERVER_EMAILVERIFCATIONRESULT_H
