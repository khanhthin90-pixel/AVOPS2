// Time stretch (WSOLA) for 48 kHz stereo: when emulation is slower than real time, the sound is played
// slower at the same pitch instead of being cut by gaps. The tempo follows how full the input queue is.
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace app {
class Stretch {
public:
    static constexpr int HOP = 960, SEARCH = 480, TARGET = 4800, RESERVE = 2240;   // frames

    void clear() { in.clear(); nominal = 0; prev = -1; }
    void push(const std::int16_t* pcm, size_t samples) {
        in.insert(in.end(), pcm, pcm + samples);
        if (frames() > 24000) {   // far ahead of the speaker (running fast): drop the oldest
            const int drop = frames() - TARGET;
            in.erase(in.begin(), in.begin() + drop * 2);
            nominal = 0; prev = -1;
        }
    }
    // Appends HOP frames to out; false if more input is needed first
    bool pull(std::vector<std::int16_t>& out) {
        if (prev < 0) {   // start: wait for some reserve
            if (frames() < RESERVE + TARGET / 4) return false;
            prev = 0; nominal = HOP;
            out.insert(out.end(), in.begin(), in.begin() + HOP * 2);
            return true;
        }
        const int at = (int)nominal, next = prev + HOP;   // next: how the last piece would go on by itself
        if (std::max(at + SEARCH, next) + HOP > frames()) return false;
        int best = at;
        double score = -1e30;
        for (int p = std::max(0, at - SEARCH); p <= at + SEARCH; p++) {
            double xy = 0, yy = 1;
            for (int i = 0; i < HOP; i += 4) {
                const double x = mono(next + i), y = mono(p + i);
                xy += x * y; yy += y * y;
            }
            const double s = xy * (xy < 0 ? -xy : xy) / yy;
            if (s > score || (s == score && p == next)) { score = s; best = p; }
        }
        for (int i = 0; i < HOP; i++) {
            const int w = i * 256 / HOP;
            for (int c = 0; c < 2; c++)
                out.push_back((std::int16_t)((in[(next + i) * 2 + c] * (256 - w) + in[(best + i) * 2 + c] * w) / 256));
        }
        prev = best;
        const double tempo = std::clamp((double)(frames() - at - RESERVE) / TARGET, 0.05, 1.15);
        nominal += HOP * tempo;
        const int drop = std::max(0, std::min(prev, (int)nominal - SEARCH));
        in.erase(in.begin(), in.begin() + drop * 2);
        prev -= drop; nominal -= drop;
        return true;
    }
private:
    std::vector<std::int16_t> in;
    double nominal = 0;
    int prev = -1;
    int frames() const { return (int)(in.size() / 2); }
    int mono(int f) const { return in[f * 2] + in[f * 2 + 1]; }
};
} // namespace app
