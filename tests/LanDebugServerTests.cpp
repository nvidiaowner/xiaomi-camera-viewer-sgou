#include <winsock2.h>
#include <windows.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>

#include "app/LanDebugServer.h"
#include "app/Version.h"
#include "config/Config.h"

namespace {
using namespace xv;
using namespace std::chrono_literals;

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

sockaddr_in loopback(int port) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return address;
}

int freePort() {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    auto address = loopback(0);
    int length = sizeof(address);
    check(bind(s, reinterpret_cast<sockaddr*>(&address), length) == 0, "reserve port");
    check(getsockname(s, reinterpret_cast<sockaddr*>(&address), &length) == 0, "read port");
    closesocket(s);
    return ntohs(address.sin_port);
}

void waitFor(LanDebugServer& server, int port) {
    for (int i = 0; i < 200; ++i) {
        if (server.status().port == port) return;
        std::this_thread::sleep_for(10ms);
    }
    check(false, "listener transition");
}

SOCKET request(int port, std::string_view verb, std::string_view path) {
    auto address = loopback(port);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    check(connect(s, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "connect");
    DWORD timeout = 3000;
    setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout));
    const auto line = std::string(verb) + " " + std::string(path) +
                      " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    const int length = static_cast<int>(line.size());
    check(send(s,line.data(),length,0) == length, "send request");
    return s;
}

std::string fetch(int port, std::string_view path, std::string_view verb = "GET") {
    SOCKET s = request(port,verb,path);
    std::string response;
    char buf[8192];
    for (;;) {
        const int n = recv(s,buf,sizeof(buf),0);
        check(n >= 0, "receive response");
        if (!n) break;
        response.append(buf,n);
    }
    closesocket(s);
    return response;
}

std::string body(const std::string& reply) {
    auto pos = reply.find("\r\n\r\n");
    check(pos != std::string::npos, "HTTP headers");
    return reply.substr(pos+4);
}

void configTest() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("lan-debug-" + std::to_string(GetCurrentProcessId()) + ".json");
    std::ofstream(path) << R"({"version":5})";
    auto config = AppConfig::load(path);
    check(!config.lanDebugEnabled && config.lanDebugPort == 18923, "opt-in defaults");
    config.lanDebugEnabled = true;
    config.lanDebugPort = 21987;
    check(config.save(path), "save port");
    auto saved = AppConfig::load(path);
    check(saved.lanDebugEnabled && saved.lanDebugPort == 21987, "read port");
    std::ofstream(path) << R"({"version":5,"lan_debug_port":80})";
    check(AppConfig::load(path).lanDebugPort == 1024, "minimum port");
    std::ofstream(path) << R"({"version":5,"lan_debug_port":99999})";
    check(AppConfig::load(path).lanDebugPort == 65535, "maximum port");
    std::filesystem::remove(path);
}

void endpoints() {
    const int port = freePort();
    LanDebugServer server;
    server.configure(port);
    waitFor(server,port);
    std::cout << "Private IPv4 URLs: " << server.status().urls.size() << '\n';
    {
        LanDebugServer conflict;
        conflict.configure(port);
        for (int i = 0; i < 200 && !conflict.status().error; ++i)
            std::this_thread::sleep_for(10ms);
        check(conflict.status().error && !conflict.status().port, "bind conflict");
    }
    LanCamera cam;
    cam.name = "Bedroom";
    cam.streamState = "Live";
    cam.config.enabled = true;
    cam.config.wav = "private-file-name.wav";
    cam.config.webhookUrl = "http://192.168.1.82/api/webhook/secret-token-id";
    cam.config.webhookSchedules = "08:00-12:00,14:00-22:00";
    cam.activeAlert = CareAlert::SitUp;
    cam.evidence = {1,CarePose::SitUp};
    cam.people.push_back({.4f,.5f,.55f,.8f,.9f,{},CarePose::SitUp});
    cam.history.emplace_back("01:02:03",CareAlert::SitUp);
    cam.occupancy = {15,38,3};
    server.publish({cam});
    check(fetch(port,"/api/snapshot").starts_with("HTTP/1.1 503"), "no frame");
    auto frame = std::make_shared<LanFrame>();
    frame->width = 960;
    frame->height = 540;
    frame->bgra.resize(960*540*4,255);
    LanCamera noFrame = cam;
    cam.frame = frame;
    server.publish({cam,noFrame});

    const auto page = fetch(port,"/");
    check(page.find("text/html; charset=utf-8") != page.npos &&
          page.find("/api/status") != page.npos, "dashboard");
    const auto reply = fetch(port,"/api/status");
    check(reply.starts_with("HTTP/1.1 200") && reply.find("application/json") != reply.npos,
          "status response");
    check(reply.find("private-file-name") == reply.npos &&
          reply.find("secret-token-id") == reply.npos &&
          reply.find("token") == reply.npos &&
          reply.find("account") == reply.npos, "no credentials or local paths");
    const auto doc = nlohmann::json::parse(body(reply));
    const auto& first = doc.at("cameras").at(0);
    const auto& care = first.at("elderCare");
    check(doc.at("version") == XV_VERSION && first.at("stream").at("state") == "Live" &&
          care.at("enabled") && care.at("activeAlert") == "SitUp" &&
          care.at("personCount") == 1 && care.at("pose") == "SitUp" &&
          care.at("people").at(0).at("joints").size() == 17 &&
          care.at("history").size() == 1 && care.at("config").contains("sitUpZone") &&
          care.at("occupancy").at(1) == 38 && care.contains("ptzOffset") &&
          care.contains("adapting") && care.contains("caregiverPresent") &&
          care.contains("onnxFailed"), "telemetry");
    const auto image = fetch(port,"/api/snapshot");
    const auto jpeg = body(image);
    check(image.find("Content-Type: image/jpeg") != image.npos &&
          jpeg.starts_with("\xff\xd8\xff") && jpeg.ends_with("\xff\xd9"), "JPEG");
    const auto headImg = fetch(port,"/api/snapshot.jpg?camera=0&t=12345","HEAD");
    check(headImg.starts_with("HTTP/1.1 200") &&
          headImg.find("Content-Type: image/jpeg") != headImg.npos &&
          headImg.find("Cross-Origin-Resource-Policy: cross-origin") != headImg.npos &&
          headImg.find("transferMode.dlna.org: Interactive") != headImg.npos &&
          body(headImg).empty(), "DLNA HEAD snapshot.jpg");
    const auto getJpg = fetch(port,"/api/snapshot.jpg?camera=0&t=12345","GET");
    check(getJpg.starts_with("HTTP/1.1 200") && body(getJpg) == jpeg, "DLNA GET snapshot.jpg");
    const auto sof = jpeg.find("\xff\xc0");
    check(sof != jpeg.npos && jpeg.substr(sof+5,4) == "\x01\x68\x02\x80", "640x360 JPEG");
    check(fetch(port,"/api/snapshot?camera=1").starts_with("HTTP/1.1 503"), "camera selection");
    check(fetch(port,"/api/snapshot?camera=-1").starts_with("HTTP/1.1 400"), "invalid index");
    check(fetch(port,"/api/stream?camera=2").starts_with("HTTP/1.1 404"), "missing camera");
    const auto postReply = fetch(port,"/api/status","POST");
    check(postReply.starts_with("HTTP/1.1 405") &&
          postReply.find("Allow: GET, HEAD") != postReply.npos, "read only");

    SOCKET stream = request(port,"GET","/api/stream?camera=0");
    std::string parts;
    char buf[8192];
    auto readPart = [&] {
        while (parts.find("\xff\xd9") == parts.npos) {
            const int n = recv(stream,buf,sizeof(buf),0);
            check(n > 0 && parts.size() < 2000000, "stream frame");
            parts.append(buf,n);
        }
    };
    readPart();
    check(parts.find("multipart/x-mixed-replace; boundary=frame") != parts.npos &&
          parts.find("--frame\r\nContent-Type: image/jpeg") != parts.npos &&
          parts.find(jpeg) != parts.npos, "MJPEG");
    parts.clear();
    auto second = std::make_shared<LanFrame>(*frame);
    std::fill(second->bgra.begin(),second->bgra.end(),0);
    cam.frame = second;
    server.publish({cam,noFrame});
    readPart();
    check(parts.find("--frame\r\n") != parts.npos && parts.find("\xff\xd8\xff") != parts.npos &&
          parts.find(jpeg) == parts.npos, "live frame replacement");
    check(fetch(port,"/api/status").starts_with("HTTP/1.1 200"), "parallel request");
    const int next = freePort();
    server.configure(next);
    waitFor(server,next);
    closesocket(stream);
    check(fetch(next,"/api/snapshot").starts_with("HTTP/1.1 503"), "rebind clears snapshots");
    server.configure(0);
    waitFor(server,0);
}
}

int main() {
    configTest();
    WSADATA data{};
    check(WSAStartup(MAKEWORD(2,2),&data) == 0, "WinSock");
    endpoints();
    WSACleanup();
    std::cout << "LAN debug tests passed\n";
}
