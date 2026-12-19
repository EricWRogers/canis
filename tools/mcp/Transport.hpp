#pragma once
#include "Preview.hpp"
#include <Canis/External/tinygltf/json.hpp>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Windows types are required by sddl.h
#include <sddl.h>
// The Win32 file type macro conflicts with MetaFileAsset::FileType.
#undef FILE_UNKNOWN
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace Canis::Mcp {
using Json = nlohmann::json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;
inline std::string nonce() {
  std::random_device random;
  std::string result;
  for (int i = 0; i < 32; i++)
    result += "0123456789abcdef"[random() & 15];
  return result;
}

// One in-flight command. Only owned JSON and pixel buffers cross the thread
// boundary.
struct Request {
  uint32_t clientPid = 0;
  Json message;
  Clock::time_point expires;
  Clock::time_point dispatchStart = Clock::now();
  double dispatchMs = 0;
  std::atomic<bool> complete{false};
  Json response;
  std::vector<unsigned char> pixels;
  std::shared_ptr<Preview> preview;
};
class Transport {
  uint32_t peerPid = 0;
  std::mutex mutex;
  std::shared_ptr<Request> pending;
  std::string secret = nonce(), instance = nonce(), address;
  fs::path record;
  std::atomic<bool> stopping{false};
  std::thread worker;
#ifdef _WIN32
  HANDLE pipe = INVALID_HANDLE_VALUE;
  // Use the actual account SID. The object owner can be a group when the
  // editor runs elevated, and OWNER RIGHTS is not supported by all runtimes.
  static PSECURITY_DESCRIPTOR userAccess(bool directory) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
      throw std::runtime_error("process identity");
    alignas(TOKEN_USER) unsigned char
        storage[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    DWORD received = 0;
    BOOL found = GetTokenInformation(token, TokenUser, storage, sizeof(storage),
                                     &received);
    CloseHandle(token);
    LPWSTR sid = nullptr;
    if (!found || !ConvertSidToStringSidW(
                      reinterpret_cast<TOKEN_USER *>(storage)->User.Sid, &sid))
      throw std::runtime_error("account SID");
    std::wstring acl = directory ? L"D:P(A;OICI;FA;;;" : L"D:P(A;;GA;;;";
    acl += sid;
    LocalFree(sid);
    acl += L")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            acl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
      throw std::runtime_error("user access permissions");
    return descriptor;
  }
  void openEndpoint() {
    address = R"(\\.\pipe\canis-)" + instance;
    auto sd = userAccess(false);
    SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES), sd, FALSE};
    pipe = CreateNamedPipeA(address.c_str(),
                            PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT |
                                PIPE_REJECT_REMOTE_CLIENTS,
                            1, 65536, 65536, 0, &attrs);
    LocalFree(sd);
    if (pipe == INVALID_HANDLE_VALUE)
      throw std::runtime_error("pipe creation");
  }
  bool connectPeer() {
    if (!ConnectNamedPipe(pipe, nullptr) &&
        GetLastError() != ERROR_PIPE_CONNECTED)
      return false;
    ULONG pid = 0;
    if (!GetNamedPipeClientProcessId(pipe, &pid) || !pid) {
      disconnect();
      return false;
    }
    peerPid = pid;
    return true;
  }
  int transfer(char *data, int size, bool sending) {
    DWORD done = 0;
    BOOL ok = sending ? WriteFile(pipe, data, size, &done, nullptr)
                      : ReadFile(pipe, data, size, &done, nullptr);
    if (!ok)
      return GetLastError() == ERROR_NO_DATA ? 0 : -1;
    return int(done);
  }
  void disconnect() { DisconnectNamedPipe(pipe); }
  void closeEndpoint() {
    if (pipe != INVALID_HANDLE_VALUE)
      CloseHandle(pipe);
  }
#else
  int listener = -1, peer = -1;
  void openEndpoint() {
    address = "/tmp/canis-" + instance + ".sock";
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, address.c_str(), address.size() + 1);
    listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener < 0 || fcntl(listener, F_SETFL, O_NONBLOCK) < 0 ||
        bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) ||
        chmod(address.c_str(), 0600) || listen(listener, 4))
      throw std::runtime_error("local socket creation");
    fcntl(listener, F_SETFD, FD_CLOEXEC);
  }
  bool connectPeer() {
    peer = accept(listener, nullptr, nullptr);
    if (peer < 0)
      return false;
    fcntl(peer, F_SETFD, FD_CLOEXEC);
    bool valid = fcntl(peer, F_SETFL, O_NONBLOCK) == 0;
#ifdef __APPLE__
    uid_t uid;
    gid_t gid;
    valid = valid && getpeereid(peer, &uid, &gid) == 0 && uid == geteuid();
    pid_t pid = 0;
    socklen_t size = sizeof(pid);
    valid = valid &&
            getsockopt(peer, SOL_LOCAL, LOCAL_PEERPID, &pid, &size) == 0 &&
            pid > 0;
    peerPid = pid;
    int enabled = 1;
    setsockopt(peer, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
#else
    struct ucred cred{};
    socklen_t length = sizeof(cred);
    valid = valid &&
            getsockopt(peer, SOL_SOCKET, SO_PEERCRED, &cred, &length) == 0 &&
            cred.uid == geteuid() && cred.pid > 0;
    peerPid = cred.pid;
#endif
    if (!valid)
      disconnect();
    return valid;
  }
  int transfer(char *data, int size, bool sending) {
#ifdef __APPLE__
    constexpr int flags = 0;
#else
    constexpr int flags = MSG_NOSIGNAL;
#endif
    auto n =
        sending ? send(peer, data, size, flags) : recv(peer, data, size, 0);
    if (n < 0 && (errno == EAGAIN || errno == EINTR || errno == EWOULDBLOCK))
      return 0;
    return n > 0 ? int(n) : -1;
  }
  void disconnect() {
    if (peer >= 0)
      close(peer);
    peer = -1;
  }
  void closeEndpoint() {
    if (listener >= 0)
      close(listener);
    if (!address.empty())
      unlink(address.c_str());
  }
#endif
  bool exchange(char *data, int size, bool sending) {
    auto deadline = Clock::now() + 5s;
    while (size > 0 && !stopping && Clock::now() < deadline) {
      int n = transfer(data, std::min(size, 32768), sending);
      if (n < 0)
        return false;
      if (n == 0)
        std::this_thread::sleep_for(2ms);
      data += n;
      size -= n;
    }
    return size == 0;
  }
  void serve() {
    uint32_t size = 0;
    if (!exchange(reinterpret_cast<char *>(&size), 4, false) || !size ||
        size > 262144)
      return;
    std::string body(size, ' ');
    if (!exchange(body.data(), size, false))
      return;
    auto started = Clock::now();
    auto request = std::make_shared<Request>();
    request->clientPid = peerPid;
    auto &msg = request->message;
    msg = Json::parse(body);
    if (msg.at("secret") != secret || msg.at("version") != 1 ||
        !msg.at("id").is_string() || !msg.at("params").is_object() ||
        !msg.at("method").is_string())
      return;
    msg.erase("secret");
    const auto deadlineMs = msg.value("deadlineMs", 5000);
    if (deadlineMs <= 0 || deadlineMs > 5000)
      return;
    request->expires = started + std::chrono::milliseconds(deadlineMs);
    {
      std::lock_guard lock(mutex);
      pending = request;
    }
    while (!request->complete && !stopping && Clock::now() < request->expires)
      std::this_thread::sleep_for(2ms);
    if (!request->complete || stopping)
      return;
    if (request->preview)
      request->pixels =
          request->preview->render(msg.at("params").at("source") == "overhead");
    auto &reply = request->response;
    auto &params = msg.at("params");
    std::string target;
    if (params.contains("uuid") && params.at("uuid").is_string()) {
      auto value = params.at("uuid").get<std::string>();
      if (value.size() <= 20 &&
          value.find_first_not_of("0123456789") == std::string::npos)
        target = value;
    }
    auto audit = record.parent_path() / "audit.jsonl";
    try {
      if (fs::is_regular_file(audit) &&
          fs::file_size(audit) > 2 * 1024 * 1024) {
        auto previous = audit;
        previous += ".old";
        if (fs::exists(previous))
          fs::remove(previous);
        fs::rename(audit, previous);
      }
      if (!fs::is_symlink(audit)) {
        std::ofstream stream(audit, std::ios::app);
        stream << Json{{"method",
                        msg.at("method").get<std::string>().substr(0, 64)},
                       {"request",
                        msg.at("id").get<std::string>().substr(0, 64)},
                       {"durationMs", std::chrono::duration<double, std::milli>(
                                          Clock::now() - started)
                                          .count()},
                       {"target", target},
                       {"dispatchMs", request->dispatchMs},
                       {"overBudget", request->dispatchMs > 1.0},
                       {"success", !reply.contains("error")}}
                      .dump()
               << '\n';
      }
    } catch (const std::exception &) {
    }
    reply["id"] = msg.at("id");
    reply["version"] = 1;
    reply["bytes"] = request->pixels.size();
    body = reply.dump(-1, ' ', false, Json::error_handler_t::replace);
    if (body.size() > 4 * 1024 * 1024)
      return;
    size = uint32_t(body.size());
    if (exchange(reinterpret_cast<char *>(&size), 4, true) &&
        exchange(body.data(), size, true) && !request->pixels.empty())
      exchange(reinterpret_cast<char *>(request->pixels.data()),
               int(request->pixels.size()), true);
#ifdef _WIN32
    // Do not disconnect the pipe while the client still has buffered bytes to
    // read.
    char received = 0;
    exchange(&received, 1, false);
#endif
  }

public:
  static bool alive(uint32_t pid) {
    if (!pid)
      return false;
#ifdef _WIN32
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!process)
      return GetLastError() == ERROR_ACCESS_DENIED;
    auto state = WaitForSingleObject(process, 0);
    CloseHandle(process);
    return state == WAIT_TIMEOUT;
#else
    return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
  }
  void start() {
    auto directory = fs::current_path() / "user_settings" / "mcp";
    fs::create_directories(directory);
#ifndef _WIN32
    struct stat st{};
    if (lstat(directory.c_str(), &st) || !S_ISDIR(st.st_mode) ||
        st.st_uid != geteuid() || chmod(directory.c_str(), 0700))
      throw std::runtime_error("private directory");
#else
    // Keep the discovery secret private even for a shared project folder.
    if (fs::is_symlink(directory))
      throw std::runtime_error("private directory");
    auto descriptor = userAccess(true);
    BOOL secured = SetFileSecurityW(directory.c_str(),
                                    DACL_SECURITY_INFORMATION |
                                        PROTECTED_DACL_SECURITY_INFORMATION,
                                    descriptor);
    LocalFree(descriptor);
    if (!secured)
      throw std::runtime_error("discovery ACL");
#endif
    openEndpoint();
    record = directory / (instance + ".json");
    std::ofstream output(record);
#ifdef _WIN32
    auto pid = GetCurrentProcessId();
#else
    auto pid = getpid();
#endif
    output << Json{
        {"pid", pid},
        {"instance", instance},
        {"version", 1},
        {"address", address},
        {"secret",
         secret}}.dump();
    output.close();
    if (!output)
      throw std::runtime_error("discovery record");
    worker = std::thread([this]() {
      while (!stopping) {
        if (!connectPeer()) {
          std::this_thread::sleep_for(10ms);
          continue;
        }
        try {
          serve();
        } catch (const std::exception &) {
        }
        disconnect();
      }
    });
  }
  std::shared_ptr<Request> take() {
    std::lock_guard lock(mutex);
    return std::exchange(pending, nullptr);
  }
  ~Transport() {
    if (worker.joinable()) {
      stopping = true;
      worker.join();
    }
    std::error_code ec;
    if (!record.empty())
      fs::remove(record, ec);
    closeEndpoint();
  }
};
} // namespace Canis::Mcp
