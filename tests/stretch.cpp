// The stretched sound must have no gaps and no clicks when emulation runs slowly
#include "../src/app/stretch.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
int main() {
    int failed = 0;
    for (double speed : {0.17, 0.33, 0.6, 1.0}) {
        app::Stretch st;
        std::vector<std::int16_t> out, out_tick;
        double made = 0, phase = 0, want = 0;
        int gaps = 0, jump = 0;
        for (int tick = 0; tick < 600; tick++) {   // 10 s in 1/60 s steps
            made += 800 * speed;
            std::vector<std::int16_t> pcm;
            for (; made >= 1; made -= 1, phase += 2 * 3.14159265 * 440 / 48000) {
                const auto v = (std::int16_t)(10000 * std::sin(phase));
                pcm.push_back(v); pcm.push_back(v);
            }
            st.push(pcm.data(), pcm.size());
            want += 800;
            while (out.size() / 2 < want && st.pull(out)) {}
            if (tick > 120 && out.size() / 2 + 960 < want) { gaps++; want = out.size() / 2.0; }
        }
        for (size_t i = 2; i < out.size(); i += 2) jump = std::max(jump, std::abs(out[i] - out[i - 2]));
        std::printf("speed %.2f: out %.2f s, gaps %d, max step %d\n", speed, out.size() / 96000.0, gaps, jump);
        if (gaps || jump > 1500) failed = 1;   // a clean 440 Hz sine steps by at most about 576
    }
    return failed;
}
