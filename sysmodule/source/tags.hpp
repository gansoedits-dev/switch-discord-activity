// Minimal ID3v2.3/2.4 reader: title, artist, album and where the cover is.
// The picture stays on the SD card (the module's heap is tiny).
#pragma once
#include <stdio.h>
#include <string.h>
#include <string>

struct Tags { std::string title, artist, album; long coverOff = 0; size_t coverLen = 0; bool png = false; };

static inline void putUtf8(std::string& o, unsigned c) {
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) { o += (char)(0xC0 | c >> 6); o += (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { o += (char)(0xE0 | c >> 12); o += (char)(0x80 | (c >> 6 & 63)); o += (char)(0x80 | (c & 63)); }
    else { o += (char)(0xF0 | c >> 18); o += (char)(0x80 | (c >> 12 & 63)); o += (char)(0x80 | (c >> 6 & 63)); o += (char)(0x80 | (c & 63)); }
}

static inline std::string id3Text(const unsigned char* p, size_t n) {
    std::string o;
    if (n < 2) return o;
    int enc = *p++; n--;
    if (enc == 3) return std::string((const char*)p, strnlen((const char*)p, n));
    if (enc == 0) { for (size_t i = 0; i < n && p[i]; i++) putUtf8(o, p[i]); return o; }
    bool be = enc == 2;
    if (n >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) { be = p[0] == 0xFE; p += 2; n -= 2; }
    for (size_t i = 0; i + 1 < n; i += 2) {
        unsigned c = be ? p[i] << 8 | p[i + 1] : p[i + 1] << 8 | p[i];
        if (!c) break;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            unsigned d = be ? p[i + 2] << 8 | p[i + 3] : p[i + 3] << 8 | p[i + 2];
            c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i += 2;
        }
        putUtf8(o, c);
    }
    return o;
}

static inline Tags readTags(const char* path) {
    Tags t;
    FILE* f = fopen(path, "rb");
    if (!f) return t;
    unsigned char h[10];
    auto be32 = [](const unsigned char* p) { return (unsigned long)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; };
    auto safe = [](const unsigned char* p) { return (unsigned long)(p[0] & 127) << 21 | (p[1] & 127) << 14 | (p[2] & 127) << 7 | (p[3] & 127); };
    if (fread(h, 1, 10, f) == 10 && !memcmp(h, "ID3", 3) && (h[3] == 3 || h[3] == 4)) {
        int ver = h[3];
        long end = 10 + (long)safe(h + 6), pos = 10;
        if (h[5] & 0x40) {  // extended header
            unsigned char e[4];
            if (fread(e, 1, 4, f) == 4) pos += ver == 4 ? safe(e) : be32(e) + 4;
        }
        static unsigned char buf[512];
        while (pos + 10 <= end && !fseek(f, pos, SEEK_SET) && fread(h, 1, 10, f) == 10 && h[0]) {
            unsigned long len = ver == 4 ? safe(h + 4) : be32(h + 4);
            if (!len || len > (unsigned long)(end - pos - 10)) break;
            size_t n = fread(buf, 1, len < sizeof(buf) ? len : sizeof(buf), f);
            if (!memcmp(h, "TIT2", 4)) t.title = id3Text(buf, n);
            else if (!memcmp(h, "TPE1", 4)) t.artist = id3Text(buf, n);
            else if (!memcmp(h, "TALB", 4)) t.album = id3Text(buf, n);
            else if (!memcmp(h, "APIC", 4) && !t.coverLen && n > 4) {
                size_t i = 1;
                while (i < n && buf[i]) i++;                       // mime
                t.png = i + 1 < n && strstr((const char*)buf + 1, "png");
                i += 2;                                            // NUL, picture type
                if (buf[0] == 1 || buf[0] == 2) { while (i + 1 < n && (buf[i] || buf[i + 1])) i += 2; i += 2; }
                else { while (i < n && buf[i]) i++; i++; }         // description
                if (i < n && len - i <= 2 * 1024 * 1024) { t.coverOff = pos + 10 + i; t.coverLen = len - i; }
            }
            pos += 10 + len;
        }
    }
    fclose(f);
    return t;
}
