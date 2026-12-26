#include "platform.h"
#include <cstring>
#include <map>
#ifdef _WIN32
#include <avrt.h>
#include <bcrypt.h>
#include <iphlpapi.h>
#else
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <cerrno>
#include <ifaddrs.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <net/if.h>
#include <netdb.h>
#include <pthread.h>
#include <unistd.h>
#endif

namespace ena {

#ifdef _WIN32
// On first use: this is a DLL, and Winsock must not start while Windows is still loading it.
static void needNetwork() { static const int started = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d); }(); (void)started; }
#else
static void needNetwork() {}
#endif

std::string Address::text() const {
    char buffer[INET_ADDRSTRLEN] = {};
    in_addr a{}; std::memcpy(&a, &ip, 4);
    inet_ntop(AF_INET, &a, buffer, sizeof buffer);
    return buffer;
}
static sockaddr_in native(const Address &a) {
    sockaddr_in s{}; s.sin_family = AF_INET; s.sin_port = htons(a.port); std::memcpy(&s.sin_addr, &a.ip, 4);
    return s;
}
static Address portable(const sockaddr_in &s) { Address a; std::memcpy(&a.ip, &s.sin_addr, 4); a.port = ntohs(s.sin_port); return a; }

Address resolve(const std::string &host, uint16_t port) {
    if (host.empty()) return {};
    needNetwork();
    addrinfo hints{}, *list = nullptr; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &list) != 0 || !list) return {};
    Address a = portable(*reinterpret_cast<sockaddr_in *>(list->ai_addr)); a.port = port;
    freeaddrinfo(list);
    return a;
}

#ifdef _WIN32

int64_t now() {
    static const double scale = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1e9 / double(f.QuadPart); }();
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return int64_t(double(t.QuadPart) * scale);
}
void randomBytes(void *bytes, size_t count) { if (BCryptGenRandom(nullptr, static_cast<PUCHAR>(bytes), ULONG(count), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) std::abort(); }

static void nameThread(const char *name) { wchar_t wide[64] = {}; MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 63); SetThreadDescription(GetCurrentThread(), wide); }
std::thread realtimeThread(const char *name, std::function<void()> body) {
    return std::thread([name, body = std::move(body)] {
        nameThread(name); DWORD task = 0; HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        if (mm) AvSetMmThreadPriority(mm, AVRT_PRIORITY_HIGH); else SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        body();
        if (mm) AvRevertMmThreadCharacteristics(mm);
    });
}
// Above other apps: these threads take the lock that the realtime threads wait for, and a waiter does not lend its priority here.
std::thread workerThread(const char *name, std::function<void()> body) { return std::thread([name, body = std::move(body)] { nameThread(name); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); body(); }); }

Wake::Wake() : event(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
Wake::~Wake() { CloseHandle(event); }
void Wake::signal() { SetEvent(event); }
void Wake::wait(int milliseconds) { WaitForSingleObject(event, DWORD(milliseconds)); }

std::vector<Interface> interfaces() {
    std::vector<Interface> found; ULONG size = 32768; std::vector<uint8_t> memory;
    ULONG status = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 3 && status == ERROR_BUFFER_OVERFLOW; ++i) {
        memory.resize(size);
        status = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(memory.data()), &size);
    }
    if (status != NO_ERROR) return found;
    for (auto *a = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(memory.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto *u = a->FirstUnicastAddress; u; u = u->Next) {
            const uint32_t ip = portable(*reinterpret_cast<sockaddr_in *>(u->Address.lpSockaddr)).ip;
            const uint32_t mask = u->OnLinkPrefixLength ? htonl(~0u << (32 - u->OnLinkPrefixLength)) : 0;
            found.push_back({ip, ip | ~mask, a->IfType == IF_TYPE_IEEE80211});
        }
    }
    return found;
}

bool Socket::open(uint16_t port) {
    needNetwork(); handle = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP); if (handle == invalid) return false;
    BOOL yes = TRUE, no = FALSE; DWORD timeout = 200, unused = 0; int buffer = 1 << 20;
    setsockopt(handle, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<char *>(&yes), sizeof yes);
    setsockopt(handle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char *>(&yes), sizeof yes);
    setsockopt(handle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char *>(&timeout), sizeof timeout);
    setsockopt(handle, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<char *>(&buffer), sizeof buffer);
    setsockopt(handle, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<char *>(&buffer), sizeof buffer);
    WSAIoctl(handle, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &no, sizeof no, nullptr, 0, &unused, nullptr, nullptr);
    sockaddr_in me = native({INADDR_ANY, port});
    if (bind(handle, reinterpret_cast<sockaddr *>(&me), sizeof me) == 0) return true;
    close(); return false;
}
void Socket::close() { if (handle != invalid) { closesocket(handle); handle = invalid; } }
static int lastError() { return WSAGetLastError(); }
static bool timedOut(int e) { return e == WSAETIMEDOUT || e == WSAEWOULDBLOCK || e == WSAEMSGSIZE || e == WSAECONNRESET || e == WSAENETRESET; }

#else

int64_t now() {
    static const mach_timebase_info_data_t base = [] { mach_timebase_info_data_t t; mach_timebase_info(&t); return t; }();
    return int64_t(mach_absolute_time() * base.numer / base.denom);
}
void randomBytes(void *bytes, size_t count) { arc4random_buf(bytes, count); }

std::thread realtimeThread(const char *name, std::function<void()> body) {
    return std::thread([name, body = std::move(body)] {
        pthread_setname_np(name);
        // The same class Core Audio's own threads run in: about 0.2 ms of work, due within 1 ms, about every millisecond.
        mach_timebase_info_data_t base; mach_timebase_info(&base);
        auto ticks = [&](double ms) { return uint32_t(ms * 1e6 * base.denom / base.numer); };
        thread_time_constraint_policy_data_t policy = {ticks(1.0), ticks(0.2), ticks(1.0), 1};
        thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
        body();
    });
}
std::thread workerThread(const char *name, std::function<void()> body) {
    return std::thread([name, body = std::move(body)] { pthread_setname_np(name); pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0); body(); });
}

Wake::Wake() { semaphore_create(mach_task_self(), &semaphore, SYNC_POLICY_FIFO, 0); }
Wake::~Wake() { semaphore_destroy(mach_task_self(), semaphore); }
void Wake::signal() { semaphore_signal(semaphore); }
void Wake::wait(int milliseconds) { semaphore_timedwait(semaphore, {unsigned(milliseconds / 1000), (milliseconds % 1000) * 1'000'000}); }

static bool isWireless(const std::string &name) {
    static Lock lock; static std::map<std::string, bool> known; // asking SystemConfiguration takes milliseconds
    { std::lock_guard hold(lock); if (auto i = known.find(name); i != known.end()) return i->second; }
    bool wireless = false;
    if (CFArrayRef all = SCNetworkInterfaceCopyAll()) {
        for (CFIndex i = 0; i < CFArrayGetCount(all); ++i) {
            auto item = static_cast<SCNetworkInterfaceRef>(CFArrayGetValueAtIndex(all, i));
            CFStringRef bsd = SCNetworkInterfaceGetBSDName(item), type = SCNetworkInterfaceGetInterfaceType(item); char text[32] = {};
            if (bsd && type && CFStringGetCString(bsd, text, sizeof text, kCFStringEncodingUTF8) && name == text) wireless = CFEqual(type, kSCNetworkInterfaceTypeIEEE80211);
        }
        CFRelease(all);
    }
    std::lock_guard hold(lock); known[name] = wireless; return wireless;
}
std::vector<Interface> interfaces() {
    std::vector<Interface> found; ifaddrs *list = nullptr; if (getifaddrs(&list) != 0) return found;
    for (auto *i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_RUNNING)) continue;
        const uint32_t ip = portable(*reinterpret_cast<sockaddr_in *>(i->ifa_addr)).ip;
        const uint32_t broadcast = (i->ifa_flags & IFF_BROADCAST) && i->ifa_dstaddr ? portable(*reinterpret_cast<sockaddr_in *>(i->ifa_dstaddr)).ip : 0;
        found.push_back({ip, broadcast, isWireless(i->ifa_name)});
    }
    freeifaddrs(list);
    return found;
}

bool Socket::open(uint16_t port) {
    handle = ::socket(AF_INET, SOCK_DGRAM, 0); if (handle == invalid) return false;
    int yes = 1, service = NET_SERVICE_TYPE_VO, buffer = 1 << 20; timeval timeout{0, 200'000};
    setsockopt(handle, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes);
    setsockopt(handle, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
    setsockopt(handle, SOL_SOCKET, SO_NET_SERVICE_TYPE, &service, sizeof service); // the voice queue on Wi-Fi
    setsockopt(handle, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(handle, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof buffer);
    setsockopt(handle, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof buffer);
    sockaddr_in me = native({INADDR_ANY, port});
    if (bind(handle, reinterpret_cast<sockaddr *>(&me), sizeof me) == 0) return true;
    close(); return false;
}
void Socket::close() { if (handle != invalid) { ::close(handle); handle = invalid; } }
static int lastError() { return errno; }
static bool timedOut(int e) { return e == EAGAIN || e == EINTR || e == ECONNREFUSED || e == EHOSTUNREACH || e == ENETDOWN || e == EHOSTDOWN; }

#endif

uint32_t localAddressFor(const Address &peer) {
    if (!peer) return 0;
    const auto handle = ::socket(AF_INET, SOCK_DGRAM, 0); sockaddr_in to = native(peer), me{}; socklen_t size = sizeof me; uint32_t ip = 0;
    if (connect(handle, reinterpret_cast<sockaddr *>(&to), sizeof to) == 0 && getsockname(handle, reinterpret_cast<sockaddr *>(&me), &size) == 0) ip = portable(me).ip;
#ifdef _WIN32
    closesocket(handle);
#else
    ::close(handle);
#endif
    return ip;
}
int Socket::send(const Address &to, const void *data, size_t size) {
    const sockaddr_in s = native(to);
    const auto sent = ::sendto(handle, static_cast<const char *>(data), int(size), 0, reinterpret_cast<const sockaddr *>(&s), sizeof s);
    return sent < 0 ? lastError() : 0;
}
int Socket::receive(Address &from, void *data, size_t capacity) {
    sockaddr_in s{}; socklen_t size = sizeof s;
    const auto got = ::recvfrom(handle, static_cast<char *>(data), int(capacity), 0, reinterpret_cast<sockaddr *>(&s), &size);
    if (got < 0) return timedOut(lastError()) ? 0 : -1;
    from = portable(s);
    return int(got);
}

} // namespace ena
