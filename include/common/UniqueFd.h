/**
 * @file
 * @brief Manage exclusive ownership of a Linux file descriptor.
 * @note get 借用，release 移交，reset 关闭旧描述符后接管新值。移动后源对象不再负责关闭。
 */
//
// Created by yangb on 2026/9/7.
//

#ifndef CPP_BACKEND_SERVER_UNIQUEFD_H
#define CPP_BACKEND_SERVER_UNIQUEFD_H
/// @brief Close the owned descriptor on destruction unless ownership was transferred.
class UniqueFd {
public:
    UniqueFd()noexcept;
    explicit UniqueFd(int fd)noexcept;
    ~UniqueFd()noexcept;
    // 复制会让两个对象都尝试关闭同一个描述符。
    UniqueFd(const UniqueFd& other)=delete;
    UniqueFd& operator=(const UniqueFd& other)=delete;
    // 移动将所有权转给新对象，原对象保留无效值。
    UniqueFd(UniqueFd&& other)noexcept;
    UniqueFd& operator=(UniqueFd&& other)noexcept;
    /**
     * @brief Borrow the descriptor without transferring ownership.
     */
    [[nodiscard]]int get() const noexcept;
    [[nodiscard]]bool valid()const noexcept;
    /**
     * @brief Transfer ownership without closing the descriptor.
     * @return The previous descriptor, or -1 if empty.
     */
    int release() noexcept;
    void reset(int new_fd=-1) noexcept;
private:
    int fd_=-1;
};


#endif //CPP_BACKEND_SERVER_UNIQUEFD_H
