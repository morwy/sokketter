#ifndef FILE_REPLACE_H
#define FILE_REPLACE_H

#pragma once

#include <filesystem>
#include <string>

/**
 * @brief writes a file completely or not at all: the content goes to a temporary file next to
 * the target, which is then renamed over it.
 * @return true if the target now holds the content.
 * @attention a concurrent reader never sees a cut-off file.
 */
auto replace_file(const std::filesystem::path &path, const std::string &content) -> bool;

#endif // FILE_REPLACE_H
