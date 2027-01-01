/**
 * @file
 * @brief Persist installation credentials and versioned push channels.
 * @note 先锁安装，再检查设备和旧绑定。切号可能使同一安装下的其他渠道也失效，返回值包含这些变化。
 */
#pragma once
#include "databases/DatabasePool.h"
#include <array>
#include <boost/uuid/uuid.hpp>
#include "domain/ApnsBindingResult.h"
#include <functional>
#include <optional>

class ApnsRepository {
public:
    explicit ApnsRepository(DatabasePool& pool);
    // 仅接收 SHA-256 原始摘要，不接收安装 secret 原文。
    void createInstallation(const boost::uuids::uuid& installation_id,
        const std::array<unsigned char, 32>& secret_hash);
    // 回调只在凭据/权限通过、行已锁定且即将改变授权时执行；不提交事务。
    // 由 Service 持有 Redis 协调逻辑，Repository 只提供准确的写入前边界。
    using BeforeBindingWrite = std::function<void(const std::optional<BindingRecord>&, bool)>;
    /// @brief Lock the installation and apply channel and ownership changes in one transaction.
    /// @note 有变化时调用 before_write，回调发生在改库前。切号还要停用旧账号的其他渠道。
    ApnsBindingResult bindToken(const BindingRecord& candidate,
        const std::array<unsigned char, 32>& secret_hash,
        const BeforeBindingWrite& before_write = {});
    // 按设备和渠道查询所有环境下的有效绑定；无结果为空vector，数据库错误抛异常。
    // 只保证查询快照有效；调用者回填Redis/发送前仍需校验暂停和版本。
    /// @brief Resolve eligible bindings for a target device and push kind.
    /// @note 发送方只知道目标设备，实际使用哪个 APNs 环境要看每条绑定。
    std::vector<BindingRecord> findBindingByDeviceId(const boost::uuids::uuid& device_id, const PushKind& push_kind);
private:
    DatabasePool& pool_;
};
