#include "common/Logger.h"
//
// Created by yangb on 2026/9/27.
//

#include "websocket/WebSocketPool.h"

#include <stdexcept>
#include <boost/uuid/uuid_io.hpp>

WebSocketPool::WebSocketPool(const WebSocketPoolConfig &config,WebSocketDispatcher &dispatcher,AuthMiddleWare &auth_middle_ware,SessionIdentityService &sessionIdentityService, ServiceThreadPool &service_thread_pool):dispatcher_(dispatcher),service_thread_pool_(service_thread_pool),auth_middle_ware_(auth_middle_ware),config_(config),sessionIdentityService_(sessionIdentityService) {

}
WebSocketPool::~WebSocketPool() {
    close();
}
bool WebSocketPool::init() {
    backend::logging::Scope operationLog{"WebSocketPool", "init"};
    {
        std::lock_guard lock(mutex_);
        if (initialized_ || !websocket_workers_.empty()) return false;
        if (config_.max_task_capacity<=0||config_.min_capacity<=0)
            throw std::invalid_argument("WebSocket Configuration must be positive");
    }

    std::vector<std::unique_ptr<WebsocketWorker>> workers;
    try {
        const size_t workerCount =static_cast<std::size_t>(config_.min_capacity);
        workers.reserve(workerCount);
        for (std::size_t i = 0;i < workerCount;++i) {
            workers.push_back(std::make_unique<WebsocketWorker>(i,dispatcher_,auth_middle_ware_,sessionIdentityService_,*this));
        }
    }
    catch (...) {
        return false;
    }

    {
        std::lock_guard lock(mutex_);
        if (initialized_ || !websocket_workers_.empty()) return false;
        websocket_workers_ = std::move(workers);
        next_worker_ = 0;
        stopping = false;
        initialized_ = true;
    }
    std::cout<<"Pool启动"<<std::endl;
    return true;

}

bool WebSocketPool::forward_connections(PendingWebsocket && request) {
    std::lock_guard lock(mutex_);
    if (!initialized_ ||stopping ||websocket_workers_.empty()) {return false;
    }
    const std::size_t index =next_worker_ %websocket_workers_.size();
    ++next_worker_;
    websocket_workers_[index]->transferSession(std::move(request));
    std::cout<<"收到websocket请求，转交给worker:"<<index<<std::endl;
    return true;
}
void WebSocketPool::close() {
    backend::logging::Scope operationLog{"WebSocketPool", "close"};
    std::vector<std::unique_ptr<WebsocketWorker>> workersToDestroy;
    {
        std::lock_guard lock(mutex_);
        if (stopping &&websocket_workers_.empty())
            return;
        stopping = true;
        initialized_ = false;
        next_worker_ = 0;
        online_connections_.clear();
        workersToDestroy.swap(websocket_workers_);
    }
    std::cout<<"Pool关闭"<<std::endl;
    workersToDestroy.clear();
}
void WebSocketPool::addIndex(const boost::uuids::uuid &device_id,const boost::uuids::uuid &user_id,std::size_t worker_id,int fd,std::uint64_t session_id) {
    std::lock_guard lock(mutex_);
    if (stopping || !initialized_ || worker_id >= websocket_workers_.size()) return;
    OnlineConnection connection{worker_id,fd,session_id,user_id};
    online_connections_.insert_or_assign(device_id, connection);
}
void WebSocketPool::removeIndex(const boost::uuids::uuid &device_id,std::size_t worker_id,int fd,std::uint64_t session_id) {
    std::lock_guard lock(mutex_);
    const auto element = online_connections_.find(device_id);
    if (element == online_connections_.end()) {
        return;
    }
    const auto& connection = element->second;
    if (connection.worker_id == worker_id &&connection.fd == fd &&connection.session_id == session_id) {
        online_connections_.erase(element);
        }
}

void WebSocketPool::push_To_Device(const boost::uuids::uuid &device_id,  nlohmann::json message) {
    backend::logging::Scope operationLog{"WebSocketPool", "push_To_Device"};
    std::lock_guard lock(mutex_);

    if (stopping || !initialized_)
        return;
    const auto element = online_connections_.find(device_id);
    if (element == online_connections_.end()) {
        backend::logging::Logger::write(backend::logging::Level::Debug, "websocket_pool", "push_offline");
        return; // 设备离线，之后通过同步补取。
    }
    const OnlineConnection connection = element->second;
    if (connection.worker_id >= websocket_workers_.size())
        return;

    websocket_workers_[connection.worker_id]->enqueuePush(connection.fd,connection.session_id,device_id,std::move(message));
    backend::logging::Logger::write(backend::logging::Level::Debug, "websocket_pool", "push_enqueued", {{"worker_id", connection.worker_id}, {"fd", connection.fd}, {"session_id", connection.session_id}});
}
void WebSocketPool::push_To_User(const boost::uuids::uuid& user_id, nlohmann::json message) {
    backend::logging::Scope operationLog{"WebSocketPool", "push_To_User"};
    std::lock_guard lock(mutex_);
    if (stopping || !initialized_) return;
    for (const auto& [deviceId, connection] : online_connections_) {
        if (connection.user_id == user_id && connection.worker_id < websocket_workers_.size()) {
            // Copy for each device: moving would empty the next device's notification.
            websocket_workers_[connection.worker_id]->enqueuePush(
                connection.fd, connection.session_id, deviceId, message);
        }
    }
}
bool WebSocketPool::closeSession(const boost::uuids::uuid &user_id,const boost::uuids::uuid &device_id) {
    backend::logging::Scope operationLog{"WebSocketPool", "closeSession"};
    std::vector<std::future<void>> completions;
    bool allQueued = true;
    {
        std::lock_guard lock(mutex_);
        if (stopping || !initialized_) return false;
        for (auto& worker : websocket_workers_) {
            try {
                completions.push_back(worker->revokeDeviceConnections(user_id, device_id));
            } catch (const std::exception&) { allQueued = false; }
        }
    } // Workers need this mutex for removeIndex; never hold it while waiting.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{8};
    for (auto& completion : completions) {
        try {
            if (completion.wait_until(deadline) != std::future_status::ready)
                allQueued = false;
            else completion.get();
        } catch (const std::exception&) { allQueued = false; }
    }
    return allQueued;
}
void WebSocketPool::createNewCall(const CallRecord & call_record, std::vector<CallReceiverDevice> receiver_devices) {
    CallRecord record = call_record;
    record.call_state = CallState::Ringing;
    record.receiver_devices = std::move(receiver_devices);
    // 只发送来电所需信息，不把VoIP token等内部绑定信息交给客户端。
    const nlohmann::json incoming{
        {"type", "call.incoming"},
        {"payload", {
            {"call_id", boost::uuids::to_string(record.call_id)},
            {"caller_id", boost::uuids::to_string(record.caller_id)},
            {"caller_device_id", boost::uuids::to_string(record.caller_device_id)},
            {"receiver_id", boost::uuids::to_string(record.receiver_id)}
        }}
    };
    std::vector<boost::uuids::uuid> online_devices;
    std::vector<BindingRecord> offline_bindings;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto [it, inserted] = CallMap.emplace(record.call_id, std::move(record));
        if (!inserted) return; // 已保存的通话不重复通知。
        // record已移入Map，从Map里的记录读取设备。
        for (const auto& device : it->second.receiver_devices) {
            const auto online = online_connections_.find(device.device_id);
            if (online != online_connections_.end() && online->second.user_id == call_record.receiver_id) {
                online_devices.push_back(device.device_id);
            } else {
                for (const auto& binding : device.voip_bindings) {
                    if (binding.user_id == call_record.receiver_id && binding.device_id == device.device_id &&
                        binding.push_kind == PushKind::voip && binding.state == bindingState::active &&
                        binding.installation_state == InstallationState::active)
                        offline_bindings.push_back(binding);
                }
            }
        }
    }
    // push_To_Device内部会加同一把锁，必须在上面的锁释放后调用。
    for (const auto& device_id : online_devices) {
        push_To_Device(device_id, incoming);
    }
    // 锁外投递，每条绑定独立执行；一个token发送失败不影响其他设备。
    for (const auto& binding : offline_bindings) {
        try {
            service_thread_pool_.receiveTask([this, call_id = call_record.call_id, binding] {
                try {
                    CallRecord current{};
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        const auto it = CallMap.find(call_id);
                        if (stopping || !initialized_ || it == CallMap.end() ||
                            it->second.call_state != CallState::Ringing ||
                            std::chrono::steady_clock::now() >= it->second.ring_deadline)
                            return; // 排队期间通话可能已接听、取消或超时。
                        current = it->second;
                    }
                    // APNs是网络请求，发送时不持有Pool的锁。
                    service_thread_pool_.apnsService.sendVoIP(binding.apns_token, binding.environment, current);
                } catch (const std::exception&) {
                    backend::logging::Logger::write(backend::logging::Level::Error,
                        "WebSocketPool", "call_voip_send_failed",
                        {{"call_id", boost::uuids::to_string(call_id)},
                         {"device_id", boost::uuids::to_string(binding.device_id)}});
                }
            });
        } catch (const std::exception&) {
            // 通话记录已保存，推送任务投递失败不能误报数据库创建失败。
            backend::logging::Logger::write(backend::logging::Level::Error,
                "WebSocketPool", "call_voip_enqueue_failed",
                {{"call_id", boost::uuids::to_string(call_record.call_id)},
                 {"device_id", boost::uuids::to_string(binding.device_id)}});
        }
    }
}
