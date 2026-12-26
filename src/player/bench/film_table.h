// UI5: what a viewer sees of the Validation's film reels (tests/v7-film). Real film and sport scenes were shot at 59.94
// pictures a second; a reel has every second or third of them, so the real pictures between its sources exist. The PC
// makes every one of them with both motion engines (the player's own code, the reel's own decoded pictures), compares
// them with the real ones and writes the scores of every pair into the reel's table (tests/v7-film/table.py). The console
// plays the reel as a film, notes which engine drew each picture and which were missed (enhance/pair_trace.h), and the
// two together say how each scene looked. The engines make the same pictures on the console as on the PC (its bytes are
// compared by the capture steps and gpu-auto-check), so the scores hold for it. A table of another revision of the
// engines is refused.
#ifndef PS4IPTV_PLAYER_BENCH_FILM_TABLE_H
#define PS4IPTV_PLAYER_BENCH_FILM_TABLE_H

#include <string>
#include <vector>

#include "../enhance/pair_trace.h"

namespace bench {
    namespace film {

        struct Look {               // the worst of the pair's made pictures
            int torn = 0;           // torn edges: pixels in a million with a sharp edge no real picture has near there
            int unexplained = 0;    // 1/100 % of the 8x8 blocks: wrong, and like neither source (holes, shreds)
            int broken = 0;         // 1/100 % of the blocks: wrong
            int psnr = 0;           // 1/10 dB, the mean of its pictures
            bool refused = false;   // the engine shows a source instead (a cut)
        };

        // a fault a viewer can see in a picture that is on screen for 1/60 s among good ones; from looking at the clips
        // of tests/v7-film (what lies under both was not found on the full size picture)
        constexpr int TORN_SEEN = 100, UNEXPLAINED_SEEN = 200;

        inline bool faulty(const Look &l) { return !l.refused && (l.torn >= TORN_SEEN || l.unexplained >= UNEXPLAINED_SEEN); }

        struct Scene {
            std::string name;
            int first = 0, count = 0;   // its sources in the reel
        };

        struct Pair {
            bool known = false;         // false: across two scenes, or not in the table
            Look native4, selection;
        };

        struct Table {
            std::string revision;       // of the motion engines
            double fps = 0;
            int sources = 0;
            std::vector<Scene> scenes;
            std::vector<Pair> pairs;    // by the number of their first source
        };

        // false: `error` says why
        bool parse(const std::string &text, const std::string &revision, Table &table, std::string &error);

        struct Seen {
            int pictures = 0;                       // between two sources of a scene
            int selection = 0, native4 = 0, repeated = 0, kept = 0;
            int faults = 0;                         // made pictures with a visible fault, as drawn here
            int bestFaults = 0, native4Faults = 0;  // ... had Selection / NATIVE4's engine made all of them
            double psnr = 0;                        // the sum over the made ones, dB

            double percent(int n) const { return pictures > 0 ? 100.0 * n / pictures : 0; }
        };

        struct Result {
            Seen all;
            std::vector<Seen> scenes;   // as Table::scenes
            int unknown = 0;            // notes outside of the table's pairs
        };

        // start: the media time of the reel's first picture
        Result judge(const Table &table, const std::vector<enhance::pairtrace::Note> &notes, double start = 0);

        std::string line(const std::string &name, const Seen &s);   // one line of the report
    }
}

#endif // PS4IPTV_PLAYER_BENCH_FILM_TABLE_H
