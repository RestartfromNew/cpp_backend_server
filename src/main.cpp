/**
 * @file
 * @brief Wire services, register routes and coordinate shutdown.
 * @note 从 main 看依赖关系：先构造被引用的服务，再注入回调。停机时要让仍可能回调的线程先退出。
 */
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <sodium.h>
#include <stdexcept>
#include "common/UniqueFd.h"
#include "handler/UserHandler.h"
#include "handler/ChatHandler.h"
#include "http/HttpParse.h"
#include "handler/Router.h"
#include "repository/UserRepository.h"
#include "handler/RefreshTokenHandler.h"
#include "server/Connection.h"
#include "service/ApnsService.h"
#include "repository/ApnsRepository.h"
#include "server/TcpServer.h"
#include "service/UserService.h"
#include "http/HttpResponseGenerator.h"
#include <cstdlib>
#include "http/HttpSession.h"
#include "service/RegisterService.h"
#include "service/LoginService.h"
#include "Auth/RefreshTokenService.h"
#include "Auth/AccessTokenService.h"
#include "http/AuthMiddleWare.h"
#include "repository/RefreshTokenRepository.h"
#include "databases/DatabasePool.h"
#include "databases/RedisClient.h"
#include "server/ThreadPool.h"
#include <cerrno>
#include <csignal>
#include <pthread.h>
#include <websocket/WebSocketPool.h>
#include <sys/signalfd.h>
#include <unistd.h>
#include <system_error>
#include <sw/redis++/command.h>

#include "websocket/WebSocketDispatcher.h"
#include "service/ServiceThreadPool.h"
#include "repository/EnvelopeRepository.h"
#include "repository/FileRepository.h"
#include "service/FileService.h"
#include "repository/CallRepository.h"
#include "service/CallService.h"
#include "service/EmailVerificationService.h"
#include <curl/curl.h>
#include "file/UploadReactor.h"
#include "file/DownloadReactor.h"
#include <atomic>
#include <memory>
#include <thread>
#include <charconv>
#include <chrono>
#include <limits>
#include <string_view>
namespace {
// 生命周期覆盖全部后台线程和 SMTP 句柄。
class CurlRuntime {
public:
    CurlRuntime() {
        if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) throw std::runtime_error("Failed to initialize libcurl");
    }
    ~CurlRuntime() { curl_global_cleanup(); }
    CurlRuntime(const CurlRuntime&) = delete;
    CurlRuntime& operator=(const CurlRuntime&) = delete;
};
// Block before starting ANY background thread. Main consumes signals as data;
// no mutex, logging, or join is executed inside a signal handler.
/** @brief Linux 信号 fd 生命周期包装；主线程同步接收停止请求，先停接入再等待后台线程退出。 */
class StopSignals {
public:
    StopSignals() {
        sigset_t mask;
        sigemptyset(&mask);
        sigaddset(&mask, SIGINT);
        sigaddset(&mask, SIGTERM);
        const int error = pthread_sigmask(SIG_BLOCK, &mask, &previous_);
        if (error) throw std::system_error(error, std::generic_category(), "block stop signals");
        fd_.reset(signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC));
        if (!fd_.valid()) {
            const int saved = errno;
            pthread_sigmask(SIG_SETMASK, &previous_, nullptr);
            throw std::system_error(saved, std::generic_category(), "signalfd");
        }
    }
    ~StopSignals() { pthread_sigmask(SIG_SETMASK, &previous_, nullptr); }
    bool requested() {
        signalfd_siginfo info{};
        const auto count = ::read(fd_.get(), &info, sizeof(info));
        if (count == static_cast<ssize_t>(sizeof(info))) {
            std::cout << "[server] stop signal " << info.ssi_signo << " received\n";
            return true;
        }
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) return false;
        throw std::runtime_error("Failed to read stop signal");
    }
private:
    sigset_t previous_{};
    UniqueFd fd_;
};
} // namespace

#include "common/Logger.h"
int main()
{
    backend::logging::Logger::write(backend::logging::Level::Info, "server", "process_start");
    try {
        StopSignals stopSignals; // Destroyed last, after all background threads.
        CurlRuntime curlRuntime;
        std::cout << std::unitbuf;
        //读取配置
        if (sodium_init() < 0) {
            throw std::runtime_error("Failed to initialize libsodium");
        }
        const char* databaseUrl = std::getenv("DATABASE_URL");
        if (databaseUrl == nullptr || databaseUrl[0] == '\0') {
            throw std::runtime_error("DATABASE_URL environment variable is not set or is empty");
        }
        //组装组件
        DatabasePoolConfig config{};
        config.min_connections_ = 4;
        config.max_connections = 128;
        config.acquire_time = 5000;
        config.idle_time = 60000;
        config.check_interval = 100;
        DatabasePool databasePool;
        if (!databasePool.init(databaseUrl, config)) {
            throw std::runtime_error("Concurrent pool initialization failed");
        }
        // Redis 在业务组件之前创建，保持到各业务线程退出后再析构。
        auto redis_client = [] {
            try {
                sw::redis::ConnectionOptions options;
                if (const char* host = std::getenv("REDIS_HOST"); host && *host)
                    options.host = host;
                else
                    options.host = "127.0.0.1";
                const auto readNumber = [](const char* name, int fallback, int minimum, int maximum) {
                    const char* raw = std::getenv(name);
                    if (!raw || !*raw) return fallback;
                    const std::string_view text{raw};
                    int value = 0;
                    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
                    if (error != std::errc{} || end != text.data() + text.size() ||
                        value < minimum || value > maximum)
                        throw std::invalid_argument(std::string{"Invalid Redis configuration: "} + name);
                    return value;
                };
                options.port = readNumber("REDIS_PORT", 6379, 1, 65535);
                options.db = readNumber("REDIS_DB", 0, 0, std::numeric_limits<int>::max());
                if (const char* user = std::getenv("REDIS_USERNAME"); user && *user)
                    options.user = user;
                if (const char* password = std::getenv("REDIS_PASSWORD"); password && *password)
                    options.password = password;
                options.connect_timeout = std::chrono::milliseconds{2000};
                options.socket_timeout = std::chrono::milliseconds{2000};
                auto client = std::make_unique<RedisClient>(options);
                // redis++ 按需建立连接，构造完成不代表服务可访问，必须主动 PING。
                if (!client->ping()) throw std::runtime_error("Unexpected Redis PING reply");
                backend::logging::Logger::write(backend::logging::Level::Info, "RedisClient", "redis_connected");
                return client;
            } catch (const std::exception&) {
                // 不记录底层异常文本，避免认证或连接诊断意外包含凭据。
                backend::logging::Logger::write(backend::logging::Level::Error, "RedisClient", "redis_init_failed");
                throw std::runtime_error("Redis initialization failed; check configuration, credentials and availability");
            }
        }();

        UserRepository userRepository{databasePool};
        RefreshTokenRepository refreshTokenRepository{databasePool};
        RefreshTokenService refreshTokenService{refreshTokenRepository};
        EmailVerificationService emailVerificationService{userRepository};
        RegisterService registerService{userRepository, emailVerificationService};



        const char* secret=std::getenv("JWT_SECRET");
        if (secret == nullptr || secret[0] == '\0') {
            throw std::runtime_error("JWT_SECRET is not set or is empty");
        }
        AccessTokenService accessTokenService{secret};
        // 这里的依赖由 main 持有，构造函数大多只借用引用。排查回调生命周期时同时看函数末尾的关闭顺序。
        UserService userService{userRepository, refreshTokenRepository, accessTokenService, refreshTokenService, emailVerificationService};
        RefreshTokenHandler refreshTokenHandler{refreshTokenService,accessTokenService};

        EnvelopeRepository envelope_repository{databasePool};
        ChatService chatService{envelope_repository};
        AuthMiddleWare authMiddleWare{accessTokenService};
        KeyRepository keyRepository{databasePool};
        LoginTicketRepository loginTicketRepository{databasePool, keyRepository};
        LoginTicketService loginTickets{loginTicketRepository, accessTokenService, refreshTokenService};
        LoginService loginService{userRepository, loginTickets};
        KeyService keyService{keyRepository,userRepository};
        WebSocketPoolConfig web_socket_pool_config{8,100};
        EnvelopeRepository envelopeRepository{databasePool};
        ChatService chat_service{envelopeRepository};
        FileRepository file_repository{databasePool};
        FileService file_service{file_repository};
        ApnsRepository apns_repository{databasePool};
        ApnsService apns_service{apns_repository, *redis_client};

        CallRepository call_repository{databasePool};
        CallService call_service{call_repository};
        ServiceThreadPool service_thread_pool(4, chat_service, file_service, call_service, apns_service);
        SessionIdentityService sessionIdentityService{userRepository};
        // 沿这两个方向读：消息从 Worker 进入 Dispatcher，业务处理完再通过回调回到网络层。
        WebSocketDispatcher web_socket_dispatcher(service_thread_pool, authMiddleWare, sessionIdentityService,
            [&userService](const boost::uuids::uuid& user_id, std::string_view jpeg_bytes) {
                return userService.uploadAvatar(user_id, jpeg_bytes);
            }, [&apns_service](const boost::uuids::uuid& recipient_device_id) {
                apns_service.pushApnsAlert(boost::uuids::to_string(recipient_device_id));
            });
        WebSocketPool web_socket_pool(web_socket_pool_config,web_socket_dispatcher,authMiddleWare,sessionIdentityService,service_thread_pool);
        userService.setAvatarChangedHandler([&userService, &web_socket_pool](const boost::uuids::uuid& user_id, const boost::uuids::uuid& avatar_id) {
            const nlohmann::json event{{"type", "user.avatar_changed"}, {"user_id", boost::uuids::to_string(user_id)},
                {"avatar_id", boost::uuids::to_string(avatar_id)}};
            for (const auto& friend_record : userService.fetchFriends(user_id)) {
                web_socket_pool.push_To_User(friend_record.user.id, event);
            }
        });
        UserHandler userHandler{userService,registerService,loginService,keyService,web_socket_pool,
            loginTickets,emailVerificationService,apns_service};
        ChatHandler chatHandler{keyService,loginTickets};
        Router router{authMiddleWare};
        router.addProtectedRoute(
            HttpMethod::POST,
            "/revoke_device",
            [&userHandler](const HttpRequest& request, const boost::uuids::uuid& user_id)->HttpResponse {
                return userHandler.RevokeDevice(request, user_id);
            }
        );

        router.addRoute(
            HttpMethod::POST, "/register_device",
            [&chatHandler](const HttpRequest& request)->HttpResponse {
                return chatHandler.registerNewDevice(request);
            }
        );

        router.addRoute(
            HttpMethod::POST, "/get_reset_email_code",
            [&userHandler](const HttpRequest& request)->HttpResponse {
                return userHandler.getResetEmailCode(request);
            }
        );
        router.addRoute(
            HttpMethod::POST, "/verify_reset_email_code",
            [&userHandler](const HttpRequest& request)->HttpResponse {
                return userHandler.VerifyResetEmailCode(request);
            }
        );
        router.addRoute(
            HttpMethod::POST, "/reset_passwords",
            [&userHandler](const HttpRequest& request)->HttpResponse {
                return userHandler.ResetPassword(request);
            }
        );
        router.addProtectedRoute(
            HttpMethod::GET,
            "/own_avatar",
            [&userHandler](const HttpRequest& request, const boost::uuids::uuid& user_id) {
                return userHandler.getOwnAvatar(request, user_id);
            }
        );
        router.addProtectedRoute(
            HttpMethod::GET,
            "/prekey_inventory",
            [&userHandler](const HttpRequest& request, const boost::uuids::uuid& user_id)->HttpResponse {
                return userHandler.getPrekeyNumber(request, user_id);
            }
        );
        router.addProtectedRoute(
            HttpMethod::POST,
            "/upload_one_time_prekeys",
            [&chatHandler](const HttpRequest& request, const boost::uuids::uuid& user_id)->HttpResponse {
                return chatHandler.uploadOneTimePrekeys(request, user_id);
            }
        );

        router.addProtectedRoute(
            HttpMethod::POST,
            "/get_one_time_prekey",
            [&chatHandler](const HttpRequest& request, const boost::uuids::uuid& user_id)->HttpResponse {
                return chatHandler.getOneTimePrekey(request, user_id);
            }
        );
        router.addProtectedRoute(
            HttpMethod::POST,
            "/friend_devices",
            [&chatHandler](const HttpRequest& request, const boost::uuids::uuid& user_id)->HttpResponse {
                return chatHandler.fetchUserDevices(request, user_id);
            }
        );
        router.addProtectedRoute(
            HttpMethod::POST,
            "/upload_avatar",
            [&userHandler](const HttpRequest& request, const boost::uuids::uuid& user_id)->HttpResponse {
                return userHandler.uploadAvatar(request, user_id);
            }
        );
        router.addProtectedRoute(
            HttpMethod::POST,
            "/user_devices",
            [&chatHandler](const HttpRequest& request, const boost::uuids::uuid& user_id)->HttpResponse {
                return chatHandler.fetchUserDevices(request, user_id);
            }
        );
        router.addProtectedRoute(
            HttpMethod::POST,
            "/get_device_key_bundle",
            [&chatHandler](const HttpRequest& request, const boost::uuids::uuid& user_id)->HttpResponse {
                return chatHandler.getDeviceKeyBundle(request, user_id);
            }
        );
        //注册路由，如果方法为Get,路径为path,就调用userHanler.getUser方法
        router.addRoute(
            HttpMethod::GET,
            "/refresh_token",
            [&refreshTokenHandler](const HttpRequest& request)->HttpResponse {
                //返回一个HttpResponse
                return refreshTokenHandler.VerifyRefreshToken(request);
            }
            );
        router.addRoute(
            HttpMethod::GET,
            "/user",
            [&userHandler](const HttpRequest& request)->HttpResponse {
                //返回一个HttpResponse
                return userHandler.getUser(request);
            }
        );
        router.addProtectedRoute(
            HttpMethod::POST,
           "/verify_access_token",
           [&userHandler](const HttpRequest& request,const boost::uuids::uuid& uuid)->HttpResponse {
               HttpResponse response =
               userHandler.verifyaccess(request);
               response.headers["Content-Type"] =
               "application/json";
               return response;
           }
            );
        router.addProtectedRoute(
           HttpMethod::GET,
          "/find_user_by_username",
          [&userHandler](const HttpRequest& request,const boost::uuids::uuid& uuid)->HttpResponse {
              HttpResponse response =userHandler.FindUserByUsername(request,uuid);
              response.headers["Content-Type"] ="application/json";
              return response;
          }
           );
        router.addProtectedRoute(
           HttpMethod::GET,
          "/find_user_by_email",
          [&userHandler](const HttpRequest& request,const boost::uuids::uuid& uuid)->HttpResponse {
              HttpResponse response =userHandler.FindUserByEmail(request,uuid);
              response.headers["Content-Type"] ="application/json";
              return response;
          }
           );
        router.addProtectedRoute(
           HttpMethod::GET,
          "/fetch_unprocessed_friend_request",
          [&userHandler](const HttpRequest& request,const boost::uuids::uuid& uuid)->HttpResponse {
              HttpResponse response =userHandler.FetchUnprocessedFriendship(request,uuid);
              response.headers["Content-Type"] ="application/json";
              return response;
          }
           );
        router.addProtectedRoute(
           HttpMethod::POST,
          "/request_friendship",
          [&userHandler](const HttpRequest& request,const boost::uuids::uuid& uuid)->HttpResponse {
              HttpResponse response =userHandler.RequestFriendship(request,uuid);
              response.headers["Content-Type"] ="application/json";
              return response;
          }
           );
        router.addProtectedRoute(
          HttpMethod::POST,
         "/binding_apns_token",
         [&userHandler](const HttpRequest& request,const boost::uuids::uuid& uuid)->HttpResponse {
             HttpResponse response =userHandler.bindingIOStoken(request,uuid);
             response.headers["Content-Type"] ="application/json";
             return response;
         }
          );
        router.addRoute(
            HttpMethod::POST,
            "/register_by_email",
            [&userHandler](const HttpRequest& request)->HttpResponse {

                //返回一个HttpResponse
                HttpResponse response=userHandler.Register(request);
                response.headers["Content-Type"] = "application/json";
                return response;
            }
            );
        router.addRoute(
            HttpMethod::POST,
            "/register_installation",
            [&userHandler](const HttpRequest& request)->HttpResponse {
                //返回一个HttpResponse
                HttpResponse response=userHandler.register_installation_id(request);
                response.headers["Content-Type"] = "application/json";
                return response;
            }
            );
        router.addProtectedRoute(
            HttpMethod::POST,
            "/get_avatar",
            [&userHandler](const HttpRequest& request, const boost::uuids::uuid& user_id)->HttpResponse {
                return userHandler.get_avatar(request, user_id);
            }
        );
        router.addRoute(
            HttpMethod::POST,
            "/login_by_email",
            //这里进行修改，登录之后将不会返回access token和refresh_token
            [&userHandler](const HttpRequest& request)->HttpResponse {
                //返回一个HttpResponse
                HttpResponse response=userHandler.LoginByEmail(request);
                response.headers["Content-Type"] = "application/json";
                return response;
            }
            );
        router.addRoute(
            HttpMethod::GET,
            "/check_registration_availability",
            //这里进行修改，登录之后将不会返回access token和refresh_token
            [&userHandler](const HttpRequest& request)->HttpResponse {
                //返回一个HttpResponse
                HttpResponse response=userHandler.CheckRegistrationAvailaility(request);
                response.headers["Content-Type"] = "application/json";
                return response;
            }
            );
        router.addProtectedRoute(
            HttpMethod::POST,
            "/process_friendship_request",
            [&userHandler](const HttpRequest& request, const boost::uuids::uuid& uuid) {
                return userHandler.ProcessFriendshipRequest(request, uuid);
            }
        );
        router.addProtectedRoute(
            HttpMethod::GET,
            "/fetch_friends",
            [&userHandler](const HttpRequest& request, const boost::uuids::uuid& uuid)->HttpResponse {
                HttpResponse response = userHandler.FetchFriends(request, uuid);
                response.headers["Content-Type"] = "application/json";
                return response;
            }
        );

        router.addRoute(
           HttpMethod::POST,
           "/device_verification",
           [&userHandler](const HttpRequest& request)->HttpResponse {
               HttpResponse response = userHandler.DeviceVerification(request);
               response.headers["Content-Type"] = "application/json";
               return response;
           }
       );
        router.addRoute(
           HttpMethod::POST,
           "/get_email_verification_code",
           [&userHandler](const HttpRequest& request)->HttpResponse {
               HttpResponse response = userHandler.GetVerificationEmailCode(request);
               response.headers["Content-Type"] = "application/json";
               return response;
           }
       );
        //启动服务
        TcpServer server{"0.0.0.0",8081};
        //TcpServer server{"0.0.0.0",8082};
        server.start();
        ThreadPoolConfig thread_pool_config{4,128};
        ThreadPool thread_pool(thread_pool_config,server,router,web_socket_pool);
        constexpr int upload_port = 8084;
        DiskPool disk_pool{4, 16};
        UploadReactor upload_reactor{upload_port, disk_pool, authMiddleWare, file_service,
            [&service_thread_pool](auto task) { service_thread_pool.receiveTask(std::move(task)); }};
        constexpr int download_port = 8085;
        DiskOperation disk_operation{file_service};
        DownloadReactor download_reactor{download_port, disk_pool, authMiddleWare, file_service, disk_operation};
        // 异常退出时也先等待磁盘回投任务结束，再销毁两个 Reactor。
        const auto stop_disk = [](DiskPool* pool) { pool->close(); };
        std::unique_ptr<DiskPool, decltype(stop_disk)> disk_shutdown{&disk_pool, stop_disk};
        if (!thread_pool.init())
            throw std::runtime_error("Thread pool initialization failed");
        if (!web_socket_pool.init())
            throw std::runtime_error("websocket pool initialization failed");
        std::atomic<bool> upload_failed{false};
        std::jthread upload_thread([&](std::stop_token stop) {
            std::stop_callback wake_reactor(stop, [&] { upload_reactor.close(); });
            try {
                upload_reactor.run();
            } catch (const std::exception& error) {
                std::cerr << "[upload] Reactor failed: " << error.what() << '\n';
                upload_failed.store(true);
            }
        });
        std::atomic<bool> download_failed{false};
        std::jthread download_thread([&](std::stop_token stop) {
            std::stop_callback wake_reactor(stop, [&] { download_reactor.close(); });
            try {
                download_reactor.run();
            } catch (const std::exception& error) {
                std::cerr << "[download] Reactor failed: " << error.what() << '\n';
                download_failed.store(true);
            }
        });
        try {
            service_thread_pool.init();
            std::cout << "[download] listening on 127.0.0.1:" << download_port << '\n';
            std::cout << "[upload] listening on 127.0.0.1:" << upload_port << '\n';
            std::cout << "[server] ready on port 8081; workers=4; queue_capacity=8; Ctrl+C to stop\n";
            backend::logging::Logger::write(backend::logging::Level::Info, "server", "ready");
            thread_pool.running([&] { return upload_failed.load() || download_failed.load() || stopSignals.requested(); });
        } catch (...) {
            download_thread.request_stop();
            download_thread.join();
            upload_thread.request_stop();
            upload_thread.join();
            disk_pool.close();
            service_thread_pool.close();
            upload_reactor.settleStoppedUploads();
            throw;
        }
        // 停止接入后先收尾文件任务，再停业务线程；最后释放网络层和仍被查询使用的连接池。
        server.stop();
        std::cout << "[server] listener closed; waiting for workers\n";
        thread_pool.close();
        download_thread.request_stop();
        download_thread.join();
        upload_thread.request_stop();
        upload_thread.join();
        disk_pool.close();
        service_thread_pool.close();
        upload_reactor.settleStoppedUploads();
        web_socket_pool.close();
        std::cout << "[server] all workers joined; closing database pool\n";
        databasePool.close();
        if (upload_failed.load() || download_failed.load()) return 1;
        backend::logging::Logger::write(backend::logging::Level::Info, "server", "shutdown_complete");
        std::cout << "[server] database pool closed; shutdown complete\n";

    } catch (const std::exception& error) {
        backend::logging::Logger::write(backend::logging::Level::Error, "server", "process_failed");
        std::cerr
            << "Server error: "
            << error.what()
            << '\n';
        return 1;
    }
}
