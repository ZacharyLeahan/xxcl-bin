#include "vfs.hpp"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <mutex>
#include <utility>

namespace xbe {
namespace kernel {

namespace fs = std::filesystem;

static std::map<std::string, std::string> g_symlinks;
static std::mutex links_mutex;
static fs::path g_dvd_root;
static fs::path g_host_root = "./hdd";

static std::string normalize_separators(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    // Object manager links and DOS drive names share one namespace.
    if (path.starts_with("/?" "?/")) path.erase(0, 4);
    return path;
}

static std::string link_key(std::string path) {
    path = normalize_separators(std::move(path));
    for (char& c : path) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return path;
}

static bool has_path_prefix(const std::string& path, const std::string& prefix) {
    if (path.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(path[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return path.size() == prefix.size() || path[prefix.size()] == '/';
}

static std::string strip_leading_slashes(std::string path) {
    while (!path.empty() && path.front() == '/') path.erase(path.begin());
    return path;
}

static bool is_safe_relative_path(const std::string& path) {
    for (const auto& component : fs::path(path)) {
        if (component == "..") return false;
    }
    return true;
}

static std::string resolve_symbolic_links(std::string path) {
    path = normalize_separators(std::move(path));
    std::lock_guard lock(links_mutex);
    for (size_t depth = 0; depth < 16; ++depth) {
        bool resolved = false;
        for (const auto& [link, target] : g_symlinks) {
            if (!has_path_prefix(path, link)) continue;
            path = target + path.substr(link.size());
            resolved = true;
            break;
        }
        if (!resolved) break;
    }
    return path;
}

bool vfs_read_link(const std::string& name, std::string& target) {
    const auto key = link_key(name);
    std::lock_guard lock(links_mutex);
    if (auto it = g_symlinks.find(key); it != g_symlinks.end()) target = it->second;
    else if (key == "d:") target = "/Device/CdRom0";
    else if (key == "c:") target = "/Device/Harddisk0/Partition2";
    else if (key == "e:") target = "/Device/Harddisk0/Partition1";
    else return false;
    std::replace(target.begin(), target.end(), '/', '\\');
    return true;
}

// Only unlink the same regular file under a writable virtual drive.
int vfs_remove_open_file(const std::string& host_path, int fd) {
    const auto relative = fs::path(host_path).lexically_relative(g_host_root);
    if (relative.empty() || (*relative.begin() != "E" && *relative.begin() != "C"))
        return EACCES;
    constexpr int flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY;
    int parent = open(g_host_root.c_str(), flags);
    if (parent < 0) return errno;
    for (const auto& component : relative.parent_path()) {
        if (component == "..") { close(parent); return EACCES; }
        int next = openat(parent, component.c_str(), flags);
        int err = errno;
        close(parent);
        if (next < 0) return err;
        parent = next;
    }
    const auto name = relative.filename();
    struct stat actual{}, target{};
    int error = 0;
    if (fstat(fd, &actual) || fstatat(parent, name.c_str(), &target, AT_SYMLINK_NOFOLLOW))
        error = errno;
    else if (!S_ISREG(target.st_mode) || actual.st_dev != target.st_dev || actual.st_ino != target.st_ino)
        error = EACCES;
    else if (unlinkat(parent, name.c_str(), 0)) error = errno;
    close(parent);
    return error;
}

void vfs_init() {
    fs::create_directories(g_host_root / "E" / "UDATA");
    fs::create_directories(g_host_root / "E" / "TDATA");
    if (g_dvd_root.empty()) fs::create_directories(g_host_root / "D");
    fs::create_directories(g_host_root / "C");
}

void vfs_set_dvd_root(const std::string& root) {
    g_dvd_root = root;
}

static std::string drive_path(char drive, const std::string& relative) {
    if (!is_safe_relative_path(relative)) return {};
    const fs::path root = drive == 'D' && !g_dvd_root.empty()
        ? g_dvd_root : g_host_root / std::string(1, drive);
    // FATX names are case insensitive. Walk existing components and keep
    // new filenames in their requested spelling. Never guess between aliases.
    auto current = root;
    for (const auto& part : fs::path(relative)) {
        if (part == ".") continue;
        std::error_code ec;
        auto next = current / part;
        if (!fs::exists(next, ec) && !ec) {
            const auto key = link_key(part.string());
            bool matched = false;
            for (fs::directory_iterator it(current, ec), end; !ec && it != end; it.increment(ec)) {
                if (link_key(it->path().filename().string()) != key) continue;
                if (matched) return {};
                next = it->path();
                matched = true;
            }
        }
        if (fs::is_symlink(next, ec)) return {};
        current = next;
    }
    return current.lexically_normal().string();
}

void vfs_set_host_root(const std::string& root) {
    g_host_root = root.empty() ? fs::path("./hdd") : fs::path(root);
}

std::string vfs_translate_path(const std::string& xbox_path) {
    const std::string path = resolve_symbolic_links(xbox_path);

    const std::string lower_path = [&path] {
        std::string lower = path;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return lower;
    }();

    struct DriveMapping {
        const char* device_path;
        char drive;
    };
    static const DriveMapping mappings[] = {
        {"/device/harddisk0/partition1", 'E'},
        {"/device/harddisk0/partition2", 'C'},
        {"/device/cdrom0", 'D'}
    };

    for (const auto& mapping : mappings) {
        const std::string prefix = mapping.device_path;
        if (has_path_prefix(lower_path, prefix)) {
            const std::string relative = strip_leading_slashes(path.substr(prefix.size()));
            return drive_path(mapping.drive, relative);
        }
    }

    if (path.size() >= 2 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':' &&
        (path.size() == 2 || path[2] == '/')) {
        const char drive = static_cast<char>(std::toupper(static_cast<unsigned char>(path[0])));
        if (drive == 'C' || drive == 'D' || drive == 'E') {
            const std::string relative = strip_leading_slashes(path.substr(2));
            return drive_path(drive, relative);
        }
    }

    return "";
}

bool vfs_is_cdrom_path(const std::string& xbox_path) {
    const std::string path = resolve_symbolic_links(xbox_path);
    std::string lower_path = path;
    std::transform(lower_path.begin(), lower_path.end(), lower_path.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return has_path_prefix(lower_path, "/device/cdrom0") ||
           (lower_path.size() >= 2 && lower_path[0] == 'd' && lower_path[1] == ':' &&
            (lower_path.size() == 2 || lower_path[2] == '/'));
}

void vfs_register_symlink(const std::string& link, const std::string& target) {
    std::lock_guard lock(links_mutex);
    g_symlinks[link_key(link)] = normalize_separators(target);
}

void vfs_delete_symlink(const std::string& link) {
    std::lock_guard lock(links_mutex);
    g_symlinks.erase(link_key(link));
}

} // namespace kernel
} // namespace xbe
