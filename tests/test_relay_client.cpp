// RelayClient against a small relay on loopback, run in a thread here.
// The relay answers Open, Resolve, and Join, sends a roster, and forwards Data.
// The full relay is checked by test_temp/loopback_regression.py.
#include "net/relay_client.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using Sock = SOCKET;
using SockLen = int;
static void CloseSock(Sock s) { closesocket(s); }
static bool Bad(Sock s) { return s == INVALID_SOCKET; }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using Sock = int;
using SockLen = socklen_t;
static void CloseSock(Sock s) { close(s); }
static bool Bad(Sock s) { return s < 0; }
#endif

static int g_fails = 0;

static void Expect(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL %s\n", what);
    g_fails++;
}

static const uint8_t kToken[16] = {0x10, 0x20, 0x30, 0x40, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

static bool Readable(Sock s, int ms) {
#if defined(_WIN32)
    WSAPOLLFD p{};
    p.fd = s;
    p.events = POLLRDNORM;
    return WSAPoll(&p, 1, ms) > 0;
#else
    pollfd p{};
    p.fd = s;
    p.events = POLLIN;
    return poll(&p, 1, ms) > 0;
#endif
}

struct FakeRelay {
    Sock sock{};
    uint16_t port = 0;
    std::atomic<bool> stop{false};
    std::thread worker;
    std::vector<sockaddr_in> seats;

    bool Start() {
        sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (Bad(sock)) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (bind(sock, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        SockLen n = sizeof a;
        if (getsockname(sock, reinterpret_cast<sockaddr*>(&a), &n) != 0) return false;
        port = ntohs(a.sin_port);
        worker = std::thread([this] { Run(); });
        return true;
    }

    void Reply(const sockaddr_in& to, const uint8_t* p, int n) {
        sendto(sock, reinterpret_cast<const char*>(p), n, 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
    }

    void Roster() {
        uint8_t r[2 + 4] = {7, uint8_t(seats.size())};
        for (size_t i = 0; i < seats.size(); i++) r[2 + i] = uint8_t(i + 1);
        for (const sockaddr_in& s : seats) Reply(s, r, 2 + int(seats.size()));
    }

    void Run() {
        while (!stop.load()) {
            if (!Readable(sock, 50)) continue;
            uint8_t buf[2048];
            sockaddr_in from{};
            SockLen flen = sizeof from;
            int n = int(recvfrom(sock, reinterpret_cast<char*>(buf), int(sizeof buf), 0,
                                 reinterpret_cast<sockaddr*>(&from), &flen));
            if (n < 1) continue;
            if (buf[0] == 1) {  // Open
                uint8_t r[17] = {4};
                std::memcpy(r + 1, kToken, 16);
                seats.push_back(from);
                Reply(from, r, 17);
                Roster();
            } else if (buf[0] == 9 && n == 7) {  // Resolve
                uint8_t r[17] = {4};
                std::memcpy(r + 1, kToken, 16);
                Reply(from, r, 17);
            } else if (buf[0] == 2 && n >= 17 && std::memcmp(buf + 1, kToken, 16) == 0) {  // Join
                seats.push_back(from);
                uint8_t r[2] = {6, uint8_t(seats.size())};
                Reply(from, r, 2);
                Roster();
            } else if (buf[0] == 3 && n >= 17) {  // Data
                for (const sockaddr_in& s : seats) {
                    if (s.sin_port == from.sin_port && s.sin_addr.s_addr == from.sin_addr.s_addr) continue;
                    Reply(s, buf + 17, n - 17);
                }
            }
        }
    }

    void Stop() {
        stop.store(true);
        if (worker.joinable()) worker.join();
        CloseSock(sock);
    }
};

int main() {
#if defined(_WIN32)
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
#endif
    FakeRelay relay;
    if (!relay.Start()) {
        std::fprintf(stderr, "test_relay_client: could not bind a loopback UDP socket\n");
        return 1;
    }
    net::RelayClient::Config cfg;
    cfg.relay_host = "127.0.0.1";
    cfg.relay_port = relay.port;

    net::RelayClient host(cfg);
    net::RelayClient::OpenInfo info;
    std::snprintf(info.name, sizeof info.name, "%s", "Test");
    uint8_t token[16]{};
    char code[net::RelayClient::kCodeLen + 1]{};
    Expect(host.OpenMatch(info, token, code), "open");
    Expect(std::memcmp(token, kToken, 16) == 0, "open token");
    char want[net::RelayClient::kCodeLen + 1];
    net::RelayClient::CodeOf(kToken, want);
    Expect(std::strcmp(code, want) == 0, "open code");

    net::RelayClient guest(cfg);
    uint8_t resolved[16]{};
    Expect(guest.Resolve(code, resolved), "resolve");
    Expect(std::memcmp(resolved, kToken, 16) == 0, "resolve token");
    int seat = 0;
    Expect(guest.Join(resolved, &seat), "join");
    Expect(seat == 2, "join seat");

    for (int i = 0; i < 40 && host.Roster() != 2; i++) {
        host.Collect();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    Expect(host.Roster() == 2, "host roster");

    const uint8_t payload[3] = {0xAB, 0xCD, 0xEF};
    Expect(guest.Send(payload, 3), "send");
    std::vector<std::vector<uint8_t>> got;
    for (int i = 0; i < 40 && got.empty(); i++) {
        host.Recv(got);
        if (got.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    Expect(got.size() == 1 && got[0].size() == 3 && std::memcmp(got[0].data(), payload, 3) == 0, "forward");

    relay.Stop();

    net::RelayClient lost(cfg);
    uint8_t none[16];
    Expect(!lost.Resolve("ABCDEF", none), "no relay");
    Expect(lost.LastFail() == 1, "no relay fail code");

    if (g_fails) {
        std::fprintf(stderr, "test_relay_client: %d failure(s)\n", g_fails);
        return 1;
    }
    std::printf("test_relay_client: PASS\n");
    return 0;
}
