// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file playlist.cpp
 * Playlists of the Mediaplayer
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

#include "../logger.h"
#include "playlist.h"

/**
 * Check, if a file is a m3u or m3u8 playlist (by its extension)
 *
 * @param name     file name
 */
bool cPlaylist::IsPlaylist(const char *name)
{
	const char *extension = strrchr(name, '.');

	return extension && (!strcasecmp(extension, ".m3u") || !strcasecmp(extension, ".m3u8"));
}

/**
 * Get the playlists in a folder
 *
 * @param folder   the folder
 *
 * @return         the file names (sorted)
 */
std::vector<std::string> cPlaylist::List(const std::string &folder)
{
	std::vector<std::string> names;

	DIR *dir = opendir(folder.c_str());
	if (!dir) {
		LOGERROR("mediaplayer: %s: can't read the playlists in %s: %m", __FUNCTION__, folder.c_str());
		return names;
	}

	while (struct dirent *entry = readdir(dir)) {
		if (entry->d_name[0] != '.' && IsPlaylist(entry->d_name))
			names.push_back(entry->d_name);
	}
	closedir(dir);

	std::sort(names.begin(), names.end());

	return names;
}

/**
 * Read all lines of a playlist
 *
 * The byte order mark of UTF-8 and the line endings of DOS are removed.
 *
 * @param path     path of the playlist
 *
 * @return         the lines (empty, if the playlist can't be read)
 */
std::vector<std::string> cPlaylist::ReadLines(const std::string &path)
{
	std::vector<std::string> lines;
	std::ifstream file(path);
	std::string line;

	while (std::getline(file, line)) {
		if (lines.empty() && !line.compare(0, 3, "\xEF\xBB\xBF"))
			line.erase(0, 3);
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		lines.push_back(line);
	}

	return lines;
}

/**
 * Read the entries of a playlist
 *
 * @param path     path of the playlist
 *
 * @return         the files (full paths) and urls
 */
std::vector<std::string> cPlaylist::Read(const std::string &path)
{
	std::vector<std::string> entries;

	if (access(path.c_str(), R_OK) < 0) {
		LOGERROR("mediaplayer: %s: can't read the playlist %s: %m", __FUNCTION__, path.c_str());
		return entries;
	}

	// relative paths are relative to the folder of the playlist
	std::string folder = path.substr(0, path.find_last_of('/') + 1);

	for (std::string &line : ReadLines(path)) {
		if (!IsEntry(line))
			continue;
		if (line[0] != '/' && line.find("://") == std::string::npos)
			line = folder + line;
		entries.push_back(line);
	}

	return entries;
}

/**
 * Add files to a playlist
 *
 * A new playlist is created.
 *
 * @param path     path of the playlist
 * @param files    the files (full paths)
 *
 * @return         false, if the playlist can't be written
 */
bool cPlaylist::Add(const std::string &path, const std::vector<std::string> &files)
{
	struct stat sb;
	bool created = stat(path.c_str(), &sb) < 0;

	FILE *file = fopen(path.c_str(), "a");
	if (!file) {
		LOGERROR("mediaplayer: %s: can't write the playlist %s: %m", __FUNCTION__, path.c_str());
		return false;
	}

	if (created)
		fprintf(file, "#EXTM3U\n");
	for (const std::string &name : files)
		fprintf(file, "%s\n", name.c_str());

	return fclose(file) == 0;
}

/**
 * Remove an entry of a playlist
 *
 * The \#EXTINF tag in front of the entry is removed, too.
 *
 * @param path     path of the playlist
 * @param index    index of the entry (see Read())
 *
 * @return         false, if the playlist can't be written or has no such entry
 */
bool cPlaylist::Remove(const std::string &path, size_t index)
{
	std::vector<std::string> lines = ReadLines(path);

	size_t entry = 0;
	size_t line = 0;
	for (; line < lines.size(); line++) {
		if (IsEntry(lines[line]) && entry++ == index)
			break;
	}
	if (line == lines.size())
		return false;

	size_t first = line;
	if (first > 0 && !lines[first - 1].compare(0, 8, "#EXTINF:"))
		first--;
	lines.erase(lines.begin() + first, lines.begin() + line + 1);

	std::string tmpName = path + ".tmp";
	{
		std::ofstream file(tmpName, std::ios::trunc);
		for (const std::string &text : lines)
			file << text << '\n';

		file.flush();
		if (!file)
			return false;
	}

	return rename(tmpName.c_str(), path.c_str()) == 0;
}

/**
 * Read the folders of the mediaplayer menu
 *
 * Each line is "name = path" or only the path (the name is the last part of the
 * path). Empty lines, lines starting with '#' and relative paths are ignored.
 *
 * @param path     path of the file (e.g. folders.conf in the config directory of the plugin)
 *
 * @return         the folders
 */
std::vector<sMediaFolder> ReadMediaFolders(const std::string &path)
{
	auto trim = [](std::string s) {
		s.erase(0, s.find_first_not_of(" \t"));
		s.erase(s.find_last_not_of(" \t") + 1);
		return s;
	};
	std::vector<sMediaFolder> folders;

	for (const std::string &line : cPlaylist::ReadLines(path)) {
		std::string text = trim(line);
		if (text.empty() || text[0] == '#')
			continue;

		size_t equal = text.find('=');
		sMediaFolder folder;
		folder.path = trim(equal == std::string::npos ? text : text.substr(equal + 1));
		while (folder.path.size() > 1 && folder.path.back() == '/')
			folder.path.pop_back();
		if (folder.path.empty() || folder.path[0] != '/')
			continue;

		folder.name = equal == std::string::npos ? "" : trim(text.substr(0, equal));
		if (folder.name.empty())
			folder.name = folder.path.substr(folder.path.find_last_of('/') + 1);
		folders.push_back(folder);
	}

	return folders;
}
