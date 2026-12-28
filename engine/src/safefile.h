// Replacing a file so that the old one stays until the new one is safely on disk. Paths are UTF-8.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <random>
#include <stdexcept>
#include <string>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace tk {
inline std::filesystem::path utf8Path(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

/** writes into a temporary file next to the target; commit() flushes it to disk and renames it over the target. Without commit() nothing changes */
class SafeFile {
public:
    explicit SafeFile(const std::string& path) : name(path), to(utf8Path(path)) {
        static std::atomic<unsigned> serial { 0 };
        static const unsigned salt = std::random_device {}();
        // the target's name, shortened so that the temporary name stays within 255 bytes
        const auto file = to.filename().u8string();
        size_t keep = file.size() < 200 ? file.size() : 200;
        while (keep < file.size() && keep > 0 && (file[keep] & 0xc0) == 0x80) keep--;
        const std::u8string prefix = file.substr(0, keep) + u8".tmp-";
        removeStale(prefix);
        char tail[64]; std::snprintf(tail, sizeof tail, "%lu-%08x-%u", pid(), salt, serial++);
        tmp = to.parent_path() / std::filesystem::path(prefix + std::u8string(tail, tail + std::char_traits<char>::length(tail)));
#if defined(_WIN32)
        h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) fail();
#else
        fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (fd < 0) fail();
#endif
    }
    SafeFile(const SafeFile&) = delete;
    ~SafeFile() {
        close();
        if (!done) { std::error_code ec; std::filesystem::remove(tmp, ec); }
    }
    void write(const void* data, size_t n) {
        const char* p = (const char*)data;
        while (n) {
            const size_t part = n < (1u << 28) ? n : (1u << 28);
#if defined(_WIN32)
            DWORD got = 0;
            if (!WriteFile(h, p, (DWORD)part, &got, nullptr) || !got) fail();
#else
            const auto got = ::write(fd, p, part);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) fail();
#endif
            p += got; n -= (size_t)got;
        }
    }
    void commit() {
#if defined(_WIN32)
        if (!FlushFileBuffers(h) || !close()) fail();
        if (!MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) fail();
        done = true;
#else
        if (::fsync(fd) != 0 || !close()) fail();
        std::error_code ec;
        std::filesystem::rename(tmp, to, ec);
        if (ec) fail();
        done = true;
        // the new name is only safe once the directory is on disk as well
        const auto dir = to.has_parent_path() ? to.parent_path() : std::filesystem::path(".");
        const int d = ::open(dir.c_str(), O_RDONLY | O_CLOEXEC);
        if (d >= 0) { const bool bad = ::fsync(d) != 0 && errno == EIO; ::close(d); if (bad) fail(); }
#endif
    }

private:
    [[noreturn]] void fail() const { throw std::runtime_error("Kann nicht speichern (Datenträger voll oder schreibgeschützt?): " + name); }
    bool close() {
#if defined(_WIN32)
        if (h == INVALID_HANDLE_VALUE) return true;
        const bool ok = CloseHandle(h) != 0; h = INVALID_HANDLE_VALUE; return ok;
#else
        if (fd < 0) return true;
        const bool ok = ::close(fd) == 0; fd = -1; return ok;
#endif
    }
    static unsigned long pid() {
#if defined(_WIN32)
        return GetCurrentProcessId();
#else
        return (unsigned long)::getpid();
#endif
    }
    static bool alive(unsigned long p) {
#if defined(_WIN32)
        const HANDLE q = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)p);
        if (!q) return GetLastError() == ERROR_ACCESS_DENIED;
        const bool running = WaitForSingleObject(q, 0) == WAIT_TIMEOUT; CloseHandle(q); return running;
#else
        return p > 0 && p < 0x7fffffffu && (::kill((pid_t)p, 0) == 0 || errno == EPERM);
#endif
    }
    /** temporary files of this target whose writer is gone (crash, power cut) */
    void removeStale(const std::u8string& prefix) const {
        std::error_code ec;
        const auto dir = to.has_parent_path() ? to.parent_path() : std::filesystem::path(".");
        for (std::filesystem::directory_iterator i(dir, ec), end; !ec && i != end; i.increment(ec)) {
            const auto f = i->path().filename().u8string();
            if (f.compare(0, prefix.size(), prefix) != 0) continue;
            const std::string tail(f.begin() + (ptrdiff_t)prefix.size(), f.end());
            unsigned long p = 0; unsigned salt = 0, n = 0; int used = 0;
            if (std::sscanf(tail.c_str(), "%lu-%8x-%u%n", &p, &salt, &n, &used) == 3 && used == (int)tail.size() && !alive(p)) { std::error_code gone; std::filesystem::remove(i->path(), gone); }
        }
    }
    std::string name;
    std::filesystem::path to, tmp;
    bool done = false;
#if defined(_WIN32)
    HANDLE h = INVALID_HANDLE_VALUE;
#else
    int fd = -1;
#endif
};
} // namespace tk
