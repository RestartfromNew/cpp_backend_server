/**
 * @file
 * @brief Define friendship actions and transition outcomes.
 * @note 接受、拒绝和取消由不同角色发起，处理前要检查当前用户与申请的关系。
 */
#pragma once

// 好友请求状态变更动作；Repository 负责检查操作者身份与请求当前状态。
enum class FriendRequestAction { Accept, Reject, Cancel };

enum class FriendRequestProcessResult {
    Success,
    AlreadyProcessed,
    NotFound,
    Forbidden,
    Conflict,
    InvalidAction
};
