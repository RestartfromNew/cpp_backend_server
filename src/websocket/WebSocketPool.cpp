#include "common/Logger.h"
#include "websocket/RevokeLog.h"
//
// Created by yangb on 2026/9/27.
//

#include "websocket/WebSocketPool.h"

#include <stdexcept>
#include <boost/uuid/uuid_io.hpp>

WebSocketPool::WebSocketPool(const WebSocketPoolConfig &config,WebSocketDispatcher &dispatcher,AuthMiddleWare &auth_middle_ware,SessionIdentityService &sessionIdentityService, ServiceThreadPool &service_thread_pool):dispatcher_(dispatcher),service_thread_pool_(service_thread_pool),auth_middle_ware_(auth_middle_ware),config_(config),sessionIdentityService_(sessionIdentityService) {

}
WebSocketPool::~WebSocketPool() {
    // close先停止并等待计时线程，再销毁Worker。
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
        // 线程创建成功后才发布Pool的已启动状态；失败时局部workers自动释放。
        try {
            call_time_thread_ = std::jthread([this](std::stop_token token) {
                runTimerThread(token);
            });
        } catch (const std::exception&) {
            backend::logging::Logger::write(backend::logging::Level::Error,
                "WebSocketPool", "call_timer_start_failed");
            return false;
        }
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
    stopTimerThread(); // 关闭Worker前停止定时检查和任务投递。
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
void WebSocketPool::removeIndex(const boost::uuids::uuid& device_id,
    std::size_t worker_id, int fd, std::uint64_t session_id, bool pong_timed_out) {
    {
        std::lock_guard lock(mutex_);
        const auto it = online_connections_.find(device_id);
        if (it == online_connections_.end()) return;
        const auto& connection = it->second;
        if (connection.worker_id != worker_id || connection.fd != fd ||
            connection.session_id != session_id) return;
        online_connections_.erase(it);
    }
    {
        std::shared_lock lock(calls_mutex_);
        const auto active = active_call_by_device_.find(device_id);
        if (active != active_call_by_device_.end())
            backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
                "call_session_offline", {{"operation_id", boost::uuids::to_string(active->second)},
                    {"session_id", session_id}, {"reason", pong_timed_out ? "pong_timeout" : "other_session_close"}});
    }
    if (pong_timed_out) {
        try {
            CallDisconnectionDetection(device_id);
        } catch (const std::exception&) {
            backend::logging::Logger::write(backend::logging::Level::Error,
                "WebSocketPool", "call_media_probe_failed");
        }
    }
}

void WebSocketPool::push_To_Device(const boost::uuids::uuid &device_id,  nlohmann::json message) {
    backend::logging::Scope operationLog{"WebSocketPool", "push_To_Device"};
    std::lock_guard lock(mutex_);

    if (stopping || !initialized_) {
        backend::logging::logRevokeDelivery(message, "pool_unavailable", {}, backend::logging::Level::Warn);
        return;
    }
    const auto element = online_connections_.find(device_id);
    if (element == online_connections_.end()) {
        backend::logging::logRevokeDelivery(message, "offline");
        backend::logging::Logger::write(backend::logging::Level::Debug, "websocket_pool", "push_offline");
        return; // 设备离线，之后通过同步补取。
    }
    const OnlineConnection connection = element->second;
    if (connection.worker_id >= websocket_workers_.size()) {
        backend::logging::logRevokeDelivery(message, "invalid_worker", {}, backend::logging::Level::Warn);
        return;
    }
    backend::logging::logRevokeDelivery(message, "routing");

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
    record.caller_connected = false;
    record.caller_signaling=true;
    record.receiver_connected = false;
    record.connected_at.reset();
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
    // 新记录在发布到Map之前初始化，不需要记录锁；保留record作为此次通知的本地快照。
    auto entry = std::make_shared<CallEntry>();
    entry->record = record;
    {
        std::unique_lock lock(calls_mutex_);
        const auto [it, inserted] = CallMap.emplace(record.call_id, entry);
        if (!inserted) return; // 已保存的通话不重复通知。
    }
    std::vector<boost::uuids::uuid> online_devices;
    std::vector<BindingRecord> offline_bindings;
    {
        std::lock_guard<std::mutex> lock(mutex_); // 这里只保护在线目录，不保护通话Map。
        for (const auto& device : record.receiver_devices) {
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
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        if (stopping || !initialized_) return;
                    }
                    std::shared_ptr<CallEntry> current_entry;
                    {
                        std::shared_lock lock(calls_mutex_); // 多个通话可以同时查找。
                        const auto it = CallMap.find(call_id);
                        if (it == CallMap.end()) return;
                        current_entry = it->second;
                    } // 释放Map锁；shared_ptr保证记录在本次使用期间仍然存在。
                    CallRecord current{};
                    {
                        std::lock_guard lock(current_entry->mutex); // 只锁这一通电话。
                        const auto& current_record = current_entry->record;
                        if (current_record.call_state != CallState::Ringing ||
                            std::chrono::steady_clock::now() >= current_record.ring_deadline)
                            return; // 排队期间通话可能已接听、取消或超时。
                        current = current_record;
                    }
                    // APNs是网络请求，发送时Map锁、记录锁和在线目录锁都已释放。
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
bool WebSocketPool::answerNewCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid &receiver_id,const boost::uuids::uuid &receiver_device_id) {
    std::shared_ptr<CallEntry> entry;
    // 第一把锁：保护Map查找，允许其他线程同时查找。
    {
        std::shared_lock lock(calls_mutex_);
        const auto it = CallMap.find(call_id);
        if (it == CallMap.end()) return false;
        entry = it->second;
    } // Map锁释放

    boost::uuids::uuid caller_device_id{};
    std::vector<boost::uuids::uuid> other_device_ids;
    {
        std::lock_guard lock(entry->mutex);
        auto& call = entry->record;
        if (call.receiver_id != receiver_id) return false;
        if (call.call_state != CallState::Ringing) return false;
        if (std::chrono::steady_clock::now() >= call.ring_deadline) return false;

        // receiver_devices是vector，逐项查找接听设备。
        bool device_found = false;
        for (const auto& device : call.receiver_devices) {
            if (device.device_id == receiver_device_id)
                device_found = true;
            else
                other_device_ids.push_back(device.device_id);
        }
        if (!device_found) return false;

        // 记录锁阻止同一通话被两台设备抢接，索引写锁阻止同一设备同时接起两通电话。不要持有索引锁等待另一条记录锁。
        std::unique_lock index_lock(calls_mutex_);
        const auto caller_active = active_call_by_device_.find(call.caller_device_id);
        const auto receiver_active = active_call_by_device_.find(receiver_device_id);
        if (caller_active != active_call_by_device_.end() || receiver_active != active_call_by_device_.end()) {
            const bool caller_busy = caller_active != active_call_by_device_.end();
            const auto& blocking_call = caller_busy ? caller_active->second : receiver_active->second;
            backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
                "call_answer_device_busy", {{"operation_id", boost::uuids::to_string(call_id)},
                    {"reason", caller_busy ? "caller_busy" : "receiver_busy"},
                    {"outcome", boost::uuids::to_string(blocking_call)}});
            return false;
        }

        const auto caller_index = active_call_by_device_.emplace(call.caller_device_id, call_id).first;
        try {
            if (receiver_device_id != call.caller_device_id)
                active_call_by_device_.emplace(receiver_device_id, call_id);
        } catch (...) {
            active_call_by_device_.erase(caller_index);
            throw;
        }
        caller_device_id = call.caller_device_id;
        // 检查和修改在同一把记录锁内，只有一个设备能从Ringing进入Connecting。
        call.receiver_device_id = receiver_device_id;
        call.call_state = CallState::Connecting;
        call.receiver_signaling = true;
    } // 先释放记录锁，再构造并投递通知。

    const nlohmann::json toCaller{
        {"type", "call.answered"},
        {"payload", {
            {"call_id", boost::uuids::to_string(call_id)},
            {"receiver_device_id", boost::uuids::to_string(receiver_device_id)}
        }}
    };
    const nlohmann::json toOtherDevice{
        {"type", "call.callpicked"},
        {"payload", {
            {"call_id", boost::uuids::to_string(call_id)},
            {"receiver_device_id", boost::uuids::to_string(receiver_device_id)}
        }}
    };
    backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
        "call_active_index_registered", {{"operation_id", boost::uuids::to_string(call_id)}});
    push_To_Device(caller_device_id, toCaller);
    for (const auto& device_id : other_device_ids) {
        push_To_Device(device_id, toOtherDevice);
    }
    return true;
}
bool WebSocketPool::EndCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid &sender_id,const boost::uuids::uuid &sender_device_id) {
    std::shared_ptr<CallEntry> entry;
    {
        std::shared_lock lock(calls_mutex_);
        const auto it = CallMap.find(call_id);
        if (it == CallMap.end()) return false;
        entry = it->second;
    }

    bool caller_cancelled = false;
    bool was_ringing = false;
    boost::uuids::uuid caller_device_id{};
    boost::uuids::uuid receiver_device_id{};
    std::vector<boost::uuids::uuid> receiver_device_ids;
    std::chrono::seconds duration{0};
    CallEndRecord end_record{};
    {
        std::lock_guard lock(entry->mutex);
        auto& call = entry->record;
        if (call.call_state == CallState::CallEnded) return false;
        was_ringing = call.call_state == CallState::Ringing;
        if (!was_ringing && call.call_state != CallState::Connecting && call.call_state != CallState::Calling)
            return false;

        // A只能使用原主叫设备；响铃中的B可由任一目标设备拒接，接听后仅允许胜出设备挂断。
        caller_cancelled = sender_id == call.caller_id && sender_device_id == call.caller_device_id;
        bool receiver_allowed = false;
        for (const auto& device : call.receiver_devices) {
            receiver_device_ids.push_back(device.device_id);
            if (sender_id == call.receiver_id && sender_device_id == device.device_id &&
                (was_ringing || sender_device_id == call.receiver_device_id))
                receiver_allowed = true;
        }
        if (!caller_cancelled && !receiver_allowed) return false;

        caller_device_id = call.caller_device_id;
        receiver_device_id = call.receiver_device_id;
        call.callEnded_time = std::chrono::steady_clock::now();
        call.duration = std::chrono::seconds{0};
        if (!was_ringing && call.connected_at) {
            call.duration = std::chrono::duration_cast<std::chrono::seconds>(
                call.callEnded_time - *call.connected_at);
        }
        duration = call.duration;
        end_record.call_id = call.call_id;
        end_record.caller_id = call.caller_id;
        end_record.receiver_id = call.receiver_id;
        end_record.ended_at = std::chrono::system_clock::now();
        end_record.duration = call.duration;
        end_record.end_reason = was_ringing ? (caller_cancelled ? "cancelled" : "refused") : "hangup";
        if (!was_ringing && call.connected_at) {
            // 用单调时钟的实际经过时间还原日期；不把steady_clock时间点直接存入数据库。
            end_record.connected_at = end_record.ended_at -
                std::chrono::duration_cast<std::chrono::system_clock::duration>(
                    call.callEnded_time - *call.connected_at);
        }
        call.caller_connected = false;
        call.receiver_connected = false;
        call.reconnect = false;
        call.reconnect_time_end.reset();
        call.call_state = CallState::CallEnded;
        removeActiveCallDevices(call);
    } // 状态修改完成，下面的通知均在锁外发送。

    enqueueCallEndSave(entry, end_record);

    if (!was_ringing) {
        const nlohmann::json ended{
            {"type", "call.ended"},
            {"payload", {{"call_id", boost::uuids::to_string(call_id)}, {"duration", duration.count()}}}
        };
        push_To_Device(caller_device_id, ended);
        push_To_Device(receiver_device_id, ended);
        return true;
    }

    // 拒接/取消操作的发起设备收到确认，B1或A只收到这一条确认。
    const nlohmann::json accepted{
        {"type", "call.callrefuseAccepted"},
        {"payload", {{"call_id", boost::uuids::to_string(call_id)}}}
    };
    push_To_Device(sender_device_id, accepted);
    if (caller_cancelled) {
        // A取消尚未接听的电话，B的所有目标设备结束来电。
        const nlohmann::json endedByCaller{
            {"type", "call.callerEndedTheCall"},
            {"payload", {{"call_id", boost::uuids::to_string(call_id)}}}
        };
        for (const auto& device_id : receiver_device_ids)
            push_To_Device(device_id, endedByCaller);
    } else {
        const nlohmann::json refused{
            {"type", "call.refused"},
            {"payload", {{"call_id", boost::uuids::to_string(call_id)}}}
        };
        push_To_Device(caller_device_id, refused);
        const nlohmann::json refusedElsewhere{
            {"type", "call.refusedInOtherDevices"},
            {"payload", {{"call_id", boost::uuids::to_string(call_id)}}}
        };
        for (const auto& device_id : receiver_device_ids) {
            if (device_id != sender_device_id)
                push_To_Device(device_id, refusedElsewhere);
        }
    }
    return true;
}
bool WebSocketPool::HandShakeCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid &user_id, const boost::uuids::uuid &device_id,const std::string &packet_base64) {
    // Base64内容由Dispatcher严格解码检查；这里保留简单的空值/长度防护。
    if (packet_base64.empty() || packet_base64.size() > 4 * ((64 * 1024 + 2) / 3) ||
        packet_base64.size() % 4 != 0) return false;
    std::shared_ptr<CallEntry> entry;
    {
        std::shared_lock lock(calls_mutex_);
        const auto it = CallMap.find(call_id);
        if (it == CallMap.end()) return false;
        entry = it->second;
    }
    boost::uuids::uuid target_device_id{};
    {
        std::lock_guard lock(entry->mutex);
        const auto& call = entry->record;
        if (call.call_state != CallState::Connecting) return false;
        if (call.caller_id == user_id && call.caller_device_id == device_id) {
            target_device_id = call.receiver_device_id;
        } else if (call.receiver_id == user_id && call.receiver_device_id == device_id) {
            target_device_id = call.caller_device_id; // 目标是A的设备，不是A的用户ID。
        } else {
            return false;
        }
    }
    if (target_device_id.is_nil()) return false;
    const nlohmann::json handshake{
        {"type", "call.handshake"},
        {"payload", {
            {"call_id", boost::uuids::to_string(call_id)},
            {"sender_device_id", boost::uuids::to_string(device_id)},
            {"packet_base64", packet_base64}
        }}
    };
    // 记录锁已释放；只转发握手数据，Noise认证和完成状态由客户端库判断。
    push_To_Device(target_device_id, handshake);
    return true; // 只表示通过校验并尝试投递，不保证对端收到或握手成功。
}

bool WebSocketPool::SignalCall(const boost::uuids::uuid &call_id,const boost::uuids::uuid &user_id, const boost::uuids::uuid &device_id,const std::string &signal_type, const std::string &packet_base64) {
    if (signal_type != "offer" && signal_type != "answer" && signal_type != "ice") return false;
    // Base64内容由Dispatcher严格解码检查；这里保留简单的空值/长度防护。
    if (packet_base64.empty() || packet_base64.size() > 4 * ((64 * 1024 + 2) / 3) ||
        packet_base64.size() % 4 != 0) return false;
    std::shared_ptr<CallEntry> entry;
    {
        std::shared_lock lock(calls_mutex_);
        const auto it = CallMap.find(call_id);
        if (it == CallMap.end()) return false;
        entry = it->second;
    }
    boost::uuids::uuid target_device_id{};
    {
        std::lock_guard lock(entry->mutex);
        const auto& call = entry->record;
        if (call.call_state != CallState::Connecting && call.call_state != CallState::Calling) return false;
        if (call.caller_id == user_id && call.caller_device_id == device_id) {
            target_device_id = call.receiver_device_id;
        } else if (call.receiver_id == user_id && call.receiver_device_id == device_id) {
            target_device_id = call.caller_device_id; // 目标是A的设备，不是A的用户ID。
        } else {
            return false;
        }
    }
    if (target_device_id.is_nil()) return false;
    const nlohmann::json signal{
        {"type", "call.signal"},
        {"payload", {
            {"call_id", boost::uuids::to_string(call_id)},
            {"sender_device_id", boost::uuids::to_string(device_id)},
            {"signal_type", signal_type},
            {"packet_base64", packet_base64}
        }}
    };
    // 记录锁已释放；只转发加密信令，服务器不读取SDP/ICE，也不改变通话状态。
    push_To_Device(target_device_id, signal);
    return true; // 只表示通过校验并尝试投递，不保证对端收到或媒体连接成功。
}

CallConnectedStatus WebSocketPool::ConnectedCall(const boost::uuids::uuid& call_id,
    const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id) {
    std::shared_ptr<CallEntry> entry;
    {
        std::shared_lock lock(calls_mutex_);
        const auto it = CallMap.find(call_id);
        if (it == CallMap.end()) return CallConnectedStatus::Unavailable;
        entry = it->second;
    }
    boost::uuids::uuid caller_device_id{};
    boost::uuids::uuid receiver_device_id{};
    {
        std::lock_guard lock(entry->mutex);
        auto& call = entry->record;
        const bool is_caller = user_id == call.caller_id && device_id == call.caller_device_id;
        const bool is_receiver = user_id == call.receiver_id && device_id == call.receiver_device_id;
        if ((!is_caller && !is_receiver) || device_id.is_nil() ||
            call.caller_device_id.is_nil() || call.receiver_device_id.is_nil())
            return CallConnectedStatus::Unavailable;
        if (call.reconnect && call.reconnect_time_end &&
            std::chrono::steady_clock::now() >= *call.reconnect_time_end)
            return CallConnectedStatus::Unavailable;
        if (call.call_state == CallState::Calling)
            return CallConnectedStatus::Connected; // 重复上报不重新计时、不重复广播。
        if (call.call_state != CallState::Connecting)
            return CallConnectedStatus::Unavailable;

        if (is_caller) call.caller_connected = true;
        else call.receiver_connected = true;
        if (call.reconnect) {
            backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
                "call_reconnect_ready", {{"operation_id", boost::uuids::to_string(call_id)}, {"kind", is_caller ? "caller" : "receiver"}, {"count", int(call.caller_connected) + int(call.receiver_connected)},
                 {"pending", !call.caller_signaling || !call.receiver_signaling}});
        }
        if (!call.caller_connected || !call.receiver_connected ||
            (call.reconnect && (!call.caller_signaling || !call.receiver_signaling)))
            return CallConnectedStatus::Waiting;

        // 两个flag的检查与状态转换在同一把记录锁内，只执行一次。
        // 恢复媒体时沿用首次接通时间，避免重连后把之前的通话时长清零。
        if (!call.connected_at) call.connected_at = std::chrono::steady_clock::now();
        if (call.reconnect) {
            backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
                "call_reconnect_completed", {{"operation_id", boost::uuids::to_string(call_id)}});
        }
        call.reconnect = false;
        call.reconnect_time_end.reset();
        call.call_state = CallState::Calling;
        caller_device_id = call.caller_device_id;
        receiver_device_id = call.receiver_device_id;
    }
    const nlohmann::json connected{
        {"type", "call.established"},
        {"payload", {{"call_id", boost::uuids::to_string(call_id)}, {"state", "calling"}}}
    };
    // 锁外分别投递，某台设备通知异常不能撤销已经确认的Calling状态。
    for (const auto& target : {caller_device_id, receiver_device_id}) {
        try {
            push_To_Device(target, connected);
        } catch (const std::exception&) {
            backend::logging::Logger::write(backend::logging::Level::Error,
                "WebSocketPool", "call_established_notify_failed");
        }
    }
    return CallConnectedStatus::Connected;
}

void WebSocketPool::stopTimerThread() {
    // 可重复调用；join期间不持有Pool锁，避免等待正在通知设备的线程时死锁。
    if (!call_time_thread_.joinable()) return;
    call_time_thread_.request_stop();
    timer_cv_.notify_all();
    call_time_thread_.join();
}

void WebSocketPool::runTimerThread(std::stop_token token) {
    std::unique_lock lock(timer_mutex_);
    while (!token.stop_requested()) {
        //休眠1秒
        timer_cv_.wait_for(lock, token, std::chrono::seconds{1}, [] { return false; });
        if (token.stop_requested()) break;
        lock.unlock();
        try {
            std::vector<std::shared_ptr<CallEntry>> entries;
            {
                //读锁，可共享，复制map
                std::shared_lock map_lock(calls_mutex_);
                for (const auto& [call_id, entry] : CallMap) {entries.push_back(entry);}
            }
            for (const auto& entry : entries) {
                // 保存锁外发送通知、落库需要的数据。
                if (token.stop_requested()) break;
                boost::uuids::uuid caller_device_id{};
                std::vector<boost::uuids::uuid> receiver_device_ids;
                CallEndRecord end_record{};
                bool reconnect_timed_out = false;
                bool probe_timed_out = false;
                boost::uuids::uuid probe_target{};
                boost::uuids::uuid probe_call_id{};
                std::uint64_t probe_id = 0;
                {
                    std::lock_guard call_lock(entry->mutex);
                    //作用域锁，只锁这条记录
                    auto& call = entry->record;

                    const auto now = std::chrono::steady_clock::now();
                    const bool ringing_timed_out = call.call_state == CallState::Ringing && now >= call.ring_deadline;
                    reconnect_timed_out =
                        (call.call_state == CallState::Connecting || call.call_state == CallState::Calling) &&
                        call.reconnect && call.reconnect_time_end && now >= *call.reconnect_time_end;
                    if (!call.reconnect && (call.detection_response_deadline || call.next_detection) &&
                        (call.call_state == CallState::Connecting || call.call_state == CallState::Calling)) {
                        const bool caller_online = isDeviceOnline(call.caller_device_id);
                        const bool receiver_online = isDeviceOnline(call.receiver_device_id);
                        if (caller_online && receiver_online) {
                            call.detection_response_deadline.reset();
                            call.next_detection.reset();
                            call.detection_misses = 0;
                        } else if (caller_online != receiver_online) {
                            const bool expired = call.detection_response_deadline &&
                                now >= *call.detection_response_deadline;
                            const bool due = !call.detection_response_deadline &&
                                call.next_detection && now >= *call.next_detection;
                            if (expired) probe_timed_out = ++call.detection_misses >= 2;
                            if ((expired || due) && !probe_timed_out) {
                                probe_target = caller_online ? call.caller_device_id : call.receiver_device_id;
                                probe_call_id = call.call_id;
                                probe_id = ++call.prod_id;
                                call.detection_target_device_id = probe_target;
                                call.detection_response_deadline = now + std::chrono::seconds{5};
                                call.next_detection.reset();
                            }
                        }
                    }
                    if (!ringing_timed_out && !reconnect_timed_out && !probe_timed_out && probe_id == 0)
                        continue;
                    if (probe_id == 0) {
                        caller_device_id = call.caller_device_id;
                        if (!ringing_timed_out) {
                            receiver_device_ids.push_back(call.receiver_device_id);
                        } else {
                            for (const auto& device : call.receiver_devices) {
                                receiver_device_ids.push_back(device.device_id);
                            }
                        }

                        end_record.call_id = call.call_id;
                        end_record.caller_id = call.caller_id;
                        end_record.receiver_id = call.receiver_id;
                        end_record.ended_at = std::chrono::system_clock::now();
                        end_record.duration = std::chrono::seconds{0};
                        end_record.end_reason = probe_timed_out ? "probe_timeout" : "timeout";
                        call.callEnded_time = now;
                        call.duration = std::chrono::seconds{0};
                        if (!ringing_timed_out && call.connected_at) {
                            const auto elapsed = now - *call.connected_at;
                            call.duration = std::chrono::duration_cast<std::chrono::seconds>(elapsed);
                            end_record.duration = call.duration;
                            end_record.connected_at = end_record.ended_at -
                                std::chrono::duration_cast<std::chrono::system_clock::duration>(elapsed);
                        }
                        call.caller_connected = false;
                        call.receiver_connected = false;
                        call.reconnect = false;
                        call.reconnect_time_end.reset();
                        call.call_state = CallState::CallEnded;
                        call.detection_response_deadline.reset();
                        call.next_detection.reset();
                        call.detection_misses = 0;
                        removeActiveCallDevices(call);
                    }
                }
                if (probe_id != 0) {
                    try {
                        push_To_Device(probe_target, {{"type", "call.mediaProbe"}, {"payload", {
                            {"call_id", boost::uuids::to_string(probe_call_id)},
                            {"probe_id", probe_id}, {"response_timeout_seconds", 5}
                        }}});
                        backend::logging::Logger::write(backend::logging::Level::Info,
                            "WebSocketPool", "call_media_probe_sent",
                            {{"operation_id", boost::uuids::to_string(probe_call_id)}, {"attempt", probe_id}});
                    } catch (const std::exception&) {
                        backend::logging::Logger::write(backend::logging::Level::Error,
                            "WebSocketPool", "call_media_probe_failed");
                    }
                    continue;
                }
                if (reconnect_timed_out || probe_timed_out) {
                    backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
                        probe_timed_out ? "call_media_probe_timeout" : "call_reconnect_timeout",
                        {{"operation_id", boost::uuids::to_string(end_record.call_id)}});
                }
                try {
                    service_thread_pool_.receiveTask(
                        [this, entry, end_record] {
                            try {
                                if (!service_thread_pool_.callService.finishCall(
                                        end_record)) {
                                    backend::logging::Logger::write(
                                        backend::logging::Level::Error,
                                        "WebSocketPool",
                                        "call_timeout_save_not_confirmed"
                                    );
                                    return;
                                }

                                std::unique_lock map_lock(calls_mutex_);
                                const auto it = CallMap.find(end_record.call_id);

                                // 防止误删同编号下的其他对象。
                                if (it != CallMap.end() && it->second == entry) {
                                    CallMap.erase(it);
                                }
                            } catch (const std::exception&) {
                                backend::logging::Logger::write(
                                    backend::logging::Level::Error,
                                    "WebSocketPool",
                                    "call_timeout_save_failed"
                                );
                            }
                        }
                    );
                } catch (const std::exception&) {
                    backend::logging::Logger::write(
                        backend::logging::Level::Error,
                        "WebSocketPool",
                        "call_timeout_enqueue_failed"
                    );
                }
                try {
                    nlohmann::json response{
                        {"type", "call.timeout"},
                        {"payload", {
                            {"call_id", boost::uuids::to_string(end_record.call_id)},
                            {"state", "timeout"}
                        }}
                    };

                    if (reconnect_timed_out || probe_timed_out) {
                        response = {{"type", "call.ended"}, {"payload", {
                            {"call_id", boost::uuids::to_string(end_record.call_id)},
                            {"duration", end_record.duration.count()},
                            {"reason", probe_timed_out ? "probe_timeout" : "reconnect_timeout"}
                        }}};
                    }

                    // 锁外通知双方；单台设备失败不影响其他设备。
                    receiver_device_ids.push_back(caller_device_id);
                    for (const auto& device_id : receiver_device_ids) {
                        try {
                            push_To_Device(device_id, response);
                        } catch (const std::exception&) {
                            backend::logging::Logger::write(
                                backend::logging::Level::Error,
                                "WebSocketPool", "call_timeout_notify_failed");
                        }
                    }
                } catch (const std::exception&) {
                    backend::logging::Logger::write(
                        backend::logging::Level::Error,
                        "WebSocketPool", "call_timeout_notify_failed");
                }
            }
        } catch (const std::exception&) {
            // 记录本轮异常，避免异常直接终止定时线程。
            backend::logging::Logger::write(
                backend::logging::Level::Error,
                "WebSocketPool", "call_timer_check_failed");
        }
        lock.lock();
    }
}

void WebSocketPool::reportRtcDisconnect(const boost::uuids::uuid& call_id,const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id,const std::uint64_t& report_seq, std::optional<std::uint64_t> probe_id) {
    // report_seq按每通话、每上报设备去重；本轮恢复不延长已有截止时间。
    boost::uuids::uuid target_device_id;
    bool sender_is_caller = false;
    std::shared_ptr<CallEntry> entry;
    {
        //找不到记录
        std::shared_lock lock(calls_mutex_);
        const auto it = CallMap.find(call_id);
        if (it == CallMap.end()) return ;
        entry = it->second;
    }
    {
        //锁住记录
        std::lock_guard lock(entry->mutex);
        auto& call = entry->record;
        if (call.caller_id == user_id && call.caller_device_id == device_id) {
            sender_is_caller = true;
            target_device_id = call.receiver_device_id;
        } else if (call.receiver_id == user_id && call.receiver_device_id == device_id) {
            target_device_id = call.caller_device_id;
        } else {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (call.call_state != CallState::Connecting && call.call_state != CallState::Calling) return;
        if (call.reconnect && call.reconnect_time_end && now >= *call.reconnect_time_end) return;

        if (probe_id) {
            if (call.reconnect || call.prod_id != *probe_id ||
                call.detection_target_device_id != device_id || !call.detection_response_deadline ||
                now >= *call.detection_response_deadline || !isDeviceOnline(device_id) ||
                isDeviceOnline(target_device_id))
                throw std::invalid_argument("Media probe is unavailable or expired");
        } else {
            auto& last_report_seq = sender_is_caller ? call.caller_report_seq : call.receiver_report_seq;
            if (report_seq <= last_report_seq) {
                backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
                    "call_reconnect_report_ignored", {{"operation_id", boost::uuids::to_string(call_id)},
                        {"attempt", report_seq}, {"reason", "stale_sequence"}});
                return;
            }
            last_report_seq = report_seq;
        }
        call.detection_response_deadline.reset();
        call.next_detection.reset();
        call.detection_misses = 0;
        if (!call.reconnect) {
            call.caller_connected = false;
            call.receiver_connected = false;
            call.reconnect = true;
            call.reconnect_time_end = now + std::chrono::seconds{30};
        }
        call.call_state = CallState::Connecting; // 复用既有握手/信令及双方就绪接口。
        if (sender_is_caller) call.caller_signaling = true;
        else call.receiver_signaling = true;
    }
    const bool peer_online = isDeviceOnline(target_device_id);
    backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
                "call_reconnect_report", {{"operation_id", boost::uuids::to_string(call_id)}, {"attempt", probe_id.value_or(report_seq)}, {"outcome", peer_online ? "peer_online" : "peer_offline"}});
    if (!peer_online) {
        // 查在线目录时不持有通话锁，离线后再锁定本条通话修改状态。
        {
            std::lock_guard lock(entry->mutex);
            auto& call = entry->record;
            if (call.call_state == CallState::CallEnded || !call.reconnect) return;
            bool& target_signaling = sender_is_caller? call.receiver_signaling : call.caller_signaling;
            //这里两个是引用，所以可以直接修改
            target_signaling = false;
            //转入恢复流程
        }
        nlohmann::json notification{
            {"type", "call.reconnecting"},
            {"payload", {
                {"call_id", boost::uuids::to_string(call_id)},
                {"report_seq", report_seq},
                {"reason", "peer_signaling_offline"},
                {"reconnect_timeout_seconds", 30}
            }}
        };
        // device_id是上报者；target_device_id是掉线的对方。
        if (probe_id) {
            notification["payload"].erase("report_seq");
            notification["payload"]["probe_id"] = *probe_id;
        }
        push_To_Device(device_id, notification);
        return;

    }
    else {
        //对方还在线
        {
            std::lock_guard lock(entry->mutex);
            auto& call = entry->record;
            if (call.call_state == CallState::CallEnded || !call.reconnect) return;
            bool& target_signaling = sender_is_caller? call.receiver_signaling : call.caller_signaling;
            //这里两个是引用，所以可以直接修改
            target_signaling = true;
        }
        nlohmann::json notification{
            {"type", "call.peerMediaDisconnected"},
            {"payload", {
            {"call_id", boost::uuids::to_string(call_id)},
            {"sender_device_id", boost::uuids::to_string(device_id)},
            {"report_seq", report_seq},
            {"reconnect_timeout_seconds", 30}
            }}
        };

        // 发给B，不是上报者A。
        if (probe_id) {
            notification["payload"].erase("report_seq");
            notification["payload"]["probe_id"] = *probe_id;
        }
        push_To_Device(target_device_id, notification);

        return;

    }
}
bool WebSocketPool::isDeviceOnline(const boost::uuids::uuid &device_id) {
    std::lock_guard lock(mutex_);
    auto record=online_connections_.find(device_id);
    if (record == online_connections_.end()) {
        return false;
    }
    return true;
}
void WebSocketPool::kickoff(const boost::uuids::uuid & user_id,const std::vector<boost::uuids::uuid> &device_ids) {
    for (auto device_id : device_ids) {
        std::lock_guard lock(mutex_);
        const auto record = online_connections_.find(device_id);
        if (record == online_connections_.end()) continue;
        const auto& connection = record->second;
        if (connection.user_id != user_id) continue;
        if (connection.worker_id >= websocket_workers_.size()) continue;
        try {
            websocket_workers_[connection.worker_id]->enqueueKickoff(
                connection.fd, connection.session_id, device_id);
        } catch (...) {
            // 单台设备投递失败，继续处理其余设备。
            backend::logging::Logger::write(backend::logging::Level::Error,
                "WebSocketPool", "kickoff_enqueue_failed",
                {{"worker_id", connection.worker_id}, {"session_id", connection.session_id}});
        }
    }
}

void WebSocketPool::queryCallState(const boost::uuids::uuid& call_id,
    const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id) {
    backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
                "call_reconnect_query", {{"operation_id", boost::uuids::to_string(call_id)}});
    std::shared_ptr<CallEntry> entry;
    {
        std::shared_lock lock(calls_mutex_);
        const auto it = CallMap.find(call_id);
        if (it != CallMap.end()) entry = it->second;
    }
    if (entry) {
        bool can_reconnect = false;
        boost::uuids::uuid peer_device_id{};
        bool notify_peer = false;
        {
            std::lock_guard lock(entry->mutex);
            auto& call = entry->record;
            if (!((call.caller_id == user_id && call.caller_device_id == device_id) ||
                  (call.receiver_id == user_id && call.receiver_device_id == device_id)))
                throw std::invalid_argument("Call does not belong to this device");
            const auto now = std::chrono::steady_clock::now();
            can_reconnect = (call.call_state == CallState::Connecting || call.call_state == CallState::Calling) &&
                (!call.reconnect_time_end || now < *call.reconnect_time_end);
            if (can_reconnect) {
                const bool is_caller = call.caller_id == user_id && call.caller_device_id == device_id;
                if (is_caller) call.caller_signaling = true;
                else call.receiver_signaling = true;
                peer_device_id = is_caller ? call.receiver_device_id : call.caller_device_id;
                notify_peer = call.reconnect;
            }
        }
        if (can_reconnect) {
            backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
                "call_reconnect_query_alive", {{"operation_id", boost::uuids::to_string(call_id)}, {"pending", notify_peer}});
            const nlohmann::json notification{
                {"type", "call.reconnecting"}, {"payload", {
                    {"call_id", boost::uuids::to_string(call_id)},
                    {"state", "alive"}, {"reconnecting", true}
                }}
            };
            push_To_Device(device_id, notification);
            // 原主叫统一发起恢复offer，双方都需知道可以继续信令交换。
            if (notify_peer && !peer_device_id.is_nil()) push_To_Device(peer_device_id, notification);
            return;
        }
    }
    // 未命中或已结束/超时：锁外投递查库，禁止阻塞Pool的锁。
    service_thread_pool_.receiveTask([this, call_id, user_id, device_id] {
        nlohmann::json response{{"type", "call.callState.result"}, {"success", false},
            {"payload", {{"call_id", boost::uuids::to_string(call_id)}}}};
        try {
            const auto record = service_thread_pool_.callService.queryEndedCall(call_id, user_id, device_id);
            if (!record) {
                response["error"] = {{"code", "call_state_unavailable"},
                    {"message", "No accessible ended call record is available"}};
            } else {
                response["success"] = true;
                auto& body = response["payload"];
                body["state"] = "ended";
                body["reconnecting"] = false;
                body["caller_id"] = boost::uuids::to_string(record->caller_id);
                body["receiver_id"] = boost::uuids::to_string(record->receiver_id);
                body["call_type"] = record->call_type;
                body["duration_seconds"] = record->duration.count();
                body["end_reason"] = record->end_reason;
                // 时间为Unix毫秒；未接通时connected_at为null。
                body["started_at"] = std::chrono::duration_cast<std::chrono::milliseconds>(record->started_at->time_since_epoch()).count();
                body["ended_at"] = std::chrono::duration_cast<std::chrono::milliseconds>(record->ended_at->time_since_epoch()).count();
                body["connected_at"] = nullptr;
                if (record->connected_at)
                    body["connected_at"] = std::chrono::duration_cast<std::chrono::milliseconds>(record->connected_at->time_since_epoch()).count();
            }
        } catch (const std::exception&) {
            response["error"] = {{"code", "call_state_query_failed"}, {"message", "Unable to query call state"}};
        }
        const std::string outcome = response["success"] == true
            ? "ended" : response.at("error").at("code").get<std::string>();
        backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
            "call_reconnect_history_result", {{"operation_id", boost::uuids::to_string(call_id)},
                {"outcome", outcome}});
        try {
            push_To_Device(device_id, response);
        } catch (const std::exception&) {
            backend::logging::Logger::write(backend::logging::Level::Error,
                "WebSocketPool", "call_state_notify_failed");
        }
    });
}
bool WebSocketPool::isDeviceCalling(const boost::uuids::uuid &device_id) {
    std::shared_lock lock(calls_mutex_);
    return active_call_by_device_.contains(device_id);
}

void WebSocketPool::removeActiveCallDevices(const CallRecord& call) {
    std::unique_lock lock(calls_mutex_);
    int removed = 0;
    for (const auto& device_id : {call.caller_device_id, call.receiver_device_id}) {
        const auto it = active_call_by_device_.find(device_id);
        if (it != active_call_by_device_.end() && it->second == call.call_id) {
            active_call_by_device_.erase(it);
            ++removed;
        }
    }
    backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
        "call_active_index_removed", {{"operation_id", boost::uuids::to_string(call.call_id)}, {"count", removed}});
}
void WebSocketPool::enqueueCallEndSave(const std::shared_ptr<CallEntry>& entry,
    const CallEndRecord& end_record) {
    // 锁外投递；结束通知不等待数据库，只有确认写入成功才清理CallMap。
    try {
        service_thread_pool_.receiveTask([this, entry, end_record] {
            try {
                if (!service_thread_pool_.callService.finishCall(end_record)) {
                    backend::logging::Logger::write(backend::logging::Level::Error,
                        "WebSocketPool", "call_end_save_not_confirmed");
                    return; // 未找到记录或已有不同结束结果，保留内存供排查。
                }
                std::unique_lock lock(calls_mutex_);
                const auto it = CallMap.find(end_record.call_id);
                // 只删除此次任务对应的对象，避免误删同编号下的其他记录。
                if (it != CallMap.end() && it->second == entry)
                    CallMap.erase(it);
            } catch (const std::exception&) {
                backend::logging::Logger::write(backend::logging::Level::Error,
                    "WebSocketPool", "call_end_save_failed");
            }
        });
    } catch (const std::exception&) {
        backend::logging::Logger::write(backend::logging::Level::Error,
            "WebSocketPool", "call_end_enqueue_failed");
    }
}

void WebSocketPool::CallDisconnectionDetection(const boost::uuids::uuid& device_id) {
    std::shared_ptr<CallEntry> entry;
    {
        std::shared_lock lock(calls_mutex_);
        const auto active = active_call_by_device_.find(device_id);
        if (active == active_call_by_device_.end()) return;
        const auto it = CallMap.find(active->second);
        if (it == CallMap.end()) return;
        entry = it->second;
    }

    boost::uuids::uuid call_id{};
    boost::uuids::uuid peer_device_id{};
    std::uint64_t probe_id = 0;
    std::optional<CallEndRecord> offline_end;
    {
        std::lock_guard lock(entry->mutex);
        auto& call = entry->record;
        if (call.call_state != CallState::Connecting && call.call_state != CallState::Calling) return;

        const bool caller_disconnected = call.caller_device_id == device_id;
        if (!caller_disconnected && call.receiver_device_id != device_id) return;
        if (isDeviceOnline(device_id)) return; // 已有新连接上线。

        auto& signaling = caller_disconnected ? call.caller_signaling : call.receiver_signaling;
        signaling = false;
        peer_device_id = caller_disconnected ? call.receiver_device_id : call.caller_device_id;
        if (peer_device_id.is_nil()) return;

        const auto now = std::chrono::steady_clock::now();
        call_id = call.call_id;
        if (!isDeviceOnline(peer_device_id)) {
            // 双方信令均已离线，立即结束并保留首次接通后的时长。
            CallEndRecord record{};
            record.call_id = call_id;
            record.caller_id = call.caller_id;
            record.receiver_id = call.receiver_id;
            record.ended_at = std::chrono::system_clock::now();
            record.end_reason = "timeout";
            if (call.connected_at) {
                const auto elapsed = now - *call.connected_at;
                record.duration = std::chrono::duration_cast<std::chrono::seconds>(elapsed);
                record.connected_at = record.ended_at -
                    std::chrono::duration_cast<std::chrono::system_clock::duration>(elapsed);
            }
            offline_end = std::move(record);

            call.caller_signaling = false;
            call.receiver_signaling = false;
            call.caller_connected = false;
            call.receiver_connected = false;
            call.reconnect = false;
            call.reconnect_time_end.reset();
            call.detection_response_deadline.reset();
            call.next_detection.reset();
            call.detection_misses = 0;
            call.callEnded_time = now;
            call.duration = offline_end->duration;
            call.call_state = CallState::CallEnded;
            removeActiveCallDevices(call);
        } else {
            if (call.reconnect || call.detection_response_deadline) return;
            probe_id = ++call.prod_id;
            call.detection_target_device_id = peer_device_id;
            call.detection_response_deadline = now + std::chrono::seconds{5};
            call.next_detection.reset();
            call.detection_misses = 0;
        }
    }

    if (offline_end) {
        enqueueCallEndSave(entry, *offline_end);
        backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
            "call_both_devices_offline", {{"operation_id", boost::uuids::to_string(call_id)}});
        return;
    }

    const nlohmann::json notification{
        {"type", "call.mediaProbe"},
        {"payload", {{"call_id", boost::uuids::to_string(call_id)},
            {"probe_id", probe_id}, {"response_timeout_seconds", 5}}}
    };
    push_To_Device(peer_device_id, notification);
    backend::logging::Logger::write(backend::logging::Level::Info, "WebSocketPool",
        "call_media_probe_sent", {{"operation_id", boost::uuids::to_string(call_id)},
            {"attempt", probe_id}});
}

void WebSocketPool::confirmMediaProbe(const boost::uuids::uuid& call_id,
    const boost::uuids::uuid& user_id, const boost::uuids::uuid& device_id, std::uint64_t probe_id) {
    std::shared_ptr<CallEntry> entry;
    {
        std::shared_lock lock(calls_mutex_);
        const auto it = CallMap.find(call_id);
        if (it == CallMap.end()) throw std::invalid_argument("Call is unavailable");
        entry = it->second;
    }

    std::lock_guard lock(entry->mutex);
    auto& call = entry->record;
    const bool is_caller = call.caller_id == user_id && call.caller_device_id == device_id;
    const bool is_receiver = call.receiver_id == user_id && call.receiver_device_id == device_id;
    const auto now = std::chrono::steady_clock::now();
    if ((!is_caller && !is_receiver) || call.reconnect ||
        (call.call_state != CallState::Connecting && call.call_state != CallState::Calling) ||
        call.prod_id != probe_id || call.detection_target_device_id != device_id ||
        !call.detection_response_deadline ||
        now >= *call.detection_response_deadline)
        throw std::invalid_argument("Media probe is unavailable or expired");

    const auto& peer_device = is_caller ? call.receiver_device_id : call.caller_device_id;
    if (!isDeviceOnline(device_id) || isDeviceOnline(peer_device))
        throw std::invalid_argument("Media probe is no longer applicable");

    call.detection_response_deadline.reset();
    call.detection_misses = 0;
    // 正常响应只安排下一次询问。等待回复看 detection_response_deadline，等待下一轮看 next_detection。
    call.next_detection = now + std::chrono::seconds{15};
}
