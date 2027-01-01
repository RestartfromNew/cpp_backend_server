/**
 * @file
 * @brief Coordinate profile, friendship, device and password operations.
 * @note 负责业务判断和密码校验。改密成功带回用户和设备 ID，由 Handler 在提交后通知网络层。
 */
//
// Created by yangb on 2026/9/2.
//

#ifndef CPP_BACKEND_SERVER_USERSERVICE_H
#define CPP_BACKEND_SERVER_USERSERVICE_H
#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>
#include <functional>


#include "Auth/RefreshTokenService.h"
#include "Auth/AccessTokenService.h"
#include "domain/AvatarErrorCode.h"
#include "repository/UserRepository.h"
class RefreshTokenService;
class EmailVerificationService;

enum class ResetPasswordStatus { Success, InvalidVerification, InvalidPassword, SamePassword };

struct ResetPasswordResult {
    ResetPasswordStatus status;
    boost::uuids::uuid user_id{};
    std::vector<boost::uuids::uuid> device_ids{};
};

enum class UserServiceErrorCode {
    UserNotFound,
    CannotAddSelf,
    InvalidPassword,
    RevokedDevice,
    NotYourDevice,
    DeviceNotFound,
    DeviceNotActive,
    NoSuchDevice,
    NotActivated,

};
/** @brief 内部凭据组合；不可写日志，也不能作为用户和设备已经通过验证的替代证据。 */
struct TokenPairs {
    std::string access_token;
    std::string refresh_token;
};

/** @brief 用户查询、好友操作及设备撤销业务；协调 Repository 并映射类型化结果，不操作 socket。 */
class UserService {
public:
    using AvatarChanged = std::function<void(const boost::uuids::uuid&, const boost::uuids::uuid&)>;

    explicit UserService(
        UserRepository& repository,
        RefreshTokenRepository& refresh_token_repository,
        AccessTokenService& access_token_service,
        RefreshTokenService& refresh_token_service,
        EmailVerificationService& emailVerificationService
    );

    EmailCodeVerificationResult verifyResetCode(const std::string& email, const std::string& code);
    std::optional<User> findUserByEmail(const std::string& email);
    std::optional<User> findUserByUserName(const std::string& username);
    std::optional<FriendshipRequestRecord> requestFriendship(const boost::uuids::uuid& my_uuid,const boost::uuids::uuid& friend_uuid,const std::string &message);
    std::optional<std::vector<FriendshipRequestRecord>> fetchFriendshipRequest(const boost::uuids::uuid& my_uuid);
    std::vector<FriendRecord> fetchFriends(const boost::uuids::uuid& my_uuid);
    FriendRequestProcessResult processFriendshipRequest(const boost::uuids::uuid& my_uuid,
        const boost::uuids::uuid& request_id, const std::string& process);
    std::variant<bool,UserServiceErrorCode> revokeUserDevice(const boost::uuids::uuid& my_uuid,const boost::uuids::uuid& device_id,const std::string &password);
    std::variant<bool,UserServiceErrorCode> verifyUserDevice(const boost::uuids::uuid& my_uuid,const boost::uuids::uuid& device_id);

    /// @brief Store an avatar and notify listeners about the new association.
    /// @note 头像更新后的通知通过 main 注入。沿回调查好友推送，沿 getOwnAvatar 查本账号同步。
    std::variant<boost::uuids::uuid, AvatarErrorCode> uploadAvatar(const boost::uuids::uuid& my_uuid,const std::string_view jpeg_bytes);
    // 在启动 HTTP 和 WebSocket 工作线程之前配置。
    void setAvatarChangedHandler(AvatarChanged handler);

    std::optional<OwnAvatar> getOwnAvatar(const boost::uuids::uuid& user_id);
    std::optional<std::string> getAvatarByID(const boost::uuids::uuid& avatar_id, const boost::uuids::uuid& my_uuid);


    // nullopt表示账号/设备不可用；0表示设备合法但没有available预密钥。
    std::optional<std::uint64_t> getPrekeyNumber(const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& device_id);
    /// @brief Reject password reuse and pass committed account and device identifiers to the handler.
    /// @note 带盐哈希不能重新生成后直接比较。先验证旧哈希，再写入新哈希并让事务复核旧值。
    ResetPasswordResult resetPassword(const boost::uuids::uuid& verification_id, const std::string& password);

private:
    bool verifyPassword( const std::string &password_hash, const std::string &password );
    bool checkPassword(const std::string &password);
    std::string passwordHash(const std::string &password);
    EmailVerificationService& emailVerificationService_;
    UserRepository& repository_;
    AccessTokenService &accessTokenService_;
    RefreshTokenService &refreshTokenService_;
    RefreshTokenRepository refresh_token_repository_;
    AvatarChanged avatarChanged_;
};


#endif //CPP_BACKEND_SERVER_USERSERVICE_H
