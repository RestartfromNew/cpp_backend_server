#!/bin/bash

# Exit immediately on errors.
set -euo pipefail

echo "正在安装数据库维护任务..."

# 获取当前脚本所在目录
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

# 定义安装目录
INSTALL_DIR="/opt/backend/maintenance"
SYSTEMD_DIR="/etc/systemd/system"

# 1. 创建维护目录和子任务目录
sudo install -d -m 755 "$INSTALL_DIR"
sudo install -d -m 755 "$INSTALL_DIR/tasks"

# 2. 安装主 SQL 文件
sudo install -m 644 \
    "$SCRIPT_DIR/cleanup_backend_database.sql" \
    "$INSTALL_DIR/"

# 3. 安装所有子任务 SQL 文件
sudo install -m 644 \
    "$SCRIPT_DIR"/tasks/*.sql \
    "$INSTALL_DIR/tasks/"

# 4. 安装 Service
sudo install -m 644 \
    "$SCRIPT_DIR/cleanup_backend_database.service" \
    "$SYSTEMD_DIR/"

# 5. 安装 Timer
sudo install -m 644 \
    "$SCRIPT_DIR/cleanup_backend_database.timer" \
    "$SYSTEMD_DIR/"

# 6. 重新加载 systemd 配置
sudo systemctl daemon-reload

echo "数据库维护任务安装完成"