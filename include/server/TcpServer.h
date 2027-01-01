/**
 * @file
 * @brief Manage the listening socket and accept incoming connections.
 * @note 监听描述符负责接入，新连接有自己的描述符，关闭监听与清理已接入连接分开处理。
 */
//
// Created by yangb on 2026/9/1.
//
#include "common/UniqueFd.h"

#pragma once
#include <string>
/** @brief 管理监听 socket 与 accept；接受后的连接所有权交给线程池，业务和协议解析不在此层。 */
class TcpServer {
public:
    TcpServer(const std::string & ip,int port);
    ~TcpServer();
    void start();
    UniqueFd acceptConnection();
    void stop() noexcept;
    int localPort() const; // Supports ephemeral ports in local tests.
private:
    void createSocket();
    void bindSocket();
    void listenSocket();
    // void acceptLoop();

    std::string ip_;
    int port_;
    UniqueFd server_fd_;
};


