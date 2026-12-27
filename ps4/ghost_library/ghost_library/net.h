// PS4 HTTP layer (sceHttp). Console-only: not part of the native tests.
#pragma once
#include <stdint.h>
#include <functional>
#include <string>

namespace net {
bool init();
// The last SCE error code of a failed request (0 if none), for diagnostics shown to the user.
int last_error();
void shutdown();
// GET into memory. Returns the HTTP status, or -1 when the request could not be made.
int get(const std::string &url, std::string &body, uint64_t maxBytes);
// POST a JSON body (used for "Ask AI YoungBoy"). Returns the HTTP status, or -1 when the request could not be made.
int post(const std::string &url, const std::string &json, std::string &body, uint64_t maxBytes);
// Download to a file. resumeFrom > 0 asks the server for the rest (Range) and appends. progress returns false to cancel.
// Returns the HTTP status (200/206 on success) or -1 on transport/file error.
int download(const std::string &url, const std::string &dst, uint64_t resumeFrom, const std::function<bool(uint64_t done, uint64_t total)> &progress);
}  // namespace net
