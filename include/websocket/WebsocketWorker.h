/**
 * @file
 * @brief Own WebSocket sessions and process socket, task and timer events.
 * @note 外部线程通过队列和 eventfd 唤醒 Worker。实际修改会话、刷新发送缓冲区和关闭连接都在所属 Worker 执行。
 */
//
// Created by yangb on 2026/9/28.
//

#ifndef CPP_BACKEND_SERVER_WEBSOCKETWORKER_H
#define CPP_BACKEND_SERVER_WEBSOCKETWORKER_H
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <vector>
#include <memory>
#include <algorithm>
#include <cctype>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include "websocket/WebSocketSession.h"
#include "http/HttpResponseGenerator.h"
#include <sys/timerfd.h>

#include "http/AuthMiddleWare.h"
#include "http/HttpRequest.h"
#include "service/SessionIdentityService.h"
#include "websocket/WebSocketHandler.h"

class WebSocketPool;
class WebSocketDispatcher;

/** @brief HTTP 升级待办，拥有已移动的 Connection 和请求；由接收 Worker 验证后注册 Session。 */
struct PendingWebsocket {
    Connection connection;
    HttpRequest request;
};
/** @brief 独占本 Worker 的 Session map 和 epoll；跨线程通过队列/eventfd 投递，跨 Worker 路由经 Pool 在线目录。 */
class WebsocketWorker {
public:
    using Task=std::function<void()>;
    WebsocketWorker(std::size_t worker_id,WebSocketDispatcher &dispatcher,
        AuthMiddleWare &auth_middle_ware,SessionIdentityService &sessionIdentityService,WebSocketPool &pool);
    ~WebsocketWorker();
    /// @brief Hand an accepted connection to the worker through its inbound queue.
    /// @note 与业务任务分开唤醒，区分新连接到达和现有会话的业务结果。
    void transferSession(PendingWebsocket session);
    /// @brief Queue work and wake the event loop through its business descriptor.
    /// @note 任务本体留在队列，eventfd 只发唤醒信号。先入队再唤醒。
    void transferTask(Task task);
    void wakeup();
    void taskWakeup();
    void enqueuecloseSession(int fd,std::uint64_t session_id,const boost::uuids::uuid& device_id);
    /// @brief Request device revocation on this worker and return a completion future.
    /// @note 撤销设备使用 4001。完成信号用于服务器等待连接清理，无法证明客户端已清除凭据。
    std::future<void> revokeDeviceConnections(const boost::uuids::uuid& user_id,
        const boost::uuids::uuid& device_id);
    // 可由外部线程调用；只排队，目标 Worker 执行时再核对 fd/session/device。
    /// @brief Validate the destination again before buffering a text frame.
    /// @note Pool 查到在线和任务实际执行之间可能发生重连，不能只比较 fd。
    void enqueuePush(int fd,std::uint64_t session_id,const boost::uuids::uuid& device_id,nlohmann::json message);
    /// @brief Queue a password-change event followed by a private close frame.
    /// @note 先把通知和关闭帧排好顺序，再尝试发送。关闭码 4002 可单独触发客户端退出。
    void enqueueKickoff(int fd,std::uint64_t session_id,const boost::uuids::uuid& device_id);
private:
    std::size_t worker_id_;
    WebSocketDispatcher &dispatcher_;
    std::thread thread_;
    int epoll_fd_=-1;
    int event_fd_=-1;
    int business_fd_=-1;

    //timer用于定时唤醒线程来检测心跳
    int timer_fd_ = -1;
    std::atomic<bool> running_{false};
    std::mutex mutex_;
    HttpResponseGenerator response_generator_;
    //注意，这是worker从业务池中返回的，需要worker操作的任务，需要从这里取任务发出
    //和worker放入业务池的队列区别
    std::queue<Task> task_queue_;
    std::queue<PendingWebsocket> pending_session_queue_;
    // 线程封闭资源：只有 worker() 所属线程可读写，外部调用通过任务队列转交。
    std::unordered_map<int,std::unique_ptr<WebSocketSession>> websocket_sessions_map;
    std::unordered_set<int> closing_sessions_;
    std::unordered_map<int, std::chrono::steady_clock::time_point> revoke_deadlines_;
    std::unordered_map<int, std::vector<std::function<void()>>> close_completions_;
    WebSocketMessageHandler message_handler_;
    std::chrono::seconds heartbeat_interval_{30};
    std::chrono::seconds pong_timeout_{10};
    void worker();
    void handleWakeup();
    void handleTask();
    void acceptingSessions(PendingWebsocket session);
    /// @brief Retire a session and remove its matching pool index.
    /// @note 在线目录与 Worker 的会话表分别维护，删除时要把同一连接的标识传回 Pool。
    void removeSession(int fd, bool pong_timed_out = false);
    /// @brief Process readable frames and bind replies to the originating session.
    /// @note 业务完成时 fd 可能已经指向新连接。回包要使用收到请求时捕获的身份。
    void handleReadable(int fd);
    /// @brief Drain pending output and retire a closing session once drained.
    /// @note 暂时写不完就保留缓冲区，等下次可写事件继续。
    void handleWritable(int fd);
    void setWriteInterest(int fd, bool enabled);
    /// @brief Check heartbeat and pending forced-close deadlines.
    /// @note 超时时刻是判断阈值，实际清理要等定时器下一次扫描。
    void handleTimer();
    SessionIdentityService &sessionIdentityService_;
    AuthMiddleWare &auth_middle_ware_;
    WebSocketPool &pool_;



};


#endif //CPP_BACKEND_SERVER_WEBSOCKETWORKER_H
