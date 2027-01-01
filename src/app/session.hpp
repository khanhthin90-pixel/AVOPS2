// Runs the core on its own thread. The front end never touches ps2::System: it posts commands
// and reads copies. No Qt here, so it can be tested alone.
#pragma once
#include <string>
#include "../ps2.hpp"
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace app {

struct Status {
    bool have_bios{}, paused{}, limiter{true};
    bool fast_boot{false}, ee_jit{true}, vu_jit{true}, vu_flag_hack{true}, skip_fmv{false};
    int gs_threads{};
    bool vulkan{};                        // the Vulkan GS is in use
    double vk_wait_pct{}, vk_cpu_draws{};  // of real time spent waiting for the GPU; primitives per frame left to the CPU
    std::string disc_boot, error;   // error: why emulation stopped itself
    ps2::u64 frames{}, cd_sectors{};
    ps2::u32 ee_pc{}, iop_pc{};
    // Measured about once a second; 0 until the first interval has passed
    double fps{};        // emulated frames per wall-clock second
    double frame_ms{};   // mean host time inside System::run_frame
    double ee_pct{}, iop_pct{}, spu_pct{};   // sampled estimates; ee_pct includes the IPU
    double gs_pct{}, vu_pct{};   // share of run_frame on the emulation thread (core tick counters)
    ps2::u64 samples{};  // number of measurement intervals so far
};

struct Input { ps2::u16 buttons{}; ps2::u8 stick[4]{0x80, 0x80, 0x80, 0x80}; };

struct Capture { std::string gs_report; std::vector<ps2::u8> dump; std::vector<ps2::u32> image; int w{}, h{}; };

class Session {
public:
    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Runs on the emulation thread between two frames; returns after it has finished
    void call(const std::function<void(ps2::System&)>& fn);

    bool load_bios(const std::filesystem::path& p);
    bool insert_disc(const std::filesystem::path& p, std::string& error);
    void eject_disc();
    void reset();
    void set_paused(bool on);
    void set_limiter(bool on);
    void set_fast_boot(bool on);
    void set_full_towers(bool on);   // from the next boot on; does not reset the machine
    void set_ee_jit(bool on);
    void set_vu_jit(bool on);
    void set_vu_flag_hack(bool on);
    void set_skip_fmv(bool on);
    void set_gs_threads(int n);
    void capture_gs();   // F9
    void set_input(const Input& in);

    Status status();
    bool take_frame(std::vector<ps2::u32>& out, int& w, int& h);   // false: nothing new
    bool take_log(std::string& out);                               // false: unchanged
    void take_audio(std::vector<ps2::s16>& out);                   // 48 kHz stereo, appends
    bool take_capture(Capture& out);

private:
    void loop();
    void publish();
    void clear_output();

    std::unique_ptr<ps2::System> sys;
    std::mutex m;
    std::condition_variable wake, done;
    std::deque<std::function<void(ps2::System&)>> commands;
    ps2::u64 posted{}, finished{};
    bool quit{};
    Status st;
    Input input;
    std::vector<ps2::u32> frame; int fw{}, fh{}; bool frame_new{};
    std::string log; bool log_new{};
    double vk_wait{}; ps2::u64 vk_cpu{};   // totals at the last status update
    std::string gs_note, tty_seen; bool vk_failed{};   // which GS was chosen, shown above the console output
    std::vector<ps2::s16> audio;
    Capture cap; bool cap_ready{};
    std::thread thread;   // keep last
};
} // namespace app
