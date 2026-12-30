#include "platform/single_instance.h"

#include <fstream>
#include <iterator>
#include <algorithm>
#include <tesseract/paths.h>

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <climits>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace tk
{

namespace
{

bool is_private_dir(const std::string& path)
{
    struct stat st{};
    return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid() &&
           (st.st_mode & 077) == 0;
}

std::string lock_path()
{
    const std::string dir = private_runtime_dir();
    return dir.empty() ? std::string{} : dir + "/tesseract" + tesseract::profile_suffix() + ".lock";
}

std::string socket_path()
{
    const std::string dir = private_runtime_dir();
    return dir.empty() ? std::string{} : dir + "/tesseract-activate" + tesseract::profile_suffix();
}

// Transitional: builds before 2026-10 used fixed /tmp paths. Remove after the next release.
std::string legacy_lock_path()
{
    return "/tmp/tesseract-" + std::to_string(getuid()) + tesseract::profile_suffix() + ".lock";
}

std::string legacy_socket_path()
{
    return "/tmp/tesseract-activate-" + std::to_string(getuid()) + tesseract::profile_suffix();
}

// True when an older build still holds its flock on the legacy lock path.
// Never creates the file.
bool legacy_instance_alive()
{
    // O_NONBLOCK: anyone can plant a FIFO at this /tmp path, and opening one
    // for reading would otherwise wait for a writer forever.
    const int fd = open(legacy_lock_path().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
    {
        return false;
    }
    struct stat st{};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != getuid())
    {
        close(fd);
        return false;
    }
    if (flock(fd, LOCK_SH | LOCK_NB) != 0)
    {
        const bool held = errno == EWOULDBLOCK || errno == EAGAIN;
        close(fd);
        return held;
    }
    flock(fd, LOCK_UN);
    close(fd);
    return false;
}

// Non-blocking AF_UNIX stream socket. fcntl rather than SOCK_NONBLOCK, which
// is Linux-only (this file is also built for macOS).
int make_nonblocking_socket()
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
    {
        return -1;
    }
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) != 0)
    {
        close(fd);
        return -1;
    }
    return fd;
}

bool make_sockaddr(sockaddr_un& addr, const std::string& path)
{
    if (path.size() >= sizeof(addr.sun_path))
    {
        return false;
    }
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    return true;
}

std::string one_line(std::string s)
{
    std::erase(s, '\n');
    return s;
}

} // namespace

std::string private_runtime_dir()
{
#if defined(__APPLE__)
    char buf[PATH_MAX];
    const std::size_t n = confstr(_CS_DARWIN_USER_TEMP_DIR, buf, sizeof(buf));
    if (n > 0 && n <= sizeof(buf))
    {
        std::string dir(buf);
        while (dir.size() > 1 && dir.back() == '/')
        {
            dir.pop_back();
        }
        if (is_private_dir(dir))
        {
            return dir;
        }
    }
#else
    // Flatpak gives every instance its own $XDG_RUNTIME_DIR bind mount; the
    // shared per-app directory under the real one is what they have in common.
    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    if (const char* app = std::getenv("FLATPAK_ID"); app && *app && xdg && *xdg)
    {
        const std::string shared = std::string(xdg) + "/app/" + app;
        if (is_private_dir(shared))
        {
            return shared;
        }
    }
    if (xdg && *xdg && is_private_dir(xdg))
    {
        return xdg;
    }
#endif
    if (std::string dir = private_dir_at("/tmp/tesseract-" + std::to_string(getuid()));
        !dir.empty())
    {
        return dir;
    }
    // /tmp is shared: another local user can occupy the name above and so stop
    // the lock from working. The user's own data directory cannot be planted.
    std::error_code ec;
    const std::filesystem::path data = tesseract::data_dir();
    std::filesystem::create_directories(data, ec);
    return private_dir_at((data / "run").string());
}

std::string private_dir_at(const std::string& path)
{
    if (mkdir(path.c_str(), 0700) != 0 && errno != EEXIST)
    {
        return {};
    }
    return is_private_dir(path) ? path : std::string{};
}

std::string format_activation_payload(const ActivationRequest& req)
{
    return one_line(req.token) + "\n" + one_line(req.uri) + "\n" + one_line(req.action) + "\n" +
           one_line(req.room_id) + "\n";
}

ActivationRequest parse_activation_payload(const std::string& payload)
{
    ActivationRequest req;
    std::string* fields[] = {&req.token, &req.uri, &req.action, &req.room_id};
    std::size_t start = 0;
    for (std::string* field : fields)
    {
        if (start >= payload.size())
        {
            break;
        }
        const auto nl = payload.find('\n', start);
        *field = payload.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (nl == std::string::npos)
        {
            break;
        }
        start = nl + 1;
    }
    return req;
}

std::string environ_block_value(std::string_view block, std::string_view name)
{
    while (!block.empty())
    {
        const std::string_view entry = block.substr(0, block.find('\0'));
        if (entry.size() > name.size() && entry.starts_with(name) && entry[name.size()] == '=')
        {
            return std::string(entry.substr(name.size() + 1));
        }
        block.remove_prefix(std::min(entry.size() + 1, block.size()));
    }
    return {};
}

ActivationRequest activation_request_for(const tesseract::LaunchArgs& args)
{
    const char* env = std::getenv("XDG_ACTIVATION_TOKEN");
    std::string token = env ? env : "";
    if (token.empty())
    {
        // Loading libgtk-4 removes the variable before main(); the process's
        // initial environment still has it.
        std::ifstream in("/proc/self/environ", std::ios::binary);
        const std::string block{std::istreambuf_iterator<char>(in), {}};
        token = environ_block_value(block, "XDG_ACTIVATION_TOKEN");
    }
    return {std::move(token), args.matrix_uri.value_or(std::string{}),
            std::string(tesseract::launch_action_option_id(args.action)),
            args.room_id.value_or(std::string{})};
}

SingleInstanceLock acquire_single_instance_lock(std::chrono::milliseconds wait)
{
    // flock() releases automatically when this process exits, normally or
    // via crash/kill, so there is no explicit cleanup path to maintain.
    // O_CLOEXEC: a process this one spawns (a --relaunch) must not inherit
    // the descriptor, or it would keep the flock held after we exit and then
    // wait on its own lock.
    const std::string path = lock_path();
    if (path.empty())
    {
        // No private runtime directory available — fail open.
        return {true};
    }
    int fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
    {
        // Can't even open the lock file (e.g. /tmp unwritable) — fail open
        // rather than block startup over an unrelated filesystem issue.
        return {true};
    }
    const auto deadline = std::chrono::steady_clock::now() + wait;
    for (;;)
    {
        if (flock(fd, LOCK_EX | LOCK_NB) == 0)
        {
            if (!legacy_instance_alive())
            {
                break;
            }
            // An older build is still running: don't hold ours while waiting.
            flock(fd, LOCK_UN);
        }
        if (std::chrono::steady_clock::now() >= deadline)
        {
            close(fd);
            return {false};
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    // Record the owner so a losing launch can find it (single_instance_owner_pid).
    const std::string pid = std::to_string(getpid());
    if (ftruncate(fd, 0) == 0)
    {
        [[maybe_unused]] auto n = pwrite(fd, pid.data(), pid.size(), 0);
    }
    // Intentionally leaked: kept open for the process's lifetime so the
    // flock stays held; the OS reclaims the fd (and the lock) on exit.
    return {true};
}

int single_instance_owner_pid()
{
    const std::string path = lock_path();
    if (path.empty())
    {
        return 0;
    }
    int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
    {
        return 0;
    }
    char buf[32] = {};
    const ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    return n > 0 ? std::atoi(buf) : 0;
}

namespace
{

// Connects to the listener at `path` and writes `request` to it.
bool send_activation_to(const std::string& path, const ActivationRequest& request)
{
    int sock = make_nonblocking_socket();
    if (sock < 0)
    {
        return false;
    }

    sockaddr_un addr{};
    if (!make_sockaddr(addr, path))
    {
        close(sock);
        return false;
    }

    bool connected = connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    if (!connected && errno == EINPROGRESS)
    {
        pollfd pfd{sock, POLLOUT, 0};
        if (poll(&pfd, 1, 200) == 1 && (pfd.revents & POLLOUT))
        {
            int err = 0;
            socklen_t len = sizeof(err);
            connected = getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
        }
    }

    if (!connected)
    {
        close(sock);
        return false;
    }

    const std::string payload = format_activation_payload(request);
    std::size_t off = 0;
    while (off < payload.size())
    {
        ssize_t n = write(sock, payload.data() + off, payload.size() - off);
        if (n <= 0)
        {
            break;
        }
        off += static_cast<std::size_t>(n);
    }
    close(sock);
    return off == payload.size();
}

} // namespace

bool forward_activation_request(const ActivationRequest& request)
{
    const std::string path = socket_path();
    if (!path.empty() && send_activation_to(path, request))
    {
        return true;
    }
    // Transitional: an older build listens on the fixed /tmp socket.
    const std::string legacy = legacy_socket_path();
    struct stat st{};
    if (lstat(legacy.c_str(), &st) == 0 && S_ISSOCK(st.st_mode) && st.st_uid == getuid())
    {
        return send_activation_to(legacy, request);
    }
    return false;
}

ActivationListener::ActivationListener(Callback on_activate) : on_activate_(std::move(on_activate))
{
    const std::string path = socket_path();
    if (path.empty())
    {
        return;
    }
    int fd = make_nonblocking_socket();
    if (fd < 0)
    {
        return;
    }

    sockaddr_un addr{};
    if (!make_sockaddr(addr, path))
    {
        close(fd);
        return;
    }

    // Remove a stale socket file left behind by an unclean previous exit —
    // safe here because we only construct this after already winning the
    // single-instance flock, so no other live process can be using it.
    unlink(path.c_str());

    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(fd, 4) != 0)
    {
        close(fd);
        return;
    }
    listen_fd_ = fd;
}

ActivationListener::~ActivationListener()
{
    if (listen_fd_ >= 0)
    {
        close(listen_fd_);
        unlink(socket_path().c_str());
    }
}

void ActivationListener::on_readable()
{
    int conn = accept(listen_fd_, nullptr, nullptr);
    if (conn < 0)
    {
        return;
    }

    // The payload is tiny (a few short lines) and the peer is a
    // process on the same machine that writes it immediately after
    // connecting — a brief bounded wait is simpler, and just as reliable,
    // as an async read state machine for this rare, one-shot event.
    std::string buf;
    char chunk[512];
    pollfd pfd{conn, POLLIN, 0};
    // One deadline for the whole message, not per read: a peer that trickles
    // a byte every few milliseconds would otherwise hold the UI thread for as
    // long as it kept writing.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    for (;;)
    {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                              deadline - std::chrono::steady_clock::now())
                              .count();
        if (left <= 0)
        {
            break;
        }
        int pr = poll(&pfd, 1, static_cast<int>(left));
        if (pr <= 0)
        {
            break;
        }
        ssize_t n = read(conn, chunk, sizeof(chunk));
        if (n <= 0)
        {
            break;
        }
        buf.append(chunk, static_cast<std::size_t>(n));
        if (buf.size() > 4096)
        {
            break; // guard against a misbehaving peer
        }
    }
    close(conn);

    if (on_activate_)
    {
        on_activate_(parse_activation_payload(buf));
    }
}

} // namespace tk
