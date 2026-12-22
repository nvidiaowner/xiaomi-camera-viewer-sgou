#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "app/LanDebugServer.h"
#include "app/I18n.h"
#include "app/Version.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <nlohmann/json.hpp>

namespace xv {
namespace {

using Microsoft::WRL::ComPtr;
using Json = nlohmann::json;
using namespace std::chrono_literals;
using Cameras = std::vector<LanCamera>;
constexpr size_t kMaxClients = 12;
constexpr int kFrameMs = 280;

const char* alertName(CareAlert alert) {
    switch (alert) {
    case CareAlert::SitUp: return "SitUp";
    case CareAlert::ToiletOrOffBed: return "ToiletOrOffBed";
    default: return "None";
    }
}

const char* poseName(CarePose pose) {
    switch (pose) {
    case CarePose::LyingInBed: return "LyingInBed";
    case CarePose::SitUp: return "SitUp";
    case CarePose::ToiletOrOffBed: return "ToiletOrOffBed";
    default: return "Unknown";
    }
}

Json telemetry(const LanCamera& cam) {
    const auto& c = cam.config;
    Json config{
        {"enabled", c.enabled}, {"bedZone", c.bedZone}, {"sitUpZone", c.sitUpZone},
        {"toiletFloorZone", c.toiletFloorZone}, {"threshold", c.threshold},
        {"sitSeconds", c.sitSeconds}, {"floorSeconds", c.floorSeconds},
        {"autoClearOnReturn", c.autoClearOnReturn}, {"returnClearSeconds", c.returnClearSeconds},
        {"autoStopSeconds", c.autoStopSeconds},
        {"autoAlign", c.autoAlign}, {"useOnnx", c.useOnnx}, {"showPose", c.showPose},
        {"suppressCaregiver", c.suppressCaregiver}, {"scheduled", c.scheduled},
        {"startMinute", c.startMinute}, {"endMinute", c.endMinute},
        {"sound", c.sound}, {"foreground", c.foreground}, {"customWav", !c.wav.empty()},
        {"webhookEnabled", c.webhookEnabled && !c.webhookUrl.empty()},
        {"webhookSchedules", c.webhookSchedules}, {"webhookWakeTv", c.webhookWakeTv},
        {"webhookVolume", c.webhookVolume}
    };
    Json people = Json::array();
    for (const auto& person : cam.people) {
        Json joints = Json::array();
        for (auto j : person.joints)
            joints.push_back({{"x",j.x}, {"y",j.y}, {"confidence",j.confidence}});
        people.push_back({{"bbox", {person.left, person.top, person.right, person.bottom}},
                          {"confidence", person.confidence}, {"pose", poseName(person.pose)},
                          {"joints", std::move(joints)}});
    }
    Json history = Json::array();
    for (const auto& [time, alert] : cam.history)
        history.push_back({{"time", time}, {"event", alert == CareAlert::None ?
                                           "ReturnedToBed" : alertName(alert)}});
    return {
        {"enabled", c.enabled}, {"activeAlert", alertName(cam.activeAlert)},
        {"caregiverPresent", cam.caregiverPresent}, {"adapting", cam.adapting},
        {"ptzOffset", {{"x",cam.ptzOffset[0]}, {"y",cam.ptzOffset[1]}}},
        {"occupancy", cam.occupancy}, {"baselineSaved", cam.baselineSaved},
        {"baselineError", cam.baselineError}, {"snoozeRemainingMs", cam.snoozeRemainingMs},
        {"sampleAgeMs", cam.sampleAgeMs}, {"poseAgeMs", cam.poseAgeMs},
        {"onnxFailed", cam.onnxFailed}, {"personCount", cam.evidence.personCount},
        {"pose", poseName(cam.evidence.pose)}, {"people", std::move(people)},
        {"history", std::move(history)}, {"config", std::move(config)}
    };
}

std::string statusJson(const Cameras& cameras) {
    Json list = Json::array();
    for (const auto& cam : cameras) {
        list.push_back({{"index", list.size()}, {"name", cam.name}, {"hasFrame", bool(cam.frame)},
            {"stream", {{"state",cam.streamState}, {"width",cam.width}, {"height",cam.height},
                        {"codec",cam.codec}, {"framesDecoded",cam.framesDecoded},
                        {"dropped",cam.dropped}, {"bytesReceived",cam.bytesReceived}}},
            {"elderCare", telemetry(cam)}});
    }
    Json doc{{"version", XV_VERSION}, {"cameras", std::move(list)}};
    return doc.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string dashboard() {
    using i18n::tr;
    Json labels{
        {"title",tr("LAN diagnostics")}, {"empty",tr("Waiting for live video")},
        {"snapshot",tr("Snapshot")}, {"stream",tr("Live preview")}, {"status",tr("Status JSON")},
        {"care",tr("Elder care")}, {"off",tr("Disabled")},
        {"learning",tr("Learning the scene...")}, {"count",tr("People")},
        {"zones",{tr("Bed"),tr("Sit-up zone"),tr("Floor / commode")}},
        {"threshold",tr("Changed area / threshold")},
        {"caregiver",tr("Caregiver present")}, {"unavailable",tr("ONNX unavailable")},
        {"None",tr("Monitoring")}, {"SitUp",tr("Sitting up alone")},
        {"ToiletOrOffBed",tr("Off bed / heading to the toilet")},
        {"LyingInBed",tr("Lying in bed")}, {"Unknown",tr("Unknown")},
        {"Idle",tr("Idle")}, {"Live",tr("Live")}, {"Connecting",tr("Connecting")},
        {"Reconnecting",tr("Reconnecting")}, {"Failed",tr("Failed")}
    };
    auto strings = labels.dump();
    for (size_t i = 0; (i = strings.find('<',i)) != std::string::npos; ++i)
        strings.replace(i, 1, "\\u003c");
    return R"html(<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
body{margin:0 auto;padding:24px;max-width:1040px;background:#10151b;color:#e9edf2;font:16px/1.5 system-ui}
header,nav{display:flex;align-items:center;gap:20px;flex-wrap:wrap}nav[hidden]{display:none}
h1{font-size:22px;margin:0 auto 0 0}a{color:#7ddaca}
select{background:#263343;color:inherit;font:inherit;padding:6px;border-radius:6px}
main{margin:22px 0;display:grid;grid-template-columns:minmax(0,2fr) minmax(230px,1fr);gap:22px}
img{display:block;width:100%;aspect-ratio:16/9;background:black}
#state{font-size:20px;font-weight:600}.alarm{color:#ff937e}p{white-space:pre-line}
@media(max-width:700px){main{display:block}}
</style></head><body>
<header><h1></h1><select></select><a href="/api/status"></a></header>
<main><img><section><div id="state"></div><p></p></section></main>
<nav><a id="snapshot"></a><a id="stream"></a></nav>
<script>
const t=)html" + strings + R"html(;
const el=s=>document.querySelector(s), menu=el('select'), preview=el('img');
document.title=el('h1').textContent=t.title;
el('header a').textContent=t.status;
el('#snapshot').textContent=t.snapshot; el('#stream').textContent=t.stream;
preview.alt=t.empty; preview.onerror=()=>preview.removeAttribute('src');
let cameras=[];
function show(){
 const c=cameras[menu.selectedIndex], state=el('#state');
 el('nav').hidden=!c;
 if(!c){preview.removeAttribute('src'); state.textContent=t.empty; el('p').textContent='';return}
 const a=c.elderCare, s=c.stream;
 for(const key of ['snapshot','stream']) el('#'+key).href='/api/'+key+'?camera='+c.index;
 if(!c.hasFrame) preview.removeAttribute('src');
 else if(preview.src!==el('#stream').href) preview.src=el('#stream').href;
 state.className=a.activeAlert==='None'?'':'alarm';
 state.textContent=t.care+' · '+(!a.enabled?t.off:a.activeAlert!=='None'?t[a.activeAlert]:!c.hasFrame?t.empty:a.adapting?t.learning:t.None);
 const lines=[t[s.state]+' · '+s.width+' × '+s.height+' '+s.codec];
 if(a.enabled){
  if(a.onnxFailed) lines.push(t.unavailable);
  if(a.personCount>=0) lines.push(t.count+': '+a.personCount+' · '+t[a.pose]);
  if(a.caregiverPresent) lines.push(t.caregiver);
  lines.push('',t.threshold);
  a.occupancy.forEach((v,i)=>lines.push(t.zones[i]+': '+v.toFixed(1)+'% / '+a.config.threshold[i]+'%'));
 }
 el('p').textContent=lines.join('\n');
}
menu.onchange=show;
async function poll(){
 try{
  const data=await (await fetch('/api/status',{cache:'no-store'})).json();
  el('h1').textContent=t.title+' · '+data.version;
  cameras=data.cameras;
  const index=menu.selectedIndex;
  if(menu.length!==cameras.length||cameras.some((c,i)=>menu.options[i].text!==c.name)){
   menu.replaceChildren(...cameras.map(c=>new Option(c.name,c.index)));
   if(index>=0&&index<cameras.length)menu.selectedIndex=index;
  }
 }catch{cameras=[]}
 show();setTimeout(poll,1000);
}
poll();
</script></body></html>)html";
}

std::string jpeg(IWICImagingFactory* factory, const LanFrame& frame) {
    if (!factory || frame.width <= 0 || frame.height <= 0 ||
        frame.bgra.size() != size_t(frame.width)*frame.height*4) return {};
    ComPtr<IWICBitmap> bitmap;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICBitmapSource> bgr;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> output;
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    // WIC's source API takes a mutable pointer, but the scaler only reads it.
    if (FAILED(factory->CreateBitmapFromMemory(frame.width, frame.height,
            GUID_WICPixelFormat32bppBGRA, frame.width*4, static_cast<UINT>(frame.bgra.size()),
            const_cast<BYTE*>(frame.bgra.data()), &bitmap)) ||
        FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(bitmap.Get(),640,360,WICBitmapInterpolationModeLinear)) ||
        FAILED(WICConvertBitmapSource(format,scaler.Get(),&bgr)) ||
        FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&stream)) ||
        FAILED(CoCreateInstance(CLSID_WICJpegEncoder,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&encoder))) ||
        FAILED(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&output,nullptr)) || FAILED(output->Initialize(nullptr)) ||
        FAILED(output->SetSize(640,360)) || FAILED(output->SetPixelFormat(&format)) ||
        FAILED(output->WriteSource(bgr.Get(),nullptr)) || FAILED(output->Commit()) ||
        FAILED(encoder->Commit())) return {};
    STATSTG stat{};
    HGLOBAL data = nullptr;
    if (FAILED(stream->Stat(&stat,STATFLAG_NONAME)) ||
        FAILED(GetHGlobalFromStream(stream.Get(),&data))) return {};
    auto* bytes = static_cast<const char*>(GlobalLock(data));
    if (!bytes) return {};
    std::string result(bytes,stat.cbSize.LowPart);
    GlobalUnlock(data);
    return result;
}

bool localAddress(ULONG networkOrder) {
    const ULONG ip = ntohl(networkOrder);
    return ip >> 24 == 127 || ip >> 24 == 10 || ip >> 20 == 0xac1 ||
           ip >> 16 == 0xc0a8 || ip >> 16 == 0xa9fe;
}

std::vector<std::string> addresses(SOCKET listener, int port) {
    INTERFACE_INFO interfaces[64]{};
    DWORD bytes = 0;
    std::vector<std::string> urls;
    if (WSAIoctl(listener, SIO_GET_INTERFACE_LIST, nullptr, 0, interfaces, sizeof(interfaces),
                 &bytes, nullptr, nullptr) == 0) {
        for (size_t i = 0; i < bytes/sizeof(INTERFACE_INFO); ++i) {
            const auto& item = interfaces[i];
            if (!(item.iiFlags & IFF_UP) || item.iiFlags & IFF_LOOPBACK) continue;
            const auto ip = item.iiAddress.AddressIn.sin_addr;
            char text[INET_ADDRSTRLEN]{};
            if (localAddress(ip.s_addr) && InetNtopA(AF_INET, &ip, text, sizeof(text)))
                urls.push_back(std::format("http://{}:{}/", text, port));
        }
    }
    return urls;
}

struct Client {
    SOCKET socket;
    std::string request, output;
    size_t sent = 0;
    size_t camera = 0;
    bool streaming = false;
    bool headOnly = false;
    ULONGLONG nextFrame = 0;
    ULONGLONG deadline = GetTickCount64() + 4000;
};

struct CachedJpeg {
    std::weak_ptr<const LanFrame> source;
    std::string bytes;
};

constexpr std::string_view kDlnaJpegHeaders =
    "Accept-Ranges: bytes\r\n"
    "Access-Control-Allow-Origin: *\r\n"
    "transferMode.dlna.org: Interactive\r\n"
    "contentFeatures.dlna.org: DLNA.ORG_PN=JPEG_MED;DLNA.ORG_OP=01;DLNA.ORG_CI=0;DLNA.ORG_FLAGS=00f00000000000000000000000000000\r\n";

constexpr std::string_view kDlnaMp3Headers =
    "Accept-Ranges: bytes\r\n"
    "Access-Control-Allow-Origin: *\r\n"
    "transferMode.dlna.org: Streaming\r\n"
    "contentFeatures.dlna.org: DLNA.ORG_PN=MP3;DLNA.ORG_OP=01;DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000\r\n";

std::string loadSiblingAsset(std::wstring_view filename) {
    std::wstring exe(32768, L'\0');
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
    const auto path = std::filesystem::path(exe).parent_path() / filename;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto size = in.tellg();
    if (size <= 0 || size > 8 * 1024 * 1024) return {};
    in.seekg(0, std::ios::beg);
    std::string bytes(static_cast<size_t>(size), '\0');
    if (!in.read(bytes.data(), size)) return {};
    return bytes;
}

std::string response(std::string_view code, std::string_view type, std::string_view body,
                     bool headOnly = false, std::string_view extraHeaders = {},
                     bool crossOriginResource = false) {
    std::string out = std::format("HTTP/1.1 {}\r\nContent-Type: {}\r\nContent-Length: {}\r\n"
                                  "Cache-Control: no-store\r\nCross-Origin-Resource-Policy: {}\r\n"
                                  "Connection: close\r\n{}{}\r\n",
                                  code, type, body.size(),
                                  crossOriginResource ? "cross-origin" : "same-origin",
                                  code.starts_with("405") ? "Allow: GET, HEAD\r\n" : "",
                                  extraHeaders);
    if (!headOnly) out.append(body);
    return out;
}

bool parseCameraQuery(std::string_view query, size_t& camera) {
    if (query.empty()) return true;
    if (query.front() == '?') query.remove_prefix(1);
    while (!query.empty()) {
        const auto amp = query.find('&');
        const auto part = amp == std::string_view::npos ? query : query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
        if (part.empty()) continue;
        if (part.starts_with("camera=")) {
            const auto val = part.substr(7);
            const auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), camera);
            if (ec != std::errc{} || ptr != val.data() + val.size()) return false;
        }
        // Ignore cache-busting parameters like t=... used by DLNA / Cast clients.
    }
    return true;
}

void route(Client& client, const Cameras& cameras) {
    constexpr auto text = "text/plain";
    const std::string_view line(client.request.data(), client.request.find("\r\n"));
    size_t targetStart = 0;
    if (line.starts_with("GET ")) {
        targetStart = 4;
        client.headOnly = false;
    } else if (line.starts_with("HEAD ")) {
        targetStart = 5;
        client.headOnly = true;
    } else {
        client.output = response("405 Method Not Allowed", text, {});
        return;
    }
    const auto end = line.find(' ', targetStart);
    if (end == line.npos) {
        client.output = response("400 Bad Request", text, {}, client.headOnly);
        return;
    }
    const auto target = line.substr(targetStart, end - targetStart);
    const auto path = target.substr(0, target.find('?'));
    if (path == "/") {
        client.output = response("200 OK", "text/html; charset=utf-8", dashboard(), client.headOnly);
    } else if (path == "/api/status") {
        client.output = response("200 OK", "application/json", statusJson(cameras), client.headOnly);
    } else if (path == "/api/alert-sit.mp3" || path == "/api/alert-floor.mp3") {
        const auto bytes = loadSiblingAsset(path == "/api/alert-sit.mp3" ? L"alert-sit.mp3" : L"alert-floor.mp3");
        if (bytes.empty()) {
            client.output = response("404 Not Found", text, {}, client.headOnly);
        } else {
            client.output = response("200 OK", "audio/mpeg", bytes, client.headOnly, kDlnaMp3Headers, true);
        }
    } else if (path == "/api/snapshot" || path == "/api/snapshot.jpg" || path == "/api/stream") {
        const auto query = target.substr(path.size());
        if (!parseCameraQuery(query, client.camera)) {
            client.output = response("400 Bad Request", text, {}, client.headOnly);
            return;
        }
        if (client.camera >= cameras.size()) {
            client.output = response(cameras.empty() ? "503 Service Unavailable" : "404 Not Found",
                                     text, {}, client.headOnly);
        } else if (!cameras[client.camera].frame) {
            client.output = response("503 Service Unavailable", text, {}, client.headOnly);
        } else if (path == "/api/stream") {
            if (client.headOnly) {
                client.output = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n"
                                "Cache-Control: no-store\r\nCross-Origin-Resource-Policy: same-origin\r\n"
                                "Connection: close\r\n\r\n";
            } else {
                client.streaming = true;
                client.output = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=frame\r\n"
                                "Cache-Control: no-store\r\nCross-Origin-Resource-Policy: same-origin\r\n"
                                "Connection: close\r\n\r\n";
            }
        }
    } else {
        client.output = response("404 Not Found", text, {}, client.headOnly);
    }
}

// Sockets are non-blocking. A slow reader can retain at most one part, and
// skips intermediate frames instead of adding latency for the other viewers.
bool service(Client& client, const Cameras& cameras, std::vector<CachedJpeg>& cache,
             IWICImagingFactory* factory, ULONGLONG now) {
    if (now >= client.deadline) return false;
    if (client.output.empty() && !client.streaming) {
        char buffer[4096];
        const int n = recv(client.socket,buffer,sizeof(buffer),0);
        if (n == SOCKET_ERROR) return WSAGetLastError() == WSAEWOULDBLOCK;
        if (!n) return false;
        client.request.append(buffer,n);
        if (client.request.size() > 8192) return false;
        if (client.request.find("\r\n\r\n") == std::string::npos) return true;
        route(client,cameras);
    }
    if (client.output.empty()) {
        if (now < client.nextFrame) return true;
        if (client.camera >= cameras.size() || !cameras[client.camera].frame) return false;
        const auto& frame = cameras[client.camera].frame;
        auto& saved = cache[client.camera];
        if (saved.source.lock() != frame) {
            saved.bytes = jpeg(factory,*frame);
            saved.source = frame;
        }
        if (saved.bytes.empty()) {
            if (client.streaming) return false;
            client.output = response("503 Service Unavailable","text/plain",{});
        } else if (client.streaming) {
            client.output = std::format("--frame\r\nContent-Type: image/jpeg\r\nContent-Length: {}\r\n\r\n",
                                        saved.bytes.size()) + saved.bytes + "\r\n";
            client.nextFrame = now + kFrameMs;
        } else {
            client.output = response("200 OK", "image/jpeg", saved.bytes, client.headOnly, kDlnaJpegHeaders, true);
        }
    }
    const int sent = send(client.socket,client.output.data()+client.sent,
                          static_cast<int>(client.output.size()-client.sent),0);
    if (sent == SOCKET_ERROR) return WSAGetLastError() == WSAEWOULDBLOCK;
    client.sent += sent;
    if (client.sent != client.output.size()) return true;
    if (!client.streaming) return false;
    client.deadline = now + 4000;
    client.output.clear();
    client.sent = 0;
    return true;
}

} // namespace

LanDebugServer::~LanDebugServer() = default;

void LanDebugServer::configure(int port) {
    if (requested_.exchange(port) == port) return;
    cameras_.store(nullptr);
    if (port && !worker_.joinable())
        worker_ = std::jthread([this](std::stop_token stop) { run(stop); });
}

LanDebugServer::Status LanDebugServer::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

void LanDebugServer::publish(Cameras cameras) {
    cameras_.store(std::make_shared<const Cameras>(std::move(cameras)));
}

void LanDebugServer::run(std::stop_token stop) {
    WSADATA data{};
    const int startup = WSAStartup(MAKEWORD(2,2),&data);
    if (startup != 0) {
        std::lock_guard lock(mutex_);
        status_.error = startup;
        return;
    }
    const HRESULT com = CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> factory;
    if (SUCCEEDED(com))
        CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));

    SOCKET listener = INVALID_SOCKET;
    std::vector<Client> clients;
    std::vector<CachedJpeg> cache;
    auto closeAll = [&] {
        for (auto& client : clients) closesocket(client.socket);
        clients.clear();
        cache.clear();
        if (listener != INVALID_SOCKET) closesocket(listener);
        listener = INVALID_SOCKET;
    };

    int bound = 0;
    const Cameras empty;
    while (!stop.stop_requested()) {
        const int port = requested_.load();
        if (port != bound) {
            closeAll();
            bound = port;
            Status state;
            if (port) {
                listener = socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
                sockaddr_in address{};
                address.sin_family = AF_INET;
                address.sin_port = htons(static_cast<u_short>(port));
                address.sin_addr.s_addr = htonl(INADDR_ANY);
                u_long nonblocking = 1;
                BOOL exclusive = TRUE;
                if (listener == INVALID_SOCKET ||
                    setsockopt(listener,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,
                               reinterpret_cast<const char*>(&exclusive),sizeof(exclusive)) != 0 ||
                    bind(listener,reinterpret_cast<sockaddr*>(&address),sizeof(address)) != 0 ||
                    listen(listener,static_cast<int>(kMaxClients)) != 0 ||
                    ioctlsocket(listener,FIONBIO,&nonblocking) != 0) {
                    state.error = WSAGetLastError();
                    closeAll();
                } else {
                    state.port = port;
                    state.urls = addresses(listener,port);
                }
            }
            std::lock_guard lock(mutex_);
            status_ = std::move(state);
        }
        if (listener == INVALID_SOCKET) {
            std::this_thread::sleep_for(40ms);
            continue;
        }
        sockaddr_in address{};
        int size = sizeof(address);
        SOCKET peer = accept(listener,reinterpret_cast<sockaddr*>(&address),&size);
        if (peer != INVALID_SOCKET) {
            if (clients.size() == kMaxClients || !localAddress(address.sin_addr.s_addr))
                closesocket(peer);
            else
                clients.push_back(Client{peer});
        }
        const auto snapshot = cameras_.load();
        const auto& cameras = snapshot ? *snapshot : empty;
        cache.resize(cameras.size());
        const auto now = GetTickCount64();
        std::erase_if(clients,[&](Client& client) {
            if (service(client,cameras,cache,factory.Get(),now)) return false;
            closesocket(client.socket);
            return true;
        });
        std::this_thread::sleep_for(15ms);
    }
    closeAll();
    factory.Reset();
    if (SUCCEEDED(com)) CoUninitialize();
    WSACleanup();
}

} // namespace xv
