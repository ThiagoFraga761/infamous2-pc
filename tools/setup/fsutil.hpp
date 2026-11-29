#pragma once
// Small POSIX helpers shared by the installer core. Header-only.
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <cerrno>
#include <csignal>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>

namespace setup {
namespace fs {

// Set by SIGINT/SIGTERM once install_stop_handlers() ran; run_process and
// run_stream kill their child's group when it is set.
inline std::atomic<bool> &stop_flag() {
    static std::atomic<bool> f(false);
    return f;
}
inline void install_stop_handlers() {
    struct sigaction sa;
    sa.sa_handler = [](int) { stop_flag().store(true); };
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;  // no SA_RESTART: blocking waits return EINTR and see the flag
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}


inline bool is_dir(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
inline bool is_file(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}
inline long long file_size(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 ? (long long)st.st_size : -1;
}
// Case-insensitive suffix test; `suf` must be lowercase.
inline bool ends_with(const std::string &s, const char *suf) {
    size_t n = std::char_traits<char>::length(suf);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[s.size() - n + i]) != suf[i]) return false;
    return true;
}
inline std::string join(const std::string &a, const std::string &b) {
    return (!a.empty() && a.back() == '/') ? a + b : a + "/" + b;
}
inline std::string read_all(const std::string &p, size_t cap) {
    std::ifstream f(p, std::ios::binary);
    std::string s;
    char buf[4096];
    while (f && s.size() < cap) {
        f.read(buf, sizeof buf);
        s.append(buf, (size_t)f.gcount());
    }
    if (s.size() > cap) s.resize(cap);
    return s;
}
inline std::vector<std::string> list_dir(const std::string &p) {
    std::vector<std::string> out;
    if (DIR *d = opendir(p.c_str())) {
        while (dirent *e = readdir(d))
            if (e->d_name[0] != '.') out.push_back(e->d_name);
        closedir(d);
        std::sort(out.begin(), out.end());
    }
    return out;
}
inline bool is_symlink(const std::string &p) {
    struct stat st;
    return lstat(p.c_str(), &st) == 0 && S_ISLNK(st.st_mode);
}
// A fresh private directory under `base` (mkdtemp: 0700, never a pre-made one).
inline std::string make_temp_dir(const std::string &base, const std::string &tag) {
    std::string tmpl = join(base, tag + "-XXXXXX");
    std::vector<char> b(tmpl.begin(), tmpl.end());
    b.push_back('\0');
    return mkdtemp(b.data()) ? std::string(b.data()) : "";
}
inline bool mkdirs(const std::string &p) {
    std::string cur;
    for (size_t i = 0; i <= p.size(); i++) {
        if (i == p.size() || p[i] == '/') {
            if (!cur.empty() && !is_dir(cur) && mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) return false;
        }
        if (i < p.size()) cur += p[i];
    }
    return is_dir(p);
}
inline void remove_tree(const std::string &p) {
    struct stat st;
    if (lstat(p.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        for (const std::string &n : list_dir(p)) remove_tree(join(p, n));
        rmdir(p.c_str());
    } else {
        unlink(p.c_str());
    }
}

// Run argv[0] (looked up in PATH) without a shell. Returns its exit status,
// 127 if it could not be started, -1 on a wait error, -2 after a timeout (the
// child is killed). stdout and stderr go to /dev/null unless `show` is set.
inline int run_process(const std::vector<std::string> &argv, int timeout_s, bool show = false,
                       const std::atomic<bool> *cancel = nullptr) {
    std::vector<char *> a;
    for (const std::string &s : argv) a.push_back(const_cast<char *>(s.c_str()));
    a.push_back(nullptr);
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        setpgid(0, 0);  // own group, so a timeout can take the whole tree down
        if (!show) {
            FILE *n = freopen("/dev/null", "w", stdout);
            n = freopen("/dev/null", "w", stderr);
            (void)n;
        }
        execvp(a[0], a.data());
        _exit(127);
    }
    setpgid(pid, pid);  // also from the parent: a kill right after fork must find the group
    time_t start = time(nullptr);
    for (;;) {
        int st = 0;
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid) return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        if (w < 0 && errno != EINTR) return -1;
        if ((timeout_s > 0 && time(nullptr) - start > timeout_s) || stop_flag().load() || (cancel && cancel->load())) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, 0);
            return -2;
        }
        usleep(100 * 1000);
    }
}

// Run argv with stdout+stderr piped; on_line gets each line (CR or LF ends
// one). `cancel` kills the whole process group. Same status codes as run_process.
inline int run_stream(const std::vector<std::string> &argv, const std::function<void(const std::string &)> &on_line,
                      const std::atomic<bool> &cancel, const std::string &cwd = "") {
    int p[2];
    if (pipe2(p, O_CLOEXEC) != 0) return -1;
    std::vector<char *> a;
    for (const std::string &s : argv) a.push_back(const_cast<char *>(s.c_str()));
    a.push_back(nullptr);
    pid_t pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); return -1; }
    if (pid == 0) {
        setpgid(0, 0);
        dup2(p[1], 1);
        dup2(p[1], 2);
        close(p[0]);
        close(p[1]);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
        execvp(a[0], a.data());
        _exit(127);
    }
    close(p[1]);
    setpgid(pid, pid);
    std::string line;
    bool killed = false;
    for (;;) {
        if ((cancel.load() || stop_flag().load()) && !killed) { kill(-pid, SIGKILL); kill(pid, SIGKILL); killed = true; }
        struct pollfd pf = {p[0], POLLIN, 0};
        int pr = poll(&pf, 1, 200);
        if (pr > 0) {
            char buf[4096];
            ssize_t n = read(p[0], buf, sizeof buf);
            if (n <= 0) break;
            for (ssize_t i = 0; i < n; i++) {
                if (buf[i] == '\n' || buf[i] == '\r') { if (!line.empty()) on_line(line); line.clear(); }
                else line += buf[i];
                if (line.size() >= 65536) { on_line(line); line.clear(); }
            }
        } else if (pr < 0 && errno != EINTR) break;
    }
    if (!line.empty()) on_line(line);
    close(p[0]);
    int st = 0;
    pid_t w;
    while ((w = waitpid(pid, &st, 0)) < 0 && errno == EINTR) {}
    if (killed) return -2;
    return w < 0 || !WIFEXITED(st) ? -1 : WEXITSTATUS(st);
}

// Run argv and return its stdout (trailing newline removed); empty on failure.
inline std::string run_capture(const std::vector<std::string> &argv, int timeout_s) {
    int p[2];
    if (pipe2(p, O_CLOEXEC) != 0) return "";
    std::vector<char *> a;
    for (const std::string &s : argv) a.push_back(const_cast<char *>(s.c_str()));
    a.push_back(nullptr);
    pid_t pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); return ""; }
    if (pid == 0) {
        dup2(p[1], 1);
        close(p[0]);
        close(p[1]);
        FILE *n = freopen("/dev/null", "w", stderr);
        (void)n;
        execvp(a[0], a.data());
        _exit(127);
    }
    close(p[1]);
    std::string out;
    time_t start = time(nullptr);
    for (;;) {
        struct pollfd pf = {p[0], POLLIN, 0};
        int pr = poll(&pf, 1, 200);
        if (pr > 0) {
            char buf[1024];
            ssize_t n = read(p[0], buf, sizeof buf);
            if (n <= 0) break;
            out.append(buf, (size_t)n);
        }
        if (timeout_s > 0 && time(nullptr) - start > timeout_s) { kill(pid, SIGKILL); break; }
    }
    close(p[0]);
    int st = 0;
    pid_t cw;
    while ((cw = waitpid(pid, &st, 0)) < 0 && errno == EINTR) {}
    if (cw < 0) return "";
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? out : "";
}

}  // namespace fs
}  // namespace setup
