/**
 * @file
 * @brief Store, page, acknowledge and recall per-device envelopes.
 * @note 按发送设备与接收设备分配序号。撤回前先保存投递目标，否则删除后就找不到需要通知的设备。
 */
#ifndef CPP_BACKEND_SERVER_ENVELOPEREPOSITORY_H
#define CPP_BACKEND_SERVER_ENVELOPEREPOSITORY_H
#include "databases/DatabasePool.h"
#include "domain/NewMessage.h"
#include <optional>
#include "domain/AckEnvelopeRequest.h"
#include <domain/SyncEnvelopeRequest.h>
#include <domain/Envelope.h>
enum class NewMessageStatus { Success, Duplicate_request, PermissionDenied, Conflict };
/** @brief 存储业务状态及可选信封；成功/重复时携带原信封，拒绝不是数据库异常。 */
struct NewMessageResult {
    NewMessageStatus status;
    std::optional<Envelope> envelope = std::nullopt;
};
/** @brief 信封存储、分页同步与 ACK；事务内验证权限并分配设备对序号，基础设施失败抛 DatabaseError。 */
class EnvelopeRepository {
public:
    explicit EnvelopeRepository(DatabasePool& databasePool);
    // Returns business outcomes; infrastructure failures throw DatabaseError.
    /// @brief Check delivery rights, detect retries and allocate a device-pair sequence.
    /// @note 同一对设备的两个方向共享序号空间。相同标识的重试需要核对原有内容。
    NewMessageResult saveNewMessage(const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& sender_device_id,
        const NewTextMessageRequest& request);
    // nullopt 表示设备权限拒绝；空 envelopes 是成功但无新消息。未知 peer 的游标按 0 处理。
    /// @brief Page deliveries using the recipient identity and per-peer cursors.
    /// @note 未提交游标的发送设备也可能有历史记录，不能只查请求列出的设备。
    std::optional<EnvelopePage> syncEnvelopeRecord(const boost::uuids::uuid& user_id, const SyncEnvelopeRequest& request);
    // nullopt: device permission denied; empty vector: no matching envelopes.
    /// @brief Mark matching envelopes as received for the authenticated device.
    /// @note 重复 ACK 要保留首次接收时间。确认收到不等于解密成功。
    std::optional<std::vector<boost::uuids::uuid>> ackEnvelopes(
        const boost::uuids::uuid& user_id, const AckEnvelopeRequest& request);
    // nullopt 表示拒绝或未找到，空列表表示已撤回，非空列表仅含本次新建的事件。
    /// @brief Replace authorized deliveries with per-route recall events in one transaction.
    /// @note 撤回事件有自己的 message_id 和 seq，target_message_id 指向原消息。离线设备通过同步读取事件。
    std::optional<std::vector<Envelope>> deleteEnvelope(const boost::uuids::uuid& user_id,const boost::uuids::uuid& sender_device_id,const boost::uuids::uuid &target_message_id,
        const std::string& operation_id = {});
private:
    DatabasePool& databasePool_;
};
#endif
