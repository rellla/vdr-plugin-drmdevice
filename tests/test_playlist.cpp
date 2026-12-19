/**
 * @file test_playlist.cpp
 * Unit tests for cPlaylist
 *
 * @license{AGPL-3.0-or-later}
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <fstream>
#include <string>
#include <unistd.h>

#include "../mediaplayer/playlist.h"

/**
 * Temporary playlist, which is removed at the end of a test
 */
class cTmpPlaylist {
public:
	explicit cTmpPlaylist(const std::string &content = "") : m_name("/tmp/test_playlist_" + std::to_string(getpid()) + ".m3u") {
		std::remove(m_name.c_str());
		if (!content.empty())
			std::ofstream(m_name) << content;
	}
	~cTmpPlaylist() { std::remove(m_name.c_str()); }
	const std::string &Name(void) const { return m_name; }
	std::string Content(void) const {
		std::ifstream file(m_name);
		return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	}
private:
	std::string m_name;
};

TEST_CASE("cPlaylist - IsPlaylist", "[playlist]") {
	REQUIRE(cPlaylist::IsPlaylist("music.m3u"));
	REQUIRE(cPlaylist::IsPlaylist("/video/List.M3U8"));
	REQUIRE_FALSE(cPlaylist::IsPlaylist("music.m3u.bak"));
	REQUIRE_FALSE(cPlaylist::IsPlaylist("music.mp3"));
}

TEST_CASE("cPlaylist - Read", "[playlist]") {
	cTmpPlaylist tmp("\xEF\xBB\xBF#EXTM3U\r\n#EXTINF:123,Title\r\n/music/a.mp3\r\n\r\nsub/b.flac\nhttp://radio/stream\n");

	auto entries = cPlaylist::Read(tmp.Name());
	REQUIRE(entries.size() == 3);
	REQUIRE(entries[0] == "/music/a.mp3");
	REQUIRE(entries[1] == "/tmp/sub/b.flac");          // relative to the folder of the playlist
	REQUIRE(entries[2] == "http://radio/stream");

	REQUIRE(cPlaylist::Read("/tmp/does_not_exist.m3u").empty());
}

TEST_CASE("cPlaylist - Add", "[playlist]") {
	cTmpPlaylist tmp;

	REQUIRE(cPlaylist::Add(tmp.Name(), { "/music/a.mp3" }));
	REQUIRE(cPlaylist::Add(tmp.Name(), { "/music/b.mp3", "/music/c.mp3" }));
	REQUIRE(tmp.Content() == "#EXTM3U\n/music/a.mp3\n/music/b.mp3\n/music/c.mp3\n");
}

TEST_CASE("cPlaylist - Remove", "[playlist]") {
	cTmpPlaylist tmp("#EXTM3U\n#EXTINF:1,A\n/music/a.mp3\n#EXTINF:2,B\n/music/b.mp3\n/music/c.mp3\n");

	REQUIRE(cPlaylist::Remove(tmp.Name(), 1));
	REQUIRE(tmp.Content() == "#EXTM3U\n#EXTINF:1,A\n/music/a.mp3\n/music/c.mp3\n");

	REQUIRE(cPlaylist::Remove(tmp.Name(), 1));
	REQUIRE(tmp.Content() == "#EXTM3U\n#EXTINF:1,A\n/music/a.mp3\n");

	REQUIRE_FALSE(cPlaylist::Remove(tmp.Name(), 5));
}

TEST_CASE("ReadMediaFolders", "[playlist]") {
	cTmpPlaylist file("# comment\n"
	                  "Music = /storage/music/\n"
	                  "/storage/pictures\n"
	                  "\n"
	                  "relative = music\n"
	                  "  Photos 2026  =  /storage/photos  \r\n");
	std::vector<sMediaFolder> folders = ReadMediaFolders(file.Name());

	REQUIRE(folders.size() == 3);
	REQUIRE(folders[0].name == "Music");
	REQUIRE(folders[0].path == "/storage/music");
	REQUIRE(folders[1].name == "pictures");
	REQUIRE(folders[1].path == "/storage/pictures");
	REQUIRE(folders[2].name == "Photos 2026");
	REQUIRE(folders[2].path == "/storage/photos");
	REQUIRE(ReadMediaFolders("/nonexistent/folders.conf").empty());
}
