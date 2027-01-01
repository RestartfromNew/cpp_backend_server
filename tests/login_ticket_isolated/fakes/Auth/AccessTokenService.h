/** @file
 * @brief Stand in for access token issuance.
 * @note 只用于检查签发路径，不验证真实 JWT。
 */
#pragma once
#include <string>
struct AccessTokenService{std::string generateAccessToken(const std::string& user){return "access:"+user;}};
