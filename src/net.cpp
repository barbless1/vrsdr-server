#include "net.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#endif

#include <algorithm>
#include <climits>
#include <stdexcept>
#include <system_error>

namespace vrsdr::net {

namespace {

#ifdef _WIN32
using Length = int;
constexpr int NO_SIGNAL = 0;

void startNetwork() {
    static const int error = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data);
    }();
    if (error != 0) { throw std::runtime_error("Windows networking: " + errorText(error)); }
}

void setNonBlocking(Socket s) {
    u_long yes = 1;
    ioctlsocket(s, FIONBIO, &yes);
}

std::string lookupText(int error) { return errorText(error); }
#else
using Length = size_t;
constexpr int NO_SIGNAL = MSG_NOSIGNAL; // a closed connection is an error, not SIGPIPE

void startNetwork() {}
void setNonBlocking(Socket s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK); }
std::string lookupText(int error) { return gai_strerror(error); }
#endif

void setOption(Socket s, int level, int option, int value) {
    setsockopt(s, level, option, reinterpret_cast<const char*>(&value), sizeof(value));
}

addrinfo* lookup(const std::string& host, uint16_t port, int flags) {
    startNetwork();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = flags;
    addrinfo* list = nullptr;
    const int error = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list);
    if (error != 0) {
        throw std::runtime_error("Cannot resolve " + host + ": " + lookupText(error));
    }
    return list;
}

// Waits for a connection under way; returns its error, 0 when it stands.
int finishConnect(Socket s, int timeoutMs) {
    if (!wait(s, Ready::WRITE, timeoutMs)) {
#ifdef _WIN32
        return WSAETIMEDOUT;
#else
        return ETIMEDOUT;
#endif
    }
    int error = 0;
    socklen_t length = sizeof(error);
    getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length);
    return error;
}

} // namespace

#ifdef _WIN32
int lastError() { return WSAGetLastError(); }
bool wouldBlock(int error) { return error == WSAEWOULDBLOCK; }
bool interrupted(int error) { return error == WSAEINTR; }
#else
int lastError() { return errno; }
bool wouldBlock(int error) { return error == EAGAIN || error == EWOULDBLOCK || error == EINPROGRESS; }
bool interrupted(int error) { return error == EINTR; }
#endif

std::string errorText(int error) {
    std::string text = std::system_category().message(error);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == '.')) {
        text.pop_back(); // as Windows ends them
    }
    return text;
}

void close(Socket& s) {
    if (s == NONE) { return; }
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
    s = NONE;
}

bool wait(Socket s, Ready what, int milliseconds) {
#ifdef _WIN32
    // Not WSAPoll: on older Windows it does not report a refused connection.
    fd_set wanted, failed;
    FD_ZERO(&wanted);
    FD_ZERO(&failed);
    FD_SET(s, &wanted);
    FD_SET(s, &failed);
    timeval time{ milliseconds / 1000, (milliseconds % 1000) * 1000 };
    const bool read = what == Ready::READ;
    return select(0, read ? &wanted : nullptr, read ? nullptr : &wanted, &failed, &time) != 0;
#else
    pollfd p{ s, static_cast<short>(what == Ready::READ ? POLLIN : POLLOUT), 0 };
    return poll(&p, 1, milliseconds) > 0;
#endif
}

Socket connectTo(const std::string& host, uint16_t port, int timeoutMs) {
    addrinfo* const list = lookup(host, port, 0);
    int error = 0;
    Socket s = NONE;
    for (addrinfo* a = list; a != nullptr && s == NONE; a = a->ai_next) {
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == NONE) {
            error = lastError();
            continue;
        }
        setNonBlocking(s);
        error = connect(s, a->ai_addr, static_cast<socklen_t>(a->ai_addrlen)) == 0 ? 0 : lastError();
        if (wouldBlock(error)) { error = finishConnect(s, timeoutMs); }
        if (error != 0) { close(s); }
    }
    freeaddrinfo(list);
    if (s == NONE) { throw std::runtime_error(errorText(error)); }
    return s;
}

Socket listenOn(const std::string& address, uint16_t port) {
    addrinfo* const list = lookup(address, port, AI_PASSIVE);
    int error = 0;
    Socket s = NONE;
    for (addrinfo* a = list; a != nullptr && s == NONE; a = a->ai_next) {
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == NONE) {
            error = lastError();
            continue;
        }
        setNonBlocking(s);
#ifdef _WIN32
        // There, SO_REUSEADDR would let a second server take over a port in use.
        setOption(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
        setOption(s, SOL_SOCKET, SO_REUSEADDR, 1); // no waiting after a restart
#endif
        if (bind(s, a->ai_addr, static_cast<socklen_t>(a->ai_addrlen)) != 0 || listen(s, 4) != 0) {
            error = lastError();
            close(s);
        }
    }
    freeaddrinfo(list);
    if (s == NONE) { throw std::runtime_error(errorText(error)); }
    return s;
}

uint16_t portOf(Socket listener) {
    sockaddr_storage bound{};
    socklen_t length = sizeof(bound);
    getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &length);
    return ntohs(bound.ss_family == AF_INET6 ? reinterpret_cast<sockaddr_in6*>(&bound)->sin6_port
                                             : reinterpret_cast<sockaddr_in*>(&bound)->sin_port);
}

Socket acceptFrom(Socket listener, std::string& from) {
    sockaddr_storage address{};
    socklen_t length = sizeof(address);
    const Socket s = accept(listener, reinterpret_cast<sockaddr*>(&address), &length);
    if (s == NONE) { return NONE; }
    setNonBlocking(s);
    setOption(s, IPPROTO_TCP, TCP_NODELAY, 1);
    char text[NI_MAXHOST] = "unknown";
    getnameinfo(reinterpret_cast<sockaddr*>(&address), length, text, sizeof(text), nullptr, 0,
                NI_NUMERICHOST);
    from = text;
    return s;
}

void setSendBuffer(Socket s, int bytes) {
    setOption(s, SOL_SOCKET, SO_SNDBUF, bytes);
}

ptrdiff_t receive(Socket s, void* data, size_t size) {
    return ::recv(s, static_cast<char*>(data), static_cast<Length>(std::min<size_t>(size, INT_MAX)), 0);
}

ptrdiff_t send(Socket s, const void* data, size_t size) {
    return ::send(s, static_cast<const char*>(data),
                  static_cast<Length>(std::min<size_t>(size, INT_MAX)), NO_SIGNAL);
}

} // namespace vrsdr::net
