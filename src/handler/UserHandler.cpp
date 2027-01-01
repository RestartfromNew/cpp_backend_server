#include "common/Logger.h"
//
// Created by yangb on 2026/9/8.
//

#include "../../include/handler/UserHandler.h"
#include "handler/UserHandler.h"
#include "handler/LoginTicketResponse.h"
#include "service/LoginTicketService.h"
#include "service/EmailVerificationService.h"
#include "service/ApnsService.h"
#include "domain/ApnsBindingRequest.h"
#include <regex>
#include "nlohmann/json.hpp"
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <algorithm>
#include <optional>
#include <string_view>
#include <system_error>

HttpResponse UserHandler::FetchFriends(const HttpRequest&, const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "FetchFriends"};
    try {
        const auto friends = userService_.fetchFriends(my_uuid);
        nlohmann::json body;
        body["friends"] = nlohmann::json::array();
        for (const auto& record : friends) {
            const auto& user = record.user;
            nlohmann::json friend_details;
            friend_details["id"] = boost::uuids::to_string(user.id);
            friend_details["username"] = user.username;
            friend_details["display_name"] = user.display_name;
            friend_details["avatar_id"] = nullptr;
            if (record.avatar_id) friend_details["avatar_id"] = boost::uuids::to_string(*record.avatar_id);
            body["friends"].push_back(std::move(friend_details));
        }
        HttpResponse response;
        response.status = HttpStatus::Ok;
        response.headers["Content-Type"] = "application/json";
        response.body = body.dump();
        return response;
    }
    catch (const DatabaseError& error) {
        std::cerr << "[FetchFriends] database failure; SQLSTATE=" << error.code() << '\n';
        if (error.kind() == DatabaseErrorKind::Connection) {
            return ErrorResponseMaker(HttpStatus::Service_Unavailable,
                "database_unavailable", "Service temporarily unavailable");
        }
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error,
            "fetch_friends_failed", "Unable to fetch friends");
    }
}
HttpResponse UserHandler::getResetEmailCode(const HttpRequest& request) {
    backend::logging::Scope operationLog{"UserHandler", "getResetEmailCode"};
    return requestEmailCode(request, EmailCodeType::Reset);
}
HttpResponse UserHandler::CheckRegistrationAvailaility(const HttpRequest& request) {
    backend::logging::Scope operationLog{"UserHandler", "CheckRegistrationAvailaility"};
    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "missing_request_body", "Request body is required");
    }
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_json", "Request body must be a valid JSON object");
    }
    auto infoIterator = body.find("email");
    if (infoIterator == body.end() || !infoIterator->is_string() || infoIterator->get_ref<const std::string&>().empty()) {
        infoIterator = body.find("username");
        if (infoIterator == body.end() || !infoIterator->is_string() || infoIterator->get_ref<const std::string&>().empty()) {
            return ErrorResponseMaker(HttpStatus::Bad_Request,
                "missing_register_information", "Email or username must be a non-empty string");
        }
    }

    const auto value = toLower(conversionInput(infoIterator->get<std::string>()));
    if (value.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "missing_register_information", "Email or username must not be blank");
    }
    try {
        const bool available = infoIterator.key() == "email" ?
            registerService_.checkEmailInfoAvaliability(value) :
            registerService_.checkUsernameInfoAvaliability(value);
        HttpResponse response;
        response.status = HttpStatus::Ok;
        response.headers["Content-Type"] = "application/json";
        response.headers["Cache-Control"] = "no-store";
        response.body = nlohmann::json{{"available", available}}.dump();
        return response;
    } catch (const DatabaseError& error) {
        backend::logging::Logger::write(backend::logging::Level::Error, "UserHandler", "registration_availability_failed",
            {{"sqlstate", error.code()}});
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08")) {
            return ErrorResponseMaker(HttpStatus::Service_Unavailable, "database_unavailable", "Service temporarily unavailable");
        }
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error,
            "registration_availability_failed", "Unable to check registration availability");
    }
}
HttpResponse UserHandler::VerifyResetEmailCode(const HttpRequest& request) {
    backend::logging::Scope operationLog{"UserHandler", "VerifyResetEmailCode"};
    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "missing_request_body", "Request body is required");
    }
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_json", "Request body must be a valid JSON object");
    }
    const auto field = body.find("email");
    if (field == body.end() || !field->is_string() || field->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "missing_email", "Email must be a non-empty string");
    }

    // 与注册入口一致，先去除首尾普通空格并转小写；同一值用于摘要、查库和收件地址。
    const auto email = toLower(conversionInput(field->get<std::string>()));
    static const std::regex email_pattern(R"(^[a-zA-Z0-9_+&*-]+(?:\.[a-zA-Z0-9_+&*-]+)*@(?:[a-zA-Z0-9-]+\.)+[a-zA-Z]{2,10}$)");
    if (email.size() > 254 || !std::regex_match(email, email_pattern)) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_email", "Invalid email");
    }

    const auto code = body.find("verification_code");
    if (code == body.end() || !code->is_string() || code->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "missing_verification_code",
            "Verification code must be a non-empty string");
    }

    try {
        // 保留前导零，非六位数字由共用验证逻辑计入错误次数。
        // 验证码作为字符串保留前导零。验证后的记录 ID 用于下一次请求，不能写入普通诊断日志。
        const auto verified = userService_.verifyResetCode(email, code->get_ref<const std::string&>());
        switch (verified.status) {
            case VerifyEmailCodeResponse::CodeDoNotMatch:
                return ErrorResponseMaker(HttpStatus::Bad_Request, "verification_code_mismatch",
                    "Verification code is incorrect or already used");
            case VerifyEmailCodeResponse::CodeExpired:
                return ErrorResponseMaker(HttpStatus::Bad_Request, "verification_code_expired",
                    "Request a new verification code");
            case VerifyEmailCodeResponse::ToMuchTry:
                return ErrorResponseMaker(HttpStatus::Too_Many_Requests, "verification_code_attempts_exceeded",
                    "Request a new verification code");
            case VerifyEmailCodeResponse::Verified: {
                if (verified.record_id.is_nil()) break;
                HttpResponse response;
                response.status = HttpStatus::Ok;
                response.headers["Content-Type"] = "application/json";
                response.headers["Cache-Control"] = "no-store";
                response.body = nlohmann::json{
                    {"success", true},
                    {"verification_id", boost::uuids::to_string(verified.record_id)}
                }.dump();
                return response;
            }
        }
    } catch (const DatabaseError& error) {
        backend::logging::Logger::write(backend::logging::Level::Error, "UserHandler",
            "reset_code_database_failed", {{"code", error.code()}});
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08"))
            return ErrorResponseMaker(HttpStatus::Service_Unavailable, "database_unavailable",
                "Service temporarily unavailable");
    } catch (const std::exception&) {
        backend::logging::Logger::write(backend::logging::Level::Error, "UserHandler", "reset_code_verify_failed");
    }
    return ErrorResponseMaker(HttpStatus::Internal_Server_Error, "verification_code_failed",
        "Unable to verify reset code");
}
HttpResponse UserHandler::ResetPassword(const HttpRequest& request) {
    backend::logging::Scope operationLog{"UserHandler", "ResetPassword"};
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (!body.is_object())
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_json", "Expected a JSON object");

    const auto id = body.find("verification_id");
    boost::uuids::uuid verificationId{};
    try {
        if (id != body.end() && id->is_string() && id->get_ref<const std::string&>().size() == 36)
            verificationId = boost::uuids::string_generator{}(id->get<std::string>());
    } catch (const std::runtime_error&) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_verification_id", "Invalid verification ID");
    }
    if (verificationId.is_nil())
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_verification_id", "Invalid verification ID");
    const auto password = body.find("new_password");
    if (password == body.end() || !password->is_string())
        return ErrorResponseMaker(HttpStatus::Bad_Request, "missing_new_password", "New password is required");

    try {
        const auto result = userService_.resetPassword(verificationId, password->get_ref<const std::string&>());
        switch (result.status) {
            case ResetPasswordStatus::InvalidVerification:
                return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_or_expired_verification",
                    "Verification is invalid or expired");
            case ResetPasswordStatus::InvalidPassword:
                return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_password", "Invalid new password");
            case ResetPasswordStatus::SamePassword:
                return ErrorResponseMaker(HttpStatus::Bad_Request, "same_password",
                    "New password must differ from the current password");
            case ResetPasswordStatus::Success: {
                // 改密已提交，下线通知失败不能改变本次 HTTP 结果。
                try {
                    // 设备列表来自刚提交的事务。这里触发异步投递，不等待客户端确认清除凭据。
                    webSocketPool_.kickoff(result.user_id, result.device_ids);
                } catch (...) {
                    backend::logging::Logger::write(backend::logging::Level::Error,
                        "UserHandler", "password_reset_kickoff_failed");
                }
                HttpResponse response;
                response.status = HttpStatus::Ok;
                response.headers["Content-Type"] = "application/json";
                response.headers["Cache-Control"] = "no-store";
                response.body = nlohmann::json{{"success", true}}.dump();
                return response;
            }
        }
    } catch (const DatabaseError& error) {
        backend::logging::Logger::write(backend::logging::Level::Error, "UserHandler",
            "password_reset_database_failed", {{"code", error.code()}});
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08"))
            return ErrorResponseMaker(HttpStatus::Service_Unavailable, "database_unavailable",
                "Service temporarily unavailable");
    } catch (const std::exception&) {
        backend::logging::Logger::write(backend::logging::Level::Error, "UserHandler", "password_reset_failed");
    }
    return ErrorResponseMaker(HttpStatus::Internal_Server_Error, "password_reset_failed", "Unable to reset password");
}
HttpResponse UserHandler::ProcessFriendshipRequest(
    const HttpRequest& request, const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "ProcessFriendshipRequest"};
    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "missing_request_body", "Request body is required");
    }
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "invalid_json", "Request body must be a valid JSON object");
    }
    const auto idField = body.find("request_id");
    const auto processField = body.find("process");
    if (idField == body.end() || !idField->is_string() ||
        idField->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "invalid_request_id", "request_id must be a UUID string");
    }
    if (processField == body.end() || !processField->is_string() ||
        processField->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "invalid_process", "process must be accepted, rejected or cancelled");
    }

    boost::uuids::uuid requestId;
    try {
        requestId = boost::uuids::string_generator{}(idField->get<std::string>());
    } catch (const std::runtime_error&) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "invalid_request_id", "request_id must be a UUID string");
    }
    const std::string process = processField->get<std::string>();
    try {
        const auto result = userService_.processFriendshipRequest(my_uuid, requestId, process);
        switch (result) {
            case FriendRequestProcessResult::Success:
            case FriendRequestProcessResult::AlreadyProcessed: {
                HttpResponse response;
                response.status = HttpStatus::Ok;
                response.headers["Content-Type"] = "application/json";
                response.body = nlohmann::json{
                    {"request_id", boost::uuids::to_string(requestId)},
                    {"status", process},
                    {"already_processed", result == FriendRequestProcessResult::AlreadyProcessed}
                }.dump();
                return response;
            }
            case FriendRequestProcessResult::NotFound:
                return ErrorResponseMaker(HttpStatus::Not_Found,
                    "friend_request_not_found", "Friend request not found");
            case FriendRequestProcessResult::Forbidden:
                return ErrorResponseMaker(HttpStatus::Forbidden,
                    "friend_request_forbidden", "You cannot perform this action on this request");
            case FriendRequestProcessResult::Conflict:
                return ErrorResponseMaker(HttpStatus::Conflict,
                    "friend_request_already_processed", "Friend request has a different final status");
            case FriendRequestProcessResult::InvalidAction:
                return ErrorResponseMaker(HttpStatus::Bad_Request,
                    "invalid_process", "process must be accepted, rejected or cancelled");
        }
        throw std::logic_error("Unhandled FriendRequestProcessResult");
    } catch (const DatabaseError& error) {
        // Log codes only: query details can contain user data.
        std::cerr << "[ProcessFriendshipRequest] database failure; SQLSTATE="
                  << error.code() << '\n';
        if (error.kind() == DatabaseErrorKind::Connection) {
            return ErrorResponseMaker(HttpStatus::Service_Unavailable,
                "database_unavailable", "Service temporarily unavailable");
        }
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error,
            "process_friend_request_failed", "Unable to process friend request");
    }
}

std::string UserHandler::toLower(std::string str) {std::transform(
        str.begin(),
        str.end(),
        str.begin(),
        [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        }
    );

    return str;
}
std::string UserHandler::conversionInput(const std::string& input) {
    const auto begin = input.find_first_not_of(' ');
    const auto end = input.find_last_not_of(' ');

    const std::string trimmedInput =begin == std::string::npos? std::string{}: input.substr(begin, end - begin + 1);
    return trimmedInput;
}

UserHandler::UserHandler(UserService& userService,RegisterService& registerService,
    LoginService &loginService,KeyService& keyService,WebSocketPool &web_socket_pool, LoginTicketService& tickets,
    EmailVerificationService& emailVerificationService, ApnsService& apnsService): userService_(userService),registerService_(registerService)
,loginService_(loginService),keyService_(keyService),webSocketPool_(web_socket_pool), tickets_(tickets),
emailVerificationService_(emailVerificationService), apnsService_(apnsService){}

HttpResponse UserHandler::register_installation_id(const HttpRequest& request) {
    backend::logging::Scope operationLog{"UserHandler", "register_installation_id"};
    const auto failure = [](HttpStatus status, const char* code, const char* message) {
        auto response = ErrorResponseMaker(status, code, message);
        response.headers["Cache-Control"] = "no-store";
        return response;
    };
    // 创建入口不接受旧安装 ID 或 secret，避免将创建误用为覆盖或找回。
    if (!request.body.empty()) {
        const auto body = nlohmann::json::parse(request.body, nullptr, false);
        if (body.is_discarded() || !body.is_object())
            return failure(HttpStatus::Bad_Request, "invalid_json", "Request body must be a JSON object");
        if (!body.empty())
            return failure(HttpStatus::Bad_Request, "invalid_request", "Installation creation accepts no fields");
    }
    try {
        const auto credentials = apnsService_.registerInstallation();
        HttpResponse response;
        response.status = HttpStatus::Created;
        response.headers["Content-Type"] = "application/json";
        response.headers["Cache-Control"] = "no-store";
        response.body = nlohmann::json{
            {"installation_id", boost::uuids::to_string(credentials.installation_id)},
            {"installation_secret", credentials.installation_secret}
        }.dump();
        return response;
    } catch (const DatabaseError& error) {
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08"))
            return failure(HttpStatus::Service_Unavailable, "database_unavailable", "Service temporarily unavailable");
        if (error.code() == "40001" || error.code() == "40P01")
            return failure(HttpStatus::Service_Unavailable, "retry_later", "Please retry later");
        return failure(HttpStatus::Internal_Server_Error, "installation_create_failed", "Unable to create installation");
    } catch (const std::exception&) {
        return failure(HttpStatus::Internal_Server_Error, "installation_create_failed", "Unable to create installation");
    }
}

HttpResponse UserHandler::Register(const HttpRequest &request) {
    backend::logging::Scope operationLog{"UserHandler", "Register"};
    HttpResponse response;
    if (request.body.empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_request_body",
            "Request body is required"
        );
    }
    const nlohmann::json body =nlohmann::json::parse(request.body,nullptr,false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "invalid_json",
            "Request body must be a valid JSON object"
        );
    }
    const auto emailIterator =body.find("email");

    if (emailIterator == body.end() ||!emailIterator->is_string() ||emailIterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_register_email",
            "Email must be a non-empty string"
        );
    }

    const auto passwordIterator =body.find("password");

    if (passwordIterator == body.end() ||!passwordIterator->is_string() ||passwordIterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_register_password",
            "Password must be a non-empty string"
        );
    }

    const auto displayNameIterator =body.find("display_name");
    if (displayNameIterator == body.end() ||!displayNameIterator->is_string() ||displayNameIterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_register_display_name",
            "Display name must be a non-empty string"
        );
    }
    const auto usernameIterator =body.find("username");
    if (usernameIterator == body.end() ||!usernameIterator->is_string() ||usernameIterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_register_username",
            "user name must be a non-empty string"
        );
    }
    const auto verification_codeIterator =body.find("verification_code");
    if (verification_codeIterator == body.end() ||!verification_codeIterator->is_string() ||verification_codeIterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_verification_code",
            "verification code must be a non-empty string"
        );
    }
    std::string verification_code=verification_codeIterator->get_ref<const std::string&>();
    std::string userEmail =emailIterator->get<std::string>();
    std::string userPassword =passwordIterator->get<std::string>();
    std::string userDisplayName =displayNameIterator->get<std::string>();
    std::string userName =usernameIterator->get<std::string>();
    userEmail=toLower(conversionInput(userEmail));
    userPassword=conversionInput(userPassword);
    userDisplayName=conversionInput(userDisplayName);
    userName=conversionInput(userName);
    RegisterResult registerResult= registerService_.RegisterUserByEmail(userEmail,userPassword,userDisplayName,userName,verification_code);
    auto user=registerResult.result;
    if (std::holds_alternative<User>(user)) {
        const User& user = std::get<User>(registerResult.result);
        nlohmann::json body;
        body["id"] = boost::uuids::to_string(user.id);
        body["display_name"] = user.display_name;
        body["username"]=user.username;
        response.body = body.dump();
        response.status=HttpStatus::Created;
        return response;
    }
    const auto error = std::get<RegisterError>(registerResult.result);
    switch (error) {
        case RegisterError::CodeDoNotMatch:
            return ErrorResponseMaker(HttpStatus::Bad_Request, "verification_code_mismatch", "Verification code is incorrect or already used");
        case RegisterError::CodeExpired:
            return ErrorResponseMaker(HttpStatus::Bad_Request, "verification_code_expired", "Request a new verification code");
        case RegisterError::ToMuchTry:
            return ErrorResponseMaker(HttpStatus::Too_Many_Requests, "verification_code_attempts_exceeded", "Request a new verification code");
        case RegisterError::RegisterFailed:
            return ErrorResponseMaker(
                HttpStatus::Internal_Server_Error,
                "register_failed",
                "Register failed"
            );
        case RegisterError::InvalidEmail:
            return ErrorResponseMaker(
                HttpStatus::Bad_Request,
                "invalid_email",
                "Invalid email"
            );

        case RegisterError::InvalidPassword:
            return ErrorResponseMaker(
                HttpStatus::Bad_Request,
                "invalid_password",
                "Password does not meet requirements"
            );

        case RegisterError::InvalidDisplayName:
            return ErrorResponseMaker(
                HttpStatus::Bad_Request,
                "invalid_display_name",
                "Display name must contain 1-50 Unicode code points"
            );

        case RegisterError::EmailExists:
            return ErrorResponseMaker(
                HttpStatus::Conflict,
                "email_already_exists",
                "This email is already registered"
            );

        case RegisterError::UsernameExists:
            return ErrorResponseMaker(
                HttpStatus::Conflict,
                "username_already_exists",
                "This username is already registered"
            );
        case RegisterError::InvalidUsername:
            return ErrorResponseMaker(
                HttpStatus::Bad_Request,
                "invalid_user_name",
                "Username must contain 3-30 lowercase letters, digits, dots, underscores or hyphens"
            );
    }
    throw std::logic_error("Unhandled RegisterError");
}
HttpResponse UserHandler::LoginByEmail(const HttpRequest& request) {
    backend::logging::Scope operationLog{"UserHandler", "LoginByEmail"};
    const auto makeResult = [](HttpStatus status, const char* code) {
        HttpResponse response;
        response.status = status;
        response.headers["Content-Type"] = "application/json";
        response.body = nlohmann::json{{"code", code}}.dump();
        return response;
    };
    if (request.body.empty()) {
        return makeResult(HttpStatus::Bad_Request, "missing_request_body");
    }
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return makeResult(HttpStatus::Bad_Request, "invalid_json");
    }
    const auto email = body.find("email");
    if (email == body.end() || !email->is_string() || email->get_ref<const std::string&>().empty()) {
        return makeResult(HttpStatus::Bad_Request, "missing_register_email");
    }
    const auto password = body.find("password");
    if (password == body.end() || !password->is_string() || password->get_ref<const std::string&>().empty()) {
        return makeResult(HttpStatus::Bad_Request, "missing_register_password");
    }
    try {
        const auto userEmail = toLower(conversionInput(email->get<std::string>()));
        const auto userPassword = conversionInput(password->get<std::string>());
        const auto result = loginService_.loginByEmail(userEmail, userPassword);
        switch (result.login) {
            case LoginError::Success: {
                if (!result.login_ticket) return makeResult(HttpStatus::Internal_Server_Error, "internal_error");
                auto response = makeResult(HttpStatus::Ok, "login_success");
                response.body = nlohmann::json{{"code", "login_success"},
                    {"login_ticket", *result.login_ticket}, {"expires_in", 300},
                    {"id", boost::uuids::to_string(result.id)}, {"email", result.email},
                    {"display_name", result.display_name}, {"username", result.username}}.dump();
                return response;
            }
            case LoginError::NoUserFound:
            case LoginError::InvalidCredentials:
                return makeResult(HttpStatus::Unauthorized, "invalid_credentials");
            case LoginError::NotActiveUser:
                return makeResult(HttpStatus::Forbidden, "account_disabled");
            case LoginError::TooManyRequests:
                return makeResult(HttpStatus::Service_Unavailable, "too_many_requests");
            case LoginError::ServiceUnavailable:
                return makeResult(HttpStatus::Service_Unavailable, "service_unavailable");
            case LoginError::InternalError:
                return makeResult(HttpStatus::Internal_Server_Error, "internal_error");
        }
        return makeResult(HttpStatus::Internal_Server_Error, "internal_error");
    } catch (const DatabaseError& error) {
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08")) {
            return makeResult(HttpStatus::Service_Unavailable, "service_unavailable");
        }
        return makeResult(HttpStatus::Internal_Server_Error, "internal_error");
    } catch (const std::exception&) {
        return makeResult(HttpStatus::Internal_Server_Error, "internal_error");
    }
}
HttpResponse UserHandler::getUser(const HttpRequest& request)
{
    backend::logging::Scope operationLog{"UserHandler", "getUser"};
    const auto emailHeader =request.headers.find("X-User-Email");
    HttpResponse response;
    response.headers["Content-Type"] = "application/json";
    // 请求缺少必要参数。
    if (emailHeader == request.headers.end() ||emailHeader->second.empty()) {
       response.status=HttpStatus::Bad_Request;
        response=ErrorResponseMaker(HttpStatus::Bad_Request,"missing_user_email","Missing X-User-Email header");
        return response;
    }
    const std::string& email = emailHeader->second;
    auto user = userService_.findUserByEmail(email);
    // 查询成功，但没有对应用户。
    if (!user) {
       response=ErrorResponseMaker(HttpStatus::Not_Found,"user_not_found","User not found");
        return response;
    }
    // 查询到用户。
    response.status=HttpStatus::Ok;
    nlohmann::json body;
    body["id"] = user->id;
    body["display_name"] = user->display_name;
    response.body = body.dump();
    return response;
};

HttpResponse UserHandler::verifyaccess(const HttpRequest& request) {
    backend::logging::Scope operationLog{"UserHandler", "verifyaccess"};
    std::cout<<"access_token received"<<std::endl;
    HttpResponse response;
    response.status=HttpStatus::Ok;
    nlohmann::json body;
    body["success"] = "success";
    return response;
}
HttpResponse UserHandler::FindUserByUsername(const HttpRequest& request,const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "FindUserByUsername"};
    HttpResponse response;
    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
        "missing_request_body",
            "Request body is required"
        );
    }
    const nlohmann::json body =nlohmann::json::parse(request.body,nullptr,false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "invalid_json",
            "Request body must be a valid JSON object"
        );
    }
    const auto userNameIterator =body.find("username");
    if (userNameIterator == body.end() ||!userNameIterator->is_string() ||userNameIterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_username",
            "user name must be a non-empty string"
        );
    }
    std::string username =userNameIterator->get<std::string>();
    auto result=userService_.findUserByUserName(username);
    if (result==std::nullopt)
        return ErrorResponseMaker(HttpStatus::Not_Found,"user_not_found","User not found");
    if (result->id==my_uuid) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,"cannot_find_myself","Can not Search for Myself");
    }
    nlohmann::json response_body;
    response_body["id"] = boost::uuids::to_string(result->id);
    response_body["display_name"] =result->display_name;
    response_body["username"] = result->username;
    response.body = response_body.dump();
    response.status=HttpStatus::Ok;
    return response;



}
HttpResponse UserHandler::FindUserByEmail(const HttpRequest& request,const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "FindUserByEmail"};
    HttpResponse response;
    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
        "missing_request_body",
            "Request body is required"
        );
    }
    const nlohmann::json body =nlohmann::json::parse(request.body,nullptr,false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "invalid_json",
            "Request body must be a valid JSON object"
        );
    }
    const auto emailIterator =body.find("email");
    if (emailIterator == body.end() ||!emailIterator->is_string() ||emailIterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_email",
            "email must be a non-empty string"
        );
    }
    std::string email =emailIterator->get<std::string>();
    auto result=userService_.findUserByEmail(email);
    if (result==std::nullopt)
        return ErrorResponseMaker(HttpStatus::Not_Found,"user_not_found","User not found");
    if (result->id==my_uuid) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,"cannot_find_myself","Can not Search for Myself");
    }
    nlohmann::json response_body;
    response_body["id"] = boost::uuids::to_string(result->id);
    response_body["display_name"] =result->display_name;
    response_body["username"] = result->username;
    response.body = response_body.dump();
    response.status=HttpStatus::Ok;
    return response;



}
HttpResponse UserHandler::RequestFriendship(const HttpRequest& request,const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "RequestFriendship"};
    HttpResponse response;
    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
        "missing_request_body",
            "Request body is required"
        );
    }
    const nlohmann::json body =nlohmann::json::parse(request.body,nullptr,false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "invalid_json",
            "Request body must be a valid JSON object"
        );
    }
    const auto uuidIterator =body.find("friend_id");
    const auto messageIterator =body.find("message");
    std::string message;
    if (uuidIterator == body.end() ||!uuidIterator->is_string() ||uuidIterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_friend_id",
            "Must has friend_id"
        );
    }
    std::string friend_uuid_string =uuidIterator->get<std::string>();
    boost::uuids::uuid friend_uuid=boost::uuids::string_generator{}(friend_uuid_string);
    if (friend_uuid==my_uuid) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,"cannot_request_friendship_myself","Can not request Myself");
    }
    if (messageIterator == body.end() ||!messageIterator->is_string() ||messageIterator->get_ref<const std::string&>().empty())
        message="";
    else
        message=messageIterator->get<std::string>();

    try {
        auto result=userService_.requestFriendship(my_uuid,friend_uuid,message);
        if (result!=std::nullopt) {
            response.status=HttpStatus::Ok;
            try {
                nlohmann::json online_push;
                nlohmann::json online_send_request_body;
                online_send_request_body["request_id"]=boost::uuids::to_string(result->request_id);
                online_send_request_body["id"]=boost::uuids::to_string(result->id);
                online_send_request_body["display_name"]=result->display_name;
                online_send_request_body["username"]=result->username;
                online_send_request_body["message"] = result->message;
                online_push["type"] = "friend.request.received";
                online_push["unprocessed_requests"] =nlohmann::json::array({online_send_request_body});
                webSocketPool_.push_To_User(friend_uuid,online_push);
            } catch (const std::exception&) {
                // The request is already stored; recipients can fetch pending requests.
                std::cerr << "[RequestFriendship] notification failed after storage\n";
            }
            return response;
        }
            return ErrorResponseMaker(HttpStatus::Conflict,"request_already_exists","Friendship request already exists");



    }
    catch (const std::exception& error) {
        std::cerr
            << "[RequestFriendship] failed: "
            << error.what()
            << '\n';

        return ErrorResponseMaker(
            HttpStatus::Service_Unavailable,
            "request_friendship_failed",
            "Unable to send friend request"
        );
    }


}

HttpResponse UserHandler::FetchUnprocessedFriendship(const HttpRequest& request,const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "FetchUnprocessedFriendship"};
    HttpResponse response;
    try {
        nlohmann::json body;
        auto result=userService_.fetchFriendshipRequest(my_uuid);
        if (result==std::nullopt) {
            response.status=HttpStatus::Ok;
            body["unprocessed_requests"] = "None";
            response.body = body.dump();
            return response;
        }
        response.status=HttpStatus::Ok;
        body["unprocessed_requests"] = nlohmann::json::array();
        for (std::size_t i = 0; i < result->size(); ++i) {
            const auto& record = (*result)[i];
            nlohmann::json request_details;
            request_details["request_id"] =boost::uuids::to_string(record.request_id);
            request_details["id"] =boost::uuids::to_string(record.id);
            request_details["username"] = record.username;
            request_details["message"] = record.message;
            request_details["display_name"] = record.display_name;
            body["unprocessed_requests"].push_back(std::move(request_details));
        }
        response.headers["Content-Type"] = "application/json";
        response.body = body.dump();
        return response;
    }
    catch (const std::exception& error) {
        std::cerr<<error.what()<<std::endl;
        return ErrorResponseMaker(HttpStatus::Service_Unavailable,"fetch_new_request_failed","Failed to fetch newly created request");
    }

}

HttpResponse UserHandler::RevokeDevice(const HttpRequest& request,const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "RevokeDevice"};
    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "missing_request_body", "Request body is required");
    }
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "invalid_json", "Request body must be a valid JSON object");
    }
    const auto passwordIterator =body.find("password");
    if (passwordIterator == body.end() ||!passwordIterator->is_string() ||passwordIterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_password",
            "Password must be a non-empty string"
        );
    }
    std::string userPassword =passwordIterator->get<std::string>();
    const auto device_id_Iterator =body.find("deviceID");
    if (device_id_Iterator == body.end() ||!device_id_Iterator->is_string() ||device_id_Iterator->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(
            HttpStatus::Bad_Request,
            "missing_deviceID",
            "deviceID must be a non-empty string"
        );
    }
    const auto device_id_string = device_id_Iterator->get<std::string>();
    boost::uuids::uuid device_id;
    try {
        if (device_id_string.size() != 36 || device_id_string[8] != '-' ||
            device_id_string[13] != '-' || device_id_string[18] != '-' ||
            device_id_string[23] != '-') {
            throw std::invalid_argument("Invalid UUID format");
        }
        device_id = boost::uuids::string_generator{}(device_id_string);
        if (device_id.is_nil()) throw std::invalid_argument("Nil device UUID");
    } catch (const std::exception&) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "invalid_deviceID", "deviceID must be a non-nil UUID string");
    }
    const auto successResponse = [&](bool alreadyRevoked) {
        const bool websocketClosed = webSocketPool_.closeSession(my_uuid, device_id);
        HttpResponse response;
        response.status = websocketClosed ? HttpStatus::Ok : HttpStatus::Accepted;
        response.headers["Content-Type"] = "application/json";
        response.body = nlohmann::json{
            {"device_id", boost::uuids::to_string(device_id)},
            {"status", "revoked"}, {"already_revoked", alreadyRevoked},
            {"websocket_closed", websocketClosed}
        }.dump();
        return response;
    };
    try {
        // Use the password exactly as supplied; never log it or the request body.
        const auto result = userService_.revokeUserDevice(my_uuid, device_id, userPassword);
        if (const auto success = std::get_if<bool>(&result)) {
            if (*success) {
                return successResponse(false);
            }

            throw std::logic_error("Unexpected false revocation result");
        }
        switch (std::get<UserServiceErrorCode>(result)) {
            case UserServiceErrorCode::RevokedDevice:
                return successResponse(true);
            case UserServiceErrorCode::UserNotFound:
                return ErrorResponseMaker(HttpStatus::Not_Found,
                    "user_not_found", "Password login record not found");
            case UserServiceErrorCode::InvalidPassword:
                return ErrorResponseMaker(HttpStatus::Forbidden,
                    "invalid_password", "Password verification failed");
            case UserServiceErrorCode::NotYourDevice:
                return ErrorResponseMaker(HttpStatus::Forbidden,
                    "device_not_owned", "Device does not belong to the authenticated user");
            case UserServiceErrorCode::DeviceNotFound:
                return ErrorResponseMaker(HttpStatus::Not_Found,
                    "device_not_found", "Device not found");
            case UserServiceErrorCode::DeviceNotActive:
                return ErrorResponseMaker(HttpStatus::Conflict,
                    "device_not_active", "Only active devices can be revoked");
            default:
                throw std::logic_error("Unhandled revocation error");
        }
    } catch (const DatabaseError& error) {
        std::cerr << "[RevokeDevice] database failure; SQLSTATE=" << error.code() << '\n';
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08")) {
            return ErrorResponseMaker(HttpStatus::Service_Unavailable,
                "database_unavailable", "Retry revocation with the same deviceID");
        }
        if (error.code() == "40001" || error.code() == "40P01") {
            return ErrorResponseMaker(HttpStatus::Service_Unavailable,
                "retry_later", "Retry revocation with the same deviceID");
        }
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error,
            "revoke_device_failed", "Unable to revoke device");
    } catch (const std::exception&) {
        std::cerr << "[RevokeDevice] unexpected failure\n";
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error,
            "revoke_device_failed", "Unable to revoke device");
    }
}

HttpResponse UserHandler::DeviceVerification(const HttpRequest& request) {
    backend::logging::Scope operationLog{"UserHandler", "DeviceVerification"};
    if (request.body.empty()) return ErrorResponseMaker(HttpStatus::Bad_Request, "missing_request_body", "Request body is required");
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (!body.is_object()) return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_json", "Request body must be a JSON object");
    const auto ticket = body.find("login_ticket");
    if (ticket == body.end() || !ticket->is_string() || ticket->get_ref<const std::string&>().empty())
        return ErrorResponseMaker(HttpStatus::Unauthorized, "invalid_login_ticket", "Login ticket is required");
    const auto device = body.find("device_id");
    if (device == body.end() || !device->is_string())
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_device_id", "Device must be a non-nil UUID");
    boost::uuids::uuid deviceId{};
    try {
        const auto& text = device->get_ref<const std::string&>();
        if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-')
            throw std::invalid_argument("UUID format");
        deviceId = boost::uuids::string_generator{}(text);
        if (deviceId.is_nil()) throw std::invalid_argument("Nil UUID");
    } catch (const std::exception&) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_device_id", "Device must be a non-nil UUID");
    }
    try {
        return loginTicketResponse(tickets_.verifyDevice(ticket->get_ref<const std::string&>(), deviceId));
    } catch (const DatabaseError& error) {
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08"))
            return ErrorResponseMaker(HttpStatus::Service_Unavailable, "database_unavailable", "Login outcome uncertain; log in again");
        if (error.code() == "40001" || error.code() == "40P01")
            return ErrorResponseMaker(HttpStatus::Service_Unavailable, "retry_later", "Retry with the same ticket");
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error, "verification_device_failed", "Unable to complete login");
    } catch (const std::exception&) {
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error, "verification_device_failed", "Unable to complete login");
    }
}

HttpResponse UserHandler::uploadAvatar(const HttpRequest& request, const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "UploadAvatar"};

    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "missing_request_body", "JPEG request body is required");
    }
    constexpr std::size_t max_avatar_bytes = 256 * 1024;
    if (request.body.size() > max_avatar_bytes) {
        return ErrorResponseMaker(HttpStatus::Payload_Too_Large, "avatar_too_large", "Avatar must be at most 256 KiB");
    }

    const auto equals_ignore_case = [](std::string_view left, std::string_view right) {
        const auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch; };
        return std::equal(left.begin(), left.end(), right.begin(), right.end(), [&](char a, char b) { return lower(a) == lower(b); });
    };

    std::optional<std::string_view> content_type;
    for (const auto& [name, value] : request.headers) {
        if (equals_ignore_case(name, "transfer-encoding")) {
            return ErrorResponseMaker(HttpStatus::Bad_Request, "unsupported_avatar_transfer_encoding", "Send the JPEG with Content-Length");
        }

        // 普通 HTTP 解析器保留了头字段原有大小写，值可能包含前后空白。
        const auto start = value.find_first_not_of(" \t");
        const auto end = value.find_last_not_of(" \t");
        const auto trimmed = start == std::string::npos ? std::string_view{} : std::string_view{value}.substr(start, end - start + 1);
        if (equals_ignore_case(name, "content-encoding") && !equals_ignore_case(trimmed, "identity")) {
            return ErrorResponseMaker(HttpStatus::Unsupported_Media_Type, "unsupported_avatar_content_encoding", "Send the JPEG without HTTP content encoding");
        }
        if (equals_ignore_case(name, "content-type")) {
            if (content_type.has_value()) {
                return ErrorResponseMaker(HttpStatus::Bad_Request, "duplicate_content_type", "Only one Content-Type header is allowed");
            }
            content_type = trimmed;
        }
    }
    if (!content_type || !equals_ignore_case(*content_type, "image/jpeg")) {
        return ErrorResponseMaker(HttpStatus::Unsupported_Media_Type, "unsupported_avatar_content_type", "Content-Type must be image/jpeg");
    }
    const std::string_view jpeg_bytes{request.body};
    const auto result = userService_.uploadAvatar(my_uuid, jpeg_bytes);
    if (const auto* error = std::get_if<AvatarErrorCode>(&result)) {
        switch (*error) {
            case AvatarErrorCode::InvalidSize:
                return ErrorResponseMaker(HttpStatus::Unprocessable_Content, "invalid_avatar_dimensions", "Avatar must be exactly 512 x 512 pixels");
            case AvatarErrorCode::ParseFailed:
                return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_avatar_jpeg", "Avatar must be a complete and valid JPEG");
            case AvatarErrorCode::DecoderUnavailable:
                return ErrorResponseMaker(HttpStatus::Service_Unavailable, "avatar_decoder_unavailable", "Avatar validation is temporarily unavailable");
            case AvatarErrorCode::StorageFailed:
                return ErrorResponseMaker(HttpStatus::Internal_Server_Error, "avatar_storage_failed", "Unable to store avatar file");
            case AvatarErrorCode::UserUnavailable:
                return ErrorResponseMaker(HttpStatus::Forbidden, "avatar_user_unavailable", "An active account is required to upload an avatar");
            case AvatarErrorCode::DataBaseError:
                return ErrorResponseMaker(HttpStatus::Internal_Server_Error, "avatar_save_failed", "Unable to save avatar");
            case AvatarErrorCode::DatabaseUnavailable:
                return ErrorResponseMaker(HttpStatus::Service_Unavailable, "database_unavailable", "Avatar save could not be confirmed");
        }
        throw std::logic_error("Unhandled AvatarErrorCode");
    }

    HttpResponse response;
    response.status = HttpStatus::Ok;
    response.headers["Content-Type"] = "application/json";
    const nlohmann::json body = {{"avatar", {{"id", boost::uuids::to_string(std::get<boost::uuids::uuid>(result))}, {"size_bytes", jpeg_bytes.size()}}}};
    response.body = body.dump();
    return response;
}

HttpResponse UserHandler::get_avatar(const HttpRequest& request, const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "GetAvatar"};
    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "missing_request_body", "Request body is required");
    }
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "invalid_json", "Request body must be a valid JSON object");
    }
    const auto avatarIdIterator = body.find("avatar_id");
    if (avatarIdIterator == body.end() || !avatarIdIterator->is_string()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "invalid_avatar_id", "avatar_id must be a UUID string");
    }

    boost::uuids::uuid avatar_id;
    try {
        avatar_id = boost::uuids::string_generator{}(avatarIdIterator->get_ref<const std::string&>());
    } catch (const std::runtime_error&) {
        return ErrorResponseMaker(HttpStatus::Bad_Request,
            "invalid_avatar_id", "avatar_id must be a UUID string");
    }

    try {
        auto avatar = userService_.getAvatarByID(avatar_id, my_uuid);
        if (!avatar) {
            return ErrorResponseMaker(HttpStatus::Not_Found, "avatar_not_found", "Avatar not found");
        }
        HttpResponse response;
        response.status = HttpStatus::Ok;
        response.headers["Content-Type"] = "image/jpeg";
        response.body = std::move(*avatar);
        return response;
    } catch (const DatabaseError& error) {
        if (error.kind() == DatabaseErrorKind::Connection) {
            return ErrorResponseMaker(HttpStatus::Service_Unavailable,
                "database_unavailable", "Service temporarily unavailable");
        }
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error,
            "avatar_fetch_failed", "Unable to fetch avatar");
    } catch (const std::system_error&) {
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error,
            "avatar_read_failed", "Unable to read avatar file");
    }
}
HttpResponse UserHandler::GetVerificationEmailCode(const HttpRequest& request) {
    backend::logging::Scope operationLog{"UserHandler", "GetVerificationEmailCode"};
    return requestEmailCode(request, EmailCodeType::Register);
}

HttpResponse UserHandler::requestEmailCode(const HttpRequest& request, EmailCodeType type) {
    if (request.body.empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "missing_request_body", "Request body is required");
    }
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_json", "Request body must be a valid JSON object");
    }
    const auto field = body.find("email");
    if (field == body.end() || !field->is_string() || field->get_ref<const std::string&>().empty()) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "missing_email", "Email must be a non-empty string");
    }

    // 与注册入口一致，先去除首尾普通空格并转小写；同一值用于摘要、查库和收件地址。
    const auto email = toLower(conversionInput(field->get<std::string>()));
    static const std::regex email_pattern(R"(^[a-zA-Z0-9_+&*-]+(?:\.[a-zA-Z0-9_+&*-]+)*@(?:[a-zA-Z0-9-]+\.)+[a-zA-Z]{2,10}$)");
    if (email.size() > 254 || !std::regex_match(email, email_pattern)) {
        return ErrorResponseMaker(HttpStatus::Bad_Request, "invalid_email", "Invalid email");
    }

    try {
        const auto result = emailVerificationService_.getVerificationEmailCode(email, type);
        // 找回入口不通过响应区分已注册、未注册和冷却中的邮箱。
        if (type == EmailCodeType::Reset && result != GetVerificationEmailCodeResponse::UnknowError) {
            HttpResponse response;
            response.status = HttpStatus::Ok;
            response.headers["Content-Type"] = "application/json";
            response.body = nlohmann::json{
                {"success", true}, {"code", "verification_code_requested"},
                {"expires_in", 300}, {"resend_after", 60}
            }.dump();
            return response;
        }
        switch (result) {
            case GetVerificationEmailCodeResponse::EmailRegistered:
                return ErrorResponseMaker(HttpStatus::Conflict, "email_already_exists", "This email is already registered");
            case GetVerificationEmailCodeResponse::ToMuchRequest: {
                auto response = ErrorResponseMaker(HttpStatus::Too_Many_Requests,
                    "too_many_requests", "Please wait before requesting another code");
                response.headers["Retry-After"] = "60";
                return response;
            }
            case GetVerificationEmailCodeResponse::Send: {
                HttpResponse response;
                response.status = HttpStatus::Ok;
                response.headers["Content-Type"] = "application/json";
                // Send 表示 SMTP 接受提交；验证码由邮件送达，不放入 HTTP 响应。
                response.body = nlohmann::json{
                    {"success", true}, {"code", "verification_code_sent"},
                    {"expires_in", 300}, {"resend_after", 60}
                }.dump();
                return response;
            }
            case GetVerificationEmailCodeResponse::EmailNotRegistered:
            case GetVerificationEmailCodeResponse::UnknowError:
                return ErrorResponseMaker(HttpStatus::Service_Unavailable,
                    "verification_email_send_failed", "Unable to send verification email");
        }
    } catch (const DatabaseError& error) {
        backend::logging::Logger::write(backend::logging::Level::Error, "UserHandler", "email_code_database_failed",
            {{"code", error.code()}});
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08")) {
            return ErrorResponseMaker(HttpStatus::Service_Unavailable, "database_unavailable", "Service temporarily unavailable");
        }
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error, "verification_code_failed", "Unable to create verification code");
    } catch (const std::exception&) {
        backend::logging::Logger::write(backend::logging::Level::Error, "UserHandler", "email_code_failed");
        return ErrorResponseMaker(HttpStatus::Internal_Server_Error, "verification_code_failed", "Unable to create verification code");
    }
    throw std::logic_error("Unhandled GetVerificationEmailCodeResponse");
}
HttpResponse UserHandler::bindingIOStoken(const HttpRequest& request, const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "bindingIOStoken"};
    const auto failure = [](HttpStatus status, std::string_view code, std::string_view message) {
        auto response = ErrorResponseMaker(status, code, message);
        response.headers["Cache-Control"] = "no-store";
        return response;
    };
    if (request.body.empty())
        return failure(HttpStatus::Bad_Request, "missing_request_body", "Request body is required");
    // 本接口只有短字段，不接收完整消息或任意大 token。
    if (request.body.size() > 16 * 1024)
        return failure(HttpStatus::Payload_Too_Large, "request_body_too_large", "Request body exceeds 16 KiB");
    const auto body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object())
        return failure(HttpStatus::Bad_Request, "invalid_json", "Request body must be a JSON object");

    for (const char* field : {"installation_id", "secret", "device_id", "environment", "push_kind", "token"}) {
        const auto value = body.find(field);
        if (value == body.end())
            return failure(HttpStatus::Bad_Request, std::string{"missing_"} + field,
                std::string{field} + " is required");
        if (!value->is_string() || value->get_ref<const std::string&>().empty())
            return failure(HttpStatus::Bad_Request, std::string{"invalid_"} + field,
                std::string{field} + " must be a non-empty string");
    }

    ApnsBindingRequest parsed{};
    parsed.user_id = my_uuid;
    const auto parseUuid = [&](const char* field, boost::uuids::uuid& output) {
        const auto& text = body.at(field).get_ref<const std::string&>();
        if (text.size() != 36 || text[8] != '-' || text[13] != '-' ||
            text[18] != '-' || text[23] != '-') return false;
        try {
            output = boost::uuids::string_generator{}(text);
            return !output.is_nil();
        } catch (const std::exception&) {
            return false;
        }
    };
    if (!parseUuid("installation_id", parsed.installation_id))
        return failure(HttpStatus::Bad_Request, "invalid_installation_id", "installation_id must be a non-nil UUID");
    if (!parseUuid("device_id", parsed.device_id))
        return failure(HttpStatus::Bad_Request, "invalid_device_id", "device_id must be a non-nil UUID");

    const auto& secret = body.at("secret").get_ref<const std::string&>();
    if (secret.size() != 64 || secret.find_first_not_of("0123456789abcdef") != std::string::npos)
        return failure(HttpStatus::Bad_Request, "invalid_secret", "secret must contain 64 lowercase hexadecimal characters");
    parsed.secret = secret; // 不 trim、不转换大小写，后续按原文验证摘要。

    const auto& environment = body.at("environment").get_ref<const std::string&>();
    if (environment == "sandbox") parsed.environment = Environment::sandbox;
    else if (environment == "production") parsed.environment = Environment::production;
    else return failure(HttpStatus::Bad_Request, "invalid_environment", "environment must be sandbox or production");

    const auto& kind = body.at("push_kind").get_ref<const std::string&>();
    if (kind == "alert") parsed.push_kind = PushKind::alert;
    else if (kind == "voip") parsed.push_kind = PushKind::voip;
    else return failure(HttpStatus::Bad_Request, "invalid_push_kind", "push_kind must be alert or voip");

    const auto& token = body.at("token").get_ref<const std::string&>();
    if (token.size() > 1024 || token.size() % 2 != 0 ||
        token.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        return failure(HttpStatus::Bad_Request, "invalid_token", "token must be even-length hexadecimal text within 1024 characters");
    parsed.token = token;
    std::transform(parsed.token.begin(), parsed.token.end(), parsed.token.begin(), [](char ch) {
        return ch >= 'A' && ch <= 'F' ? static_cast<char>(ch - 'A' + 'a') : ch;
    });

    try {
        const auto result = apnsService_.bindIOSToken(parsed);
        switch (result.status) {
            case ApnsBindingStatus::InvalidInstallation:
                return failure(HttpStatus::Forbidden, "invalid_installation_credentials", "Installation credentials are invalid");
            case ApnsBindingStatus::InstallationRevoked:
                return failure(HttpStatus::Forbidden, "installation_revoked", "Installation is revoked");
            case ApnsBindingStatus::DeviceUnavailable:
                return failure(HttpStatus::Forbidden, "device_unavailable", "An active device belonging to the user is required");
            case ApnsBindingStatus::TokenConflict:
                return failure(HttpStatus::Conflict, "push_token_conflict", "Push token is already assigned to another installation");
            case ApnsBindingStatus::Success: break;
        }
        if (!result.write) throw std::logic_error("Missing committed binding result");
        const auto& write = *result.write;
        const auto& binding = write.binding;
        HttpResponse response;
        response.status = HttpStatus::Ok; // 数据库创建/更新成功统一200，缓存结果单独返回。
        response.headers["Content-Type"] = "application/json";
        response.headers["Cache-Control"] = "no-store";
        response.body = nlohmann::json{
            {"installation_id", boost::uuids::to_string(binding.installation_id)},
            {"binding_id", boost::uuids::to_string(binding.binding_id)},
            {"device_id", boost::uuids::to_string(binding.device_id)},
            {"environment", binding.environment == Environment::sandbox ? "sandbox" : "production"},
            {"push_kind", binding.push_kind == PushKind::alert ? "alert" : "voip"},
            {"state", "active"}, {"revision", binding.revision},
            {"updated_at", std::chrono::duration_cast<std::chrono::seconds>(binding.updated_at.time_since_epoch()).count()},
            {"created", write.created}, {"changed", write.changed}, {"redis_synced", write.redis_synced}
        }.dump();
        return response;
    } catch (const DatabaseError& error) {
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08"))
            return failure(HttpStatus::Service_Unavailable, "database_unavailable", "Service temporarily unavailable");
        if (error.code() == "40001" || error.code() == "40P01")
            return failure(HttpStatus::Service_Unavailable, "retry_later", "Please retry later");
        if (error.code() == "23505")
            return failure(HttpStatus::Conflict, "binding_conflict", "Binding conflicts with another registration");
        return failure(HttpStatus::Internal_Server_Error, "apns_binding_failed", "Unable to save APNs binding");
    } catch (const std::invalid_argument&) {
        return failure(HttpStatus::Bad_Request, "invalid_request", "Invalid push binding parameters");
    } catch (const std::exception&) {
        return failure(HttpStatus::Internal_Server_Error, "apns_binding_failed", "Unable to save APNs binding");
    }
}

HttpResponse UserHandler::getOwnAvatar(const HttpRequest& request, const boost::uuids::uuid& user_id) {
    if (!request.body.empty())
        return ErrorResponseMaker(HttpStatus::Bad_Request, "unexpected_request_body",
            "This GET endpoint does not accept a body");

    const auto avatar = userService_.getOwnAvatar(user_id);
    nlohmann::json body{{"avatar_id", nullptr}, {"updated_at", nullptr}};
    if (avatar) {
        body["avatar_id"] = boost::uuids::to_string(avatar->avatar_id);
        body["updated_at"] = avatar->updated_at_ms;
    }
    HttpResponse response;
    response.status = HttpStatus::Ok;
    response.headers["Content-Type"] = "application/json";
    response.headers["Cache-Control"] = "no-store";
    response.body = body.dump();
    return response;
}

HttpResponse UserHandler::getPrekeyNumber(
    const HttpRequest& request, const boost::uuids::uuid& my_uuid) {
    backend::logging::Scope operationLog{"UserHandler", "getPrekeyNumber"};
    const auto failure = [](HttpStatus status, std::string_view code, std::string_view message) {
        auto response = ErrorResponseMaker(status, code, message);
        response.headers["Cache-Control"] = "no-store";
        return response;
    };
    if (!request.body.empty())
        return failure(HttpStatus::Bad_Request, "unexpected_request_body", "This GET endpoint does not accept a body");
    // HTTP头名称不区分大小写；拒绝不同大小写重复传入，避免设备选择歧义。
    const std::string* device_text = nullptr;
    for (const auto& [name, value] : request.headers) {
        std::string lowered = name;
        std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char ch) {
            return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : static_cast<char>(ch);
        });
        if (lowered != "deviceid") continue;
        if (device_text)
            return failure(HttpStatus::Bad_Request, "duplicate_device_id", "Supply deviceID only once");
        device_text = &value;
    }
    if (!device_text)
        return failure(HttpStatus::Bad_Request, "missing_device_id", "deviceID header is required");
    boost::uuids::uuid device_id;
    try {
        if (device_text->size() != 36 || (*device_text)[8] != '-' || (*device_text)[13] != '-' ||
            (*device_text)[18] != '-' || (*device_text)[23] != '-')
            throw std::invalid_argument("UUID format");
        device_id = boost::uuids::string_generator{}(*device_text);
        if (device_id.is_nil()) throw std::invalid_argument("Nil UUID");
    } catch (const std::exception&) {
        return failure(HttpStatus::Bad_Request, "invalid_device_id", "deviceID must be a non-nil UUID");
    }
    try {
        const auto count = userService_.getPrekeyNumber(my_uuid, device_id);
        if (!count)
            return failure(HttpStatus::Forbidden, "device_unavailable", "An active device belonging to the current user is required");
        HttpResponse response;
        response.status = HttpStatus::Ok;
        response.headers["Content-Type"] = "application/json";
        response.headers["Cache-Control"] = "no-store";
        response.body = nlohmann::json{
            {"device_id", boost::uuids::to_string(device_id)}, {"available_count", *count}
        }.dump();
        return response;
    } catch (const DatabaseError& error) {
        if (error.kind() == DatabaseErrorKind::Connection || error.code().starts_with("08"))
            return failure(HttpStatus::Service_Unavailable, "database_unavailable", "Service temporarily unavailable");
        return failure(HttpStatus::Internal_Server_Error, "prekey_inventory_failed", "Unable to query prekey inventory");
    } catch (const std::exception&) {
        return failure(HttpStatus::Internal_Server_Error, "prekey_inventory_failed", "Unable to query prekey inventory");
    }
}
