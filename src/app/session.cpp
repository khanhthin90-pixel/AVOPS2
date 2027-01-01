#include "session.hpp"
#include "../vk/gs_vulkan.hpp"
#include <chrono>
#include <cstdlib>

namespace app {
using Clock = std::chrono::steady_clock;

Session::Session() : sys(std::make_unique<ps2::System>()) {
    // AVOPS2_GS=vulkan (see chay_vulkan.bat) selects the Vulkan GS; anything else keeps the software GS
    const char* want = std::getenv("AVOPS2_GS");
    if (want && std::string(want) == "vulkan") {
        std::string msg;
        const bool ok = sys->gs.set_vulkan(true, msg);
        gs_note = (ok ? "[EMU] GS: Vulkan, " : "[EMU] GS phan mem, khong bat duoc Vulkan: ") + msg + "\n";
    }
    thread = std::thread(&Session::loop, this);
}

Session::~Session() {
    { std::lock_guard<std::mutex> l(m); quit = true; }
    wake.notify_all();
    thread.join();
}

void Session::call(const std::function<void(ps2::System&)>& fn) {
    std::unique_lock<std::mutex> l(m);
    commands.push_back(fn);
    const ps2::u64 mine = ++posted;
    wake.notify_all();
    done.wait(l, [&] { return finished >= mine; });
}

void Session::clear_output() {   // emulation thread, after a reset
    std::fill(sys->frame.begin(), sys->frame.end(), 0);
    sys->spu.out.clear();
    std::lock_guard<std::mutex> l(m);
    audio.clear();
    st.paused = false; st.error.clear();
    frame.assign((size_t)sys->frame_w * sys->frame_h, 0); fw = sys->frame_w; fh = sys->frame_h; frame_new = true;
}

bool Session::load_bios(const std::filesystem::path& p) {
    bool ok = false;
    call([&](ps2::System& s) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(p, ec)) return;
        const std::vector<ps2::u8> old = s.bios;
        ok = s.load_bios(p);
        if (!ok) { s.bios = old; return; }   // a rejected file must not damage the loaded BIOS
        { std::lock_guard<std::mutex> l(m); st.have_bios = true; }
        s.reset(); clear_output();
    });
    return ok;
}

bool Session::insert_disc(const std::filesystem::path& p, std::string& error) {
    bool ok = false;
    call([&](ps2::System& s) {
        try { ok = s.insert_disc(p, error); }
        catch (const std::exception&) { error = "cannot read the path"; s.eject_disc(); }
        s.reset(); clear_output();
    });
    return ok;
}

void Session::eject_disc() { call([&](ps2::System& s) { s.eject_disc(); s.reset(); clear_output(); }); }
void Session::reset() { call([&](ps2::System& s) { s.reset(); clear_output(); }); }
void Session::set_paused(bool on) { call([&](ps2::System&) { std::lock_guard<std::mutex> l(m); st.paused = on; if (!on) st.error.clear(); }); }
void Session::set_limiter(bool on) { call([&](ps2::System&) { std::lock_guard<std::mutex> l(m); st.limiter = on; }); }
void Session::set_fast_boot(bool on) {
    call([&](ps2::System& s) {
        if (s.fast_boot == on) return;
        s.fast_boot = on;
        bool bios; { std::lock_guard<std::mutex> l(m); bios = st.have_bios; }
        if (bios) { s.reset(); clear_output(); }
    });
}
void Session::set_full_towers(bool on) { call([&](ps2::System& s) { s.full_towers = on; }); }
void Session::set_ee_jit(bool on) { call([&](ps2::System& s) { s.ee.use_jit = on; }); }
void Session::set_vu_jit(bool on) { call([&](ps2::System& s) { s.vu_jit = on; }); }
void Session::set_vu_flag_hack(bool on) { call([&](ps2::System& s) { s.vu_flag_hack = on; }); }
void Session::set_skip_fmv(bool on) { call([&](ps2::System& s) { s.skip_fmv = on; }); }
void Session::set_gs_threads(int n) {
    call([&](ps2::System& s) { s.gs.set_threads(n); std::lock_guard<std::mutex> l(m); st.gs_threads = n; });
}
void Session::capture_gs() {
    call([&](ps2::System& s) {
        { std::lock_guard<std::mutex> l(m); if (!st.have_bios) return; }
        s.gs.capture = 3; s.request_report();
    });
}
void Session::set_input(const Input& in) {
    std::lock_guard<std::mutex> l(m);
    // buttons accumulate until a frame has read them, so that a short tap is not lost
    const ps2::u16 held = input.buttons;
    input = in; input.buttons |= held;
}

Status Session::status() { std::lock_guard<std::mutex> l(m); return st; }
bool Session::take_frame(std::vector<ps2::u32>& out, int& w, int& h) {
    std::lock_guard<std::mutex> l(m);
    if (!frame_new) return false;
    out = frame; w = fw; h = fh; frame_new = false;
    return true;
}
bool Session::take_log(std::string& out) {
    std::lock_guard<std::mutex> l(m);
    if (!log_new) return false;
    out = log; log_new = false;
    return true;
}
void Session::take_audio(std::vector<ps2::s16>& out) {
    std::lock_guard<std::mutex> l(m);
    out.insert(out.end(), audio.begin(), audio.end());
    audio.clear();
}
bool Session::take_capture(Capture& out) {
    std::lock_guard<std::mutex> l(m);
    if (!cap_ready) return false;
    out = std::move(cap); cap = Capture{}; cap_ready = false;
    return true;
}

void Session::publish() {
    std::lock_guard<std::mutex> l(m);
    st.fast_boot = sys->fast_boot; st.ee_jit = sys->ee.use_jit; st.vu_jit = sys->vu_jit; st.vu_flag_hack = sys->vu_flag_hack; st.skip_fmv = sys->skip_fmv;
    st.disc_boot = sys->cd.disc.boot;
    st.frames = sys->frames; st.cd_sectors = sys->cd.sectors_read;
    st.ee_pc = sys->ee.pc; st.iop_pc = sys->iop.pc;
    st.vulkan = sys->gs.vk && !sys->gs.vk->failed;
    if (sys->gs.vk && sys->gs.vk->failed && !vk_failed) { vk_failed = true; gs_note += "[EMU] GS Vulkan bi loi thiet bi, da chuyen ve CPU\n"; log_new = true; }
    if (sys->tty != tty_seen || log_new) { tty_seen = sys->tty; log = gs_note + sys->tty; log_new = true; }
}

void Session::loop() {
    const std::chrono::nanoseconds frame_time(16659300);   // one emulated frame: 799.6 sound samples
    auto next = Clock::now(), mark = next;
    int count = 0;
    double busy_ms = 0;
    for (;;) {
        bool run;
        {
            std::unique_lock<std::mutex> l(m);
            wake.wait(l, [&] { return quit || !commands.empty() || (st.have_bios && !st.paused); });
            while (!commands.empty()) {
                auto fn = std::move(commands.front());
                commands.pop_front();
                l.unlock();
                fn(*sys);
                publish();
                l.lock();
                ++finished;
                done.notify_all();
            }
            if (quit) return;
            run = st.have_bios && !st.paused;
            if (run) {
                sys->buttons = input.buttons;
                std::copy(input.stick, input.stick + 4, sys->stick);
                input.buttons = 0;
            }
        }
        if (!run) { next = mark = Clock::now(); count = 0; busy_ms = 0; continue; }

        const auto begin = Clock::now();
        try {
            sys->run_frame();
        } catch (const std::exception& e) {
            std::lock_guard<std::mutex> l(m);
            st.paused = true; st.error = e.what();
            continue;
        }
        busy_ms += std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
        count++;
        {
            std::lock_guard<std::mutex> l(m);
            frame.assign(sys->frame.begin(), sys->frame.begin() + (size_t)sys->frame_w * sys->frame_h);
            fw = sys->frame_w; fh = sys->frame_h; frame_new = true;
            // at most half a second waits for a front end that has stopped reading
            if (audio.size() < 48000) audio.insert(audio.end(), sys->spu.out.begin(), sys->spu.out.end());
            if (sys->gs.report_ready) {
                cap.gs_report = sys->gs.take_report();
                cap.dump = sys->gs.take_dump();
                cap.image = frame; cap.w = fw; cap.h = fh;
                cap_ready = true;
                sys->tty += "[EMU] da ghi avops2_gs.txt, avops2_dump.bin va anh chup canh file exe\n";
            }
        }
        sys->spu.out.clear();
        publish();

        const auto now = Clock::now();
        const double span = std::chrono::duration<double>(now - mark).count();
        if (span >= 1.0) {
            const double all = sys->prof_frame ? (double)sys->prof_frame : 1.0;
            std::lock_guard<std::mutex> l(m);
            st.fps = count / span; st.frame_ms = busy_ms / count;
            st.gs_pct = 100.0 * sys->prof_gs / all; st.vu_pct = 100.0 * sys->prof_vu / all;
            auto share = [&](auto v) { return std::clamp(100.0 * v / all, 0.0, 100.0); };
            st.ee_pct = share(sys->prof_ee); st.iop_pct = share(sys->prof_iop); st.spu_pct = share(sys->prof_spu);
            st.samples++;
            if (sys->gs.vk) {
                st.vk_wait_pct = 100.0 * (sys->gs.vk->wait_seconds - vk_wait) / span;
                st.vk_cpu_draws = count ? (double)(sys->gs.vk->cpu_prims - vk_cpu) / count : 0;
                vk_wait = sys->gs.vk->wait_seconds; vk_cpu = sys->gs.vk->cpu_prims;
            }
            sys->prof_gs = sys->prof_vu = sys->prof_frame = sys->prof_ee = sys->prof_iop = sys->prof_spu = 0;
            mark = now; count = 0; busy_ms = 0;
        }
        bool limit; { std::lock_guard<std::mutex> l(m); limit = st.limiter; }
        if (limit) {
            next += frame_time;
            const auto t = Clock::now();
            if (next > t) {   // a command wakes the thread early
                std::unique_lock<std::mutex> l(m);
                wake.wait_until(l, next, [&] { return quit || !commands.empty(); });
            } else if (t - next > std::chrono::milliseconds(50)) next = t;
        } else next = Clock::now();
    }
}
} // namespace app
