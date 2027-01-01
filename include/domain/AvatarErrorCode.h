/**
 * @file
 * @brief Classify avatar operation failures for HTTP mapping.
 * @note 排查头像失败时分开看图片校验、文件操作和数据库关联。
 */
#pragma once

enum class AvatarErrorCode {
    InvalidSize,
    ParseFailed,
    DataBaseError,
    DatabaseUnavailable,
    DecoderUnavailable,
    StorageFailed,
    UserUnavailable
};
