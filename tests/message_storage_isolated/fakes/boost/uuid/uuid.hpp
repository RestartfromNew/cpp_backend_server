/** @file
 * @brief Represent fixture UUIDs without the production Boost dependency.
 * @note 隔离测试依赖可比较的标识，真实格式约束仍需集成测试。
 */
#pragma once
#include <string>
namespace boost::uuids {
struct uuid {
 std::string text="00000000-0000-0000-0000-000000000000";
 bool is_nil()const{return text=="00000000-0000-0000-0000-000000000000";}
 bool operator==(const uuid&)const=default;
};
}
