// UDP relay. The client cannot pick the session.
// One session holds four seats. The default cap is one session.
// Type byte, then a body:
//   1 Open. Empty body: private, no name. Or flags, name length, name
//        (16 bytes max). Flag bit 0 lists the game.
//        -> 4 Accept + token, or 5 Reject
//   2 Join + token -> 6 Joined + seat, or 5 Reject
//   3 Data + token + payload -> payload only, to every other bound seat
//   7 Roster + count + seat bytes, sent to every bound seat
//   8 Start + token, host only -> 8 Start + mask, to every bound seat, or 5 Reject
//   9 Resolve + 6 char code -> 4 Accept + token, or 5 Reject
//  10 List -> 10 List + count + rows. A row is the code, the name length,
//        the name, and the seat count.
//  11 Heartbeat + token, host only. Refreshes the list time.
//  12 Restart + token, host only. Each original seat rejoins with Join +
//      token + seat. The relay starts when all original seats return.
// A duplicate preferred Join from its bound endpoint repeats Joined and,
// after restart completes, Start. The mask bit 0 is seat 1.
// A second endpoint for a seat is dropped.
// CodeOf matches src/net/relay_client.cpp.
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <random>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#if defined(_MSC_VER)
#pragma comment(lib, "ws2_32.lib")
#endif
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

#if defined(_WIN32)
using Sock = SOCKET;
using SockLen = int;
bool BadSock(Sock s) { return s == INVALID_SOCKET; }
void Perror(const char* what) { std::cerr << what << ": error " << WSAGetLastError() << "\n"; }
#else
using Sock = int;
using SockLen = socklen_t;
bool BadSock(Sock s) { return s < 0; }
void Perror(const char* what) { perror(what); }
#endif

void SendTo(Sock sock, const void* data, size_t n, const sockaddr_in& to) {
    sendto(sock, static_cast<const char*>(data), int(n), 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
}

constexpr uint8_t kOpen = 1;
constexpr uint8_t kJoin = 2;
constexpr uint8_t kData = 3;
constexpr uint8_t kAccept = 4;
constexpr uint8_t kReject = 5;
constexpr uint8_t kJoined = 6;
constexpr uint8_t kRoster = 7;
constexpr uint8_t kStart = 8;
constexpr uint8_t kResolve = 9;
constexpr uint8_t kList = 10;
constexpr uint8_t kHeartbeat = 11;
constexpr uint8_t kRestart = 12;
constexpr int kToken = 16;
constexpr int kSeats = 4;
constexpr int kCodeLen = 6;
constexpr int kNameLen = 16;
constexpr int kPerAddr = 4;
constexpr char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

using Token = std::array<uint8_t, kToken>;
using Clock = std::chrono::steady_clock;

struct Session {
    sockaddr_in seat[kSeats]{};
    bool have[kSeats]{};
    int count = 0;
    bool started = false;
    bool listed = false;
    bool restarting = false;
    sockaddr_in original[kSeats]{};
    uint8_t reserved = 0;
    Clock::time_point next_notice{};
    Clock::time_point restart_deadline{};
    uint8_t start_mask = 0;
    char code[kCodeLen + 1]{};
    char name[kNameLen + 1]{};
    Clock::time_point opened{};
    Clock::time_point last{};
};

bool SameEndpoint(const sockaddr_in& a, const sockaddr_in& b) {
    return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}

void Reply(Sock sock, const sockaddr_in& to, uint8_t type, const uint8_t* extra, int n) {
    uint8_t buf[1 + kToken];
    buf[0] = type;
    if (n > 0 && extra) std::memcpy(buf + 1, extra, size_t(n));
    SendTo(sock, buf, size_t(1 + n), to);
}

void SendRoster(Sock sock, const Session& session) {
    uint8_t buf[2 + kSeats];
    buf[0] = kRoster;
    buf[1] = uint8_t(session.count);
    int n = 2;
    for (int i = 0; i < kSeats; i++) {
        if (!session.have[i]) continue;
        buf[n++] = uint8_t(i + 1);
    }
    for (int i = 0; i < kSeats; i++) {
        if (!session.have[i]) continue;
        SendTo(sock, buf, size_t(n), session.seat[i]);
    }
}

int FindSeat(const Session& session, const sockaddr_in& who) {
    for (int i = 0; i < kSeats; i++) {
        if (session.have[i] && SameEndpoint(session.seat[i], who)) return i;
    }
    return -1;
}

void Mint(Token& out) {
    std::random_device rd;
    for (int i = 0; i < 4; i++) {
        uint32_t w = rd();
        std::memcpy(out.data() + i * 4, &w, 4);
    }
}

void CodeOf(const Token& token, char out[kCodeLen + 1]) {
    uint32_t v = (uint32_t(token[0]) << 24) | (uint32_t(token[1]) << 16) | (uint32_t(token[2]) << 8) | uint32_t(token[3]);
    v >>= 2;
    for (int i = 0; i < kCodeLen; i++) {
        out[i] = kAlphabet[v & 31];
        v >>= 5;
    }
    out[kCodeLen] = '\0';
}

bool CodeUsed(const std::map<Token, Session>& sessions, const char* code) {
    for (const auto& it : sessions) {
        if (std::memcmp(it.second.code, code, kCodeLen) == 0) return true;
    }
    return false;
}

int CountAddr(const std::map<Token, Session>& sessions, const sockaddr_in& who) {
    int n = 0;
    for (const auto& it : sessions) {
        const Session& s = it.second;
        const sockaddr_in& host = s.restarting ? s.original[0] : s.seat[0];
        if (host.sin_addr.s_addr == who.sin_addr.s_addr) n++;
    }
    return n;
}

const Session* FindCode(const std::map<Token, Session>& sessions, const char* code, Token* token) {
    for (const auto& it : sessions) {
        if (std::memcmp(it.second.code, code, kCodeLen) != 0) continue;
        if (token) *token = it.first;
        return &it.second;
    }
    return nullptr;
}

void Sweep(Sock sock, std::map<Token, Session>& sessions, Clock::time_point now, std::chrono::seconds idle,
           std::chrono::seconds life) {
    for (auto it = sessions.begin(); it != sessions.end();) {
        Session& s = it->second;
        if (now - s.last >= idle || now - s.opened >= life || (s.restarting && now >= s.restart_deadline)) {
            it = sessions.erase(it);
            continue;
        }
        if (s.restarting && now >= s.next_notice) {
            for (int i = 0; i < kSeats; i++)
                if ((s.reserved & (1u << i)) && !s.have[i]) Reply(sock, s.original[i], kRestart, nullptr, 0);
            s.next_notice = now + std::chrono::milliseconds(200);
        }
        ++it;
    }
}

void SendList(Sock sock, const sockaddr_in& to, const std::map<Token, Session>& sessions, Clock::time_point now) {
    uint8_t buf[1200];
    buf[0] = kList;
    int n = 2;
    int count = 0;
    const auto fresh = std::chrono::seconds(20);
    for (const auto& it : sessions) {
        const Session& s = it.second;
        if (!s.listed || s.started || s.restarting || now - s.last >= fresh) continue;
        int name_n = int(std::strlen(s.name));
        int row = kCodeLen + 1 + name_n + 1;
        if (n + row > int(sizeof buf) || count >= 32) break;
        std::memcpy(buf + n, s.code, kCodeLen);
        n += kCodeLen;
        buf[n++] = uint8_t(name_n);
        if (name_n > 0) std::memcpy(buf + n, s.name, size_t(name_n));
        n += name_n;
        buf[n++] = uint8_t(s.count);
        count++;
    }
    buf[1] = uint8_t(count);
    SendTo(sock, buf, size_t(n), to);
}

bool TakeName(const uint8_t* buffer, int len, Session& session) {
    if (len == 1) {
        session.listed = false;
        session.name[0] = '\0';
        return true;
    }
    if (len < 3) return false;
    int name_n = buffer[2];
    if (name_n < 0 || name_n > kNameLen || len < 3 + name_n) return false;
    session.listed = (buffer[1] & 1) != 0;
    for (int i = 0; i < name_n; i++) {
        unsigned char c = buffer[3 + i];
        session.name[i] = (c >= 32 && c < 127) ? char(c) : '?';
    }
    session.name[name_n] = '\0';
    return true;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Usage: relay_server <port> [max_sessions] [idle_sec] [abs_sec]\n";
        return 1;
    }

    int port = std::stoi(argv[1]);
    int max_sessions = argc >= 3 ? std::stoi(argv[2]) : 1;
    int idle_sec = argc >= 4 ? std::stoi(argv[3]) : 15 * 60;
    int abs_sec = argc >= 5 ? std::stoi(argv[4]) : 3 * 60 * 60;
    if (max_sessions < 1) max_sessions = 1;
    if (idle_sec < 1) idle_sec = 1;
    if (abs_sec < 1) abs_sec = 1;
    const auto idle = std::chrono::seconds(idle_sec);
    const auto life = std::chrono::seconds(abs_sec);

#if defined(_WIN32)
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "relay: Winsock did not start\n";
        return 1;
    }
#endif
    Sock sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (BadSock(sock)) {
        Perror("socket");
        return 1;
    }
#if defined(_WIN32)
    // A client that went away must not fail the next recvfrom with WSAECONNRESET.
    BOOL no_reset = FALSE;
    DWORD ioctl_bytes = 0;
    WSAIoctl(sock, SIO_UDP_CONNRESET, &no_reset, sizeof no_reset, nullptr, 0, &ioctl_bytes, nullptr, nullptr);
#endif

    sockaddr_in server_addr{};
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(uint16_t(port));
    if (bind(sock, reinterpret_cast<sockaddr*>(&server_addr), sizeof server_addr) < 0) {
        Perror("bind");
        return 1;
    }

    // Port 0 asks the stack for a free port. Any other argument stays what the caller passed.
    if (port == 0) {
        sockaddr_in bound{};
        SockLen bound_len = sizeof bound;
        if (getsockname(sock, reinterpret_cast<sockaddr*>(&bound), &bound_len) != 0) {
            Perror("getsockname");
            return 1;
        }
        port = ntohs(bound.sin_port);
        if (port <= 0 || port > 65535) {
            std::cerr << "relay: bound port is not usable\n";
            return 1;
        }
    }

    std::cout << "Relay listening on port " << port << " cap " << max_sessions << " idle " << idle_sec
              << "s life " << abs_sec << "s" << std::endl;

#if defined(_WIN32)
    DWORD timeout = 200;
#else
    timeval timeout{0, 200000};
#endif
    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout) < 0) {
        Perror("setsockopt");
        return 1;
    }
    std::map<Token, Session> sessions;
    uint8_t buffer[2048];
    while (true) {
        sockaddr_in client{};
        SockLen addr_len = sizeof client;
        int len = int(recvfrom(sock, reinterpret_cast<char*>(buffer), int(sizeof buffer), 0,
                               reinterpret_cast<sockaddr*>(&client), &addr_len));
        const auto now = Clock::now();
        Sweep(sock, sessions, now, idle, life);
        if (len < 1) continue;
        const uint8_t type = buffer[0];

        if (type == kList) {
            SendList(sock, client, sessions, now);
            continue;
        }

        if (type == kOpen) {
            if (int(sessions.size()) >= max_sessions || CountAddr(sessions, client) >= kPerAddr) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            Session session;
            if (!TakeName(buffer, int(len), session)) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            Token token{};
            bool minted = false;
            for (int n = 0; n < 8; n++) {
                Mint(token);
                CodeOf(token, session.code);
                if (sessions.find(token) == sessions.end() && !CodeUsed(sessions, session.code)) {
                    minted = true;
                    break;
                }
            }
            if (!minted) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            session.seat[0] = client;
            session.have[0] = true;
            session.count = 1;
            session.opened = now;
            session.last = now;
            sessions.emplace(token, session);
            Reply(sock, client, kAccept, token.data(), kToken);
            SendRoster(sock, sessions[token]);
            continue;
        }

        if (type == kResolve) {
            if (len != 1 + kCodeLen) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            char code[kCodeLen + 1];
            std::memcpy(code, buffer + 1, kCodeLen);
            code[kCodeLen] = '\0';
            Token token{};
            if (!FindCode(sessions, code, &token)) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            Reply(sock, client, kAccept, token.data(), kToken);
            continue;
        }

        if (len < 1 + kToken) {
            Reply(sock, client, kReject, nullptr, 0);
            continue;
        }
        Token token{};
        std::memcpy(token.data(), buffer + 1, kToken);
        auto it = sessions.find(token);

        if (type == kHeartbeat) {
            if (it == sessions.end() || FindSeat(it->second, client) != 0) continue;
            it->second.last = now;
            continue;
        }

        if (type == kRestart) {
            if (it != sessions.end() && it->second.reserved && SameEndpoint(it->second.original[0], client)) {
                if (it->second.restarting && !it->second.have[0]) Reply(sock, client, kRestart, nullptr, 0);
                continue;
            }
            if (it == sessions.end() || it->second.started || it->second.restarting || FindSeat(it->second, client) != 0) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            Session& s = it->second;
            for (int i = 0; i < kSeats; i++) {
                if (!s.have[i]) continue;
                s.reserved |= uint8_t(1u << i);
                s.original[i] = s.seat[i];
                s.have[i] = false;
                Reply(sock, s.original[i], kRestart, nullptr, 0);
            }
            s.count = 0;
            s.restarting = true;
            s.last = now;
            s.next_notice = now + std::chrono::milliseconds(200);
            s.restart_deadline = now + std::chrono::seconds(60);
            continue;
        }

        if (type == kJoin) {
            if (it == sessions.end()) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            Session& s = it->second;
            int slot = -1;
            int bound = FindSeat(s, client);
            if (s.reserved && len == 2 + kToken) {
                int wanted = int(buffer[1 + kToken]) - 1;
                if (wanted >= 0 && wanted < kSeats && (s.reserved & (1u << wanted))) {
                    if (bound == wanted) {
                        Reply(sock, client, kJoined, buffer + 1 + kToken, 1);
                        if (s.started) Reply(sock, client, kStart, &s.start_mask, 1);
                        continue;
                    }
                    if (s.restarting && bound < 0 && !s.have[wanted]) slot = wanted;
                }
            } else if (!s.reserved && !s.started && len == 1 + kToken && bound < 0) {
                for (int i = 1; i < kSeats; i++) {
                    if (!s.have[i]) {
                        slot = i;
                        break;
                    }
                }
            }
            if (slot < 0) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            it->second.seat[slot] = client;
            it->second.have[slot] = true;
            it->second.count++;
            it->second.last = now;
            uint8_t seat = uint8_t(slot + 1);
            Reply(sock, client, kJoined, &seat, 1);
            SendRoster(sock, it->second);
            if (s.restarting) {
                uint8_t mask = 0;
                for (int i = 0; i < kSeats; i++)
                    if (s.have[i]) mask |= uint8_t(1u << i);
                if (mask == s.reserved) {
                    s.started = true;
                    s.restarting = false;
                    s.start_mask = mask;
                    for (int i = 0; i < kSeats; i++)
                        if (s.have[i]) Reply(sock, s.seat[i], kStart, &mask, 1);
                }
            }
            continue;
        }

        if (type == kStart) {
            if (it == sessions.end()) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            int from = FindSeat(it->second, client);
            if (from != 0 || it->second.started || it->second.restarting) {
                Reply(sock, client, kReject, nullptr, 0);
                continue;
            }
            it->second.last = now;
            uint8_t mask = 0;
            for (int i = 0; i < kSeats; i++)
                if (it->second.have[i]) mask = uint8_t(mask | (1u << i));
            it->second.started = true;
            it->second.start_mask = mask;
            uint8_t buf[2] = {kStart, mask};
            for (int i = 0; i < kSeats; i++) {
                if (!it->second.have[i]) continue;
                SendTo(sock, buf, sizeof buf, it->second.seat[i]);
            }
            continue;
        }

        if (type != kData || it == sessions.end()) continue;
        Session& session = it->second;
        int from = FindSeat(session, client);
        if (from < 0) continue;
        session.last = now;
        const uint8_t* payload = buffer + 1 + kToken;
        int payload_n = int(len) - (1 + kToken);
        if (payload_n <= 0) continue;
        for (int i = 0; i < kSeats; i++) {
            if (i == from || !session.have[i]) continue;
            if (session.started && (session.start_mask & (1u << i)) == 0) continue;
            SendTo(sock, payload, size_t(payload_n), session.seat[i]);
        }
    }
}
