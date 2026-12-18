#include "kernel/exports.hpp"
#include "kernel/xodk.hpp"
#include "kernel/mmio.hpp"
#include "kernel/dispatcher.hpp"
#include "kernel/nt_time.hpp"
#include "kernel/hal.hpp"
#include "kernel/apu.hpp"
#include "loader.hpp"
#include "kernel/mm.hpp"
#include "kernel/nv2a.hpp"
#include "kernel/vfs.hpp"
#include "video/window.hpp"
#include <iostream>
#include <iomanip>
#include <string>
#include <thread>
#include <algorithm>

// ANSI Color Codes
const std::string RESET = "\033[0m";
const std::string BOLD = "\033[1m";
const std::string RED = "\033[31m";
const std::string GREEN = "\033[32m";
const std::string YELLOW = "\033[33m";
const std::string BLUE = "\033[34m";
const std::string CYAN = "\033[36m";

void print_hex_row(const std::string& label, uint32_t value, const std::string& color = RESET) {
    std::cout << BOLD << std::left << std::setfill(' ') << std::setw(25) << label << RESET 
              << ": " << color << "0x" << std::right << std::hex << std::uppercase << std::setfill('0') << std::setw(8) << value << RESET << "\n";
}

void print_str_row(const std::string& label, const std::string& value, const std::string& color = RESET) {
    std::cout << BOLD << std::left << std::setfill(' ') << std::setw(25) << label << RESET 
              << ": " << color << value << RESET << "\n";
}

int main(int argc, char* argv[]) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    bool run_mode = false, check_imports = false;
    std::string filepath;
    bool omega_hdd = false;
    std::string hdd_root, dvd_root;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--omega-hdd") omega_hdd = true;
        else if (arg == "--check-imports") check_imports = true;
        else if (arg == "--run") {
            run_mode = true;
        } else if (arg == "--hdd-root" || arg == "--dvd-root") {
            if (i + 1 >= argc) {
                std::cerr << RED << "Hata: " << arg << " bir dizin yolu gerektirir.\n" << RESET;
                return 1;
            }
            (arg == "--hdd-root" ? hdd_root : dvd_root) = argv[++i];
        } else {
            filepath = arg;
        }
    }

    if (filepath.empty()) {
        std::cerr << RED << "Hata: XBE dosyasi belirtilmedi.\n" << RESET
                  << "Kullanim: " << argv[0] << " <dosya.xbe> [--run] [--hdd-root path] [--dvd-root path]\n";
        return 1;
    }
    if (omega_hdd) {
        if (hdd_root.empty() || filepath != hdd_root + "/E/Apps/KodiOmega/default.xbe") {
            std::cerr << "--omega-hdd requires a staged E/Apps/KodiOmega/default.xbe under --hdd-root\n";
            return 1;
        }
        xbe::kernel::set_guest_image_name(filepath, true);
    } else xbe::kernel::set_guest_image_name(filepath);
    auto res = xbe::parse_file(filepath);

    if (!res.valid) {
        std::cerr << RED << "[XBE PARSE HATASI] " << res.error_message << RESET << "\n";
        return 1;
    }

    xbe::kernel::set_image_bytes(res.image_size);
    if (check_imports) {
        size_t missing = 0;
        for (auto ordinal : res.kernel_imports) {
            if (xbe::kernel::get_kernel_export(ordinal)) continue;
            ++missing;
            const char* name = xbe::kernel::get_kernel_export_name(ordinal);
            std::cout << ordinal << " " << (name ? name : "Unknown") << "\n";
        }
        std::cout << missing << " missing of " << res.kernel_imports.size() << " imports\n";
        return missing ? 2 : 0;
    }

    std::cout << "\n" << CYAN << "=== XBE INsPECTOR ===" << RESET << "\n\n";

    // Genel Bilgiler
    std::cout << YELLOW << "[Genel Bilgiler]" << RESET << "\n";
    print_str_row("Dosya Adi", filepath);
    print_str_row("Title Name (Oyun Adi)", res.title_name.empty() ? "<Bos>" : res.title_name, GREEN);
    print_hex_row("Base Address", res.base_address, CYAN);
    std::cout << "\n";

    // Entry Point Bilgileri
    std::cout << YELLOW << "[Entry Point]" << RESET << "\n";
    print_hex_row("Entry Point (Raw)", res.entry_point_raw);
    print_hex_row("Entry Point (Retail)", res.entry_point_retail, GREEN);
    print_hex_row("Entry Point (Debug)", res.entry_point_debug, BLUE);
    std::cout << "\n";

    // Kernel Bilgileri
    std::cout << YELLOW << "[Kernel Image Thunk]" << RESET << "\n";
    print_hex_row("Thunk Addr (Raw)", res.kernel_thunk_address_raw);
    print_hex_row("Thunk Addr (Selected)", res.kernel_thunk_address, GREEN);
    std::cout << "\n";

    if (!res.kernel_imports.empty()) {
        std::cout << YELLOW << "[Import Edilen Kernel Fonksiyonlari (" << std::dec << res.kernel_imports.size() << " Ordinal)]" << RESET << "\n";
        int count = 0;
        for (uint32_t ord : res.kernel_imports) {
            std::cout << "Ordinal: " << std::dec << std::setw(3) << std::setfill(' ') << ord << "   ";
            if (++count % 4 == 0) std::cout << "\n";
        }
        if (count % 4 != 0) std::cout << "\n";
        std::cout << "\n";
    }

    // Section Tablosu
    std::cout << YELLOW << "[Section Tablosu (" << std::dec << res.sections.size() << " Bolum)]" << RESET << "\n";
    
    // Tablo Basligi
    std::cout << BOLD << std::left << std::setfill(' ')
              << std::setw(15) << "Isim"
              << std::setw(15) << "V.Address"
              << std::setw(15) << "V.Size"
              << std::setw(15) << "R.Address"
              << std::setw(15) << "R.Size"
              << RESET << "\n";
    
    std::cout << std::string(75, '-') << "\n";

    for (const auto& sec : res.sections) {
        std::cout << std::left << std::setfill(' ') << std::setw(15) << sec.name;

        std::cout << "0x" << std::right << std::hex << std::uppercase << std::setw(8) << std::setfill('0') << sec.virtual_address << "   ";
        std::cout << "0x" << std::right << std::hex << std::uppercase << std::setw(8) << std::setfill('0') << sec.virtual_size << "   ";
        std::cout << "0x" << std::right << std::hex << std::uppercase << std::setw(8) << std::setfill('0') << sec.raw_address << "   ";
        std::cout << "0x" << std::right << std::hex << std::uppercase << std::setw(8) << std::setfill('0') << sec.raw_size << "\n";
    }
    
    std::cout << std::endl;

    if (run_mode) {
        std::cout << YELLOW << "\n[Baslatiliyor...]" << RESET << "\n";
        if (!dvd_root.empty()) xbe::kernel::vfs_set_dvd_root(dvd_root);
        if (!hdd_root.empty()) xbe::kernel::vfs_set_host_root(hdd_root);
        if (!xbe::kernel::mm_init_physical_memory_mirrors()) {
            std::cerr << "[MM] Could not reserve guest memory.\n";
            return 1;
        }
        if (omega_hdd) xbe::kernel::enable_direct_dma();
        if (!xbe::kernel::nv2a_init_mmio()) return 1;
        if (!xbe::kernel::hal_init_mmio()) return 1;
        if (!xbe::video::video_init_window(omega_hdd ? 720 : 640, 480) ||
            !xbe::kernel::nv2a_start_worker()) return 1;
        if (!xbe::load_and_run(res, filepath)) {
            xbe::kernel::nv2a_stop_worker();
            return 1;
        }
        using namespace std::chrono;
        constexpr auto period = nanoseconds(1000000000 / 60);
        auto next_frame = steady_clock::now();
        while (true) {
            const auto ticks = xbe::kernel::interrupt_ticks();
            xbe::kernel::update_tick_count(ticks);
            xbe::kernel::dispatch_due_timers(ticks);
            if (omega_hdd && xbe::kernel::nv2a_raise_finished_buffer())
                xbe::kernel::dispatch_interrupt(0x33);
            const auto now = steady_clock::now();
            const bool vblank = now >= next_frame;
            if (vblank) {
                xbe::kernel::nv2a_vblank();
                if (xbe::kernel::mmio_raise_vblank()) xbe::kernel::dispatch_interrupt(0x33);
                next_frame += period;
                if (next_frame <= now) next_frame = now + period;
            }
            xbe::kernel::dispatch_pending_dpcs();
            if (vblank) xbe::video::video_poll_events();
            std::this_thread::sleep_until(std::min(next_frame, now + milliseconds(1)));
        }
    }
    return 0;
}
