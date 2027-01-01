/**
 * @file
 * @brief Describe file authorization and storage failures.
 * @note 上传授权与实际写盘分开进行，定位失败先看它发生在哪个阶段。
 */
#pragma once

enum class FileError {
    NoSuchFile,
    PermissionDenied,
    FileExpired,
    FileDeleted,
    FileNotReady,
    LookupFailed
};
