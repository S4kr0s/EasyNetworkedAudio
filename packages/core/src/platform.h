// The few things the operating systems do differently: clock, realtime threads, wake-ups, a light lock, UDP and network interfaces.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <mach/semaphore.h>
#include <netinet/in.h>
#include <os/lock.h>
#include <sys/socket.h>
#endif

namespace ena {

int64_t now();
void randomBytes(void *bytes, size_t count);

// Runs `body` on a thread the scheduler treats like an audio thread.
std::thread realtimeThread(const char *name, std::function<void()> body);
std::thread workerThread(const char *name, std::function<void()> body);

// Signalled from audio callbacks: one system call, no lock.
class Wake {
  public:
    Wake();
    ~Wake();
    void signal();
    void wait(int milliseconds);

  private:
#ifdef _WIN32
    HANDLE event;
#else
    semaphore_t semaphore;
#endif
};

// Unlike std::mutex on macOS, os_unfair_lock lends the holder the waiter's priority.
class Lock {
  public:
#ifdef _WIN32
    void lock() { AcquireSRWLockExclusive(&raw); }
    void unlock() { ReleaseSRWLockExclusive(&raw); }

  private:
    SRWLOCK raw = SRWLOCK_INIT;
#else
    void lock() { os_unfair_lock_lock(&raw); }
    void unlock() { os_unfair_lock_unlock(&raw); }

  private:
    os_unfair_lock raw = OS_UNFAIR_LOCK_INIT;
#endif
};

struct Address {
    uint32_t ip = 0;   // network byte order
    uint16_t port = 0; // host byte order
    bool operator==(const Address &) const = default;
    explicit operator bool() const { return ip != 0; }
    std::string text() const;
};

struct Interface { uint32_t ip, broadcast; bool wireless; };
std::vector<Interface> interfaces();
// Numbers directly, names (also .local) through the system resolver. May block.
Address resolve(const std::string &host, uint16_t port);
// The local address the system would use to reach `peer`.
uint32_t localAddressFor(const Address &peer);

class Socket {
  public:
    bool open(uint16_t port);
    void close();
    bool isOpen() const { return handle != invalid; }
    int send(const Address &to, const void *data, size_t size); // 0 or the error number
    int receive(Address &from, void *data, size_t capacity);    // bytes, 0 on timeout, -1 when closed

  private:
#ifdef _WIN32
    using Handle = SOCKET;
    static constexpr Handle invalid = INVALID_SOCKET;
#else
    using Handle = int;
    static constexpr Handle invalid = -1;
#endif
    Handle handle = invalid;
};

} // namespace ena
