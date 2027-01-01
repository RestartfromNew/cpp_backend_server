/**
 * @file
 * @brief Execute queued service tasks synchronously in tests.
 * @note 接收任务后立即执行，适合测试业务结果，不会暴露真实队列等待。
 */
#include "service/ServiceThreadPool.h"
ServiceThreadPool::ServiceThreadPool(int count,ChatService& service):chatService(service),threadCount(count){}
void ServiceThreadPool::init(){}
void ServiceThreadPool::close(){stop_=true;}
void ServiceThreadPool::receiveTask(Task task){if(stop_)throw std::runtime_error("closed");task();}
