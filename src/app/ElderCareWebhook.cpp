#include "app/ElderCareWebhook.h"

#include <windows.h>
#include <winhttp.h>

#include "app/Log.h"
#include "util/Encoding.h"

namespace xv {
namespace {

constexpr size_t kMaxQueuedJobs = 16;

struct WinHttpHandle {
    HINTERNET handle = nullptr;
    ~WinHttpHandle() {
        if (handle) WinHttpCloseHandle(handle);
    }
    explicit operator bool() const { return handle != nullptr; }
};

} // namespace

ElderCareWebhook::ElderCareWebhook()
    : worker_([this](std::stop_token stop) { run(stop); }) {}

ElderCareWebhook::~ElderCareWebhook() {
    worker_.request_stop();
    cv_.notify_all();
}

void ElderCareWebhook::send(std::string url, std::string jsonBody) {
    if (url.empty()) return;
    {
        std::lock_guard lock(mutex_);
        if (queue_.size() >= kMaxQueuedJobs) queue_.pop_front();
        queue_.push_back({std::move(url), std::move(jsonBody)});
    }
    cv_.notify_one();
}

void ElderCareWebhook::run(std::stop_token stop) {
    while (!stop.stop_requested()) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, stop, [&] { return !queue_.empty(); });
            if (stop.stop_requested() || queue_.empty()) break;
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        postOnce(job);
    }
}

void ElderCareWebhook::postOnce(const Job& job) {
    const std::wstring wideUrl = encoding::utf8ToWide(job.url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wideUrl.c_str(), static_cast<DWORD>(wideUrl.size()), 0, &parts) ||
        parts.dwHostNameLength == 0 ||
        (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS)) {
        XV_WARN("elder care webhook skipped invalid URL");
        return;
    }

    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path = parts.dwUrlPathLength > 0
        ? std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength)
        : std::wstring(L"/");
    if (parts.dwExtraInfoLength > 0) {
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    }

    WinHttpHandle session{WinHttpOpen(L"XiaomiCameraViewer/ElderCare",
                                      WINHTTP_ACCESS_TYPE_NO_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session) {
        XV_WARN("elder care webhook WinHttpOpen failed ({})", GetLastError());
        return;
    }
    WinHttpSetTimeouts(session.handle, 4000, 4000, 5000, 5000);

    WinHttpHandle connection{WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0)};
    if (!connection) {
        XV_WARN("elder care webhook WinHttpConnect failed ({})", GetLastError());
        return;
    }

    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    WinHttpHandle request{WinHttpOpenRequest(connection.handle, L"POST", path.c_str(), nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             flags)};
    if (!request) {
        XV_WARN("elder care webhook WinHttpOpenRequest failed ({})", GetLastError());
        return;
    }

    constexpr wchar_t kHeaders[] = L"Content-Type: application/json; charset=utf-8\r\n";
    const auto size = static_cast<DWORD>(job.body.size());
    if (!WinHttpSendRequest(request.handle, kHeaders, static_cast<DWORD>(-1),
                            const_cast<char*>(job.body.data()), size, size, 0) ||
        !WinHttpReceiveResponse(request.handle, nullptr)) {
        XV_WARN("elder care webhook POST failed ({})", GetLastError());
        return;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    WinHttpQueryHeaders(request.handle,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                        WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) {
        XV_WARN("elder care webhook returned HTTP {}", status);
    }
}

} // namespace xv
