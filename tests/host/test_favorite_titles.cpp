// Favorites of the Stremio source that no loaded list has (app/favorite_titles.h).

#include "check.h"
#include "../../src/app/favorite_titles.h"
#include "../../src/iptv/stremio.h"

using namespace iptv;

namespace {
    Series show(const std::string &id, const std::string &name, const std::string &category) {
        Series s = favtitles::title((const Series *) nullptr, id, name, "https://img.example.com/" + id);
        s.categoryId = category;
        return s;
    }

    SeriesCatalog listed(std::vector<Category> categories, std::vector<Series> items) {
        SeriesCatalog c;
        c.prepare(std::move(categories), std::move(items));
        return c;
    }

    const Category LIBRARY{"library/series", "Library", ""};

    SeriesCatalog joined(const SeriesCatalog &list, const std::vector<Series> &titles, size_t most = 100) {
        favtitles::Joined<Series> j = favtitles::join(list, titles, LIBRARY, most);
        SeriesCatalog c = listed(j.categories, j.items);
        c.shareCategory(LIBRARY, j.library);
        return c;
    }
}

TEST(favorites_no_list_has_are_shown_too) {
    // the owner's case: three favorites, one of them in the lists
    const std::set<std::string> favorites = {"tt1", "tt7", "tt8"};
    const SeriesCatalog list = listed({{"a", "A", ""}}, {show("tt1", "One", "a"), show("tt2", "Two", "a")});
    CHECK_EQ(list.favorites(favorites).size(), (size_t) 1);
    CHECK(favtitles::lacking(list, favorites) == (std::vector<std::string>{"tt7", "tt8"}));

    const SeriesCatalog all = joined(list, {show("tt7", "Seven", ""), show("tt8", "Eight", "")});
    CHECK(favtitles::lacking(all, favorites).empty());
    CHECK_EQ(all.favorites(favorites).size(), (size_t) 3);
    // the titles shown keep their places; the new ones are in the library, never "uncategorized", and are found
    CHECK_EQ(all.indexOf("tt1"), 0);
    CHECK_EQ(all.indexOf("tt2"), 1);
    CHECK_EQ(all.find("tt8")->title, std::string("Eight"));
    CHECK_EQ(all.find("tt8")->cover, std::string("https://img.example.com/tt8"));
    CHECK_EQ(all.categories().size(), (size_t) 2);
    CHECK_EQ(all.categories()[0].id, LIBRARY.id);
    CHECK_EQ(all.inCategory(LIBRARY.id).size(), (size_t) 2);
    CHECK_EQ(all.inCategory("a").size(), (size_t) 2);
    CHECK_EQ(all.search("seven").size(), (size_t) 1);
}

TEST(favorites_join_the_library_there_is_and_get_their_names) {
    // the account's library is listed already, with a title of an add-on's list in it and one without a name (sent so
    // by V7 before)
    SeriesCatalog list = listed({LIBRARY, {"a", "A", ""}}, {show("tt1", "One", "a"), show("tt5", "", LIBRARY.id), show("tt6", "tt6", "a")});
    list.shareCategory(LIBRARY, {"tt5", "tt1"});
    const std::set<std::string> favorites = {"tt1", "tt5", "tt6", "tt9"};
    CHECK(favtitles::lacking(list, favorites) == (std::vector<std::string>{"tt5", "tt6", "tt9"}));
    Series named = show("tt5", "Five", "");
    const SeriesCatalog all = joined(list, {named, show("tt6", "Six", ""), show("tt9", "Nine", ""), show("tt9", "Again", "")});
    CHECK(favtitles::lacking(all, favorites).empty());
    CHECK_EQ(all.size(), (size_t) 4);
    CHECK_EQ(all.indexOf("tt5"), 1);
    CHECK_EQ(all.find("tt5")->title, std::string("Five"));
    CHECK_EQ(all.find("tt6")->categoryId, std::string("a"));
    CHECK_EQ(all.find("tt9")->title, std::string("Nine"));
    CHECK_EQ(all.categories().size(), (size_t) 2);
    CHECK_EQ(all.inCategory(LIBRARY.id).size(), (size_t) 4);     // tt5, tt6, tt9 and tt1, which stays in it

    // a title with its name is left as its add-on lists it; a full list takes no new one
    favtitles::Joined<Series> j = favtitles::join(all, {show("tt1", "Other", ""), show("tt10", "Ten", "")}, LIBRARY, 4);
    CHECK_EQ(j.changed, 0);
    CHECK_EQ(j.items[0].title, std::string("One"));
    CHECK_EQ(j.items.size(), (size_t) 4);
}

TEST(favorites_movie_details_carry_the_name) {
    MovieInfo info;
    CHECK(stremio::parseMovieMeta("{\"meta\":{\"id\":\"tt3\",\"type\":\"movie\",\"name\":\"Three\"}}", info));
    CHECK_EQ(info.name, std::string("Three"));
    CHECK(favtitles::named(info.name, "tt3") && !favtitles::named("tt3", "tt3") && !favtitles::named("", "tt3"));
}
