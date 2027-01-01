/**
 * @file
 * @brief Serialize ticket issuance and one-time device login completion.
 * @note 签发时重新核对已验证的密码哈希。兑换时把消费票据、设备处理和刷新凭据写入同一事务。
 */
#pragma once
#include "domain/LoginTicket.h"
#include "databases/DatabasePool.h"
#include "repository/KeyRepository.h"
/** @brief 持久化 ticket 哈希；完成登录时锁行、复查过期，并将消费、设备登记和刷新凭据写入放在同一事务。 */
class LoginTicketRepository {
public:
    LoginTicketRepository(DatabasePool& pool, KeyRepository& keys) : pool_(pool), keys_(keys) {}
    /// @brief Lock and recheck the verified password before creating a ticket.
    /// @note 防止密码校验刚通过，改密事务就先提交，旧密码请求随后又签发票据。
    bool issue(const boost::uuids::uuid& user_id, const std::string& hash, const std::string& verified_password_hash);
    /// @brief Consume a ticket and persist device login in a single transaction.
    /// @note 票据行锁决定并发兑换的先后。后续写设备或刷新凭据失败时一并回滚。
    LoginTicketResult complete(const std::string& hash, const std::string& refresh_hash,
        const boost::uuids::uuid* device_id, const DeviceRegistrationInput* registration);
private:
    DatabasePool& pool_;
    KeyRepository& keys_;
};
