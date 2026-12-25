#include "core/Dedither.h"
#include "core/RowPool.h"

#include <cstring>

namespace wow
{
    namespace
    {
        constexpr uint32_t KeyTop = 0x5A;

        // the two colours no more than 0.2 apart by ScaleFX's own measure (compuphase's, the colours 0 to 1),
        // squared and in whole numbers
        bool Close(uint32_t p, uint32_t q)
        {
            const int pr = int((p >> 16) & 255), qr = int((q >> 16) & 255), s = pr + qr;
            const int dr = pr - qr, dg = int((p >> 8) & 255) - int((q >> 8) & 255), db = int(p & 255) - int(q & 255);
            return (1020 + s) * dr * dr + 2040 * dg * dg + (1530 - s) * db * db < 11938590;
        }
    }

    Dedither::Dedither(int threads) : pool(threads <= 0 ? RowPool::Shared() : std::make_shared<RowPool>(threads)) {}

    Dedither::~Dedither() = default;

    const uint32_t* Dedither::Apply(const uint32_t* source, int w, int h, int strength)
    {
        if (!source || w <= 0 || h <= 0) return nullptr;
        const int radius = std::clamp(strength, 1, 2);
        const size_t size = size_t(w) * size_t(h);
        const bool fresh = w != width || h != height || radius != made;
        if (fresh)
        {
            width = w;
            height = h;
            made = radius;
            last.assign(size, 0);
            out.assign(size, 0);
        }
        std::vector<uint8_t> changed(size_t(h), 0);
        for (int y = 0; y < h; y++)
        {
            const uint32_t* row = source + size_t(y) * size_t(w);
            uint32_t* kept = last.data() + size_t(y) * size_t(w);
            if (!fresh && std::memcmp(row, kept, size_t(w) * 4) == 0) continue;
            std::memcpy(kept, row, size_t(w) * 4);
            changed[size_t(y)] = 1;
        }
        std::vector<int> rows;
        for (int y = 0, to = -1, k = 0; y < h; y++)
        {
            for (; k < h && k <= y + radius; k++) if (changed[size_t(k)]) to = k + radius;
            if (y <= to) rows.push_back(y);
        }

        // how much each place counts: 256 x e^-(distance squared / (radius squared + 0.5))
        static constexpr int Weights[2][3][3] = {
            { { 256, 131, 0 }, { 131, 67, 0 }, { 0, 0, 0 } },
            { { 256, 205, 105 }, { 205, 164, 84 }, { 105, 84, 43 } },
        };
        const auto& weights = Weights[radius - 1];
        pool->For(int(rows.size()), [&](int n) {
            const int y = rows[size_t(n)];
            uint32_t* to = out.data() + size_t(y) * size_t(w);
            for (int x = 0; x < w; x++)
            {
                const uint32_t c = last[size_t(y) * size_t(w) + size_t(x)];
                to[x] = c;
                if ((c >> 24) == KeyTop) continue;
                uint32_t r = 0, g = 0, b = 0, total = 0;
                bool mixed = false;
                for (int j = -radius; j <= radius; j++)
                {
                    const uint32_t* row = last.data() + size_t(std::clamp(y + j, 0, h - 1)) * size_t(w);
                    for (int i = -radius; i <= radius; i++)
                    {
                        const uint32_t q = row[std::clamp(x + i, 0, w - 1)];
                        if (q != c)
                        {
                            if ((q >> 24) == KeyTop || !Close(c, q)) continue;
                            mixed = true;
                        }
                        const uint32_t k = uint32_t(weights[j < 0 ? -j : j][i < 0 ? -i : i]);
                        r += k * ((q >> 16) & 255);
                        g += k * ((q >> 8) & 255);
                        b += k * (q & 255);
                        total += k;
                    }
                }
                if (mixed) to[x] = (c & 0xFF000000u) | ((r + total / 2) / total) << 16 | ((g + total / 2) / total) << 8 | ((b + total / 2) / total);
            }
        });
        return out.data();
    }
}
