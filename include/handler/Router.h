/**
 * @file
 * @brief Select public or authenticated HTTP handlers by method and path.
 * @note 先到 main 找路由注册，再看是否经过认证。受保护接口从认证结果取得用户身份。
 */
//
// Created by yangb on 2026/9/8.
//

#ifndef CPP_BACKEND_SERVER_ROUTER_H
#define CPP_BACKEND_SERVER_ROUTER_H
#include <functional>
#include <string>
#include <vector>
#include <boost/uuid/uuid.hpp>

#include "http/AuthMiddleWare.h"
#include "http/HttpRequest.h"
#include "http/HttpResponse.h"
/** @brief 按方法和精确路径选择 HTTP Handler；受保护路由先验证 Token，注册完成后共享读取，避免运行时无锁修改。 */
// 路由条目只在启动组装期间写入；HTTP 线程并发读取时不得新增或删除条目。
class Router {
public:
    Router(const AuthMiddleWare &authMiddleWare);
    // 两类回调都返回 HTTP 响应；受保护的版本还接收认证得到的账号 ID。
    using Handler =std::function<HttpResponse(const HttpRequest&)>;
    using Protected_Handler=std::function<HttpResponse(const HttpRequest&,const boost::uuids::uuid&)>;
    void addRoute(HttpMethod method,std::string path,Handler handler);
    void addProtectedRoute(HttpMethod method,std::string path,Protected_Handler handler);
    /**
     * @brief Match public routes first, then try the authenticated route table.
     *
     * @return The handler response or an HTTP routing or authentication error.
     */
    [[nodiscard]]
    HttpResponse route(const HttpRequest& request) const;
    HttpResponse protected_route(const HttpRequest& request) const;

private:
    struct Route {
        //Method+path->决定用哪个handler
        HttpMethod method;
        std::string path;
        Handler handler;
    };
    struct Protected_Route {
        HttpMethod method;
        std::string path;
        Protected_Handler protected_handler;
    };
    std::vector<Route> routes_;
    std::vector<Protected_Route> protected_routes_;
   const AuthMiddleWare &authMiddleWare_;
};


#endif //CPP_BACKEND_SERVER_ROUTER_H
