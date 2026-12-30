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
 * @return true if the target now holds the content; false if it was left as it was, except for
 * a file that belongs to another user, which a failed write may have changed.
 * @attention a concurrent reader never sees a cut-off file, except for a file that belongs to
 * another user: that one is written in place with overwrite_file() to keep its owner.
 */
auto replace_file(const std::filesystem::path &path, const std::string &content) -> bool;

/**
 * @brief writes over an existing file in place, without emptying or cutting it.
 *
 * The content is written from the start of the file; a shorter content is followed by spaces up
 * to the old length. A concurrent reader therefore never sees an empty file, which it would take
 * for a file without data, and a crash after the write leaves the content plus whitespace.
 *
 * @param path the file to write; it must exist.
 * @param content the new content of the file, for which trailing whitespace is harmless.
 * @return true if the file now holds the content, followed by spaces if it was longer before.
 * @attention a reader may see a mix of old and new content while the write runs; for an edit
 * that keeps the length, that mix can be well-formed.
 */
auto overwrite_file(const std::filesystem::path &path, const std::string &content) -> bool;

#endif // FILE_REPLACE_H
