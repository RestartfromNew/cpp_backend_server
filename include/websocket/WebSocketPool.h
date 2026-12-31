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
    bool forward_connections(PendingWebsocket && request);
    void push_To_Device(const boost::uuids::uuid &device_id,  nlohmann::json);
    void push_To_User(const boost::uuids::uuid &user_id,  nlohmann::json);
    void addIndex(const boost::uuids::uuid &device_id,const boost::uuids::uuid &user_id,std::size_t worker_id,int fd,std::uint64_t session_id);
    // 必须匹配 worker/fd/session_id 才删除，避免旧连接清理覆盖同设备新连接。
    void removeIndex(const boost::uuids::uuid &device_id,std::size_t worker_id,int fd,std::uint64_t session_id, bool pong_timed_out = false);
    // HTTP/owner threads only; never wait from a WebSocket worker.
    bool closeSession(const boost::uuids::uuid &user_id,const boost::uuids::uuid &device_id);
    void createNewCall(const CallRecord & call_record, std::vector<CallReceiverDevice> receiver_devices);
    bool answerNewCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid &receiver_id,const boost::uuids::uuid &receiver_device_id);
    bool EndCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid &sender_id,const boost::uuids::uuid &sender_device_id);
    bool HandShakeCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid & user_id, const boost::uuids::uuid & device_id,const std::string &packet_base64);
    bool SignalCall(const boost::uuids::uuid& call_id, const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& device_id, const std::string& signal_type, const std::string& packet_base64);
    void reportRtcDisconnect(const boost::uuids::uuid &call_id,const boost::uuids::uuid &user_id,const boost::uuids::uuid &device_id,const std::uint64_t &report_seq,
        std::optional<std::uint64_t> probe_id = std::nullopt);

    void queryCallState(const boost::uuids::uuid &call_id,const boost::uuids::uuid &user_id,const boost::uuids::uuid &device_id);
    CallConnectedStatus ConnectedCall(const boost::uuids::uuid& call_id,
        const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id);
    bool isDeviceCalling(const boost::uuids::uuid &device_id);
    void confirmMediaProbe(const boost::uuids::uuid& call_id, const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& device_id, std::uint64_t probe_id);
    void CallDisconnectionDetection(const boost::uuids::uuid &device_id);
    void kickoff(const boost::uuids::uuid & user_id,const std::vector<boost::uuids::uuid> &device_ids);

private:
    //device_id 和worker的归谁关系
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
    void removeActiveCallDevices(const CallRecord& call);
    bool isDeviceOnline(const boost::uuids::uuid& device_id);
    void enqueueCallEndSave(const std::shared_ptr<CallEntry>& entry, const CallEndRecord& end_record);
    std::mutex timer_mutex_;
    std::condition_variable_any timer_cv_;
    // 成员按声明逆序析构，线程必须先于它使用的条件变量和互斥锁析构。
    std::jthread call_time_thread_;
    void runTimerThread(std::stop_token token);
    void stopTimerThread();



};


#endif //CPP_BACKEND_SERVER_WEBSOCKETPOOL_H
