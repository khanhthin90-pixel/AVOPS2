// The threaded session, without Qt. Uses a synthetic BIOS image that only loops at the reset vector.
#include "../src/app/session.hpp"
#include <chrono>

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

int main() {
    const auto dir = std::filesystem::temp_directory_path();
    const auto good = dir / "avops2_session_bios.bin", bad = dir / "avops2_session_bad.bin";
    {
        std::vector<char> rom(4u << 20, 0);
        const unsigned loop = 0x0BF00000;   // j 0xBFC00000
        std::memcpy(rom.data(), &loop, 4);
        std::memcpy(rom.data() + 0x1000, "RESET", 5);
        std::ofstream(good, std::ios::binary).write(rom.data(), (std::streamsize)rom.size());
        std::ofstream(bad, std::ios::binary) << "not a bios";
    }
    {
        app::Session s;
        CHECK(!s.status().have_bios);
        CHECK(!s.load_bios(bad));
        CHECK(s.load_bios(good));
        CHECK(!s.load_bios(bad));
        CHECK(s.status().have_bios);
        s.set_limiter(false);
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while ((s.status().frames < 3 || s.status().samples < 1) && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(s.status().frames >= 3);
        CHECK(s.status().fps > 0 && s.status().frame_ms > 0);
        std::vector<ps2::u32> px; int w = 0, h = 0;
        CHECK(s.take_frame(px, w, h));
        CHECK(px.size() == (size_t)w * h && w > 0);
        std::vector<float> ms;
        s.take_frame_times(ms);
        CHECK(!ms.empty() && ms.size() <= 600 && ms.back() > 0);
        s.set_paused(true);
        const auto at = s.status().frames;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(s.status().frames == at);
        s.set_ee_jit(false);
        CHECK(!s.status().ee_jit);
        s.reset();
        CHECK(!s.status().paused);
        std::string error;
        CHECK(!s.insert_disc(dir / "no_such_disc.iso", error));
        CHECK(!error.empty());
    }
    std::filesystem::remove(good); std::filesystem::remove(bad);
    std::printf("%s\n", fails ? "session: FAILED" : "session: ok");
    return fails ? 1 : 0;
}
