// TCP sockets on Linux and Windows. All sockets are non-blocking; wait() does the waiting,
// in the same way on both systems. No system header is included here.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace vrsdr::net {

#ifdef _WIN32
using Socket = uintptr_t; // SOCKET
#else
using Socket = int;
#endif
constexpr Socket NONE = static_cast<Socket>(-1); // also INVALID_SOCKET

// Of the last call that failed.
int lastError();
std::string errorText(int error);
bool wouldBlock(int error); // nothing to read, or no room to write, just now
bool interrupted(int error);

// Both throw std::runtime_error. Port 0 picks a free port.
Socket connectTo(const std::string& host, uint16_t port, int timeoutMs);
Socket listenOn(const std::string& address, uint16_t port);

uint16_t portOf(Socket listener);
// A new connection, or NONE. from is set to its address.
Socket acceptFrom(Socket listener, std::string& from);
void setSendBuffer(Socket s, int bytes);
void close(Socket& s); // and sets it to NONE

// Bytes done, 0 when the other side has closed (receive only), or -1: see lastError().
ptrdiff_t receive(Socket s, void* data, size_t size);
ptrdiff_t send(Socket s, const void* data, size_t size);

enum class Ready { READ, WRITE };
// False if it is not ready within this time, or if a signal came. An error counts as ready.
bool wait(Socket s, Ready what, int milliseconds);

} // namespace vrsdr::net
