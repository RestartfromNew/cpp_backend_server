/**
 * @file
 * @brief Generate and verify purpose-bound email codes and submit mail.
 * @note 发信和验码必须按相同顺序拼接用途、邮箱和验证码，前导零也属于验证码。
 */
//
// Created by yangb on 2026/11/18.
//

#ifndef CPP_BACKEND_SERVER_EMAILVERIFICATIONSERVICE_H
#define CPP_BACKEND_SERVER_EMAILVERIFICATIONSERVICE_H

#include <string>
#include <string_view>
#include <cstddef>
#include "domain/EmailVerifcationResult.h"
#include "repository/UserRepository.h"
#include <sodium.h>
#include <array>
#include <curl/curl.h>
struct MailPayload {
    std::string_view remaining;
};



class EmailVerificationService {
public:
    EmailVerificationService(UserRepository & user_repository);
    GetVerificationEmailCodeResponse getVerificationEmailCode(const std::string & email, EmailCodeType type = EmailCodeType::Register);
    // 仅验证，消费应与创建账号或重置票据在同一事务中完成。
    EmailCodeVerificationResult verifyCode(const std::string& email, const std::string& code, EmailCodeType type);

private:
    std::string generateCode();
    std::string makeCodeDigest(const std::string& email, const std::string& code, EmailCodeType type);
    UserRepository& user_repository_;
    std::array<unsigned char, crypto_auth_hmacsha256_KEYBYTES> code_hmac_key_;
    std::string SMTP_URL;
    std::string SMTP_USERNAME;
    std::string SMTP_PASSWORD;
    std::string SMTP_FROM;
    std::string SMTP_FROM_NAME;
    // libcurl 通过普通函数指针调用；邮件读取进度由 context 传入。
    static std::size_t readMail(char* buffer, std::size_t size, std::size_t count, void* context);
};


#endif //CPP_BACKEND_SERVER_EMAILVERIFICATIONSERVICE_H
