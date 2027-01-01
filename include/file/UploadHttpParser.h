/**
 * @file
 * @brief Interpret upload request headers before streaming the body.
 * @note 这里只解析上传协议的请求头，大文件正文继续由 UploadReactor 分块处理。
 */
#pragma once

#include "http/HttpRequestHeadParser.h"

using UploadHeaderStatus = HttpRequestHeadStatus;
using UploadHeaderResult = HttpRequestHeadResult;

// 上传入口的请求头规则及原有错误码。
class UploadHttpParser {
public:
    static constexpr std::size_t max_header_bytes = HttpRequestHeadParser::max_header_bytes;
    [[nodiscard]] static UploadHeaderResult parse(std::string_view input);
};
