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
 * @attention a concurrent reader never sees a cut-off file.
 */
auto replace_file(const std::filesystem::path &path, const std::string &content) -> bool;

#endif // FILE_REPLACE_H
