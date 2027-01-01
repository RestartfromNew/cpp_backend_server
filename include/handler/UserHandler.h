/**
 * @file
 * @brief Translate account HTTP requests into service calls and responses.
 * @note 这里负责 JSON、状态码和提交后的通知。密码重置返回给 Pool 的设备列表只供服务器内部使用。
 */
//
// Created by yangb on 2026/9/8.
//

#ifndef CPP_BACKEND_SERVER_USERHANDLER_H
#define CPP_BACKEND_SERVER_USERHANDLER_H


#include "http/HttpRequest.h"
#include "domain/EmailVerifcationResult.h"
#include "service/UserService.h"
#include "nlohmann/json.hpp"
#include "http/HttpResponse.h"
#include <service/RegisterService.h>
#include "service/LoginService.h"
#include <boost/uuid/uuid_io.hpp>
#include <domain/FriendshipRequestRecord.h>
#include <stdexcept>

#include <exception>
#include <iostream>

#include "service/KeyService.h"
#include "websocket/WebSocketPool.h"


class LoginTicketService;
class EmailVerificationService;
class ApnsService;
/** @brief 用户 HTTP 协议边界：检查 JSON，调用 Service，映射状态与错误；在线通知在持久化成功后进行。 */
class UserHandler {
public:
    explicit UserHandler(UserService& userService,RegisterService& registerService,
        LoginService& loginService,KeyService& keyService,WebSocketPool& webSocketPool, LoginTicketService& tickets,
        EmailVerificationService& emailVerificationService, ApnsService& apnsService);
    HttpResponse getOwnAvatar(const HttpRequest& request, const boost::uuids::uuid& user_id);
    HttpResponse getPrekeyNumber(const HttpRequest& request, const boost::uuids::uuid& my_uuid);
    HttpResponse getUser(const HttpRequest& request);
    HttpResponse Register(const HttpRequest& request);
    HttpResponse LoginByEmail(const HttpRequest& request);
    HttpResponse FindUserByUsername(const HttpRequest& request,const boost::uuids::uuid&);
    HttpResponse FindUserByEmail(const HttpRequest& request,const boost::uuids::uuid&);
    HttpResponse RequestFriendship(const HttpRequest& request,const boost::uuids::uuid&);
    HttpResponse FetchUnprocessedFriendship(const HttpRequest& request,const boost::uuids::uuid&);
    HttpResponse FetchFriends(const HttpRequest& request,const boost::uuids::uuid& my_uuid);
    HttpResponse ProcessFriendshipRequest(const HttpRequest& request,
        const boost::uuids::uuid& my_uuid);
    HttpResponse verifyaccess(const HttpRequest& request);
    HttpResponse RevokeDevice(const HttpRequest& request,const boost::uuids::uuid& my_uuid);
    HttpResponse DeviceVerification(const HttpRequest& request);
    HttpResponse CheckRegistrationAvailaility(const HttpRequest& request);
    HttpResponse GetVerificationEmailCode(const HttpRequest& request);
    HttpResponse uploadAvatar(const HttpRequest& request,const boost::uuids::uuid& my_uuid);
    HttpResponse register_installation_id(const HttpRequest& request);
    HttpResponse get_avatar(const HttpRequest& request, const boost::uuids::uuid& my_uuid);
    /// @brief Parse an installation-bound push token for the authenticated account.
    /// @note 用户身份来自已认证请求，安装凭据和设备归属还需要在后续链路中复核。
    HttpResponse bindingIOStoken(const HttpRequest& request, const boost::uuids::uuid& my_uuid);
    HttpResponse getResetEmailCode(const HttpRequest& request);
    /// @brief Exchange an email code for a verified record identifier.
    /// @note 成功响应只用于下一步重置密码，不能当作登录凭据。
    HttpResponse VerifyResetEmailCode(const HttpRequest& request);
    /// @brief Redeem a verification ID and request sign-out after a successful password reset.
    /// @note 数据库成功后才调用 Pool。下线任务投递失败需要单独记录，客户端仍收到改密成功。
    HttpResponse ResetPassword(const HttpRequest& request);


private:
    /// @brief Share email input validation across registration and recovery.
    /// @note 重置入口对未注册和冷却中的邮箱也返回统一提示，HTTP 成功不证明邮件送达。
    HttpResponse requestEmailCode(const HttpRequest& request, EmailCodeType type);
    std::string toLower(std::string str);
    std::string conversionInput(const std::string &input);
    //Handler 保存一个service示例
    UserService& userService_;
    RegisterService& registerService_;
    LoginService & loginService_;
    KeyService& keyService_;
    WebSocketPool &webSocketPool_;
    LoginTicketService& tickets_;
    EmailVerificationService& emailVerificationService_;
    ApnsService& apnsService_;

};


#endif //CPP_BACKEND_SERVER_USERHANDLER_H
