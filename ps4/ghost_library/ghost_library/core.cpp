#include "core.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <map>

#include "miniz.h"

namespace gl {

// =====================================================================================
// SHA-256
// =====================================================================================
namespace {
const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

struct Sha {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buf[64];
    size_t fill = 0;
    uint64_t total = 0;
    void block(const uint8_t *p) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25), ch = (e & f) ^ (~e & g), t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22), mj = (a & b) ^ (a & c) ^ (b & c), t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const void *data, size_t len) {
        const uint8_t *p = (const uint8_t *)data;
        total += len;
        while (len) {
            size_t n = std::min(len, 64 - fill);
            memcpy(buf + fill, p, n); fill += n; p += n; len -= n;
            if (fill == 64) { block(buf); fill = 0; }
        }
    }
    std::string finish() {
        uint64_t bits = total * 8;
        uint8_t pad = 0x80; update(&pad, 1);
        uint8_t z = 0; while (fill != 56) update(&z, 1);
        uint8_t l[8]; for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
        update(l, 8);
        char out[65];
        for (int i = 0; i < 8; i++) snprintf(out + i * 8, 9, "%08x", h[i]);
        return std::string(out, 64);
    }
};
}  // namespace

std::string sha256_hex(const void *data, size_t len) { Sha s; s.update(data, len); return s.finish(); }

bool sha256_file(const std::string &path, std::string &hexOut, const std::function<void(uint64_t, uint64_t)> &progress) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); uint64_t size = (uint64_t)ftell(f); fseek(f, 0, SEEK_SET);
    Sha s; std::vector<uint8_t> buf(256 * 1024); uint64_t done = 0; size_t n;
    while ((n = fread(buf.data(), 1, buf.size(), f)) > 0) { s.update(buf.data(), n); done += n; if (progress) progress(done, size); }
    bool err = ferror(f); fclose(f);
    if (err) return false;
    hexOut = s.finish();
    return true;
}

// =====================================================================================
// JSON
// =====================================================================================
static const J kNull;
const J &J::operator[](const char *key) const {
    if (t == Obj) for (auto &kv : o) if (kv.first == key) return kv.second;
    return kNull;
}
const J &J::at(size_t i) const { return (t == Arr && i < a.size()) ? a[i] : kNull; }

namespace {
struct Parser {
    const std::string &s; size_t i = 0; int depth = 0;
    explicit Parser(const std::string &str) : s(str) {}
    void ws() { while (i < s.size() && isspace((unsigned char)s[i])) i++; }
    static void utf8(std::string &out, uint32_t cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
        else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
    }
    bool hex4(uint32_t &v) {
        if (i + 4 > s.size()) return false; v = 0;
        for (int k = 0; k < 4; k++) { char c = s[i++]; v <<= 4; if (c >= '0' && c <= '9') v |= c - '0'; else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10; else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10; else return false; }
        return true;
    }
    bool str(std::string &out) {
        if (i >= s.size() || s[i] != '"') return false; i++;
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) return false;
            char e = s[i++];
            switch (e) {
                case '"': out += '"'; break; case '\\': out += '\\'; break; case '/': out += '/'; break;
                case 'b': out += '\b'; break; case 'f': out += '\f'; break; case 'n': out += '\n'; break; case 'r': out += '\r'; break; case 't': out += '\t'; break;
                case 'u': {
                    uint32_t cp; if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') { i += 2; uint32_t lo; if (!hex4(lo)) return false; cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); }
                    utf8(out, cp); break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(J &out) {
        if (++depth > 64) return false;
        ws(); if (i >= s.size()) return false;
        char c = s[i]; bool ok = false;
        if (c == '{') {
            out.t = J::Obj; i++; ws();
            if (i < s.size() && s[i] == '}') { i++; ok = true; }
            else for (;;) {
                ws(); std::string k; if (!str(k)) break; ws();
                if (i >= s.size() || s[i++] != ':') break;
                J v; if (!value(v)) break; out.o.emplace_back(std::move(k), std::move(v)); ws();
                if (i < s.size() && s[i] == ',') { i++; continue; }
                if (i < s.size() && s[i] == '}') { i++; ok = true; }
                break;
            }
        } else if (c == '[') {
            out.t = J::Arr; i++; ws();
            if (i < s.size() && s[i] == ']') { i++; ok = true; }
            else for (;;) {
                J v; if (!value(v)) break; out.a.push_back(std::move(v)); ws();
                if (i < s.size() && s[i] == ',') { i++; continue; }
                if (i < s.size() && s[i] == ']') { i++; ok = true; }
                break;
            }
        } else if (c == '"') { out.t = J::Str; ok = str(out.s); }
        else if (s.compare(i, 4, "true") == 0) { out.t = J::Bool; out.b = true; i += 4; ok = true; }
        else if (s.compare(i, 5, "false") == 0) { out.t = J::Bool; i += 5; ok = true; }
        else if (s.compare(i, 4, "null") == 0) { out.t = J::Null; i += 4; ok = true; }
        else { char *end; const char *st = s.c_str() + i; double d = strtod(st, &end); if (end != st) { out.t = J::Num; out.n = d; i += (size_t)(end - st); ok = true; } }
        depth--; return ok;
    }
};
}  // namespace

bool json_parse(const std::string &text, J &out) {
    Parser p(text); J v; if (!p.value(v)) return false; p.ws();
    if (p.i != text.size()) return false;
    out = std::move(v); return true;
}

std::string json_escape(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        switch (c) { case '"': o += "\\\""; break; case '\\': o += "\\\\"; break; case '\n': o += "\\n"; break; case '\r': o += "\\r"; break; case '\t': o += "\\t"; break;
            default: if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; } else o += (char)c; }
    }
    return o;
}

// =====================================================================================
// filesystem
// =====================================================================================
bool file_exists(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode); }
bool read_file(const std::string &p, std::string &out) {
    FILE *f = fopen(p.c_str(), "rb"); if (!f) return false;
    out.clear(); char buf[8192]; size_t n; while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    bool err = ferror(f); fclose(f); return !err;
}
bool write_file(const std::string &p, const std::string &data) {
    FILE *f = fopen(p.c_str(), "wb"); if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size(); ok = (fclose(f) == 0) && ok; return ok;
}
bool mkdir_p(const std::string &p) {
    if (p.empty()) return false;
    std::string cur;
    for (size_t i = 0; i <= p.size(); i++) {
        if (i == p.size() || p[i] == '/') {
            if (!cur.empty()) { struct stat st; if (stat(cur.c_str(), &st) != 0) { if (mkdir(cur.c_str(), 0777) != 0 && errno != EEXIST) return false; } else if (!S_ISDIR(st.st_mode)) return false; }
        }
        if (i < p.size()) cur += p[i];
    }
    return true;
}

// =====================================================================================
// policy
// =====================================================================================
bool PathPolicy::resolve(const std::string &in, std::string &normalized, std::string &err) const {
    std::string p = in;
    for (char &c : p) if (c == '\\') c = '/';
    while (!p.empty() && isspace((unsigned char)p.front())) p.erase(p.begin());
    while (!p.empty() && isspace((unsigned char)p.back())) p.pop_back();
    if (p.empty() || p.find('\0') != std::string::npos) { err = "Empty or invalid path."; return false; }
    if (p[0] != '/') { err = "Path must be absolute."; return false; }
    std::vector<std::string> parts; size_t i = 0;
    while (i <= p.size()) {
        size_t j = p.find('/', i); if (j == std::string::npos) j = p.size();
        std::string seg = p.substr(i, j - i);
        if (seg == "..") { err = "Path traversal is not allowed."; return false; }
        if (!seg.empty() && seg != ".") parts.push_back(seg);
        i = j + 1;
    }
    normalized = "/"; for (size_t k = 0; k < parts.size(); k++) { if (k) normalized += "/"; normalized += parts[k]; }
    std::string withSlash = normalized + "/";
    for (auto r : roots) {
        for (char &c : r) if (c == '\\') c = '/';
        while (!r.empty() && r.back() == '/') r.pop_back();
        r += "/";
        if (withSlash.compare(0, r.size(), r) == 0) return true;
    }
    err = "Path '" + normalized + "' is outside allowed locations."; return false;
}

bool is_blocked_extension(const std::string &name) {
    static const char *bad[] = {".exe", ".dll", ".bat", ".cmd", ".ps1", ".vbs", ".js", ".msi", ".scr", ".com", ".sh", ".elf", ".self", ".prx", ".sprx", ".py", ".jar", ".bin"};
    size_t dot = name.rfind('.'); if (dot == std::string::npos) return false;
    std::string ext = name.substr(dot); for (char &c : ext) c = (char)tolower((unsigned char)c);
    for (auto b : bad) if (ext == b) return true;
    return false;
}

// =====================================================================================
// dlclist.xml
// =====================================================================================
bool dlc_valid_name(const std::string &n) {
    if (n.empty() || n.size() > 64) return false;
    for (unsigned char c : n) if (!(isalnum(c) || c == '_' || c == '-')) return false;
    return true;
}

// Checks tag nesting, quotes and comments. Not a full XML parser, but enough to refuse a corrupted file before we touch it.
bool xml_wellformed(const std::string &x) {
    std::vector<std::string> stack; size_t i = 0; bool root = false;
    while (i < x.size()) {
        if (x[i] != '<') { i++; continue; }
        if (x.compare(i, 4, "<!--") == 0) { size_t e = x.find("-->", i + 4); if (e == std::string::npos) return false; i = e + 3; continue; }
        if (x.compare(i, 2, "<?") == 0) { size_t e = x.find("?>", i + 2); if (e == std::string::npos) return false; i = e + 2; continue; }
        if (x.compare(i, 9, "<![CDATA[") == 0) { size_t e = x.find("]]>", i + 9); if (e == std::string::npos) return false; i = e + 3; continue; }
        if (x.compare(i, 2, "<!") == 0) { size_t e = x.find('>', i); if (e == std::string::npos) return false; i = e + 1; continue; }
        size_t j = i + 1; bool closing = j < x.size() && x[j] == '/'; if (closing) j++;
        size_t ns = j; while (j < x.size() && !isspace((unsigned char)x[j]) && x[j] != '>' && x[j] != '/') j++;
        std::string name = x.substr(ns, j - ns); if (name.empty()) return false;
        char q = 0; bool selfClose = false;
        while (j < x.size()) {
            char c = x[j];
            if (q) { if (c == q) q = 0; }
            else if (c == '"' || c == '\'') q = c;
            else if (c == '>') break;
            else if (c == '/' && j + 1 < x.size() && x[j + 1] == '>') selfClose = true;
            j++;
        }
        if (j >= x.size() || q) return false;
        if (closing) { if (stack.empty() || stack.back() != name) return false; stack.pop_back(); }
        else if (!selfClose) { if (stack.empty() && root) return false; stack.push_back(name); root = true; }
        else { if (stack.empty()) { if (root) return false; root = true; } }
        i = j + 1;
    }
    return stack.empty() && root;
}

static std::string lower(std::string s) { for (char &c : s) c = (char)tolower((unsigned char)c); return s; }

DlcResult dlc_add(const std::string &xml, const std::string &name, std::string &out) {
    if (!dlc_valid_name(name)) return DlcBadName;
    if (!xml_wellformed(xml)) return DlcBadXml;
    std::string entry = "dlcpacks:/" + name + "/";
    std::string lx = lower(xml);
    size_t pathsOpen = lx.find("<paths"), pathsClose = lx.find("</paths>");
    if (pathsOpen == std::string::npos || pathsClose == std::string::npos || pathsClose < pathsOpen) return DlcNoPaths;
    // duplicate check inside <Paths> only
    std::string inside = lx.substr(pathsOpen, pathsClose - pathsOpen);
    if (inside.find("<item>" + lower(entry) + "</item>") != std::string::npos) return DlcAlready;
    // Pretty-printed file ("\n   </Paths>"): add the item on its own line in the file's style. Otherwise insert inline.
    size_t ls = xml.rfind('\n', pathsClose);
    bool pretty = ls != std::string::npos && xml.substr(ls + 1, pathsClose - ls - 1).find_first_not_of(" \t") == std::string::npos;
    if (pretty) {
        std::string indent = xml.substr(ls + 1, pathsClose - ls - 1);
        out = xml.substr(0, ls + 1) + indent + "\t<Item>" + entry + "</Item>\n" + xml.substr(ls + 1);
    } else {
        out = xml.substr(0, pathsClose) + "<Item>" + entry + "</Item>" + xml.substr(pathsClose);
    }
    if (!xml_wellformed(out)) return DlcBadXml;
    return DlcAdded;
}

// =====================================================================================
// install
// =====================================================================================
namespace {
size_t zread(void *opaque, mz_uint64 ofs, void *buf, size_t n) {
    FILE *f = (FILE *)opaque;
    if (fseek(f, (long)ofs, SEEK_SET) != 0) return 0;  // long is 64-bit on x86_64
    return fread(buf, 1, n, f);
}
size_t zwrite(void *opaque, mz_uint64, const void *buf, size_t n) { return fwrite(buf, 1, n, (FILE *)opaque); }

std::string join(const std::string &root, const std::string &virt) {
    std::string r = root; while (r.size() > 1 && r.back() == '/') r.pop_back();
    if (r == "/") return virt;
    return r + virt;
}
}  // namespace

InstallResult install_zip(const std::string &zipPath, const Plan &plan, const PathPolicy &policy, const std::string &root, const std::string &backupDir,
                          bool allowOverwrite, const std::function<void(const Step &)> &beforeWrite, const std::function<void(int, int)> &progress) {
    InstallResult R;
    struct Backup { std::string target, bak; };
    std::vector<Backup> backups; std::vector<std::string> created; FILE *zf = nullptr; mz_zip_archive z; memset(&z, 0, sizeof z); bool zopen = false;
    std::string tmpToClean;
    auto fail = [&](const std::string &msg) {
        if (!tmpToClean.empty()) remove(tmpToClean.c_str());
        for (auto it = backups.rbegin(); it != backups.rend(); ++it) { std::string d; if (read_file(it->bak, d)) write_file(it->target, d); }
        for (auto &c : created) remove(c.c_str());
        R.ok = false; R.error = msg; R.log.push_back("ROLLED BACK: " + msg);
        if (zopen) mz_zip_reader_end(&z);
        if (zf) fclose(zf);
        return R;
    };

    if (plan.steps.empty()) return fail("Nothing to install.");
    zf = fopen(zipPath.c_str(), "rb");
    if (!zf) return fail("Cannot open package.");
    fseek(zf, 0, SEEK_END); long zsize = ftell(zf);
    z.m_pRead = zread; z.m_pIO_opaque = zf;
    if (!mz_zip_reader_init(&z, (mz_uint64)zsize, 0)) return fail("Archive is corrupt.");
    zopen = true;

    // ---- 1. validate everything before touching the disk ----
    std::vector<int> idx; std::vector<std::string> targets;
    for (auto &s : plan.steps) {
        std::string norm, err;
        if (!policy.resolve(s.target, norm, err)) return fail(err);
        if (is_blocked_extension(s.source) || is_blocked_extension(norm)) return fail("Blocked file type: " + s.source);
        int k = mz_zip_reader_locate_file(&z, s.source.c_str(), nullptr, 0);
        if (k < 0) return fail("Missing in package: " + s.source);
        if (mz_zip_reader_is_file_a_directory(&z, (mz_uint)k)) return fail("Not a file: " + s.source);
        if (file_exists(join(root, norm)) && !allowOverwrite) return fail("Refusing to overwrite '" + norm + "' without approval.");
        idx.push_back(k); targets.push_back(norm);
    }
    std::string dlcPath;
    if (!plan.dlcName.empty()) {
        if (!dlc_valid_name(plan.dlcName)) return fail("Invalid DLC name.");
        std::string err; if (!policy.resolve(plan.dlcListPath, dlcPath, err)) return fail("dlclist path: " + err);
        std::string cur; if (!read_file(join(root, dlcPath), cur)) return fail("dlclist.xml not found at " + dlcPath);
        std::string tmp; DlcResult dr = dlc_add(cur, plan.dlcName, tmp);
        if (dr == DlcBadXml) return fail("dlclist.xml is not valid XML; left untouched.");
        if (dr == DlcNoPaths) return fail("dlclist.xml has no <Paths> list.");
    }
    R.log.push_back("Validation passed.");
    if (!mkdir_p(backupDir)) return fail("Cannot create backup folder.");

    // ---- 2. write files (temp + rename) ----
    for (size_t n = 0; n < plan.steps.size(); n++) {
        const std::string dest = join(root, targets[n]);
        if (!mkdir_p(dest.substr(0, dest.rfind('/')))) return fail("Cannot create folder for " + targets[n]);
        if (file_exists(dest)) {
            std::string bak = backupDir + "/" + std::to_string(backups.size()) + "_" + sha256_hex(dest.data(), dest.size()).substr(0, 8) + ".bak", d;
            if (!read_file(dest, d) || !write_file(bak, d)) return fail("Backup failed for " + targets[n]);
            backups.push_back({dest, bak});
        } else created.push_back(dest);
        if (beforeWrite) { try { beforeWrite(plan.steps[n]); } catch (const std::exception &e) { return fail(e.what()); } }
        tmpToClean = dest + ".ghosttmp";
        FILE *o = fopen(tmpToClean.c_str(), "wb");
        if (!o) return fail("Cannot write " + targets[n]);
        mz_bool ok = mz_zip_reader_extract_to_callback(&z, (mz_uint)idx[n], zwrite, o, 0);
        bool closed = fclose(o) == 0;
        if (!ok || !closed) return fail("Extraction failed (corrupt data or disk full): " + plan.steps[n].source);
        if (rename(tmpToClean.c_str(), dest.c_str()) != 0) return fail("Cannot finalize " + targets[n]);
        tmpToClean.clear();
        R.log.push_back("Wrote " + targets[n]);
        if (progress) progress((int)n + 1, (int)plan.steps.size());
    }

    // ---- 3. dlclist: insert one entry, keep the rest of the user's file untouched ----
    if (!plan.dlcName.empty()) {
        std::string p = join(root, dlcPath), cur, out;
        if (!read_file(p, cur)) return fail("Cannot re-read dlclist.xml");
        std::string bak = backupDir + "/dlclist_" + sha256_hex(cur.data(), cur.size()).substr(0, 8) + ".bak";
        if (!write_file(bak, cur)) return fail("Backup of dlclist.xml failed");
        backups.push_back({p, bak});
        DlcResult dr = dlc_add(cur, plan.dlcName, out);
        if (dr == DlcAdded) { if (!write_file(p, out)) return fail("Cannot write dlclist.xml"); R.log.push_back("dlclist: entry added."); }
        else if (dr == DlcAlready) R.log.push_back("dlclist: entry already present.");
        else return fail("dlclist.xml could not be updated.");
    }
    mz_zip_reader_end(&z); fclose(zf);
    R.ok = true; return R;
}

bool plan_from_manifest(const J &detail, const std::string &modId, Plan &plan, std::string &err) {
    const J &m = detail["manifest"];
    if (m.isNull()) { err = "Mod has no install manifest."; return false; }
    plan = Plan(); plan.modId = modId; plan.version = detail["mod"]["version"].str();
    const J &files = m["Files"];
    for (size_t i = 0; i < files.size(); i++) plan.steps.push_back({files.at(i)["Source"].str(), files.at(i)["Target"].str()});
    if (plan.steps.empty()) { err = "Manifest has no files."; return false; }
    plan.dlcName = m["DlcName"].str(); plan.dlcListPath = m["DlcListPath"].str();
    return true;
}

// =====================================================================================
// registry (ghost-installed.json, same shape as the Windows side)
// =====================================================================================
bool registry_record(const std::string &path, const std::string &modId, const std::string &version, const std::vector<std::string> &files, const std::string &dlcName) {
    std::string txt; J cur; std::vector<std::string> entries;
    if (read_file(path, txt) && json_parse(txt, cur) && cur.t == J::Arr) {
        for (auto &e : cur.a) {
            if (e["ModId"].str() == modId) continue;
            std::string line = "  {\"ModId\": \"" + json_escape(e["ModId"].str()) + "\", \"Version\": \"" + json_escape(e["Version"].str()) + "\", \"Files\": [";
            for (size_t i = 0; i < e["Files"].size(); i++) line += (i ? ", " : "") + std::string("\"") + json_escape(e["Files"].at(i).str()) + "\"";
            line += "], \"DlcName\": " + (e["DlcName"].isNull() ? std::string("null") : "\"" + json_escape(e["DlcName"].str()) + "\"") + "}";
            entries.push_back(line);
        }
    }
    std::string line = "  {\"ModId\": \"" + json_escape(modId) + "\", \"Version\": \"" + json_escape(version) + "\", \"Files\": [";
    for (size_t i = 0; i < files.size(); i++) line += (i ? ", " : "") + std::string("\"") + json_escape(files[i]) + "\"";
    line += "], \"DlcName\": " + (dlcName.empty() ? std::string("null") : "\"" + json_escape(dlcName) + "\"") + "}";
    entries.push_back(line);
    std::string out = "[\n"; for (size_t i = 0; i < entries.size(); i++) out += entries[i] + (i + 1 < entries.size() ? ",\n" : "\n"); out += "]\n";
    std::string dir = path.substr(0, path.rfind('/')); if (path.rfind('/') != std::string::npos) mkdir_p(dir);
    return write_file(path, out);
}

std::vector<std::string> registry_ids(const std::string &path) {
    std::vector<std::string> ids; std::string txt; J j;
    if (read_file(path, txt) && json_parse(txt, j) && j.t == J::Arr) for (auto &e : j.a) ids.push_back(e["ModId"].str());
    return ids;
}

// =====================================================================================
// compatibility + settings
// =====================================================================================
Compat check_compat(const GameSetup &g, const std::string &modRegion, const std::string &modVer, const std::vector<std::string> &modCusa) {
    if (!g.done) return {CompatWarn, "Set up your GTA V copy first (Options)."};
    if (modRegion != g.region) return {CompatBlock, "This mod is for the " + modRegion + " version; yours is " + g.region + "."};
    bool cusaOk = false; for (auto &c : modCusa) if (c == g.cusa) cusaOk = true;
    if (!cusaOk) return {CompatBlock, "Not listed for your CUSA (" + g.cusa + ")."};
    if (modVer != g.gameVersion) return {CompatWarn, "Made for game update " + modVer + "; you have " + g.gameVersion + ". It may crash."};
    return {CompatOk, "Compatible with your game."};
}

bool settings_load(const std::string &path, Settings &s) {
    std::string txt; if (!read_file(path, txt)) return false;
    size_t i = 0;
    while (i < txt.size()) {
        size_t e = txt.find('\n', i); if (e == std::string::npos) e = txt.size();
        std::string line = txt.substr(i, e - i); i = e + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        size_t eq = line.find('='); if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "setup_done") s.game.done = v == "1";
        else if (k == "region" && (v == "US" || v == "EU")) s.game.region = v;
        else if (k == "cusa") s.game.cusa = v;
        else if (k == "game_version") s.game.gameVersion = v;
        else if (k == "folder") s.game.folder = v;
        else if (k == "server") s.server = v;
        else if (k == "update_source" && (v == "server" || v == "github" || v == "custom")) s.updateSource = v;
        else if (k == "update_url") s.updateUrl = v;
        else if (k == "favorites") { s.favorites.clear(); size_t p = 0; while (p < v.size()) { size_t c = v.find(',', p); if (c == std::string::npos) c = v.size(); long id = atol(v.substr(p, c - p).c_str()); if (id > 0) s.favorites.push_back(id); p = c + 1; } }
    }
    return true;
}

bool settings_save(const std::string &path, const Settings &s) {
    std::string o = std::string("setup_done=") + (s.game.done ? "1" : "0") + "\nregion=" + s.game.region + "\ncusa=" + s.game.cusa + "\ngame_version=" + s.game.gameVersion +
                    "\nfolder=" + s.game.folder + "\nserver=" + s.server + "\nupdate_source=" + s.updateSource + "\nupdate_url=" + s.updateUrl + "\nfavorites=";
    for (size_t i = 0; i < s.favorites.size(); i++) o += (i ? "," : "") + std::to_string(s.favorites[i]);
    o += "\n";
    std::string dir = path.substr(0, path.rfind('/')); if (path.rfind('/') != std::string::npos) mkdir_p(dir);
    return write_file(path, o);
}

static bool parse_version(const std::string &v, std::vector<long> &out) {
    out.clear(); size_t i = 0; if (i < v.size() && (v[i] == 'v' || v[i] == 'V')) i++;
    if (i >= v.size()) return false;
    long cur = 0; bool digits = false;
    for (; i <= v.size(); i++) {
        if (i == v.size() || v[i] == '.') { if (!digits) return false; out.push_back(cur); cur = 0; digits = false; }
        else if (v[i] >= '0' && v[i] <= '9') { cur = cur * 10 + (v[i] - '0'); digits = true; if (cur > 1000000) return false; }
        else return false;
    }
    return true;
}
bool version_newer(const std::string &cand, const std::string &cur) {
    std::vector<long> a, b; if (!parse_version(cand, a) || !parse_version(cur, b)) return false;
    size_t n = a.size() > b.size() ? a.size() : b.size();
    for (size_t i = 0; i < n; i++) { long x = i < a.size() ? a[i] : 0, y = i < b.size() ? b[i] : 0; if (x != y) return x > y; }
    return false;
}

bool update_parse(const std::string &json, const std::string &component, UpdateInfo &out) {
    J j; if (!json_parse(json, j) || j.t != J::Obj) return false;
    const J &f = j["components"][component.c_str()]; if (f.isNull()) return false;
    UpdateInfo u; u.version = j["version"].str(); u.notes = j["notes"].str(); u.file = f["file"].str(); u.sha256 = f["sha256"].str(); u.size = (uint64_t)f["size"].num();
    if (u.version.empty() || u.file.empty() || u.file.find('/') != std::string::npos || u.file.find('\\') != std::string::npos || u.file.find("..") != std::string::npos) return false;
    if (u.sha256.size() != 64) return false;
    for (char &ch : u.sha256) { if (ch >= 'A' && ch <= 'F') ch = (char)(ch - 'A' + 'a'); if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false; }
    out = u; return true;
}

std::string update_base_url(const Settings &s, const std::string &repo) {
    std::string b;
    if (s.updateSource == "github") b = "https://github.com/" + repo + "/releases/latest/download/";
    else if (s.updateSource == "custom" && !s.updateUrl.empty()) { b = s.updateUrl; if (b.size() >= 5 && b.compare(b.size() - 5, 5, ".json") == 0) b.erase(b.rfind('/') + 1); }
    else b = s.server + "/updates/";
    if (b.empty() || b.back() != '/') b += '/';
    return b;
}

}  // namespace gl
