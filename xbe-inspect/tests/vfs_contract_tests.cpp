#include "../src/kernel/vfs.hpp"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;
using xbe::kernel::vfs_init;
using xbe::kernel::vfs_register_symlink;
using xbe::kernel::vfs_set_host_root;
using xbe::kernel::vfs_translate_path;

static void expect_equal(const std::string& actual, const std::string& expected, const char* behavior) {
    if (actual != expected) {
        throw std::runtime_error(std::string(behavior) + ": expected '" + expected + "', got '" + actual + "'");
    }
}

int main() {
    const fs::path root = fs::temp_directory_path() / ("xxcl-vfs-tests-" + std::to_string(getpid()));
    fs::remove_all(root);
    fs::create_directories(root);

    try {
        vfs_set_host_root(root.string());
        vfs_init();
        fs::create_directories(root / "E" / "Fonts" / "Mixed.TTF");
        expect_equal(vfs_translate_path("e:/fonts/mixed.ttf"),
                     (root / "E" / "Fonts" / "Mixed.TTF").string(), "case insensitive path");

        if (!fs::is_directory(root / "D") || !fs::is_directory(root / "E") || !fs::is_directory(root / "C")) {
            throw std::runtime_error("VFS initialization did not create all drive roots");
        }

        expect_equal(
            vfs_translate_path("\\Device\\Harddisk0\\partition1\\UDATA\\game\\save.dat"),
            (root / "E" / "UDATA" / "game" / "save.dat").string(),
            "hard disk device path mapping");

        expect_equal(
            vfs_translate_path("d:\\DATA\\cars.afs"),
            (root / "D" / "DATA" / "cars.afs").string(),
            "drive-letter path mapping");

        vfs_register_symlink("\\??\\D:", "\\Device\\CdRom0");
        expect_equal(
            vfs_translate_path("\\??\\D:\\DATA\\cars.afs"),
            (root / "D" / "DATA" / "cars.afs").string(),
            "Xbox symbolic-link path mapping");
        if (!xbe::kernel::vfs_is_cdrom_path("\\??\\D:\\DATA\\cars.afs") ||
            xbe::kernel::vfs_is_cdrom_path("E:\\UDATA\\save.dat")) {
            throw std::runtime_error("VFS drive classification did not identify optical media");
        }

        vfs_register_symlink("\\??\\T:", "\\Device\\Harddisk0\\partition1\\TDATA\\Title");
        expect_equal(vfs_translate_path("t:\\save.bin"), (root / "E/TDATA/Title/save.bin").string(),
                     "drive letter resolves a title-specific symbolic link");
        expect_equal(vfs_translate_path("T:\\..\\other"), "", "title drive cannot traverse upwards");
        xbe::kernel::vfs_delete_symlink("t:");
        expect_equal(vfs_translate_path("T:\\save.bin"), "", "deleted symbolic link");
        xbe::kernel::vfs_set_dvd_root((root / "Disc").string());
        expect_equal(vfs_translate_path("D:\\Media\\test"), (root / "Disc/Media/test").string(),
                     "separate optical media root");
        expect_equal(vfs_translate_path("\\Device\\Unknown\\file"), "", "unknown device rejection");
        expect_equal(vfs_translate_path("D:\\..\\..\\outside"), "", "host-root traversal rejection");
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        fs::remove_all(root);
        return 1;
    }

    fs::remove_all(root);
    return 0;
}
