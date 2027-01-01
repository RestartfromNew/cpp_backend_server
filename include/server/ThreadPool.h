/**
 * @file
 * @brief Dispatch incoming connections to HTTP workers.
 * @note 这里处理接入的 TCP 连接。WebSocket 升级后转给专用 Worker，业务任务另有 ServiceThreadPool。
 */
#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <set>
#include <thread>
#include <vector>
#include "common/UniqueFd.h"
#include "server/TcpServer.h"
#include "handler/Router.h"
#include "websocket/WebSocketPool.h"

/** @brief HTTP worker 数和待处理连接容量；max_capacity 是队列长度，不是动态扩容上限。 */
struct ThreadPoolConfig {
    int min_capacity; // Fixed worker count.
    int max_capacity; // Queue capacity, not dynamic thread count.
};
/** @brief HTTP 接入线程池：有界连接队列、活跃 fd 与停止协调；升级连接移动交给 WebSocketPool。 */
class ThreadPool {
public:
    ThreadPool(const ThreadPoolConfig&, TcpServer&, Router&, WebSocketPool&);
    ~ThreadPool();
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;
    bool init();
    void running(const std::function<bool()>& stopRequested = {});
    void requestStop(); // Thread-safe, no join.
    void close(); // Owner thread only, after running() returns; repeatable.
    bool is_Running();
private:
    /// @brief Handle queued HTTP connections and hand upgrades to the WebSocket pool.
    /// @note 普通请求由 HTTP 层处理，协议升级后同一连接的后续事件由 WebSocket Worker 接管。
    void worker(std::size_t index);
    std::queue<UniqueFd> task_queue;
    std::vector<std::thread> threads;
    std::mutex mutex_;
    std::condition_variable condition_;
    std::set<int> active_fds_;
    bool initialized_ = false;
    bool is_running = false;
    bool stopping = true;
    ThreadPoolConfig config_;
    TcpServer& server_;
    Router& router_;
    WebSocketPool &webSocketPool_;
};
