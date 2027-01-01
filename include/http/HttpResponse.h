/**
 * @file
 * @brief Represent HTTP status, headers and response content.
 * @note 业务错误用稳定的错误码表达，最终写入网络前再序列化。
 */
//
// Created by yangb on 2026/9/9.
//

#ifndef CPP_BACKEND_SERVER_HTTPRESPONSE_H
#define CPP_BACKEND_SERVER_HTTPRESPONSE_H
#include <string>
#include "unordered_map"
#include "nlohmann/json.hpp"
enum class HttpStatus {
    Ok = 200,
    Created = 201,
    Accepted = 202,
    No_Content=204,
    Bad_Request = 400,
    Unauthorized = 401,
    Forbidden = 403,
    Not_Found = 404,
    Method_Not_Allowed = 405,
    Request_Timeout = 408,
    Payload_Too_Large = 413,
    Unsupported_Media_Type = 415,
    Unprocessable_Content = 422,
    Too_Many_Requests = 429,
    Internal_Server_Error = 500,
    Service_Unavailable = 503,
    Bad_Gateway = 502,
    Conflict=409,
    Switching_Protocol = 101
};
constexpr const char* reasonPhrase(HttpStatus status)
{
    switch (status) {
        case HttpStatus::Ok:
            return "OK";
        case HttpStatus::Created:
            return "Created";
        case HttpStatus::Accepted:
            return "Accepted";
        case HttpStatus::No_Content:
            return "No Content";
        case HttpStatus::Bad_Request:
            return "Bad Request";
        case HttpStatus::Forbidden:
            return "Forbidden";
        case HttpStatus::Not_Found:
            return "Not Found";
        case HttpStatus::Method_Not_Allowed:
            return "Method Not Allowed";
        case HttpStatus::Request_Timeout:
            return "Request Timeout";
        case HttpStatus::Payload_Too_Large:
            return "Payload Too Large";
        case HttpStatus::Unsupported_Media_Type:
            return "Unsupported Media Type";
        case HttpStatus::Unprocessable_Content:
            return "Unprocessable Content";
        case HttpStatus::Too_Many_Requests:
            return "Too Many Requests";
        case HttpStatus::Internal_Server_Error:
            return "Internal Server Error";
        case HttpStatus::Bad_Gateway:
            return "Bad Gateway";
        case HttpStatus::Service_Unavailable:
            return "Service Unavailable";
        case HttpStatus::Conflict:
            return "Conflict";
        case HttpStatus::Unauthorized:
            return "Unauthorized";
        case HttpStatus::Switching_Protocol:
            return "Switching Protocols";

    }

    return "Unknown";
}

/** @brief HTTP 状态、头和响应体；响应可能包含凭据，只记录状态与固定操作名，不打印完整 body。 */
struct HttpResponse {
    HttpStatus status{HttpStatus::Ok};
    std::unordered_map<std::string, std::string> headers;
    std::string body;
};
HttpResponse ErrorResponseMaker(HttpStatus status,std::string_view code,std::string_view message);
#endif //CPP_BACKEND_SERVER_HTTPRESPONSE_H
