#include "common/Logger.h"
//
// Created by yangb on 2026/9/4.
//

#include "databases/RedisClient.h"
#include <sw/redis++/redis++.h>
#include <vector>
#include <stdexcept>
RedisClient::RedisClient(const sw::redis::ConnectionOptions& options):redisPool_(options){};
RedisClient::~RedisClient(){};

bool RedisClient::ping() {
    return redisPool_.ping() == "PONG";
}

std::optional<std::string>
RedisClient::get(const std::string& key) {
    backend::logging::Scope operationLog{"RedisClient", "get"};
    auto val = redisPool_.get(key);
    return val;
}

void RedisClient::set(const std::string& key, const std::string& value) {
    backend::logging::Scope operationLog{"RedisClient", "set"};
    redisPool_.set(key, value);
}
void RedisClient::set(const std::string& key, const std::string& value,std::chrono::seconds ttl) {
    backend::logging::Scope operationLog{"RedisClient", "set"};
    redisPool_.set(key, value, ttl);
}
bool RedisClient::exists(const std::string& key) {
    backend::logging::Scope operationLog{"RedisClient", "exists"};
    return redisPool_.exists(key);
}
bool RedisClient:: remove(const std::string& key) {
    backend::logging::Scope operationLog{"RedisClient", "remove"};
    return redisPool_.del(key);
}
void RedisClient::setHashField(const std::string& key, const std::string &field,const std::string &value) {
    backend::logging::Scope operationLog{"RedisClient", "setOneHashField"};
    redisPool_.hset(key,field,value);
}
void RedisClient::setHash(const std::string& key, const std::unordered_map<std::string,std::string> &hash) {
    backend::logging::Scope operationLog{"RedisClient", "setHash"};
    redisPool_.hmset(key,hash.begin(),hash.end());
}
void RedisClient::setHash(const std::string& key, const std::unordered_map<std::string,std::string> &hash,std::chrono::seconds ttl) {
    backend::logging::Scope operationLog{"RedisClient", "setHash"};
    redisPool_.hmset(key,hash.begin(),hash.end());
    redisPool_.expire(key,ttl);
}
void RedisClient::deleteSetValue(const std::string& key,const std::string& setValue) {
    backend::logging::Scope operationLog{"RedisClient", "deleteSetValue"};
    redisPool_.srem(key,setValue);
}
bool RedisClient::setIfAbsent(const std::string& key,const std::string& value) {
    backend::logging::Scope operationLog{"RedisClient", "setIfAbsent"};
    return redisPool_.set(
       key,
       value,
       std::chrono::milliseconds{0}, // 不设置过期时间
       sw::redis::UpdateType::NOT_EXIST
   );
}
void RedisClient::setSetValue(const std::string& key, const std::string& setValue) {
    backend::logging::Scope operationLog{"RedisClient", "setSetValue"};
    redisPool_.sadd(key,setValue);
}
void RedisClient::setSetValue(const std::string& key, const std::string& setValue,std::chrono::seconds ttl) {
    backend::logging::Scope operationLog{"RedisClient", "setSetValue"};
    redisPool_.sadd(key,setValue);
    redisPool_.expire(key,ttl);
}
sw::redis::OptionalString RedisClient::get(std::string_view key) {
    backend::logging::Scope operationLog{"RedisClient", "get"};
    auto val = redisPool_.get(key);
    return val;
}
bool RedisClient::removeIfValueMatches(const std::string& key,const std::string& expected) {
    backend::logging::Scope operationLog{"RedisClient", "removeIfValueMatches"};
    {
        const std::string script = R"lua(
        local current = redis.call('GET', KEYS[1])

        if current == ARGV[1] then
            return redis.call('DEL', KEYS[1])
        end

        return 0
    )lua";

        const auto result = redisPool_.eval<long long>(
            script,
            {key},       // KEYS[1]
            {expected}   // ARGV[1]
        );

        return result == 1;
    }
}
// 暂停检查、版本比较、Hash写入和TTL设置在Redis的一次脚本执行中完成。
bool RedisClient::publishHashIfCurrent(const std::string& key, const std::string& pause_key,
    const std::string& operation_id,
    const std::unordered_map<std::string, std::string>& fields, std::chrono::seconds ttl) {
    backend::logging::Scope operationLog{"RedisClient", "publishHashIfCurrent"};
    const auto revision = fields.find("revision");
    // 版本会跨 C++、字符串和 Lua 三种表示。限定为规范十进制数字后，脚本可先比长度再比字典序。
    const auto valid_revision = [](const std::string& value) {
        return !value.empty() && value[0] >= '1' && value[0] <= '9' &&
            value.size() <= 19 && value.find_first_not_of("0123456789") == std::string::npos;
    };
    if (key.empty() || pause_key.empty() || key == pause_key ||
        ttl.count() <= 0 || ttl.count() > 86400 || revision == fields.end() ||
        !valid_revision(revision->second) || fields.size() > 64)
        throw std::invalid_argument("Invalid versioned cache publication");
    std::vector<std::string> keys{pause_key, key};
    std::vector<std::string> args{operation_id, revision->second, std::to_string(ttl.count())};
    for (const auto& [field, value] : fields) {
        args.push_back(field);
        args.push_back(value);
    }
    const std::string script = R"lua(
        -- KEYS: 暂停key、绑定Hash。ARGV: 操作编号、版本、TTL、后续字段和值。
        -- 空操作编号是查库回填，只允许在没有暂停时写入；正常发布仍须匹配编号。
        if ARGV[1] == '' then
            if redis.call('EXISTS', KEYS[1]) ~= 0 then return 0 end
        elseif redis.call('GET', KEYS[1]) ~= ARGV[1] then
            return 0
        end
        local current = redis.call('HGET', KEYS[2], 'revision')
        if current then
            if not string.match(current, '^[1-9][0-9]*$') or #current > 19 then return 0 end
            -- 版本按十进制字符串比较，避免BIGINT转Lua浮点数时丢失精度。
            if #current > #ARGV[2] or (#current == #ARGV[2] and current > ARGV[2]) then
                return 0
            end
        end
        -- 所有检查通过才开始写；HSET支持一次写入多组字段。
        redis.call('HSET', KEYS[2], unpack(ARGV, 4))
        redis.call('EXPIRE', KEYS[2], ARGV[3])
        return 1
    )lua";
    return redisPool_.eval<long long>(script, keys.begin(), keys.end(), args.begin(), args.end()) == 1;
}
std::unordered_set<std::string> RedisClient::getSet(const std::string& key) {
    auto result=std::unordered_set<std::string>{};
    backend::logging::Scope operationLog{"RedisClient", "getSet"};
    redisPool_.smembers(key,std::inserter(result, result.end()));
    return result;
}
std::unordered_map<std::string,std::string> RedisClient::getHash(const std::string& key) {
    backend::logging::Scope operationLog{"RedisClient", "getHash"};
    auto result=std::unordered_map<std::string,std::string>{};
    redisPool_.hgetall(key,std::inserter(result, result.end()));
    return result;
}

