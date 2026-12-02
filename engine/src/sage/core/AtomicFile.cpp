#include "sage/core/AtomicFile.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "sage/core/Paths.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace sage {
namespace {

#ifdef _WIN32
unsigned long ProcessId() { return (unsigned long)GetCurrentProcessId(); }
#else
unsigned long ProcessId() { return (unsigned long)getpid(); }
#endif

// Имя временного файла уникально в процессе и между процессами: две записи
// одного файла (автосохранение и ручное, два окна редактора) с общим «.tmp»
// писали бы в один временный файл и подменяли цель чужими байтами.
std::string TempSuffix() {
    static std::atomic<unsigned> counter{0};
    return ".tmp." + std::to_string(ProcessId()) + "." + std::to_string(counter.fetch_add(1));
}

#ifdef _WIN32
std::string Win32Error(const char* operation, DWORD code) {
    return std::string(operation) + " (Win32 " + std::to_string(code) + ")";
}

bool WriteTemp(const std::filesystem::path& file, const std::string& bytes, std::string& why,
               bool& created) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        why = Win32Error("CreateFileW", GetLastError());
        return false;
    }
    created = true;
    for (size_t offset = 0; offset < bytes.size();) {
        const DWORD count = static_cast<DWORD>(std::min<size_t>(bytes.size() - offset, 16u * 1024u * 1024u));
        DWORD written = 0;
        if (!WriteFile(h, bytes.data() + offset, count, &written, nullptr)) {
            why = Win32Error("WriteFile", GetLastError());
            break;
        }
        if (written == 0) {
            why = "WriteFile: 0 bytes written";
            break;
        }
        offset += written;
    }
    if (why.empty() && !FlushFileBuffers(h)) why = Win32Error("FlushFileBuffers", GetLastError());
    if (!CloseHandle(h) && why.empty()) why = Win32Error("CloseHandle", GetLastError());
    return why.empty();
}
#else
std::string ErrnoError(const char* operation, int code) {
    return std::string(operation) + " (errno " + std::to_string(code) + ": " + std::strerror(code) + ")";
}

bool WriteTemp(const std::filesystem::path& file, const std::string& bytes, std::string& why,
               bool& created) {
    const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) {
        why = ErrnoError("open", errno);
        return false;
    }
    created = true;
    for (size_t offset = 0; offset < bytes.size();) {
        const size_t count = std::min<size_t>(bytes.size() - offset, 16u * 1024u * 1024u);
        const ssize_t written = ::write(fd, bytes.data() + offset, count);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            why = ErrnoError("write", written < 0 ? errno : EIO);
            break;
        }
        offset += static_cast<size_t>(written);
    }
    if (why.empty() && ::fsync(fd) != 0) why = ErrnoError("fsync", errno);
    if (::close(fd) != 0 && why.empty()) why = ErrnoError("close", errno);
    return why.empty();
}
#endif

// Атомарная подмена: цель либо прежняя, либо новая — промежуточного
// состояния «старого уже нет, нового ещё нет» не бывает. Прежний путь на
// Windows сначала УДАЛЯЛ цель и потом переименовывал временный: сбой между
// двумя шагами (антивирус держит файл, нет прав) оставлял пользователя вовсе
// без сцены.
bool SwapIntoPlace(const std::filesystem::path& tmp, const std::filesystem::path& target, std::string& why) {
#ifdef _WIN32
    if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    why = Win32Error("MoveFileExW", GetLastError());
    return false;
#else
    // rename(2) подменяет существующий файл атомарно.
    if (std::rename(tmp.c_str(), target.c_str()) == 0) return true;
    why = ErrnoError("rename", errno);
    return false;
#endif
}

void RemoveTemp(const std::filesystem::path& tmp) {
    std::error_code ec;   // временный мог и не создаться — это не ошибка
    std::filesystem::remove(tmp, ec);
}

} // namespace

bool WriteFileAtomic(const std::string& utf8Path, const std::string& bytes, std::string& err) {
    const std::filesystem::path path = PathFromUtf8(utf8Path);
    const std::filesystem::path tmp = PathFromUtf8(utf8Path + TempSuffix());
    std::string why;
    bool created = false;
    if (!WriteTemp(tmp, bytes, why, created)) {
        err = why + ": " + PathToUtf8(tmp) + " -> " + utf8Path;
        if (created) RemoveTemp(tmp);
        return false;
    }
    if (!SwapIntoPlace(tmp, path, why)) {
        err = why + ": " + PathToUtf8(tmp) + " -> " + utf8Path;
        RemoveTemp(tmp);
        return false;
    }
    return true;
}

bool CopyFileAtomic(const std::string& utf8Source, const std::string& utf8Target, std::string& err) {
    std::ifstream source(PathFromUtf8(utf8Source), std::ios::binary);
    if (!source) {
        const int code = errno;
        err = "open source (errno " + std::to_string(code) + "): " + utf8Source + " -> " + utf8Target;
        return false;
    }

    std::string bytes;
    char buffer[8192];
    while (source.read(buffer, sizeof(buffer))) bytes.append(buffer, sizeof(buffer));
    bytes.append(buffer, static_cast<size_t>(source.gcount()));
    if (source.bad() || !source.eof()) {
        const int code = errno;
        err = "read source (errno " + std::to_string(code) + "): " + utf8Source + " -> " + utf8Target;
        return false;
    }
    return WriteFileAtomic(utf8Target, bytes, err);
}

} // namespace sage
