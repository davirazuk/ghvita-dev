#pragma once
#include <stdbool.h>
#include <stddef.h>

// The browser edition's ZIP unpacking (zlib, no libarchive): stored and deflated files, paths kept inside dir.
bool web_zip_extract(const char * file, const char * dir, char * err, size_t err_size);
