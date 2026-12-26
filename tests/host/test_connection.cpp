// UI5: Settings > Internet speed: what V7 fetches by itself, and that older files and builds keep their meaning.

#include "check.h"
#include "../../src/network/connection.h"
#include "../../src/storage/settings_store.h"

using connection::Choice;
using images::Ahead;

TEST(connection_rules) {
    const connection::Rules before = connection::rulesOf(Choice::Auto);      // V7 as it was before the choice
    CHECK(before.ahead && before.pictures == 3 && before.nearRows && !before.small && before.listsAge == 1);
    CHECK(before.films == StabilityPreset::Balanced && before.first == Ahead::Speed::Unknown && before.most == Ahead::Speed::Fast);
    const connection::Rules slow = connection::rulesOf(Choice::Slow);
    CHECK(!slow.ahead && !slow.nearRows && slow.small && slow.pictures < before.pictures && slow.listsAge > 1);
    CHECK(slow.films == StabilityPreset::MaxStability);
}

TEST(connection_limits_what_is_fetched_ahead) {
    Ahead a;
    a.setLimits(Ahead::Speed::Good, Ahead::Speed::Fast);
    CHECK(a.pace().together == 2);                               // Fast: does not wait for the first pictures
    for (int i = 0; i < 5; i++) a.took(60 * 1024, 0.05);
    CHECK(a.speed() == Ahead::Speed::Fast && a.pace().posters > Ahead::paceOf(Ahead::Speed::Good).posters);
    a.setLimits(Ahead::Speed::Unknown, Ahead::Speed::Fair);      // Medium: the same quick line, held back
    CHECK(a.speed() == Ahead::Speed::Fast && a.used() == Ahead::Speed::Fair && a.pace().together == 1);
    for (int i = 0; i < 9; i++) a.took(60 * 1024, 5);
    CHECK(a.used() == Ahead::Speed::Slow);                       // measured slower than the choice: the slower counts
}

TEST(connection_small_posters) {
    using connection::smallPoster;
    CHECK(smallPoster("https://image.tmdb.org/t/p/w600_and_h900_bestv2/a.jpg") == "https://image.tmdb.org/t/p/w342/a.jpg");
    CHECK(smallPoster("https://image.tmdb.org/t/p/original/a.jpg") == "https://image.tmdb.org/t/p/w342/a.jpg");
    CHECK(smallPoster("https://image.tmdb.org/t/p/w185/a.jpg") == "https://image.tmdb.org/t/p/w185/a.jpg");
    CHECK(smallPoster("https://image.tmdb.org/t/p/") == "https://image.tmdb.org/t/p/");
    CHECK(smallPoster("http://panel.example/w600/a.jpg") == "http://panel.example/w600/a.jpg");
}

TEST(connection_is_kept_and_older_files_stay_as_they_were) {
    SettingsStore s("/nonexistent");
    std::string error;
    CHECK(s.deserialize(s.serialize(), &error) && s.get().connection == Choice::Auto);
    for (int i = 0; i < connection::CHOICES; i++) {
        s.get().connection = (Choice) i;
        const std::string text = s.serialize();
        SettingsStore t("/nonexistent");
        CHECK(t.deserialize(text, &error) && t.get().connection == (Choice) i);
        CHECK(t.serialize() == text);
    }
    s.get().connection = Choice::Slow;
    std::string text = s.serialize();
    const size_t at = text.find("\"connection\"");
    CHECK(at != std::string::npos);
    std::string unknown = text;
    unknown.replace(unknown.find("slow", at), 4, "warp");
    SettingsStore t("/nonexistent");
    CHECK(t.deserialize(unknown, &error) && t.get().connection == Choice::Auto);
    // a file written before the choice existed
    text.replace(at, std::string("\"connection\"").size(), "\"other\"");
    CHECK(t.deserialize(text, &error) && t.get().connection == Choice::Auto && t.get().loadImages);
}
