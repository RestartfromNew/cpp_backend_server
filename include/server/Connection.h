/**
 * @file
 * @brief Own a socket and buffer input and pending output.
 * @note write 先追加到输出缓冲区。只有 flush 实际推进后，才能判断哪些字节仍待发送。
 */
//
// Created by yangb on 2026/9/7.
//

#ifndef CPP_BACKEND_SERVER_CONNECTION_H
#define CPP_BACKEND_SERVER_CONNECTION_H
#include "common/UniqueFd.h"
#include <cstddef>
#include <string>
#include <string_view>
#include <errno.h>
#include <iostream>

/** @brief 独占 socket 及输入/输出缓冲；由所属线程操作。write 仅排队，flush/sendAll 的语义不同。 */
class Connection {
    public:
    explicit Connection(UniqueFd&& connection)noexcept;
    ~Connection()noexcept=default;
    //不允许移动和复制
    Connection(const Connection& other)=delete;
    Connection& operator=(const Connection& other)=delete;
    Connection(Connection&&) noexcept = default;
    Connection& operator=(Connection&&) noexcept=default;

    ssize_t read();
    void write(std::string_view data);
    ssize_t flush();
    std::string_view input()const noexcept;
    void consume(std::size_t n);
    bool is_open()const noexcept;
    int fd()const noexcept;
    void close()noexcept;
    void sendAll(std::string_view data);
    std::string_view inputBuffer() const ;
    [[nodiscard]] bool hasPendingOutput() const noexcept;

    void consumeInput(std::size_t n);



private:
    UniqueFd fd_;
    std:: string input_buffer_;
    std:: string output_buffer_;
    bool state_=true;
};


#endif //CPP_BACKEND_SERVER_CONNECTION_H
