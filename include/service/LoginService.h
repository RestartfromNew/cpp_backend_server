/**
 * @file
 * @brief Check password credentials and request a short-lived login ticket.
 * @note 密码正确后只进入设备确认阶段，正式访问令牌由 LoginTicketService 完成登录时签发。
 */
#ifndef CPP_BACKEND_SERVER_LOGINSERVICE_H
#define CPP_BACKEND_SERVER_LOGINSERVICE_H
#include "repository/UserRepository.h"
#include <string>
#include "service/LoginTicketService.h"
#include "boost/uuid/uuid.hpp"

enum class LoginError {
    TooManyRequests, NoUserFound, InvalidCredentials, InternalError,
    ServiceUnavailable, NotActiveUser, Success
};
/** @brief 密码登录结果码及可选 ticket；只有 Success 才读取 ticket，原文只返回客户端。 */
struct LoginServiceResult {
    LoginError login;
    std::optional<std::string> login_ticket = std::nullopt;
    boost::uuids::uuid id{};
    std::string email{};
    std::string display_name{};
    std::string username{};
};
/** @brief 验证密码与账号状态后签发短期 ticket；不直接签发正式 Token。数据库异常交 HTTP 边界处理。 */
class LoginService {
public:
    LoginService(UserRepository& userRepository, LoginTicketService& tickets);
    ~LoginService() = default;
    /// @brief Verify the password and request a ticket for device completion.
    /// @note 认证成功仍要选择已有设备验证或新设备注册，客户端此时还拿不到正式访问凭据。
    LoginServiceResult loginByEmail(const std::string& email, const std::string& password);
private:
    UserRepository& userRepository_;
    LoginTicketService& tickets_;
    bool verifyPassword(const std::string& password_hash, const std::string& password);
};
#endif
