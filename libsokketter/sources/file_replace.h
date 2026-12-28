#ifndef FILE_REPLACE_H
#define FILE_REPLACE_H

#pragma once

#include <filesystem>
#include <string>

/**
 * @brief writes a file completely or not at all.
 *
 * The content goes to a temporary file next to the target, which is then renamed over it. The
 * folder is created if needed.
 *
 * @param path the file to replace.
 * @param content the new content of the file.
 * @return true if the target now holds the content; false if it was left as it was.
 * @attention a concurrent reader never sees a cut-off file, except for a file that belongs to
 * another user: that one is written in place with overwrite_file() to keep its owner.
 */
auto replace_file(const std::filesystem::path &path, const std::string &content) -> bool;

/**
 * @brief writes over an existing file in place, without emptying it first.
 *
 * The content is written from the start of the file, and the file is cut to its length only
 * afterwards. A concurrent reader therefore sees the old content, a mix of old and new, or the
 * new content, but never an empty file, which a reader would take for a file without data.
 *
 * @param path the file to write; it must exist.
 * @param content the new content of the file.
 * @return true if the file now holds exactly the content.
 */
auto overwrite_file(const std::filesystem::path &path, const std::string &content) -> bool;

#endif // FILE_REPLACE_H
