#pragma once
#include "domain/ApnsBinding.h"
#include <optional>
#include <vector>

enum class ApnsBindingStatus {
    Success,
    InvalidInstallation,
    InstallationRevoked,
    DeviceUnavailable,
    TokenConflict
};

struct ApnsBindingWrite {
    BindingRecord binding;
    bool redis_synced = false; // 数据库提交成功不等于Redis同步成功。
    bool created = false;
    bool changed = false; // 授权发生变化；重复登记仅刷新时间与 revision。
    bool ownership_changed = false;
    // 切号时同一事务停用的其他渠道，供后续 Redis 发布时同步处理。
    std::vector<BindingRecord> disabled_bindings;
};

struct ApnsBindingResult {
    ApnsBindingStatus status;
    std::optional<ApnsBindingWrite> write = std::nullopt;
};
