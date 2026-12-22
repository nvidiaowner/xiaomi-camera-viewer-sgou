#pragma once

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace xv {

// Non-blocking asynchronous HTTP/HTTPS JSON POST sender for Home Assistant /
// LAN webhooks using native WinHTTP. Safe to call from the UI thread.
class ElderCareWebhook {
public:
    ElderCareWebhook();
    ~ElderCareWebhook();

    ElderCareWebhook(const ElderCareWebhook&) = delete;
    ElderCareWebhook& operator=(const ElderCareWebhook&) = delete;

    void send(std::string url, std::string jsonBody);

private:
    struct Job {
        std::string url;
        std::string body;
    };

    void run(std::stop_token stop);
    static void postOnce(const Job& job);

    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::deque<Job> queue_;
    std::jthread worker_;
};

} // namespace xv
