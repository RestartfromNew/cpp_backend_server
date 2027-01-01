/**
 * @file
 * @brief Route device traffic and coordinate live call state across workers.
 * @note 在线目录定位 Worker，通话索引定位 CallEntry。先取得共享指针再锁单条通话，避免无关通话互相等待。
 */
//
// Created by yangb on 2026/9/27.
//

#ifndef CPP_BACKEND_SERVER_WEBSOCKETPOOL_H
#define CPP_BACKEND_SERVER_WEBSOCKETPOOL_H
#include <condition_variable>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <queue>
#include <thread>
#include <vector>

#include "common/UniqueFd.h"
#include "http/HttpRequest.h"
#include "server/Connection.h"
#include "websocket/WebsocketWorker.h"
#include "service/ServiceThreadPool.h"
#include <memory>
#include <vector>
#include <boost/uuid/uuid.hpp>
#include <domain/Call.h>

#include "http/HttpRequest.h"

/** @brief WebSocket worker 数及现有容量配置；不应把字段存在视为所有内部队列已有背压限制。 */
struct WebSocketPoolConfig {
    int min_capacity;
    int max_task_capacity;
};
/** @brief 在线目录快照：worker/fd/session_id/user；投递后目标 Worker 再核对，避免断线重连和 fd 重用误发。 */
struct OnlineConnection {
    std::size_t worker_id;     // 属于哪个 Worker
    int fd;                    // 哪条连接
    std::uint64_t session_id;  // 防止断线后 fd 重用
    boost::uuids::uuid user_id;
};


class WebSocketDispatcher;

/** @brief 互斥保护设备在线目录并转投目标 Worker；不共享 Session 对象，不持有独立业务 Task 执行队列。 */
class WebSocketPool {
    public:
    using Task=std::function<void()>;
    WebSocketPool(const WebSocketPoolConfig &config,WebSocketDispatcher &dispatcher,AuthMiddleWare &auth_middle_ware,SessionIdentityService &sessionIdentityService, ServiceThreadPool &service_thread_pool);
    ~WebSocketPool();
    bool init();
    void close();
    /// @brief Assign an upgraded connection to a worker.
    /// @note HTTP 移交后由目标 Worker 创建会话，路由表要等身份校验通过才登记。
    bool forward_connections(PendingWebsocket && request);
    /// @brief Queue a message on the worker currently responsible for a device.
    /// @note 目录里保存的是路由快照，入队后由 Worker 复核。入队成功不等于客户端已收。
    void push_To_Device(const boost::uuids::uuid &device_id,  nlohmann::json);
    /// @brief Fan out a message to the indexed connections of one account.
    /// @note 每台设备都需要完整 JSON，第一次投递时不能移走后面还要复用的消息。
    void push_To_User(const boost::uuids::uuid &user_id,  nlohmann::json);
    /// @brief Record the latest route for a device.
    /// @note 同一设备重连会覆盖旧索引，覆盖本身不会销毁旧 Socket。
    void addIndex(const boost::uuids::uuid &device_id,const boost::uuids::uuid &user_id,std::size_t worker_id,int fd,std::uint64_t session_id);
    // 必须匹配 worker/fd/session_id 才删除，避免旧连接清理覆盖同设备新连接。
    /// @brief Remove the route only if its worker, descriptor and session still match.
    /// @note 旧连接的关闭事件可能迟到，不能因此删除刚建立的新连接。
    void removeIndex(const boost::uuids::uuid &device_id,std::size_t worker_id,int fd,std::uint64_t session_id, bool pong_timed_out = false);
    // HTTP/owner threads only; never wait from a WebSocket worker.
    /// @brief Ask workers to revoke matching device sessions and collect completion results.
    /// @note 等待 Worker 回报时不能占用在线目录锁，否则 Worker 清理索引也要等这把锁。
    bool closeSession(const boost::uuids::uuid &user_id,const boost::uuids::uuid &device_id);
    /// @brief Register a ringing call and dispatch invitations by device availability.
    /// @note 在线设备走 WebSocket，离线设备有 VoIP 绑定时走业务线程。真正推送前还要确认通话仍在响铃。
    void createNewCall(const CallRecord & call_record, std::vector<CallReceiverDevice> receiver_devices);
    /// @brief Authorize the answering device and claim a ringing call.
    /// @note 同一条记录的锁把检查与状态改变连在一起。不同设备抢接时，后到者会看到已经进入 Connecting。
    bool answerNewCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid &receiver_id,const boost::uuids::uuid &receiver_device_id);
    /// @brief Resolve the end reason and capture a single terminal call snapshot.
    /// @note 响铃时区分主叫取消与被叫拒接。接听后只处理参与通话的设备，时长从首次媒体接通起算。
    bool EndCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid &sender_id,const boost::uuids::uuid &sender_device_id);
    /// @brief Relay an opaque handshake packet during connection setup.
    /// @note 服务端负责检查参与者并寻找对端，端到端握手内容由客户端处理。
    bool HandShakeCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid & user_id, const boost::uuids::uuid & device_id,const std::string &packet_base64);
    /// @brief Forward negotiation data between the two selected devices.
    /// @note ICE 候选可能在已经通话后继续到达，所以这里也允许 Calling 状态。
    bool SignalCall(const boost::uuids::uuid& call_id, const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& device_id, const std::string& signal_type, const std::string& packet_base64);
    /// @brief Validate a media loss report and start or continue the recovery window.
    /// @note 上报序号按设备分别推进。媒体断线可能发生在双方 WebSocket 都在线时。
    void reportRtcDisconnect(const boost::uuids::uuid &call_id,const boost::uuids::uuid &user_id,const boost::uuids::uuid &device_id,const std::uint64_t &report_seq,
        std::optional<std::uint64_t> probe_id = std::nullopt);

    /// @brief Resolve recovery eligibility from live state or look up ended history.
    /// @note Map 命中也可能正在等待结束落库。能否恢复还要看状态、设备身份和截止时间。
    void queryCallState(const boost::uuids::uuid &call_id,const boost::uuids::uuid &user_id,const boost::uuids::uuid &device_id);
    /// @brief Record one endpoint’s readiness and promote the call when both are ready.
    /// @note 重连时还要确认两端信令都恢复。重复上报不会重置首次接通时间。
    CallConnectedStatus ConnectedCall(const boost::uuids::uuid& call_id,
        const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id);
    bool isDeviceCalling(const boost::uuids::uuid &device_id);
    /// @brief Accept a matching probe response and schedule the next check.
    /// @note 迟到的回包不能替下一轮探测作答。按探测编号、响应设备和截止时间筛选。
    void confirmMediaProbe(const boost::uuids::uuid& call_id, const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& device_id, std::uint64_t probe_id);
    /// @brief Handle signaling loss and probe the remaining participant when possible.
    /// @note 仅一端信令掉线时媒体仍可能正常。另一端也离线时没有可询问的设备。
    void CallDisconnectionDetection(const boost::uuids::uuid &device_id);
    /// @brief Queue password-change notifications for matching online devices.
    /// @note 一台设备投递失败不应中止其余投递。这里仅处理在线目录中可定位的会话。
    void kickoff(const boost::uuids::uuid & user_id,const std::vector<boost::uuids::uuid> &device_ids);

private:
    // mutex_ 保护设备到当前 Worker 会话的路由，通话状态另有记录锁。
    std::unordered_map<boost::uuids::uuid,OnlineConnection> online_connections_;
    WebSocketDispatcher &dispatcher_;
    // 借用main创建的服务池；投递后台任务前先释放Pool的锁。
    ServiceThreadPool &service_thread_pool_;
    AuthMiddleWare &auth_middle_ware_;
    std::mutex mutex_;
    WebSocketPoolConfig config_;
    std::vector<std::unique_ptr<WebsocketWorker>> websocket_workers_;
    bool initialized_ = false;
    bool stopping = true;
    std::size_t next_worker_ = 0;
    SessionIdentityService &sessionIdentityService_;
    // 锁只属于Pool的内存管理，不放入各层传递的CallRecord。
    struct CallEntry {
        std::mutex mutex; // 只保护这一通电话的record。
        CallRecord record;
    };
    // 查找用shared_lock；插入/删除用unique_lock。取得shared_ptr后先释放Map锁，再锁记录。
    std::shared_mutex calls_mutex_;
    std::unordered_map<boost::uuids::uuid, std::shared_ptr<CallEntry>> CallMap;
    // 由 calls_mutex_ 保护。已有记录锁时可以取 Map 锁，反向顺序禁止。
    std::unordered_map<boost::uuids::uuid, boost::uuids::uuid> active_call_by_device_;
    /// @brief Release device reservations that still point to this call.
    /// @note 结束回调可能晚于下一通电话，删除前核对 call_id 能避免误删新占用。
    void removeActiveCallDevices(const CallRecord& call);
    bool isDeviceOnline(const boost::uuids::uuid& device_id);
    /// @brief Submit the terminal snapshot and retire the matching entry after persistence.
    /// @note 任务捕获快照和条目指针，写库期间无需持有单条通话锁。
    void enqueueCallEndSave(const std::shared_ptr<CallEntry>& entry, const CallEndRecord& end_record);
    std::mutex timer_mutex_;
    std::condition_variable_any timer_cv_;
    // 成员按声明逆序析构，线程必须先于它使用的条件变量和互斥锁析构。
    std::jthread call_time_thread_;
    /// @brief Check ringing, recovery and media probe deadlines until stopped.
    /// @note 先快照共享指针，再逐通话判断。状态改变在单条锁内，网络通知与数据库任务在锁外。
    void runTimerThread(std::stop_token token);
    void stopTimerThread();



};


#endif //CPP_BACKEND_SERVER_WEBSOCKETPOOL_H
