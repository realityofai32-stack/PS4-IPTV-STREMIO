#include "film_table.h"

#include <cmath>
#include <cstdio>
#include <sstream>

#include "../../platform/log.h"

namespace bench {
    namespace film {

        namespace {
            constexpr int MOST_SOURCES = 100000;
        }

        // i18n-exempt-begin: a file's contents and the report
        bool parse(const std::string &text, const std::string &revision, Table &table, std::string &error) {
            table = Table();
            std::istringstream in(text);
            std::string row;
            int version = 0, rateN = 0, rateD = 0, n = 0;
            while (std::getline(in, row)) {
                n++;
                char word[64] = {};
                if (n == 1) {
                    if (std::sscanf(row.c_str(), "v7film %d %63s %d/%d %d", &version, word, &rateN, &rateD, &table.sources) != 5
                        || version != 1 || rateN <= 0 || rateD <= 0 || table.sources < 2 || table.sources > MOST_SOURCES) {
                        error = "not a film table";
                        return false;
                    }
                    table.revision = word;
                    if (table.revision != revision) {
                        error = "the table is of motion engines " + table.revision + ", this build has " + revision;
                        return false;
                    }
                    table.fps = (double) rateN / rateD;
                    table.pairs.resize((size_t) table.sources);
                    continue;
                }
                Scene s;
                int p = 0, a[10] = {};
                if (std::sscanf(row.c_str(), "scene %63s %d %d", word, &s.first, &s.count) == 3) {
                    s.name = word;
                    if (s.first < 0 || s.count < 2 || s.count > table.sources || s.first > table.sources - s.count) {
                        error = "a scene outside of the reel";
                        return false;
                    }
                    table.scenes.push_back(s);
                } else if (std::sscanf(row.c_str(), "pair %d %d %d %d %d %d %d %d %d %d %d", &p, &a[0], &a[1], &a[2], &a[3],
                                       &a[4], &a[5], &a[6], &a[7], &a[8], &a[9]) == 11 && p >= 0 && p < table.sources - 1) {
                    table.pairs[(size_t) p] = {true, {a[0], a[1], a[2], a[3], a[4] != 0}, {a[5], a[6], a[7], a[8], a[9] != 0}};
                } else if (!row.empty()) {
                    error = diag::format("line %d of the film table is wrong", n);
                    return false;
                }
            }
            if (n == 0 || table.scenes.empty()) {
                error = "an empty film table";
                return false;
            }
            return true;
        }

        Result judge(const Table &table, const std::vector<enhance::pairtrace::Note> &notes, double start) {
            using enhance::pairtrace::Shown;
            Result r;
            r.scenes.resize(table.scenes.size());
            for (const auto &note: notes) {
                const long at = std::lround((note.pairTime - start) * table.fps);
                if (at < 0 || at >= table.sources || !table.pairs[(size_t) at].known) {
                    r.unknown++;
                    continue;
                }
                size_t scene = 0;
                while (scene < table.scenes.size()
                       && (at < table.scenes[scene].first || at >= table.scenes[scene].first + table.scenes[scene].count)) {
                    scene++;
                }
                if (scene == table.scenes.size()) {
                    r.unknown++;
                    continue;
                }
                const Pair &p = table.pairs[(size_t) at];
                const bool made = note.shown == Shown::Native4 || note.shown == Shown::Selection;
                const Look &look = note.shown == Shown::Native4 ? p.native4 : p.selection;
                for (Seen *s: {&r.all, &r.scenes[scene]}) {
                    s->pictures++;
                    s->selection += note.shown == Shown::Selection;
                    s->native4 += note.shown == Shown::Native4;
                    s->repeated += note.shown == Shown::Repeated;
                    s->kept += note.shown == Shown::Kept;
                    s->faults += made && faulty(look);
                    s->bestFaults += faulty(p.selection);
                    s->native4Faults += faulty(p.native4);
                    s->psnr += made ? look.psnr / 10.0 : 0;
                }
            }
            return r;
        }

        std::string line(const std::string &name, const Seen &s) {
            const int made = s.selection + s.native4;
            return diag::format("%s: %d pictures, Selection %.1f %%, NATIVE4 %.1f %%, missed %d, kept at cuts %d; visible faults "
                          "%.1f %% (all by Selection %.1f %%, all by NATIVE4 %.1f %%); likeness %.1f dB", name.c_str(),
                          s.pictures, s.percent(s.selection), s.percent(s.native4), s.repeated, s.kept, s.percent(s.faults),
                          s.percent(s.bestFaults), s.percent(s.native4Faults), made > 0 ? s.psnr / made : 0.0);
        }
        // i18n-exempt-end
    }
}
