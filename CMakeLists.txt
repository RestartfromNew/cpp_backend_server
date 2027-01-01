# Build the backend and its test targets.
# 先看依赖查找，再看各可执行目标的源文件列表。隔离测试使用独立的替身头文件路径。
cmake_minimum_required(VERSION 4.2.3)
project(cpp_backend_server)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PostgreSQL REQUIRED)
set(hiredis_DIR "/usr/lib/x86_64-linux-gnu/cmake/Hiredis")
find_package(redis++ CONFIG REQUIRED)
find_package(nlohmann_json REQUIRED)
find_package(Boost REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SODIUM REQUIRED libsodium)
find_package(jwt-cpp CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_path(TURBOJPEG_INCLUDE_DIR NAMES turbojpeg.h REQUIRED)
find_library(TURBOJPEG_LIBRARY NAMES turbojpeg REQUIRED)
find_package(CURL REQUIRED)
add_executable(cpp_backend_server src/main.cpp
        src/repository/LoginTicketRepository.cpp
        src/service/LoginTicketService.cpp
        src/server/TcpServer.cpp
        include/server/TcpServer.h
        src/databases/DatabaseConnection.cpp
        include/databases/DatabaseConnection.h
        src/repository/UserRepository.cpp
        include/repository/UserRepository.h
        src/service/UserService.cpp
        include/service/UserService.h
        src/databases/RedisClient.cpp
        include/databases/RedisClient.h
        include/domain/User.h
        #不要有重复项
        src/databases/DatabaseError.cpp
        include/databases/DatabaseError.h
        src/databases/DatabaseResult.cpp
        include/databases/DatabaseResult.h
        src/common/UniqueFd.cpp
        include/common/UniqueFd.h
        src/server/Connection.cpp
        include/server/Connection.h
        include/http/HttpRequest.h
        include/http/HttpRequest.h
        src/http/HttpParse.cpp
        include/http/HttpParse.h
        src/handler/Router.cpp
        include/handler/Router.h
        src/handler/UserHandler.cpp
        include/handler/UserHandler.h
        include/http/HttpResponse.h
        src/http/HttpResponseGenerator.cpp
        include/http/HttpResponseGenerator.h
        src/http/HttpResponse.cpp
        src/http/HttpSession.cpp
        include/http/HttpSession.h
        src/service/RegisterService.cpp
        include/service/RegisterService.h
        src/service/LoginService.cpp
        include/service/LoginService.h
        src/service/LoginService.cpp
        src/Auth/RefreshTokenService.cpp
        include/Auth/RefreshTokenService.h
        src/Auth/AccessTokenService.cpp
        include/Auth/AccessTokenService.h
        src/repository/RefreshTokenRepository.cpp
        include/repository/RefreshTokenRepository.h
        src/handler/RefreshTokenHandler.cpp
        include/handler/RefreshTokenHandler.h
        src/http/AuthMiddleWare.cpp
        include/http/AuthMiddleWare.h
        src/databases/DatabasePool.cpp
        include/databases/DatabasePool.h
        src/databases/ConnectionLease.cpp
        include/databases/ConnectionLease.h
        src/server/ThreadPool.cpp
        include/server/ThreadPool.h
        src/websocket/WebSocketPool.cpp
        include/websocket/WebSocketPool.h
        src/service/ServiceThreadPool.cpp
        include/service/ServiceThreadPool.h
        src/websocket/WebsocketWorker.cpp
        include/websocket/WebsocketWorker.h
        src/websocket/WebSocketSession.cpp
        include/websocket/WebSocketSession.h
        src/websocket/WebSocketHandler.cpp
        include/websocket/WebSocketHandler.h
        src/service/ChatService.cpp
        include/service/ChatService.h
        src/websocket/WebSocketDispatcher.cpp
        include/websocket/WebSocketDispatcher.h
        include/domain/FriendshipRequestRecord.h
        src/repository/KeyRepository.cpp
        include/repository/KeyRepository.h
        src/repository/EnvelopeRepository.cpp
        include/repository/EnvelopeRepository.h
        include/domain/Device.h
        include/domain/DeviceKeyBundle.h
        src/service/KeyService.cpp
        include/service/KeyService.h
        src/handler/ChatHandler.cpp
        include/handler/ChatHandler.h
        include/domain/Envelope.h
        include/domain/SyncEnvelopeRequest.h
        src/service/SessionIdentityService.cpp
        include/service/SessionIdentityService.h
        src/file/UploadReactor.cpp
        include/file/UploadReactor.h
        src/file/DiskPool.cpp
        include/file/DiskPool.h
        include/domain/UploadSession.h
        src/file/DiskOperation.cpp
        include/file/DiskOperation.h
        src/http/HttpRequestHeadParser.cpp
        src/file/UploadHttpParser.cpp
        include/file/UploadHttpParser.h
        src/service/FileService.cpp
        include/service/FileService.h
        src/repository/FileRepository.cpp
        include/repository/FileRepository.h
        include/domain/DownloadSession.h
        src/file/DownloadReactor.cpp
        include/file/DownloadReactor.h
        src/service/EmailVerificationService.cpp
        include/service/EmailVerificationService.h
        include/domain/EmailVerifcationResult.h
        src/service/CallService.cpp
        include/service/CallService.h
        src/repository/CallRepository.cpp
        include/repository/CallRepository.h
        src/service/ApnsService.cpp
        include/service/ApnsService.h
        src/repository/ApnsRepository.cpp
        include/repository/ApnsRepository.h
        include/domain/Installation.h
        include/domain/ApnsBinding.h
        include/domain/ApnsBindingRequest.h
        include/domain/ApnsBindingResult.h
        include/common/ApnsBindingParser.h
        include/domain/Call.h
)
target_include_directories(
        cpp_backend_server

        PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${SODIUM_INCLUDE_DIRS}
        ${TURBOJPEG_INCLUDE_DIR}
)
target_link_libraries(
        cpp_backend_server
        PRIVATE
        PostgreSQL::PostgreSQL
        redis++::redis++
        nlohmann_json::nlohmann_json
        Boost::headers
        ${SODIUM_LIBRARIES}
        ${TURBOJPEG_LIBRARY}
        jwt-cpp::jwt-cpp
        OpenSSL::Crypto
        CURL::libcurl
)
target_compile_options(
        cpp_backend_server
        PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wshadow
)



find_package(Threads REQUIRED)
target_link_libraries(cpp_backend_server PRIVATE Threads::Threads)

add_executable(thread_pool_test
        tests/thread_pool_test.cpp
        src/server/ThreadPool.cpp
        src/server/TcpServer.cpp
        src/server/Connection.cpp
        src/common/UniqueFd.cpp
        src/http/HttpSession.cpp
        src/http/HttpParse.cpp
        src/http/HttpResponse.cpp
        src/http/HttpResponseGenerator.cpp
        src/http/AuthMiddleWare.cpp
        src/handler/Router.cpp
        src/Auth/AccessTokenService.cpp
        src/databases/DatabaseError.cpp
)
target_include_directories(thread_pool_test PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(thread_pool_test PRIVATE Threads::Threads Boost::headers
        nlohmann_json::nlohmann_json jwt-cpp::jwt-cpp)

add_executable(websocket_connection_test
        tests/websocket_connection_test.cpp
        src/server/ThreadPool.cpp
        src/server/TcpServer.cpp
        src/server/Connection.cpp
        src/common/UniqueFd.cpp
        src/http/HttpSession.cpp
        src/http/HttpParse.cpp
        src/http/HttpResponse.cpp
        src/http/HttpResponseGenerator.cpp
        src/http/AuthMiddleWare.cpp
        src/handler/Router.cpp
        src/Auth/AccessTokenService.cpp
        src/databases/DatabaseError.cpp
        src/websocket/WebSocketPool.cpp
        src/websocket/WebsocketWorker.cpp
        src/websocket/WebSocketSession.cpp
        src/websocket/WebSocketHandler.cpp
)

target_include_directories(websocket_connection_test
        PRIVATE
        ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(websocket_connection_test
        PRIVATE
        Threads::Threads
        Boost::headers
        nlohmann_json::nlohmann_json
        jwt-cpp::jwt-cpp
        OpenSSL::Crypto
)

target_compile_options(websocket_connection_test
        PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wshadow
)

add_executable(database_pool_test
        tests/data_connection_pool_main.cpp
        src/databases/DatabasePool.cpp
        src/databases/DatabaseConnection.cpp
        src/databases/DatabaseResult.cpp
        src/databases/DatabaseError.cpp
        src/databases/ConnectionLease.cpp
)

target_include_directories(database_pool_test
        PRIVATE
        ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(database_pool_test
        PRIVATE
        PostgreSQL::PostgreSQL
        Threads::Threads
)

enable_testing()
add_test(NAME thread_pool_lifecycle COMMAND thread_pool_test)
set_tests_properties(thread_pool_lifecycle PROPERTIES TIMEOUT 20)

add_test(NAME websocket_connection_lifecycle COMMAND websocket_connection_test)
set_tests_properties(websocket_connection_lifecycle PROPERTIES TIMEOUT 75)

add_test(
        NAME database_pool_smoke
        COMMAND database_pool_test
)

set_tests_properties(database_pool_smoke PROPERTIES
        TIMEOUT 20
)


# Test doubles redefine Boost / service types. Keep them out of the normal IDE model.
# Enable explicitly with -DBUILD_LOGIN_TICKET_ISOLATED_TEST=ON.
option(BUILD_LOGIN_TICKET_ISOLATED_TEST "Build login-ticket tests with fake dependencies" OFF)
if(BUILD_LOGIN_TICKET_ISOLATED_TEST)
    add_executable(login_ticket_isolated_test
        tests/login_ticket_isolated/test.cpp
        src/repository/LoginTicketRepository.cpp
        src/service/LoginTicketService.cpp
        src/service/LoginService.cpp)
    target_include_directories(login_ticket_isolated_test PRIVATE
        tests/login_ticket_isolated/fakes
        tests/message_storage_isolated/fakes
        include)
    target_link_libraries(login_ticket_isolated_test PRIVATE Threads::Threads)
    add_test(NAME login_ticket_isolated COMMAND login_ticket_isolated_test)
    set_tests_properties(login_ticket_isolated PROPERTIES TIMEOUT 20)
endif()

add_executable(upload_http_headers_test tests/upload_http_headers_test.cpp src/file/UploadHttpParser.cpp src/http/HttpRequestHeadParser.cpp)
target_include_directories(upload_http_headers_test PRIVATE ${PROJECT_SOURCE_DIR}/include)
add_test(NAME upload_http_headers COMMAND upload_http_headers_test)
set_tests_properties(upload_http_headers PROPERTIES TIMEOUT 10)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(upload_reactor_disk_smoke_test
        tests/upload_reactor_disk_smoke_test.cpp
        src/common/UniqueFd.cpp
        src/file/DiskOperation.cpp
        src/file/DiskPool.cpp
        src/http/HttpRequestHeadParser.cpp
        src/file/UploadHttpParser.cpp
        src/file/UploadReactor.cpp
        src/http/AuthMiddleWare.cpp
        src/Auth/AccessTokenService.cpp
        src/service/FileService.cpp
        src/repository/FileRepository.cpp
        src/databases/DatabasePool.cpp
        src/databases/DatabaseConnection.cpp
        src/databases/DatabaseResult.cpp
        src/databases/DatabaseError.cpp
        src/databases/ConnectionLease.cpp)
    target_include_directories(upload_reactor_disk_smoke_test PRIVATE ${PROJECT_SOURCE_DIR}/include ${SODIUM_INCLUDE_DIRS})
    target_compile_definitions(upload_reactor_disk_smoke_test PRIVATE UPLOAD_TEST_PROJECT_ROOT="${PROJECT_SOURCE_DIR}")
    target_link_libraries(upload_reactor_disk_smoke_test PRIVATE Threads::Threads Boost::headers
        PostgreSQL::PostgreSQL jwt-cpp::jwt-cpp nlohmann_json::nlohmann_json ${SODIUM_LIBRARIES})
    add_test(NAME upload_reactor_disk_smoke COMMAND upload_reactor_disk_smoke_test)
    set_tests_properties(upload_reactor_disk_smoke PROPERTIES TIMEOUT 20)
endif()

# Manual integration test: execution sends a real verification email.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(email_verification_smoke_test
        tests/email_verification_smoke_test.cpp
        src/service/EmailVerificationService.cpp
        src/repository/UserRepository.cpp
        src/databases/DatabasePool.cpp
        src/databases/DatabaseConnection.cpp
        src/databases/DatabaseResult.cpp
        src/databases/DatabaseError.cpp
        src/databases/ConnectionLease.cpp
        src/common/UniqueFd.cpp)
    target_include_directories(email_verification_smoke_test PRIVATE
        ${PROJECT_SOURCE_DIR}/include ${SODIUM_INCLUDE_DIRS})
    target_link_libraries(email_verification_smoke_test PRIVATE
        PostgreSQL::PostgreSQL Threads::Threads Boost::headers
        nlohmann_json::nlohmann_json ${SODIUM_LIBRARIES} CURL::libcurl)
    target_compile_options(email_verification_smoke_test PRIVATE -Wall -Wextra -Wpedantic)
endif()
