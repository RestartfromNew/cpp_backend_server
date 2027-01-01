/**
 * @file
 * @brief Persist upload authorizations and resolve accessible storage objects.
 * @note 数据库记录文件状态和存储键。排查上传失败时要同时核对授权、认领和最终落库。
 */
//
// Created by yangb on 2026/11/11.
//

#ifndef CPP_BACKEND_SERVER_FILEREPOSITORY_H
#define CPP_BACKEND_SERVER_FILEREPOSITORY_H

#include "databases/DatabasePool.h"
#include "domain/FileError.h"
#include "domain/FileStorageInfo.h"
#include "domain/UploadPermission.h"

class FileRepository {
public:
    explicit FileRepository(DatabasePool& pool);
    // token_hash_hex 为 Service 计算的 SHA-256 十六进制字符串。新任务的 token 原文由 Service 填入。
    std::variant<UploadPermissionError, UploadPermissionGranted> createFileUploadPermission(
        const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id,
        const std::string& token_hash_hex, const UploadPermissionRequest& request);
    [[nodiscard]] VerifyPermissionResult verifyUploadPermission(const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& upload_id, const std::string& token_hash_hex, std::uint64_t content_length);
    /// @brief Claim a valid upload authorization for one transfer.
    /// @note 认领把授权状态推进到接收中，防止两条连接同时用一份凭据上传。
    std::variant<VerifyPermissionResult, ClaimedUpload> claimUpload(const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& upload_id, const std::string& token_hash_hex, std::uint64_t content_length);
    /// @brief Record completion and start the retention window for an unreferenced file.
    /// @note 文件已上传和消息已引用是两件事，排查过期要看未引用期限。
    bool finishUpload(const boost::uuids::uuid& upload_id, std::uint64_t size, const std::string& digest);
    void failUpload(const boost::uuids::uuid& upload_id, const std::string& code);

    [[nodiscard]] std::variant<FileError, FileStorageInfo> getFileStorageKey(const boost::uuids::uuid& attachment_id, const boost::uuids::uuid& uploader_id, const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id);

private:
    DatabasePool& pool_;
};


#endif //CPP_BACKEND_SERVER_FILEREPOSITORY_H
