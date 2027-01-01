/** @file
 * @brief Format fixture device and message identifiers.
 * @note 把测试标识转成模拟数据库使用的字符串。
 */
#pragma once
#include "uuid.hpp"
namespace boost::uuids {inline std::string to_string(const uuid& id){return id.text;}}
