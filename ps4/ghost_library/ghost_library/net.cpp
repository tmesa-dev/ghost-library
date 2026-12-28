#include "net.h"

#include <new>
#include <stdio.h>
#include <string.h>

#include <orbis/Http.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>
#include <orbis/Sysmodule.h>

#define HTTP_USER_AGENT "GhostLibrary/1.0 (PLAYSTATION 4)"
#define NET_POOLSIZE (256 * 1024)   // the DNS resolver and sockets allocate from this pool; 4 KB was far too small

// The OpenOrbis header declares this function without parameters; the real signature is (id, bytes).
extern "C" int ghostSetHeaderMax(int id, uint64_t bytes) __asm__("sceHttpSetResponseHeaderMaxSize");
namespace net {
static int g_lastErr = 0;
int last_error() { return g_lastErr; }
static int g_netMem = 0, g_httpCtx = 0, g_sslCtx = 0;
static bool g_ready = false;

#ifdef GHOST_INSECURE_TLS
// Off by default: certificate errors are NOT ignored. Enable only for a private test server with a self-signed cert.
static int skipSsl(int, unsigned int, void *const[], int, void *) { return 1; }
#endif

bool init() {
    if (g_ready) return true;
    if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET) < 0) return false;
    if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP) < 0) return false;
    if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL) < 0) return false;
    sceNetInit();
    int r = sceNetPoolCreate("ghostNetPool", NET_POOLSIZE, 0);
    if (r < 0) return false;
    g_netMem = r;
    r = sceSslInit(SSL_POOLSIZE);
    if (r < 0) return false;
    g_sslCtx = r;
    r = sceHttpInit(g_netMem, g_sslCtx, LIBHTTP_POOLSIZE);
    if (r < 0) return false;
    g_httpCtx = r;
    g_ready = true;
    return true;
}

void shutdown() {
    if (!g_ready) return;
    sceHttpTerm(g_httpCtx);
    sceSslTerm();
    sceNetPoolDestroy(g_netMem);
    g_ready = false;
}

struct Req {
    int tpl = 0, conn = 0, req = 0;
    ~Req() {
        if (req > 0) sceHttpDeleteRequest(req);
        if (conn > 0) sceHttpDeleteConnection(conn);
        if (tpl > 0) sceHttpDeleteTemplate(tpl);
    }
};

static int open(Req &r, const std::string &url, uint64_t rangeFrom, int method = ORBIS_METHOD_GET, const std::string *body = nullptr) {
    if (!g_ready) return -1;
    r.tpl = sceHttpCreateTemplate(g_httpCtx, HTTP_USER_AGENT, ORBIS_HTTP_VERSION_1_1, 1);
    if (r.tpl < 0) { g_lastErr = r.tpl; return -1; }
#ifdef GHOST_INSECURE_TLS
    sceHttpsSetSslCallback(r.tpl, skipSsl, NULL);
#endif
    ghostSetHeaderMax(r.tpl, 256 * 1024);   // GitHub redirects to a ~1 KB signed URL: the default header limit gives error 0x80431073 (TOO_LARGE_RESPONSE_HEADER)
    r.conn = sceHttpCreateConnectionWithURL(r.tpl, url.c_str(), 1);
    if (r.conn < 0) { g_lastErr = r.conn; return -1; }
    sceHttpSetResolveTimeOut(r.conn, 8 * 1000 * 1000);   // DNS can be slow on the first try
    sceHttpSetSendTimeOut(r.conn, 20 * 1000 * 1000);     // (redirects such as GitHub -> release-assets.githubusercontent.com are followed by libhttp by default)
    sceHttpSetConnectTimeOut(r.conn, 6 * 1000 * 1000);   // short: an unreachable server must not freeze the screen for long
    r.req = sceHttpCreateRequestWithURL(r.conn, method, url.c_str(), body ? (uint64_t)body->size() : 0);
    if (r.req < 0) { g_lastErr = r.req; return -1; }
    ghostSetHeaderMax(r.req, 256 * 1024);
    if (rangeFrom > 0) {
        char h[64];
        snprintf(h, sizeof h, "bytes=%llu-", (unsigned long long)rangeFrom);
        sceHttpAddRequestHeader(r.req, "Range", h, 0 /* overwrite */);
    }
    if (body) sceHttpAddRequestHeader(r.req, "Content-Type", "application/json", 0);
    g_lastErr = 0; int sr = sceHttpSendRequest(r.req, body ? body->data() : NULL, body ? body->size() : 0); if (sr < 0) { g_lastErr = sr; return -1; }   // DNS / TLS certificate problems end up here
    int32_t status = 0;
    int gs = sceHttpGetStatusCode(r.req, &status); if (gs < 0) { g_lastErr = gs; return -1; }
    return status;
}

int get(const std::string &url, std::string &body, uint64_t maxBytes) {
    Req r;
    int status = open(r, url, 0);
    if (status < 0) { r.~Req(); new (&r) Req(); status = open(r, url, 0); }   // one retry: the first DNS/TLS attempt often fails on a cold connection
    if (status < 0) return -1;
    body.clear();
    char buf[16 * 1024];
    for (;;) {
        int n = sceHttpReadData(r.req, buf, sizeof buf);
        if (n < 0) return -1;
        if (n == 0) break;
        body.append(buf, (size_t)n);
        if (body.size() > maxBytes) return -1;  // refuse absurdly large API answers
    }
    return status;
}

int post(const std::string &url, const std::string &json, std::string &body, uint64_t maxBytes) {
    Req r;
    int status = open(r, url, 0, ORBIS_METHOD_POST, &json);
    if (status < 0) return -1;
    body.clear();
    char buf[8 * 1024];
    for (;;) {
        int n = sceHttpReadData(r.req, buf, sizeof buf);
        if (n < 0) return -1;
        if (n == 0) break;
        body.append(buf, (size_t)n);
        if (body.size() > maxBytes) return -1;
    }
    return status;
}

int download(const std::string &url, const std::string &dst, uint64_t resumeFrom, const std::function<bool(uint64_t, uint64_t)> &progress) {
    Req r;
    int status = open(r, url, resumeFrom);
    if (status < 0) return -1;
    if (status != 200 && status != 206) return status;
    bool append = status == 206 && resumeFrom > 0;  // server ignored Range -> status 200 -> start over
    int lenType = 0;
    uint64_t len = 0;
    uint64_t total = 0;
    if (sceHttpGetResponseContentLength(r.req, &lenType, &len) >= 0 && lenType == ORBIS_HTTP_CONTENTLEN_EXIST) total = len + (append ? resumeFrom : 0);
    FILE *f = fopen(dst.c_str(), append ? "ab" : "wb");
    if (!f) return -1;
    uint64_t done = append ? resumeFrom : 0;
    static uint8_t buf[64 * 1024];
    int result = status;
    for (;;) {
        int n = sceHttpReadData(r.req, buf, sizeof buf);
        if (n < 0) { result = -1; break; }
        if (n == 0) break;
        if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) { result = -1; break; }
        done += (uint64_t)n;
        if (progress && !progress(done, total)) { result = -1; break; }
    }
    if (fclose(f) != 0) result = -1;
    return result;
}
}  // namespace net
