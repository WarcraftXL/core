// SPDX-License-Identifier: GPL-3.0-or-later
// wxl-patch-archive-limit-test.exe: the most patches the client's archive handle table holds, exactly (one more
// overflows it), the alternate locales, and the list cut to them in the client's order.

#include "runtime/archives/PatchArchiveLimit.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

    namespace limit = wxl::runtime::archives::patchlimit;

    /// The slots OpenArchives writes for `patches` opened patches, every alternate opening (the most it can take).
    uint32_t SlotsWritten(uint32_t patches, const limit::Reserve& reserve)
    {
        return patches + (reserve.baseAlternate ? 1 : 0) + (reserve.alternateChains ? patches : 0) + limit::kBaseArchives +
               (reserve.streaming ? limit::kStreamingArchives : 0);
    }

    void Caps()
    {
        // 36 patches without alternate.MPQ nor streaming
        CHECK(limit::Cap({}) == 36);
        // Every reserve: the cap fills at most 64 slots, one more patch overflows.
        for (int mask = 0; mask < 8; ++mask)
        {
            limit::Reserve r;
            r.streaming       = (mask & 1) != 0;
            r.baseAlternate   = (mask & 2) != 0;
            r.alternateChains = (mask & 4) != 0 || r.baseAlternate;
            const uint32_t cap = limit::Cap(r);
            std::printf("     streaming %d, alternate.MPQ %d, chains %d: %u patches\n", r.streaming, r.baseAlternate,
                        r.alternateChains, cap);
            CHECK(SlotsWritten(cap, r) <= limit::kHandleSlots && SlotsWritten(cap + 1, r) > limit::kHandleSlots);
        }
    }

    void Locales()
    {
        // the four alternate locales, any case
        CHECK(limit::AlternateLocale("zhCN") && limit::AlternateLocale("enTW") && limit::AlternateLocale("ZHtw"));
        // no other locale
        CHECK(!limit::AlternateLocale("frFR") && !limit::AlternateLocale("zhCNx") && !limit::AlternateLocale("zh") &&
              !limit::AlternateLocale(nullptr));
    }

    /// The list as the client opens it: the last entry first. Five for three: the first two leave, in their order.
    void Truncation()
    {
        const char* list[] = { "Data\\Patch-Z.MPQ", "Data\\Patch-Y.MPQ", "Data\\patch-3.MPQ", "Data\\patch-2.MPQ",
                               "Data\\patch.MPQ" };
        // two of five left out for three slots
        CHECK(limit::Truncate(list, 5, 3) == 2);
        // the three opened first are kept, in their order
        CHECK(!std::strcmp(list[0], "Data\\patch-3.MPQ") && !std::strcmp(list[1], "Data\\patch-2.MPQ") &&
              !std::strcmp(list[2], "Data\\patch.MPQ"));
        // the two of highest priority follow them, in their order
        CHECK(!std::strcmp(list[3], "Data\\Patch-Z.MPQ") && !std::strcmp(list[4], "Data\\Patch-Y.MPQ"));
        // nothing left out under the cap
        CHECK(limit::Truncate(list, 3, 3) == 0 && limit::Truncate(list, 2, 3) == 0);
    }
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Caps();
    Locales();
    Truncation();
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
