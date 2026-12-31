//
// Created by yangb on 2026/9/2.
//

#ifndef CPP_BACKEND_SERVER_USERREPOSITORY_H
#define CPP_BACKEND_SERVER_USERREPOSITORY_H
#include <cstdint>
#include <optional>
#include <boost/uuid/uuid.hpp>

#include <optional>
#include <variant>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <exception>

#include "RefreshTokenRepository.h"
#include "databases/DatabaseConnection.h"
#include "boost/uuid/uuid_io.hpp"
#include "databases/DatabaseError.h"
#include "domain/User.h"
#include "databases/ConnectionLease.h"
#include "databases/DatabasePool.h"
#include "domain/FriendshipRequestRecord.h"
#include "domain/FriendRequestProcess.h"
#include "domain/EmailVerifcationResult.h"
//负责接受service来的业务数据，包装成数据库需要形式，执行数据库连接和命令，返回service层处理需要的结果
//借用但是不拥有数据库连接，不负责析构
/** @brief 仅供密码验证使用的内部记录，含 password_hash；不能直接序列化成 API 响应或日志。 */
struct PasswordLoginRecord {
    boost::uuids::uuid id;
    std::string display_name;
    bool is_active;
    std::string password_hash;
    std::string username;
    std::string email; // 从密码凭据读取的登录邮箱。
};


// 设备验证的可区分拒绝原因；由 DeviceRelationException 传递，避免按异常文本分支。
enum class DeviceRelationError {
    NoSuchDevice,
    NotActivated,
    NotYourDevice
};
enum class RevokeDeviceResult {
    Success,
    DeviceNotFound,
    NotYourDevice,
    AlreadyRevoked,
    DeviceNotActive
};

struct FriendRecord {
    User user;
    std::optional<boost::uuids::uuid> avatar_id;
};
/** @brief 携带类型化设备关系拒绝原因；Service 通过 error() 映射状态，不能靠匹配 what() 文本判断。 */
class DeviceRelationException : public std::runtime_error {
public:
    explicit DeviceRelationException(DeviceRelationError error)
        : std::runtime_error("Device relation verification failed"),
          error_(error) {}

    DeviceRelationError error() const noexcept {
        return error_;
    }

private:
    DeviceRelationError error_;
};

/** @brief 用户、好友请求及设备关系的持久化入口；参数化 SQL，业务结果交 Service，基础设施失败保留异常。 */
struct OwnAvatar {
    boost::uuids::uuid avatar_id;
    std::int64_t updated_at_ms;
};

class UserRepository {
public:
    explicit UserRepository(DatabasePool &databasePool);
    std::optional<User> findByEmail(const std::string& email);
    std::variant<User, VerifyEmailCodeResponse> CreateNewUserByEmail(const std::string& email, const std::string& password_hash, const std::string& display_name, const std::string& username, const boost::uuids::uuid& code_record_id);
    std::optional<PasswordLoginRecord> FindLoginRecordByEmail(const std::string &email);
    std::optional<std::string> FindLoginRecordByUserId(const boost::uuids::uuid &user_id);

    std::optional<User> FindUserByUsername(const std::string &username);
    FriendshipRequestRecord CreateNewFriendship(const boost::uuids::uuid &my_id,const boost::uuids::uuid &friend_id,const std::string &message);
    std::optional<std::vector<FriendshipRequestRecord>> FetchUnprocessedRequest(const boost::uuids::uuid &my_id);
    std::vector<FriendRecord> FetchFriends(const boost::uuids::uuid& my_id);
    FriendRequestProcessResult processFriendshipRequest(const boost::uuids::uuid& my_id,
        const boost::uuids::uuid& request_id, FriendRequestAction action);
    bool VerifyFriendShip(const boost::uuids::uuid &my_id,const boost::uuids::uuid &friend_id);
    bool VerifyUserDeviceRelation(const boost::uuids::uuid &my_id,const boost::uuids::uuid &device_id);
    RevokeDeviceResult revokeUserDevice(const boost::uuids::uuid& my_id,
        const boost::uuids::uuid& device_id);
    std::optional<boost::uuids::uuid> saveAvatar(const boost::uuids::uuid& my_id, std::string_view avatar_bytes);
    std::optional<std::string> getAvatarById(const boost::uuids::uuid& avatar_id, const boost::uuids::uuid& my_id);
    EmailCodeVerificationResult verifyEmailCode(const std::string& email, const std::string& code_digest_hex, EmailCodeType type);
    // code_digest_hex 为验证码 HMAC-SHA256 摘要的 64 位十六进制文本；Send 表示记录已提交。
    GetVerificationEmailCodeResponse createEmailCodeRecord(const std::string& email, const std::string& code_digest_hex,EmailCodeType type);
    bool checkEmailAvaliability(const std::string &register_info);
    bool checkUsernameAvaliability(const std::string &register_info);
    std::optional<std::string> findResetPasswordHash(const boost::uuids::uuid& verification_id);
    // 成功返回用户 ID 和设备列表（可为空），验证失效返回 nullopt。
    using ResetAccount = std::pair<boost::uuids::uuid, std::vector<boost::uuids::uuid>>;
    std::optional<ResetAccount> resetPassword(
        const boost::uuids::uuid& verification_id, const std::string& old_hash, const std::string& new_hash);

    // nullopt表示账号/设备不可用；0表示设备合法但没有available预密钥。
    std::optional<OwnAvatar> getOwnAvatar(const boost::uuids::uuid& user_id);
    std::optional<std::uint64_t> getPrekeyNumber(const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& device_id);

private:
    DatabasePool &databasePool_;
    const char* configured_root;
};

#endif //CPP_BACKEND_SERVER_USERREPOSITORY_H
