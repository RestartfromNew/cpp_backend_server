/**
 * @file
 * @brief Persist device key material and claim one-time prekeys.
 * @note 一次性预密钥按目标设备领取。并发请求必须在同一事务里选中并更新密钥状态。
 */
//
// Created by yangb on 2026/10/7.
//

#ifndef CPP_BACKEND_SERVER_KEYREPOSITORY_H
#define CPP_BACKEND_SERVER_KEYREPOSITORY_H
    #include "RefreshTokenRepository.h"
#include "databases/DatabaseConnection.h"
#include "boost/uuid/uuid_io.hpp"
#include "databases/DatabaseError.h"
#include "domain/User.h"
#include "databases/ConnectionLease.h"
#include "databases/DatabasePool.h"
#include "domain/Device.h"
#include "domain/DeviceKeyBundle.h"
#include <unordered_map>
#include "domain/OneTimePrekey.h"

/** @brief 设备与公钥/一次性预密钥持久化；领取预密钥使用事务，带连接的登记重载服从调用者事务。 */
class KeyRepository {
public:
    // Caller owns the transaction; no nested lease/commit.
    Device RegisterNewDevice(DatabaseConnection& connection, const boost::uuids::uuid &user_id,std::string identity_public_key_hex,std::string device_name,std::string protocol_suite,
    std::string signed_prekey_id,std::string signed_prekey_public_hex,std::string signed_prekey_signature_hex);
    explicit KeyRepository(DatabasePool &databasePool);
    std::optional<Device> FindDeviceByDeviceId(const boost::uuids::uuid &user_id,const boost::uuids::uuid& device_id);
    // bool InsertNewDevice(const boost::uuids::uuid &user_id,std::string device_name,std::vector<std::uint8_t> identity_public_key,std::string protocol_suite);
    std::optional<std::vector<Device>> GetDevicesByUserId(const boost::uuids::uuid &user_id);
    std::vector<Device> GetUserDevicesByUserId(
        const boost::uuids::uuid& my_id, const boost::uuids::uuid& friend_id);
    Device RegisterNewDevice(const boost::uuids::uuid &user_id,std::string identity_public_key_hex,std::string device_name,std::string protocol_suite,
    std::string signed_prekey_id,std::string signed_prekey_public_hex,std::string signed_prekey_signature_hex);
    bool createNewOnetimeKey(const boost::uuids::uuid& user_id,
        const boost::uuids::uuid &device_id,std::unordered_map<int,std::string> prekey_record);
    /// @brief Claim an available prekey for the target device under a row lock.
    /// @note 并发领取时跳过其他事务锁定的行，避免把同一把一次性公钥分给两个请求。
    PrekeyClaimResult getOneTimeKey(const boost::uuids::uuid& my_id,
        const boost::uuids::uuid& friend_id, const boost::uuids::uuid& device_id);
    std::optional<DeviceKeyBundle> getDeviceKeyBundle(const boost::uuids::uuid &friend_id,const boost::uuids::uuid &my_id,const boost::uuids::uuid &device_id);

private:
    DatabasePool &databasePool_;
};


#endif //CPP_BACKEND_SERVER_KEYREPOSITORY_H
