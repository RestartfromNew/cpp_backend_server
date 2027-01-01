/**
 * @file
 * @brief Expose Redis operations and atomic cache publication scripts.
 * @note 普通命令只保证各自执行。检查操作编号再改缓存需要在同一段 Lua 中完成。
 */
//
// Created by yangb on 2026/9/4.
//

#ifndef CPP_BACKEND_SERVER_REDISCLIENT_H
#define CPP_BACKEND_SERVER_REDISCLIENT_H
#include <sw/redis++/redis++.h>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

/**
 * @brief Manages a Redis server
 *
 * @note DatabaseConnection owns a Redis pools and automatically release it when the object is destroyed
 * automatically when the object is destroyed.
 *
 * The connection is non-copyable or movable.
 */
/** @brief redis++ 基础键值访问包装；拥有 Redis 客户端，目前不等同于认证缓存或在线设备目录。 */
class RedisClient {
    private:
    //理论上不需要这个options_
    // sw::redis::ConnectionOptions options_;
    sw::redis::Redis redisPool_;
    public:
    /**
     *
    * @param options sw::redis::ConnectionOptions options;
        options.host = "127.0.0.1";
        options.port = 6379;
     */
    explicit RedisClient(const sw::redis::ConnectionOptions& options);
    ~RedisClient();
    RedisClient(const RedisClient&) = delete;
    RedisClient& operator=(const RedisClient&) = delete;
    RedisClient(RedisClient&&) = delete;
    RedisClient& operator=(RedisClient&&) = delete;

    // 检查暂停标记属于本次操作、缓存版本不更新后，原子写Hash并设置TTL。
    // operation_id为空表示查库回填，此时必须没有暂停标记；非空仍须匹配标记。
    // 被其他操作或新版本拒绝返回false；参数/Redis错误抛异常。
    /// @brief Atomically validate the pause owner and revision before writing a hash and TTL.
    /// @note 有编号代表绑定发布，空编号代表读路径回填。设备索引由调用方另外维护。
    bool publishHashIfCurrent(const std::string& key, const std::string& pause_key,
        const std::string& operation_id,
        const std::unordered_map<std::string, std::string>& fields,
        std::chrono::seconds ttl);
    bool ping();
    std::optional<std::string> get(const std::string& key);
    void set(const std::string& key, const std::string& value);
    void set(const std::string& key, const std::string& value,std::chrono::seconds ttl);
    bool remove(const std::string& key);
    bool exists(const std::string& key);
    sw::redis::OptionalString get(std::string_view key);
    void setHash(const std::string& key, const std::unordered_map<std::string,std::string> &hash);
    void setHash(const std::string& key, const std::unordered_map<std::string,std::string> &hash,std::chrono::seconds ttl);
    void setHashField(const std::string& key, const std::string &field,const std::string &value);
    // key不存在才写入：成功返回true，已存在返回false；连接错误抛异常。
    std::unordered_map<std::string,std::string> getHash(const std::string& key);
    /// @brief Acquire a key only when it does not exist.
    /// @note 用一条带 NX 条件的命令争取操作权，分开查询和写入会留下竞争窗口。
    bool setIfAbsent(const std::string& key,const std::string& value);
    /// @brief Delete a key only while its value matches the expected owner.
    /// @note 恢复推送前核对操作编号，避免迟到的请求移除别人的暂停标记。
    bool removeIfValueMatches(const std::string& key,const std::string& expected);
    void setSetValue(const std::string& key, const std::string& setValue);
    void deleteSetValue(const std::string& key,const std::string& setValue);
    void setSetValue(const std::string& key, const std::string& setValue,std::chrono::seconds ttl);
    std::unordered_set<std::string> getSet(const std::string& key);
};


#endif //CPP_BACKEND_SERVER_REDISCLIENT_H
