/** @file
 * @brief Simulate token generation and hashing.
 * @note 替身便于断言令牌流向，不具备生产加密能力。
 */
#pragma once
#include <string>
#include <atomic>
struct RefreshTokenService{inline static std::atomic<int> count{0};std::string generateRefreshToken(){return "refresh:"+std::to_string(++count);}std::string RefreshTokenHash(const std::string& t){return "hashed:"+t;}};
