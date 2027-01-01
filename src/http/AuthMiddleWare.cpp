#include "common/Logger.h"
//
// Created by yangb on 2026/9/17.
//

#include "http/AuthMiddleWare.h"
AuthMiddleWare::AuthMiddleWare(AccessTokenService &accessTokenService):accessTokenService_(accessTokenService) {}
AuthResult AuthMiddleWare::authenticate(const HttpRequest &request)const{
    backend::logging::Scope operationLog{"AuthMiddleWare", "authenticate"};
    auto iterator = request.headers.find("authorization");
    if (iterator == request.headers.end()) {
        iterator = request.headers.find("Authorization");
    }
    if (iterator == request.headers.end()) {
        return AuthResult{AuthError::UnAuthorized};
    }
    const std::string& authorization = iterator->second;
    // 先用简单写法检查固定前缀。
    const std::string prefix = "Bearer ";
    if (!authorization.starts_with(prefix))
        return AuthResult{AuthError::UnAuthorized};
    const std::string access_token =authorization.substr(prefix.size());
    AccessTokenResult access_token_result=accessTokenService_.verify(access_token);
    if (std::holds_alternative<AccessTokenError>(access_token_result)) {
        const auto & error_type =std::get<AccessTokenError>(access_token_result);
        if (error_type==AccessTokenError::Invalid)
            return AuthResult{AuthError::UnAuthorized};
        if (error_type==AccessTokenError::Expired)
            return AuthResult{AuthError::Expired};
    }
    const boost::uuids::uuid authId=std::get<AuthIdentity>(access_token_result).userId;
    return AuthResult{authId};
}
// 这条入口接收已提取的认证字段，跟踪 WebSocket 请求时从这里继续查到 AccessTokenService。
AuthResult AuthMiddleWare::authenticate(const std::string& authorization) const {
    backend::logging::Scope operationLog{"AuthMiddleWare", "authenticate"};
    const std::string prefix = "Bearer ";

    if (!authorization.starts_with(prefix) ||
        authorization.size() == prefix.size()) {
        return AuthResult{AuthError::UnAuthorized};
        }

    const std::string accessToken =authorization.substr(prefix.size());
    const auto tokenResult =accessTokenService_.verify(accessToken);
    if (std::holds_alternative<AccessTokenError>(tokenResult)) {
        const auto error = std::get<AccessTokenError>(tokenResult);
        if (error == AccessTokenError::Expired) {
            return AuthResult{AuthError::Expired};
        }

        return AuthResult{AuthError::UnAuthorized};
    }
    return AuthResult{
        std::get<AuthIdentity>(tokenResult).userId
    };
}
